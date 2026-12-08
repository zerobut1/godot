/**************************************************************************/
/*  lumen_scene.cpp                                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "lumen_scene.h"

#include "core/math/math_funcs_binary.h"
#ifdef DEV_ENABLED
#include "core/os/os.h"
#endif

#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_rt_scene.h"

#include <cfloat>

namespace RendererSceneRenderImplementation {

using namespace LumenConstants;

namespace {

constexpr int MIN_LEVEL = int(MIN_RES_LEVEL);
constexpr int MAX_LEVEL = int(MAX_RES_LEVEL);
constexpr int BIN_LEVEL = int(SUB_ALLOCATION_RES_LEVEL);

bool is_transform_orthogonal(const Transform3D &p_transform, Vector3 p_scale) {
	constexpr real_t epsilon = 0.0001f;
	if (!p_transform.is_finite() || p_scale[p_scale.min_axis_index()] < epsilon) {
		return false;
	}
	const Vector3 x = p_transform.basis.get_column(0) / p_scale.x;
	const Vector3 y = p_transform.basis.get_column(1) / p_scale.y;
	const Vector3 z = p_transform.basis.get_column(2) / p_scale.z;
	return Math::abs(x.dot(y)) < epsilon && Math::abs(x.dot(z)) < epsilon && Math::abs(y.dot(z)) < epsilon;
}

void store_xyz(float *r_xyz, const Vector3 &p_v) {
	r_xyz[0] = float(p_v.x);
	r_xyz[1] = float(p_v.y);
	r_xyz[2] = float(p_v.z);
}

void store_size(uint32_t (&r_xy)[2], Size2i p_size) {
	r_xy[0] = p_size.x;
	r_xy[1] = p_size.y;
}

bool is_emissive(const YutrelSceneInstanceSnapshot &p_instance, YutrelMaterialBridge &p_bridge) {
	const int count = RendererRD::MeshStorage::get_singleton()->mesh_get_surface_count(p_instance.mesh_rid);
	for (int i = 0; i < count; ++i) {
		const RID material = p_bridge.get_surface_material(*p_instance.geometry, p_instance.mesh_rid, i);
		YutrelMaterialBridge::Material resolved;
		if (p_bridge.get_material(material, resolved) && !resolved.transparent) {
			const YutrelMaterialData &data = resolved.data;
			const bool texture_emission = (data.flags & YutrelMaterialData::HAS_EMISSION_TEXTURE) && !(data.flags & YutrelMaterialData::EMISSION_OP_MULTIPLY);
			const bool cpu_emissive = (data.flags & YutrelMaterialData::UNLIT) ||
					(data.emission_energy > 0 && (texture_emission || data.emission[0] > 0 || data.emission[1] > 0 || data.emission[2] > 0));
			const bool custom_unlit = resolved.possible_shading_models == YutrelMaterialBridge::shading_model_bit(YutrelMaterialBridge::SHADING_UNLIT);
			const bool custom_emissive = resolved.custom_shader_rid.is_valid() && resolved.render_config.has_emissive_output;
			if (cpu_emissive || custom_unlit || custom_emissive) {
				return true;
			}
		}
	}
	return false;
}

bool has_two_sided_foliage(const YutrelSceneInstanceSnapshot &p_instance, YutrelMaterialBridge &p_bridge) {
	const uint32_t foliage_bit = YutrelMaterialBridge::shading_model_bit(YutrelMaterialBridge::SHADING_TWO_SIDED_FOLIAGE);
	const int count = RendererRD::MeshStorage::get_singleton()->mesh_get_surface_count(p_instance.mesh_rid);
	for (int i = 0; i < count; ++i) {
		const RID material = p_bridge.get_surface_material(*p_instance.geometry, p_instance.mesh_rid, i);
		YutrelMaterialBridge::Material resolved;
		if (p_bridge.get_material(material, resolved) && !resolved.transparent && (resolved.possible_shading_models & foliage_bit)) {
			return true;
		}
	}
	return false;
}

bool allows_card_sharing(const YutrelSceneInstanceSnapshot &p_instance, YutrelMaterialBridge &p_bridge) {
	const int count = RendererRD::MeshStorage::get_singleton()->mesh_get_surface_count(p_instance.mesh_rid);
	for (int i = 0; i < count; ++i) {
		const RID material = p_bridge.get_surface_material(*p_instance.geometry, p_instance.mesh_rid, i);
		YutrelMaterialBridge::Material resolved;
		if (p_bridge.get_material(material, resolved) && !resolved.transparent && resolved.custom_shader_rid.is_valid() &&
				(resolved.render_config.uses_world_position || resolved.render_config.has_custom_vertex)) {
			return false;
		}
	}
	return true;
}

Size2i compute_res_level_xy_bias(float p_aspect) {
	const float ratio = p_aspect >= 1.0f ? p_aspect : 1.0f / p_aspect;
	const uint32_t rounded = uint32_t(Math::round(MIN(ratio, float(1 << (MAX_LEVEL - MIN_LEVEL)))));
	const int bias = Math::get_shift_from_power_of_2(Math::previous_power_of_2(rounded));
	return p_aspect >= 1.0f ? Size2i(0, bias) : Size2i(bias, 0);
}

Vector4 page_card_uv(Point2i p_coord, Size2i p_pages) {
	const Vector2 step(1.0f / p_pages.x, 1.0f / p_pages.y);
	const Vector2 border = step * (0.5f * (PHYSICAL_PAGE_SIZE - VIRTUAL_PAGE_SIZE) / PHYSICAL_PAGE_SIZE);
	return Vector4(p_coord.x * step.x - (p_coord.x > 0 ? border.x : 0),
			p_coord.y * step.y - (p_coord.y > 0 ? border.y : 0),
			(p_coord.x + 1) * step.x + (p_coord.x + 1 < p_pages.x ? border.x : 0),
			(p_coord.y + 1) * step.y + (p_coord.y + 1 < p_pages.y ? border.y : 0));
}

} // namespace

void LumenCard::set_transform(const Transform3D &p_transform, const Vector3 &p_scale) {
	axis_x_flipped = p_transform.basis.determinant() < 0;
	world.origin = p_transform.xform(local.origin);
	world.axis_x = p_transform.basis.xform(axis_x_flipped ? -local.axis_x : local.axis_x).normalized();
	world.axis_y = p_transform.basis.xform(local.axis_y).normalized();
	world.axis_z = p_transform.basis.xform(local.axis_z).normalized();
	world.extent = local.extent * local.rotate_local_to_card(p_scale).abs();
	world.extent.z = MAX(world.extent.z, real_t(0.01));
	mesh_cards_origin = local.origin * p_scale;
	mesh_cards_extent = local.rotate_card_to_local(world.extent).abs();
	res_level_xy_bias = compute_res_level_xy_bias(float(world.extent.x / world.extent.y));
}

LumenMipMapDesc LumenCard::get_mip_map_desc(int p_level) const {
	LumenMipMapDesc desc;
	Size2i &level = desc.res_level_xy;
	level = Size2i(CLAMP(p_level - res_level_xy_bias.x, MIN_LEVEL, MAX_LEVEL), CLAMP(p_level - res_level_xy_bias.y, MIN_LEVEL, MAX_LEVEL));
	desc.sub_allocation = level.x <= BIN_LEVEL && level.y <= BIN_LEVEL;
	if (desc.sub_allocation) {
		desc.size_in_pages = Size2i(1, 1);
		desc.resolution = Size2i(1 << level.x, 1 << level.y);
		desc.page_resolution = desc.resolution;
	} else {
		level = level.maxi(BIN_LEVEL);
		desc.size_in_pages = Size2i(1 << (level.x - BIN_LEVEL), 1 << (level.y - BIN_LEVEL));
		desc.resolution = desc.size_in_pages * int(VIRTUAL_PAGE_SIZE);
		desc.page_resolution = Size2i(PHYSICAL_PAGE_SIZE, PHYSICAL_PAGE_SIZE);
	}
	return desc;
}

float LumenCard::distance_to(const Vector3 &p_camera) const {
	return (world.rotate_local_to_card(p_camera - world.origin).abs() - world.extent).max(Vector3()).length();
}

int LumenCard::desired_locked_level_from_distance(float p_distance, float p_max_distance, uint32_t p_min_resolution) const {
	const float distance = MAX(1.0f, p_distance);
	const float extent = float(MAX(world.extent.x, world.extent.y));
	const float projected = MIN(100.0f * extent / distance, 20.0f * extent);
	const uint32_t snapped = Math::next_power_of_2(uint32_t(MIN(projected, float(CARD_MAX_RESOLUTION))));
	if (distance >= p_max_distance || snapped < p_min_resolution) {
		return -1;
	}
	return CLAMP(Math::get_shift_from_power_of_2(MAX(snapped, MIN_CARD_RESOLUTION)), MIN_LEVEL, MAX_LEVEL);
}

int LumenCard::desired_locked_level(const Vector3 &p_camera, float p_max_distance, uint32_t p_min_resolution) const {
	return desired_locked_level_from_distance(distance_to(p_camera), p_max_distance, p_min_resolution);
}

uint32_t LumenScene::SpanPool::allocate(uint32_t p_count) {
	for (uint32_t i = 0; i < holes.size(); ++i) {
		Range &hole = holes[i];
		if (hole.count >= p_count) {
			const uint32_t start = hole.start;
			hole.start += p_count;
			hole.count -= p_count;
			if (!hole.count) {
				holes.remove_at(i);
			}
			return start;
		}
	}
	const uint32_t start = end;
	end += p_count;
	return start;
}

void LumenScene::SpanPool::release(uint32_t p_start, uint32_t p_count) {
	uint32_t i = 0;
	while (i < holes.size() && holes[i].start < p_start) {
		++i;
	}
	if (i && holes[i - 1].start + holes[i - 1].count == p_start) {
		--i;
		p_start = holes[i].start;
		p_count += holes[i].count;
		holes.remove_at(i);
	}
	if (i < holes.size() && p_start + p_count == holes[i].start) {
		p_count += holes[i].count;
		holes.remove_at(i);
	}
	if (p_start + p_count == end) {
		end = p_start;
	} else {
		holes.insert(i, { p_start, p_count });
	}
}

void LumenScene::unmap_page(uint32_t p_index) {
	LumenVirtualPage &page = pages[p_index];
	const auto &allocation = page.allocation;
	if (allocation.phys_page_coord.x < 0) {
		return;
	}
	const auto &desc = cards[page.card_index].surface_mip_maps[page.res_level - MIN_LEVEL].desc;
	allocator.free(desc.sub_allocation, desc.page_resolution, allocation.phys_page_coord, allocation.phys_atlas_rect);
	unlocked_allocation_heap.remove(p_index);
	last_captured_page_heap.remove(p_index);
	pages_to_recapture_heap.remove(p_index);
	lighting_state_resets.push_back(p_index);
	page.allocation = {};
	page.captured = false;
	page.sample = {};
	dirty_cards.insert(page.card_index);
}

void LumenScene::free_mip(LumenCard &r_card, int p_level) {
	LumenSurfaceMipMap &mip = r_card.surface_mip_maps[p_level - MIN_LEVEL];
	if (!mip.page_count) {
		return;
	}
	if (mip.locked) {
		remove_card_sharing(r_card);
	}
	for (uint32_t i = 0; i < mip.page_count; ++i) {
		unmap_page(mip.page_table_offset + i);
		pages[mip.page_table_offset + i] = {};
	}
	page_spans.release(mip.page_table_offset, mip.page_count);
	mip = {};
	gpu_dirty = true;
}

void LumenScene::update_card_mip_map_hierarchy(LumenCard &r_card) {
	const int prev_min = r_card.min_allocated_res_level;
	const int prev_max = r_card.max_allocated_res_level;
	bool changed = false;
	r_card.min_allocated_res_level = INT32_MAX;
	r_card.max_allocated_res_level = -1;
	const LumenSurfaceMipMap *parent = nullptr;
	for (int level = MIN_LEVEL; level <= MAX_LEVEL; ++level) {
		const LumenSurfaceMipMap &mip = r_card.surface_mip_maps[level - MIN_LEVEL];
		if (!mip.page_count) {
			continue;
		}
		bool mapped = false;
		for (uint32_t i = 0; i < mip.page_count; ++i) {
			const uint32_t index = mip.page_table_offset + i;
			LumenVirtualPage &page = pages[index];
			mapped |= page.allocation.phys_page_coord.x >= 0;
			const LumenVirtualPage::Sample prev_sample = page.sample;
			if (page.captured) {
				page.sample = { index, page.allocation.phys_atlas_rect.position / int(MIN_CARD_RESOLUTION), mip.desc.res_level_xy };
			} else if (parent) {
				const Size2i size = mip.desc.size_in_pages;
				const Point2i coord = Point2i(i % size.x, i / size.x) * parent->desc.size_in_pages / size;
				page.sample = pages[parent->page_table_offset + coord.x + coord.y * parent->desc.size_in_pages.x].sample;
			} else {
				// A recycled physical slot is invisible until its copy has been submitted.
				page.sample = {};
			}
			if (page.sample != prev_sample) {
				changed = true;
			}
		}
		if (!mapped) {
			free_mip(r_card, level);
			changed = true;
			continue;
		}
		r_card.min_allocated_res_level = MIN(r_card.min_allocated_res_level, level);
		r_card.max_allocated_res_level = level;
		parent = &mip;
	}
	if (changed || r_card.min_allocated_res_level != prev_min || r_card.max_allocated_res_level != prev_max) {
		gpu_dirty = true;
	}
}

LumenSurfaceMipMap &LumenScene::allocate_mip(uint32_t p_card, int p_level, bool p_lock) {
	LumenCard &card = cards[p_card];
	LumenSurfaceMipMap &mip = card.surface_mip_maps[p_level - MIN_LEVEL];
	if (!mip.page_count) {
		mip.desc = card.get_mip_map_desc(p_level);
		const Size2i size = mip.desc.size_in_pages;
		mip.page_count = size.x * size.y;
		mip.page_table_offset = page_spans.allocate(mip.page_count);
		if (pages.size() < page_spans.end) {
			pages.resize(page_spans.end);
		}
		for (uint32_t i = 0; i < mip.page_count; ++i) {
			LumenVirtualPage &page = pages[mip.page_table_offset + i];
			page.card_index = p_card;
			page.res_level = p_level;
			page.card_uv_rect = page_card_uv(Point2i(i % size.x, i / size.x), size);
		}
	}
	if (p_lock) {
		mip.locked = true;
		for (uint32_t i = 0; i < mip.page_count; ++i) {
			unlocked_allocation_heap.remove(mip.page_table_offset + i);
		}
		card.min_allocated_res_level = p_level;
		if (card.sharing_id != UINT64_MAX) {
			pending_add_sharing.insert(p_card);
		}
	}
	dirty_cards.insert(p_card);
	return mip;
}

void LumenScene::map_page(uint32_t p_index, LumenSurfaceMipMap &r_mip) {
	LumenVirtualPage &page = pages[p_index];
	ERR_FAIL_COND(!allocator.allocate(r_mip.desc.sub_allocation, r_mip.desc.page_resolution, page.allocation));
	if (!r_mip.locked) {
		unlocked_allocation_heap.add(feedback->get_frame_index(), p_index);
	}
	last_captured_page_heap.add(uniforms.update_frame_index, p_index);
}

void LumenScene::queue_capture(uint32_t p_index, LumenSurfaceCacheAllocator &r_capture, int p_copy, bool p_flip, bool p_resample_lighting) {
	const auto &page = pages[p_index];
	const auto &desc = cards[page.card_index].surface_mip_maps[page.res_level - MIN_LEVEL].desc;
	LumenSurfaceCacheAllocator::Allocation allocation;
	ERR_FAIL_COND(!r_capture.allocate(desc.sub_allocation, desc.page_resolution, allocation));
	card_pages_to_render.push_back({ p_index, allocation.phys_atlas_rect, p_copy, p_flip, p_resample_lighting });
	last_captured_page_heap.update(uniforms.update_frame_index, p_index);
	pages_to_recapture_heap.remove(p_index);
}

bool LumenScene::evict_oldest_allocation(uint32_t p_age) {
	if (!unlocked_allocation_heap.size()) {
		return false;
	}
	const uint32_t index = unlocked_allocation_heap.top();
	if (feedback->get_frame_index() - unlocked_allocation_heap.get_key(index) < p_age) {
		return false;
	}
	unmap_page(index);
#ifdef DEV_ENABLED
	if (unlikely(stats_enabled)) {
		++stats.num_evicted_pages;
	}
#endif
	return true;
}

const LumenScene::SharingEntry *LumenScene::find_matching_card_for_copy(const LumenCard &p_card, int p_level) const {
	const auto *entries = card_sharing_map.getptr(p_card.sharing_id);
	if (entries) {
		// The sharing ID contains a 32-bit hash. Check the donor's full layout identity.
		const uint64_t variant_id = meshes[p_card.instance_slot].cards_variant_id;
		for (const SharingEntry &entry : *entries) {
			if (entry.ready && entry.level >= p_level && entry.cards_variant_id == variant_id) {
				return &entry;
			}
		}
	}
	return nullptr;
}

void LumenScene::remove_card_sharing(LumenCard &r_card) {
	if (r_card.sharing_slot >= 0) {
		pending_remove_sharing.push_back({ r_card.sharing_id, r_card.sharing_slot });
		r_card.sharing_slot = -1;
	}
}

void LumenScene::flush_pending_card_sharing() {
	// Keep the UE sparse list order: release slots in ascending order, reuse the
	// last freed slot first, and insert higher-resolution donors first per ID.
	pending_remove_sharing.sort();
	for (const auto &remove : pending_remove_sharing) {
		card_sharing_map[remove.id][remove.slot].ready = false;
		free_sharing_slots[remove.id].push_back(remove.slot);
	}
	LocalVector<SharingAddition> adds;
	for (uint32_t index : pending_add_sharing) {
		const LumenCard &card = cards[index];
		if (card.min_allocated_res_level != INT32_MAX && card.sharing_id != UINT64_MAX) {
			adds.push_back({ card.sharing_id, { meshes[card.instance_slot].cards_variant_id, index, card.min_allocated_res_level, card.axis_x_flipped } });
		}
	}
	adds.sort();
	for (const auto &add : adds) {
		auto &entries = card_sharing_map[add.id];
		auto *holes = free_sharing_slots.getptr(add.id);
		int slot = int(entries.size());
		if (holes && !holes->is_empty()) {
			slot = (*holes)[holes->size() - 1];
			holes->resize(holes->size() - 1);
			entries[slot] = add.entry;
		} else {
			entries.push_back(add.entry);
		}
		cards[add.entry.card].sharing_slot = slot;
		dirty_cards.insert(add.entry.card);
	}
	for (const auto &remove : pending_remove_sharing) {
		const auto *holes = free_sharing_slots.getptr(remove.id);
		if (holes && holes->size() == card_sharing_map[remove.id].size()) {
			card_sharing_map.erase(remove.id);
			free_sharing_slots.erase(remove.id);
		}
	}
	pending_add_sharing.clear();
	pending_remove_sharing.clear();
}

void LumenScene::update_sharing_readiness(uint32_t p_card) {
	const LumenCard &card = cards[p_card];
	if (card.sharing_slot < 0) {
		return;
	}
	SharingEntry &entry = card_sharing_map[card.sharing_id][card.sharing_slot];
	if (!entry.ready) {
		const auto &mip = card.surface_mip_maps[card.min_allocated_res_level - MIN_LEVEL];
		for (uint32_t i = 0; i < mip.page_count; ++i) {
			const uint32_t page = mip.page_table_offset + i;
			if (!pages[page].captured || pages_to_recapture_heap.is_present(page)) {
				return;
			}
		}
		entry.ready = true;
	}
}

void LumenScene::release_instance(uint32_t p_slot) {
	pending_card_slots.erase(p_slot);
	const LumenMeshCardsDataGPU &mesh = meshes[p_slot].gpu;
	for (uint32_t i = 0; i < mesh.card_count; ++i) {
		LumenCard &card = cards[mesh.first_card + i];
		for (int level = MIN_LEVEL; level <= MAX_LEVEL; ++level) {
			free_mip(card, level);
		}
		card = {};
	}
	if (mesh.card_count) {
		card_spans.release(mesh.first_card, mesh.card_count);
		++card_mapping_generation;
	}
	meshes[p_slot] = {};
	scene_instance_to_mesh_cards[p_slot] = LUMEN_INVALID_MESH_CARDS_INDEX;
	gpu_dirty = true;
}

void LumenScene::sync_instance(uint32_t p_slot, const YutrelSceneInstanceSnapshot &p_instance, LumenMeshCardsCache &p_cache, YutrelMaterialBridge &p_bridge, const YutrelRayTracingScene &p_rt_scene) {
	constexpr uint32_t mask_surface = 2;
	MeshCards &mesh = meshes[p_slot];
	if (!p_instance.active || !(p_instance.ray_mask & mask_surface) || !p_instance.geometry) {
		release_instance(p_slot);
		return;
	}

	const Transform3D &transform = p_instance.transform;
	const Vector3 scale = transform.basis.get_scale_abs();
	if (!is_transform_orthogonal(transform, scale)) {
		release_instance(p_slot);
		return;
	}
	const bool mirrored = transform.basis.determinant() < 0;
	const LumenMeshCardsBuildData *build = nullptr;
	uint64_t cards_version, cards_variant_id;
	const auto status = p_cache.request_or_get(p_instance.mesh_rid, p_bridge, &p_rt_scene, build, {}, true, p_instance.geometry, &cards_version, &cards_variant_id);
	if (status != LumenMeshCardsCache::QueryStatus::READY || !build) {
		release_instance(p_slot);
		if (status == LumenMeshCardsCache::QueryStatus::PENDING) {
			pending_card_slots.insert(p_slot);
		}
		return;
	}
	bool rebuild = mesh.generation != p_instance.generation || mesh.mesh != p_instance.mesh_rid ||
			mesh.mesh_version != p_instance.mesh_version || mesh.cards_version != cards_version || mesh.cards_variant_id != cards_variant_id ||
			mesh.mirrored != mirrored || !mesh.scale.is_equal_approx(scale);
	bool emissive = mesh.emissive;
	bool two_sided_foliage = mesh.two_sided_foliage;
	if (rebuild || mesh.material_hash != p_instance.material_hash) {
		emissive = is_emissive(p_instance, p_bridge);
		two_sided_foliage = build->mostly_two_sided && has_two_sided_foliage(p_instance, p_bridge);
		rebuild |= mesh.emissive != emissive;
		if (mesh.two_sided_foliage != two_sided_foliage) {
			mesh.two_sided_foliage = two_sided_foliage;
			gpu_dirty = true;
		}
	}
	if (rebuild) {
		release_instance(p_slot);
		mesh.generation = p_instance.generation;
		mesh.mesh = p_instance.mesh_rid;
		mesh.mesh_version = p_instance.mesh_version;
		mesh.cards_version = cards_version;
		mesh.cards_variant_id = cards_variant_id;
		mesh.material_hash = p_instance.material_hash;
		mesh.scale = scale;
		mesh.mirrored = mirrored;
		mesh.gpu.flags = uint32_t(build->mostly_two_sided);
		mesh.emissive = emissive;
		mesh.two_sided_foliage = two_sided_foliage;
		const float min_area = emissive ? 0.002f : 0.01f;
		const Vector3 bounds = build->bounds.size * scale;
		if (MAX(bounds.x * bounds.y, MAX(bounds.y * bounds.z, bounds.x * bounds.z)) <= min_area) {
			return;
		}
		const LumenCardBuildData *kept[MAX_LOOKUP_CARDS];
		for (const LumenCardBuildData &source : build->cards) {
			const Vector3 extent = source.obb.extent * source.obb.rotate_local_to_card(scale).abs();
			if (4 * extent.x * extent.y > min_area) {
				kept[mesh.gpu.card_count++] = &source;
				if (mesh.gpu.card_count == MAX_LOOKUP_CARDS) {
					break;
				}
			}
		}
		if (!mesh.gpu.card_count) {
			return;
		}
		mesh.gpu.first_card = card_spans.allocate(mesh.gpu.card_count);
		++card_mapping_generation;
		if (cards.size() < card_spans.end) {
			cards.resize(card_spans.end);
		}
		for (uint32_t i = 0; i < mesh.gpu.card_count; ++i) {
			LumenCard &card = cards[mesh.gpu.first_card + i];
			card.instance_slot = p_slot;
			card.allocation_generation = card_mapping_generation;
			card.local = kept[i]->obb;
			card.axis_aligned_direction_index = kept[i]->axis_aligned_direction_index;
			mesh.gpu.card_lookup[card.axis_aligned_direction_index] |= 1u << i;
		}
		scene_instance_to_mesh_cards[p_slot] = p_slot;
	} else if (mesh.material_hash != p_instance.material_hash) {
		mesh.material_hash = p_instance.material_hash;
		for (uint32_t i = 0; i < mesh.gpu.card_count; ++i) {
			const uint32_t index = mesh.gpu.first_card + i;
			LumenCard &card = cards[index];
			remove_card_sharing(card);
			pending_add_sharing.insert(index);
			for (const auto &mip : card.surface_mip_maps) {
				for (uint32_t j = 0; j < mip.page_count; ++j) {
					const uint32_t page = mip.page_table_offset + j;
					if (last_captured_page_heap.is_present(page) && !pages_to_recapture_heap.is_present(page)) {
						pages_to_recapture_heap.add(uniforms.update_frame_index, page);
					}
				}
			}
		}
	} else if (mesh.transform_hash == p_instance.transform_hash) {
		return;
	}

	mesh.transform_hash = p_instance.transform_hash;
	store_xyz(mesh.gpu.world_origin, transform.origin);
	for (int i = 0; i < 3; ++i) {
		store_xyz(mesh.gpu.world_to_local_rotation[i], transform.basis.get_column(i) / scale[i]);
	}
	uint32_t custom_id = UINT32_MAX;
	if (allows_card_sharing(p_instance, p_bridge)) {
		custom_id = hash_murmur3_one_64(mesh.mesh.get_id());
		custom_id = hash_murmur3_one_64(mesh.mesh_version, custom_id);
		custom_id = hash_murmur3_one_64(mesh.cards_version, custom_id);
		custom_id = hash_murmur3_one_64(mesh.cards_variant_id, custom_id);
		custom_id = hash_murmur3_one_64(mesh.material_hash, custom_id);
		for (int axis = 0; axis < 3; ++axis) {
			custom_id = hash_murmur3_one_32(uint32_t(Math::round(mesh.scale[axis] * 1024.0f)), custom_id);
		}
	}
	for (uint32_t i = 0; i < mesh.gpu.card_count; ++i) {
		const uint32_t index = mesh.gpu.first_card + i;
		LumenCard &card = cards[index];
		card.set_transform(transform, scale);
		const LumenCardSharingId id = custom_id == UINT32_MAX ? UINT64_MAX :
				(uint64_t(custom_id) << 32) | (uint64_t(i) << 11) | (card.axis_aligned_direction_index << 8) | (card.res_level_xy_bias.y << 4) | card.res_level_xy_bias.x;
		if (card.sharing_id != id) {
			remove_card_sharing(card);
			card.sharing_id = id;
			if (card.min_allocated_res_level != INT32_MAX) {
				pending_add_sharing.insert(index);
			}
		}
	}
	gpu_dirty = true;
}

static uint32_t get_mesh_card_distance_bin(float p_distance_m) {
	const uint32_t offset = uint32_t(MAX(1.0f, p_distance_m * METERS_TO_UE - 1000.0f));
	return MIN(uint32_t(Math::get_shift_from_power_of_2(Math::previous_power_of_2(offset))), NUM_DISTANCE_BUCKETS - 1);
}

void LumenScene::Requests::add(uint32_t p_card, int p_level, int p_page, float p_distance) {
	const uint32_t bin = get_mesh_card_distance_bin(p_distance);
	++histogram[bin];
	entries.push_back({ p_card, p_level, p_page, bin });
}

void LumenScene::update_surface_cache_feedback(Requests &r_requests) {
	LocalVector<LumenSurfaceCacheFeedback::Result> results;
	feedback->take_ready(results);
	for (const LumenSurfaceCacheFeedback::Result &result : results) {
		if (result.data.size() < int(sizeof(LumenSurfaceCacheFeedbackGPU)) || !result.buffer_size) {
			continue;
		}
		const uint32_t capacity = uint32_t(result.data.size() / sizeof(LumenSurfaceCacheFeedbackGPU));
		const uint32_t *words = reinterpret_cast<const uint32_t *>(result.data.ptr());
		const uint32_t count = MIN(words[0], capacity - 1);
#ifdef DEV_ENABLED
		if (unlikely(stats_enabled)) {
			stats.num_feedback_elements += count;
		}
#endif
		for (uint32_t i = 1; i <= count; ++i) {
			const uint32_t a = words[2 * i];
			const uint32_t b = words[2 * i + 1];
			const uint32_t index = a & 0xffffffu;
			const uint32_t hits = b >> 16;
			if (hits <= LumenSurfaceCacheFeedback::MIN_PAGE_HITS || index >= card_spans.end ||
					cards[index].instance_slot == UINT32_MAX || cards[index].allocation_generation > result.card_generation) {
				continue;
			}
			const LumenCard &card = cards[index];
			const int level = CLAMP(int(a >> 24), MIN_LEVEL, MAX_LEVEL);
			const Size2i size = card.get_mip_map_desc(level).size_in_pages;
			const int local = MIN(int(b & 255), size.x - 1) + MIN(int((b >> 8) & 255), size.y - 1) * size.x;
			const auto &mip = card.surface_mip_maps[level - MIN_LEVEL];
			const uint32_t page = mip.page_table_offset + local;
			if (mip.page_count && pages[page].allocation.phys_page_coord.x >= 0) {
				if (!mip.locked) {
					unlocked_allocation_heap.update(feedback->get_frame_index(), page);
				}
			} else if (level > card.min_allocated_res_level) {
				float distance = FLT_MAX;
				for (const ActiveView &view : active_views) {
					distance = MIN(distance, card.distance_to(view.origin));
				}
				const float normalized_hits = float(hits) / result.buffer_size;
				r_requests.add(index, level, local, distance + 25.0f + 25.0f * (1.0f - normalized_hits));
			}
		}
	}
}

void LumenScene::process_requests(Requests &r_requests) {
	uint32_t offsets[NUM_DISTANCE_BUCKETS] = {};
	for (uint32_t i = 1; i < NUM_DISTANCE_BUCKETS; ++i) {
		offsets[i] = offsets[i - 1] + r_requests.histogram[i - 1];
	}
	LocalVector<SurfaceCacheRequest> sorted, hi_res;
	LocalVector<uint32_t> invalidated_copies;
	sorted.resize(r_requests.entries.size());
	for (const auto &request : r_requests.entries) {
		sorted[offsets[request.distance_bin]++] = request;
	}

	LumenSurfaceCacheAllocator capture;
	constexpr int side = CAPTURE_SIZE / PHYSICAL_PAGE_SIZE;
	capture.init(Size2i(side, side));
	last_process_had_unsatisfied_locked = false;
	const uint32_t budget = captures_this_frame < CARD_CAPTURES_PER_FRAME ? CARD_CAPTURES_PER_FRAME - captures_this_frame : 0;
	for (uint32_t req_idx = 0; req_idx < sorted.size(); ++req_idx) {
		const auto &request = sorted[req_idx];
		if (card_pages_to_render.size() + hi_res.size() >= budget) {
			for (uint32_t rem = req_idx; rem < sorted.size(); ++rem) {
				if (sorted[rem].local_page < 0) {
					last_process_had_unsatisfied_locked = true;
					break;
				}
			}
			break;
		}
		LumenCard &card = cards[request.card];
		if (request.local_page >= 0) {
			hi_res.push_back(request);
			continue;
		}
		int level = request.level;
		auto desc = card.get_mip_map_desc(level);
		while (!allocator.is_space_available(desc, false) && evict_oldest_allocation(2)) {
		}
		while (level > MIN_LEVEL && !allocator.is_space_available(desc, false)) {
			desc = card.get_mip_map_desc(--level);
		}
		const uint32_t page_count = desc.size_in_pages.x * desc.size_in_pages.y;
		if (!allocator.is_space_available(desc, false) || !capture.is_space_available(desc, false) ||
				page_count > budget - card_pages_to_render.size()) {
			last_process_had_unsatisfied_locked = true;
			continue;
		}

		int copy = -1;
		bool flip = false;
		const int previous = card.min_allocated_res_level;
		const bool resample_lighting = previous != INT32_MAX;
		bool invalidate_copy = false;
		if (previous != INT32_MAX && level <= previous) {
			copy = int(request.card);
			const auto &old = card.surface_mip_maps[previous - MIN_LEVEL];
			for (uint32_t i = 0; i < old.page_count; ++i) {
				invalidate_copy |= pages_to_recapture_heap.is_present(old.page_table_offset + i);
			}
		} else if (const auto *donor = find_matching_card_for_copy(card, level)) {
			copy = int(donor->card);
			flip = donor->flipped != card.axis_x_flipped;
		}
		if (previous != INT32_MAX) {
			free_mip(card, previous);
		}
		for (int lower = MIN_LEVEL; lower < level; ++lower) {
			free_mip(card, lower);
		}
		auto &mip = allocate_mip(request.card, level, true);
		card.last_requested_level = request.level;
		for (uint32_t i = 0; i < mip.page_count; ++i) {
			const uint32_t page = mip.page_table_offset + i;
			if (pages[page].allocation.phys_page_coord.x < 0) {
				map_page(page, mip);
				queue_capture(page, capture, copy, flip, resample_lighting);
				if (invalidate_copy) {
					invalidated_copies.push_back(page);
				}
			}
		}
	}
	for (const auto &request : hi_res) {
		const LumenCard &card = cards[request.card];
		if (request.level <= card.min_allocated_res_level || card_pages_to_render.size() >= budget) {
			continue;
		}
		const auto desc = card.get_mip_map_desc(request.level);
		while (!allocator.is_space_available(desc, true) && evict_oldest_allocation(LumenSurfaceCacheFeedback::TILE_SIZE * LumenSurfaceCacheFeedback::TILE_SIZE)) {
		}
		if (!allocator.is_space_available(desc, true) || !capture.is_space_available(desc, true)) {
			continue;
		}
		const bool resample_lighting = card.min_allocated_res_level != INT32_MAX;
		auto &mip = allocate_mip(request.card, request.level, false);
		const uint32_t page = mip.page_table_offset + request.local_page;
		if (pages[page].allocation.phys_page_coord.x < 0) {
			map_page(page, mip);
			queue_capture(page, capture, -1, false, resample_lighting);
		}
	}

	flush_pending_card_sharing();
	auto recapture = [&](uint32_t p_index) {
		const auto &page = pages[p_index];
		const auto &desc = cards[page.card_index].surface_mip_maps[page.res_level - MIN_LEVEL].desc;
		if (!capture.is_space_available(desc, true)) {
			return false;
		}
		queue_capture(p_index, capture, -1, false, true);
		return true;
	};
	while (pages_to_recapture_heap.size() && card_pages_to_render.size() < budget) {
		if (!recapture(pages_to_recapture_heap.top())) {
			break;
		}
	}

	const int capture_pages = int((uint32_t(atlas_size / Math::sqrt(float(CARD_CAPTURE_FACTOR)) + 0.5f) + PHYSICAL_PAGE_SIZE - 1) / PHYSICAL_PAGE_SIZE);
	const int capture_side = CLAMP(capture_pages * int(PHYSICAL_PAGE_SIZE), int(CARD_MAX_RESOLUTION), atlas_size);
	const int max_refresh_texels = MAX(int(capture_side * capture_side * CARD_CAPTURE_REFRESH_FRACTION), int(PHYSICAL_PAGE_SIZE * PHYSICAL_PAGE_SIZE));
	int refresh_texels = max_refresh_texels - refresh_texels_this_frame;
	const uint32_t max_refresh_pages = CLAMP(uint32_t(CARD_CAPTURES_PER_FRAME * CARD_CAPTURE_REFRESH_FRACTION), 1u, CARD_CAPTURES_PER_FRAME);
	const uint32_t remaining_refresh = refresh_pages_this_frame < max_refresh_pages ? max_refresh_pages - refresh_pages_this_frame : 0;
	uint32_t refresh_pages = MIN(remaining_refresh, card_pages_to_render.size() < budget ? budget - card_pages_to_render.size() : 0u);
	while (last_captured_page_heap.size() && refresh_pages) {
		const uint32_t page = last_captured_page_heap.top();
		refresh_texels -= pages[page].allocation.phys_atlas_rect.get_area();
		if (last_captured_page_heap.get_key(page) == uniforms.update_frame_index || refresh_texels < 0 || !recapture(page)) {
			break;
		}
		refresh_texels_this_frame += pages[page].allocation.phys_atlas_rect.get_area();
		++refresh_pages_this_frame;
		--refresh_pages;
	}
	if (evict_oldest_allocation(UNUSED_PAGE_RETENTION_FRAMES)) {
		while (evict_oldest_allocation(UNUSED_PAGE_RETENTION_FRAMES)) {
		}
		// A refresh or invalidation queued above may have lost its physical page.
		for (uint32_t i = card_pages_to_render.size(); i > 0; --i) {
			if (!last_captured_page_heap.is_present(card_pages_to_render[i - 1].page_index)) {
				card_pages_to_render.remove_at(i - 1);
			}
		}
	}
	for (uint32_t index : invalidated_copies) {
		pages_to_recapture_heap.add(uniforms.update_frame_index, index);
	}
	captures_this_frame += card_pages_to_render.size();
	for (uint32_t index : dirty_cards) {
		if (index < card_spans.end && cards[index].instance_slot != UINT32_MAX) {
			update_card_mip_map_hierarchy(cards[index]);
			update_sharing_readiness(index);
		}
	}
	dirty_cards.clear();
}

LumenScene::ActiveView::ActiveView(const YutrelFrameData &p_frame) :
		origin(p_frame.camera_position[0], p_frame.camera_position[1], p_frame.camera_position[2]),
		ortho(p_frame.camera_forward[3] != 0) {
	const auto &m = p_frame.unjittered_view_projection;
	for (int col = 0; col < 4; ++col) {
		// Outward normals: inside requires z <= w (reverse-Z near), -w <= x,y <= w.
		frustum_planes[0][col] = m[2][col] - m[3][col];
		frustum_planes[1][col] = -m[0][col] - m[3][col];
		frustum_planes[2][col] = m[0][col] - m[3][col];
		frustum_planes[3][col] = m[1][col] - m[3][col];
		frustum_planes[4][col] = -m[1][col] - m[3][col];
	}
	for (auto &plane : frustum_planes) {
		const float length = Vector3(plane[0], plane[1], plane[2]).length();
		if (length > 0) {
			for (float &v : plane) {
				v /= length;
			}
		}
	}
}

bool LumenScene::register_view(uint64_t p_view_id, RID p_scenario, const IndirectLightingInputs &p_inputs, uint64_t p_frame) {
	bool is_new_view = true;
	for (uint32_t i = active_views.size(); i > 0; --i) {
		const ActiveView &entry = active_views[i - 1];
		if (entry.scenario != p_scenario || (p_frame > entry.last_seen_frame && p_frame - entry.last_seen_frame > 1)) {
			active_views.remove_at(i - 1);
		} else if (entry.view_id == p_view_id) {
			active_views.remove_at(i - 1);
			is_new_view = false;
		}
	}
	ActiveView view(p_inputs.frame);
	view.view_id = p_view_id;
	view.scenario = p_scenario;
	view.max_trace_distance = p_inputs.environment.lumen.max_trace_distance;
	view.last_seen_frame = p_frame;
	active_views.push_back(view);
	return is_new_view;
}

void LumenScene::unregister_view(uint64_t p_view_id) {
	for (uint32_t i = active_views.size(); i > 0; --i) {
		if (active_views[i - 1].view_id == p_view_id) {
			active_views.remove_at(i - 1);
		}
	}
}

void LumenScene::update(const IndirectLightingInputs &p_inputs, LumenMeshCardsCache &p_cache, uint64_t p_view_id) {
	// Each scenario observes completions independently, including updates polled by another world.
	const uint64_t completion_revision = p_cache.poll_completed();
	const YutrelSceneSnapshot &snapshot = p_inputs.rt_scene.get_snapshot();
	const YutrelSceneDelta &delta = snapshot.delta;
	const int size = p_inputs.environment.lumen.surface_cache_atlas_size;
	card_pages_to_render.clear();
	const uint64_t frame = RendererCompositor::get_singleton()->get_frame_number();
	const RID scenario = YutrelRayTracingScene::get_scenario(p_inputs.render_data);
	register_view(p_view_id, scenario, p_inputs, frame);
	if (render_frame != frame) {
		render_frame = frame;
		captures_this_frame = 0;
		refresh_pages_this_frame = 0;
		refresh_texels_this_frame = 0;
		if (++uniforms.update_frame_index == 0) {
			++uniforms.update_frame_index;
		}
	}
	if (reset_required || size != atlas_size || compress_requested != p_inputs.environment.lumen.surface_cache_compress ||
			(revision != delta.revision && delta.full_reset)) {
		reset_required = false;
		compress_requested = p_inputs.environment.lumen.surface_cache_compress;
		atlas_size = size;
		const int side = size / int(PHYSICAL_PAGE_SIZE);
		allocator.init(Size2i(side, side));
		feedback = std::make_unique<LumenSurfaceCacheFeedback>();
		unlocked_allocation_heap.clear();
		last_captured_page_heap.clear();
		pages_to_recapture_heap.clear();
		card_sharing_map.clear();
		free_sharing_slots.clear();
		pending_remove_sharing.clear();
		pending_add_sharing.clear();
		dirty_cards.clear();
		lighting_state_resets.clear();
		if (page_lighting_state_buffer.is_valid()) {
			RD::get_singleton()->free_rid(page_lighting_state_buffer);
			page_lighting_state_buffer = RID();
			lighting_state_capacity = 0;
		}
		cards.clear();
		pages.clear();
		meshes.clear();
		pending_card_slots.clear();
		scene_instance_to_mesh_cards.clear();
		card_spans = SpanPool();
		page_spans = SpanPool();
		++card_mapping_generation;
		revision = UINT64_MAX;
		last_locked_eval_views.clear();
		locked_levels_converged = false;
		gpu_dirty = true;
	}
	const uint32_t old_size = meshes.size();
	for (uint32_t i = snapshot.instances.size(); i < old_size; ++i) {
		release_instance(i);
	}
	meshes.resize(snapshot.instances.size());
	scene_instance_to_mesh_cards.resize(meshes.size());
	for (uint32_t i = old_size; i < meshes.size(); ++i) {
		scene_instance_to_mesh_cards[i] = LUMEN_INVALID_MESH_CARDS_INDEX;
	}
	if (revision != delta.revision) {
		// Other viewport passes can advance the RT scene while Lumen is inactive.
		// Reconcile the complete snapshot if the latest event lists cannot bridge that gap.
		const bool incremental = revision != UINT64_MAX && delta.revision == revision + 1 && delta.has_changes();
		if (incremental) {
			for (uint32_t slot : delta.removed_slots) {
				if (slot < meshes.size()) {
					release_instance(slot);
				}
			}
			for (const auto *slots : { &delta.added_slots, &delta.mesh_changed_slots, &delta.material_changed_slots, &delta.transform_changed_slots }) {
				for (uint32_t slot : *slots) {
					sync_instance(slot, snapshot.instances[slot], p_cache, *p_inputs.material_bridge, p_inputs.rt_scene);
				}
			}
		} else {
			for (uint32_t slot = 0; slot < meshes.size(); ++slot) {
				sync_instance(slot, snapshot.instances[slot], p_cache, *p_inputs.material_bridge, p_inputs.rt_scene);
			}
		}
		revision = delta.revision;
		locked_levels_converged = false;
		gpu_dirty = true;
	}
	const bool cards_changed = completion_revision != mesh_cards_completion_revision;
	if (cards_changed || !pending_card_slots.is_empty()) {
		HashSet<uint32_t> slots;
		for (uint32_t slot : pending_card_slots) {
			if (slot >= snapshot.instances.size()) {
				continue;
			}
			const auto &instance = snapshot.instances[slot];
			const bool completed = cards_changed && p_cache.mesh_completed_since(instance.mesh_rid, mesh_cards_completion_revision);
			if (instance.active && (completed || p_cache.is_ready(instance.mesh_rid, instance.geometry, p_inputs.material_bridge))) {
				slots.insert(slot);
			}
		}
		if (cards_changed) {
			for (uint32_t slot = 0; slot < meshes.size(); ++slot) {
				if (snapshot.instances[slot].active && meshes[slot].mesh.is_valid() && p_cache.mesh_completed_since(meshes[slot].mesh, mesh_cards_completion_revision)) {
					slots.insert(slot);
				}
			}
		}
		for (uint32_t slot : slots) {
			sync_instance(slot, snapshot.instances[slot], p_cache, *p_inputs.material_bridge, p_inputs.rt_scene);
			locked_levels_converged = false;
			gpu_dirty = true;
		}
	}
	mesh_cards_completion_revision = completion_revision;
	bool views_changed = active_views.size() != last_locked_eval_views.size();
	if (!views_changed) {
		for (uint32_t v = 0; v < active_views.size(); ++v) {
			const ActiveView &av = active_views[v];
			const LockedEvalView cur = { av.origin, av.max_trace_distance, av.ortho };
			if (cur != last_locked_eval_views[v]) {
				views_changed = true;
				break;
			}
		}
	}
	if (views_changed) {
		locked_levels_converged = false;
	}
	Requests requests;
	const bool evaluated_locked_cards = !locked_levels_converged;
	if (evaluated_locked_cards) {
		for (uint32_t i = 0; i < card_spans.end; ++i) {
			LumenCard &card = cards[i];
			if (card.instance_slot == UINT32_MAX) {
				continue;
			}
			// Match UE 5.8.4 (FLumenSurfaceCacheUpdateMeshCardsTask): evaluate every card against
			// the closest active view so multiple viewports never fight over locked mip levels.
			int level = -1;
			float min_distance = FLT_MAX;
			const bool is_emissive_mesh = meshes[card.instance_slot].emissive;
			for (const ActiveView &view : active_views) {
				const uint32_t min_resolution = (view.ortho || is_emissive_mesh) ? 1u : 4u;
				const float dist = card.distance_to(view.origin);
				level = MAX(level, card.desired_locked_level_from_distance(dist, view.max_trace_distance, min_resolution));
				min_distance = MIN(min_distance, dist);
			}
			if (level == card.last_requested_level) {
				continue;
			}
			if (level < 0) {
				for (int mip = MIN_LEVEL; mip <= MAX_LEVEL; ++mip) {
					free_mip(card, mip);
				}
				card.min_allocated_res_level = INT32_MAX;
				card.max_allocated_res_level = -1;
				card.last_requested_level = -1;
			} else {
				float distance = MAX(1.0f, min_distance);
				if (card.last_requested_level >= 0) {
					const int delta_level = Math::abs(level - card.last_requested_level);
					distance += (1.0f - MIN((delta_level + 1.0f) / 3.0f, 1.0f)) * 25.0f;
				}
				requests.add(i, level, -1, distance);
			}
		}
		last_locked_eval_views.resize(active_views.size());
		for (uint32_t v = 0; v < active_views.size(); ++v) {
			last_locked_eval_views[v] = { active_views[v].origin, active_views[v].max_trace_distance, active_views[v].ortho };
		}
	}
	update_surface_cache_feedback(requests);
	process_requests(requests);
	if (evaluated_locked_cards && !last_process_had_unsatisfied_locked) {
		locked_levels_converged = true;
	}
	uniforms.num_cards = card_spans.end;
	uniforms.num_mesh_cards = meshes.size();
	uniforms.num_card_pages = page_spans.end;
	uniforms.num_scene_instances = scene_instance_to_mesh_cards.size();
	uniforms.physical_atlas_size[0] = uniforms.physical_atlas_size[1] = float(size);
	uniforms.inv_physical_atlas_size[0] = uniforms.inv_physical_atlas_size[1] = 1.0f / size;
	uniforms.diffuse_color_boost = 1.0f / MAX(1.0f, p_inputs.environment.lumen.diffuse_color_boost);
	p_cache.finish_frame_telemetry();
}

void LumenScene::mark_captured(uint32_t p_page) {
	LumenVirtualPage &page = pages[p_page];
	ERR_FAIL_COND(page.allocation.phys_page_coord.x < 0);
	lighting_state_resets.push_back(p_page);
	if (!page.captured) {
		page.captured = true;
		dirty_cards.insert(page.card_index);
	} else {
		update_sharing_readiness(page.card_index);
	}
}

bool LumenScene::upload_tables() {
	LocalVector<LumenMeshCardsDataGPU> mesh_data;
	LocalVector<LumenCardDataGPU> card_data;
	LocalVector<LumenCardPageDataGPU> page_data;
	LocalVector<LumenPageTableEntryGPU> table_data;
	mesh_data.resize_initialized(MAX(1u, meshes.size()));
	card_data.resize_initialized(MAX(1u, card_spans.end));
	page_data.resize_initialized(MAX(1u, page_spans.end));
	table_data.resize_initialized(page_data.size());
	for (uint32_t i = 0; i < meshes.size(); ++i) {
		mesh_data[i] = meshes[i].gpu;
	}
	for (uint32_t i = 0; i < card_spans.end; ++i) {
		const LumenCard &card = cards[i];
		if (card.instance_slot == UINT32_MAX) {
			continue;
		}
		auto &out = card_data[i];
		store_xyz(out.world_origin, card.world.origin);
		store_xyz(out.world_to_card_x, card.world.axis_x);
		store_xyz(out.world_to_card_y, card.world.axis_y);
		store_xyz(out.world_to_card_z, card.world.axis_z);
		store_xyz(out.world_extent, card.world.extent);
		store_xyz(out.mesh_cards_origin, card.mesh_cards_origin);
		store_xyz(out.mesh_cards_extent, card.mesh_cards_extent);
		store_size(out.res_level_xy_bias, card.res_level_xy_bias);
		out.axis_aligned_dir = card.axis_aligned_direction_index;
		out.flags = (uint32_t(card.axis_x_flipped) << 1) | (uint32_t(meshes[card.instance_slot].two_sided_foliage) << 2);
		if (card.max_allocated_res_level >= 0) {
			const auto &lo = card.surface_mip_maps[card.min_allocated_res_level - MIN_LEVEL];
			const auto &hi = card.surface_mip_maps[card.max_allocated_res_level - MIN_LEVEL];
			store_size(out.size_in_pages, lo.desc.size_in_pages);
			store_size(out.hi_res_size_in_pages, hi.desc.size_in_pages);
			out.page_table_offset = lo.page_table_offset;
			out.hi_res_page_table_offset = hi.page_table_offset;
			out.flags |= 1;
		}
	}
	mapped_tiles = 0;
	const float inv_size = 1.0f / atlas_size;
	for (uint32_t i = 0; i < page_spans.end; ++i) {
		const LumenVirtualPage &page = pages[i];
		const auto &sample = page.sample;
		table_data[i].packed[0] = (uint32_t(sample.atlas_bias.x) & 0xfffu) | ((uint32_t(sample.atlas_bias.y) & 0xfffu) << 12) |
				((uint32_t(sample.card_res_level.x) & 15u) << 24) | ((uint32_t(sample.card_res_level.y) & 15u) << 28);
		table_data[i].packed[1] = sample.page_index;
		auto &out = page_data[i];
		out.card_index = page.card_index;
		if (page.card_index == UINT32_MAX) {
			continue;
		}
		const auto &mip = cards[page.card_index].surface_mip_maps[page.res_level - MIN_LEVEL];
		const Rect2i &rect = page.allocation.phys_atlas_rect;
		mapped_tiles += (rect.size.x / CARD_TILE_SIZE) * (rect.size.y / CARD_TILE_SIZE);
		out.res_level_page_table_offset = mip.page_table_offset;
		store_size(out.res_level_size_in_tiles, mip.desc.size_in_pages * mip.desc.page_resolution / int(CARD_TILE_SIZE));
		for (int j = 0; j < 4; ++j) {
			out.card_uv_rect[j] = float(page.card_uv_rect[j]);
		}
		for (int axis = 0; axis < 2; ++axis) {
			out.size_in_texels[axis] = float(rect.size[axis]);
			out.physical_atlas_uv_rect[axis] = rect.position[axis] * inv_size;
			out.physical_atlas_uv_rect[axis + 2] = rect.get_end()[axis] * inv_size;
			out.card_uv_texel_scale[axis] = rect.size[axis] ? (out.card_uv_rect[axis + 2] - out.card_uv_rect[axis]) / out.size_in_texels[axis] : 0.0f;
		}
	}
	const LocalVector<uint32_t> empty_mapping = { LUMEN_INVALID_MESH_CARDS_INDEX };
	return mesh_buffer.upload(mesh_data, "Lumen Mesh Cards") && card_buffer.upload(card_data, "Lumen Cards") &&
			page_buffer.upload(page_data, "Lumen Card Pages") && table_buffer.upload(table_data, "Lumen Virtual Page Table") &&
			instance_buffer.upload(scene_instance_to_mesh_cards.is_empty() ? empty_mapping : scene_instance_to_mesh_cards, "Lumen Scene Instance To Mesh Cards");
}

bool LumenScene::upload_lighting_state() {
	RD *rd = RD::get_singleton();
	const uint32_t required = MAX(1u, page_count());
	constexpr uint32_t stride = sizeof(LumenPageLightingStateGPU);
	if (required > lighting_state_capacity) {
		const uint32_t capacity = Math::next_power_of_2(required);
		const RID next = rd->storage_buffer_create(capacity * stride);
		ERR_FAIL_COND_V(next.is_null(), false);
		if (rd->buffer_clear(next, lighting_state_capacity * stride, (capacity - lighting_state_capacity) * stride) != OK ||
				(lighting_state_capacity && rd->buffer_copy(page_lighting_state_buffer, next, 0, 0, lighting_state_capacity * stride) != OK)) {
			rd->free_rid(next);
			return false;
		}
		if (page_lighting_state_buffer.is_valid()) {
			rd->free_rid(page_lighting_state_buffer);
		}
		page_lighting_state_buffer = next;
		lighting_state_capacity = capacity;
		rd->set_resource_name(next, "Lumen Page Lighting State");
	}

	// Coalesce captures and evictions into contiguous transfer clears. CPU table uploads
	// never write this buffer; the update-list kernel owns all four counters thereafter.
	lighting_state_resets.sort();
	for (uint32_t i = 0; i < lighting_state_resets.size();) {
		uint32_t first = lighting_state_resets[i++];
		uint32_t end = first + 1;
		while (i < lighting_state_resets.size() && lighting_state_resets[i] <= end) {
			end = MAX(end, lighting_state_resets[i] + 1);
			++i;
		}
		if (first < lighting_state_capacity && rd->buffer_clear(page_lighting_state_buffer, first * stride, (MIN(end, lighting_state_capacity) - first) * stride) != OK) {
			return false;
		}
	}
	lighting_state_resets.clear();
	return true;
}

bool LumenScene::upload() {
	for (uint32_t card : dirty_cards) {
		if (card < card_spans.end && cards[card].instance_slot != UINT32_MAX) {
			update_card_mip_map_hierarchy(cards[card]);
			update_sharing_readiness(card);
		}
	}
	dirty_cards.clear();
	if (!upload_lighting_state() || (gpu_dirty && !upload_tables())) {
		return false;
	}
	gpu_dirty = false;
	RD *rd = RD::get_singleton();
	if (uniform_buffer.is_null()) {
		uniform_buffer = rd->uniform_buffer_create(sizeof(uniforms));
		ERR_FAIL_COND_V(uniform_buffer.is_null(), false);
		rd->set_resource_name(uniform_buffer, "Lumen Scene Uniforms");
	}
	return rd->buffer_update(uniform_buffer, 0, sizeof(uniforms), &uniforms) == OK;
}

LumenScene::LumenScene() {
#ifdef DEV_ENABLED
	stats_enabled = OS::get_singleton()->get_environment("YUTREL_LUMEN_L3_LOG_STATS") == "1";
#endif
}

#ifdef DEV_ENABLED
void LumenScene::log_stats(bool p_compressed) {
	if (likely(!stats_enabled)) {
		return;
	}
	stats.num_hi_res_pages = unlocked_allocation_heap.size();
	stats.num_locked_pages = last_captured_page_heap.size() - stats.num_hi_res_pages;
	stats.compressed_active = p_compressed;
	for (const auto &capture : card_pages_to_render) {
		if (capture.copy_card_index == int(pages[capture.page_index].card_index)) {
			++stats.num_self_downsamples;
		} else if (capture.copy_card_index >= 0) {
			++stats.num_shared_copies;
		}
	}
	print_line(vformat("Lumen L3 frame=%d num_locked_pages=%d num_hi_res_pages=%d num_shared_copies=%d num_self_downsamples=%d num_evicted_pages=%d num_feedback_elements=%d compressed_active=%d",
			uniforms.update_frame_index, stats.num_locked_pages, stats.num_hi_res_pages, stats.num_shared_copies, stats.num_self_downsamples,
			stats.num_evicted_pages, stats.num_feedback_elements, int(p_compressed)));
}
#endif

LumenScene::~LumenScene() {
	if (page_lighting_state_buffer.is_valid()) {
		RD::get_singleton()->free_rid(page_lighting_state_buffer);
	}
	if (uniform_buffer.is_valid()) {
		RD::get_singleton()->free_rid(uniform_buffer);
	}
}

} // namespace RendererSceneRenderImplementation
