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
#include "core/object/worker_thread_pool.h"
#ifdef DEV_ENABLED
#include "core/os/os.h"
#endif

#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_rt_scene.h"

#include <algorithm>
#include <array>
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
		if (p_bridge.get_material(material, resolved) && !resolved.transparent && !resolved.is_decal()) {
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
		if (p_bridge.get_material(material, resolved) && !resolved.transparent && !resolved.is_decal() && (resolved.possible_shading_models & foliage_bit)) {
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
		if (p_bridge.get_material(material, resolved) && !resolved.transparent && !resolved.is_decal() && resolved.custom_shader_rid.is_valid() &&
				(resolved.render_config.uses_world_position || (resolved.is_forward() && resolved.render_config.has_custom_vertex))) {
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
	const float projected = MIN(CARD_TEXEL_DENSITY_SCALE * extent / distance, CARD_MAX_TEXEL_DENSITY_M * extent);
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

void LumenScene::PersistentScatterBuffer::free_gpu() {
	if (buffer.is_valid()) {
		RD::get_singleton()->free_rid(buffer);
		buffer = RID();
	}
	capacity = 0;
}

bool LumenScene::PersistentScatterBuffer::ensure_capacity(uint32_t p_required, uint32_t p_stride, const char *p_name) {
	const uint32_t target = MAX(1024u, p_required);
	if (buffer.is_valid() && target <= capacity) {
		return true;
	}
	RD *rd = RD::get_singleton();
	const uint32_t next_cap = Math::next_power_of_2(target);
	const RID next = rd->storage_buffer_create(next_cap * p_stride);
	ERR_FAIL_COND_V(next.is_null(), false);
	const YutrelScopedLabel grow_label("Lumen Scene Grow Scatter Buffer");
	if (rd->buffer_clear(next, capacity * p_stride, (next_cap - capacity) * p_stride) != OK ||
			(capacity > 0 && buffer.is_valid() && rd->buffer_copy(buffer, next, 0, 0, capacity * p_stride) != OK)) {
		rd->free_rid(next);
		return false;
	}
	if (buffer.is_valid()) {
		rd->free_rid(buffer);
	}
	buffer = next;
	capacity = next_cap;
	rd->set_resource_name(next, p_name);
	return true;
}

void LumenScene::SparseDirtyList::add(uint32_t p_index) {
	if (p_index >= present.size()) {
		const uint32_t old = present.size();
		const uint32_t next_size = MAX(p_index + 1u, old * 2u + 64u);
		present.resize_uninitialized(next_size);
		memset(present.ptr() + old, 0, next_size - old);
	}
	if (!present[p_index]) {
		present[p_index] = 1;
		indices.push_back(p_index);
	}
}

void LumenScene::SparseDirtyList::clear() {
	for (uint32_t idx : indices) {
		if (idx < present.size()) {
			present[idx] = 0;
		}
	}
	indices.clear();
}

void LumenScene::SparseDirtyList::reset() {
	indices.clear();
	present.clear();
}

void LumenScene::unmap_page(uint32_t p_index) {
	LumenVirtualPage &page = pages[p_index];
	const auto &allocation = page.allocation;
	if (allocation.phys_page_coord.x < 0) {
		return;
	}
	const auto &desc = cards[page.card_index].surface_mip_maps[page.res_level - MIN_LEVEL].desc;
	const Rect2i &rect = allocation.phys_atlas_rect;
	const uint32_t tiles = uint32_t((rect.size.x / int(CARD_TILE_SIZE)) * (rect.size.y / int(CARD_TILE_SIZE)));
	mapped_tiles = mapped_tiles >= tiles ? (mapped_tiles - tiles) : 0u;
	allocator.free(desc.sub_allocation, desc.page_resolution, allocation.phys_page_coord, allocation.phys_atlas_rect);
	unlocked_allocation_heap.remove(p_index);
	last_captured_page_heap.remove(p_index);
	pages_to_recapture_heap.remove(p_index);
	lighting_state_resets.push_back(p_index);
	page.allocation = {};
	page.captured = false;
	page.sample = {};
	dirty_cards.insert(page.card_index);
	dirty_gpu_pages.add(p_index);
}

void LumenScene::free_mip(uint32_t p_card_index, int p_level) {
	LumenCard &r_card = cards[p_card_index];
	LumenSurfaceMipMap &mip = r_card.surface_mip_maps[p_level - MIN_LEVEL];
	if (!mip.page_count) {
		return;
	}
	if (mip.locked) {
		remove_card_sharing(r_card);
	}
	for (uint32_t i = 0; i < mip.page_count; ++i) {
		const uint32_t page_idx = mip.page_table_offset + i;
		unmap_page(page_idx);
		pages[page_idx] = {};
		dirty_gpu_pages.add(page_idx);
	}
	page_spans.release(mip.page_table_offset, mip.page_count);
	mip = {};
	dirty_gpu_cards.add(p_card_index);
}

void LumenScene::update_card_mip_map_hierarchy(uint32_t p_card_index) {
	LumenCard &r_card = cards[p_card_index];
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
				dirty_gpu_pages.add(index);
			}
		}
		if (!mapped) {
			free_mip(p_card_index, level);
			changed = true;
			continue;
		}
		r_card.min_allocated_res_level = MIN(r_card.min_allocated_res_level, level);
		r_card.max_allocated_res_level = level;
		parent = &mip;
	}
	if (changed || r_card.min_allocated_res_level != prev_min || r_card.max_allocated_res_level != prev_max) {
		dirty_gpu_cards.add(p_card_index);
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
			const uint32_t page_idx = mip.page_table_offset + i;
			LumenVirtualPage &page = pages[page_idx];
			page.card_index = p_card;
			page.res_level = p_level;
			page.card_uv_rect = page_card_uv(Point2i(i % size.x, i / size.x), size);
			dirty_gpu_pages.add(page_idx);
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
	dirty_gpu_cards.add(p_card);
	return mip;
}

void LumenScene::map_page(uint32_t p_index, LumenSurfaceMipMap &r_mip) {
	LumenVirtualPage &page = pages[p_index];
	ERR_FAIL_COND(!allocator.allocate(r_mip.desc.sub_allocation, r_mip.desc.page_resolution, page.allocation));
	const Rect2i &rect = page.allocation.phys_atlas_rect;
	mapped_tiles += uint32_t((rect.size.x / int(CARD_TILE_SIZE)) * (rect.size.y / int(CARD_TILE_SIZE)));
	if (!r_mip.locked) {
		unlocked_allocation_heap.add(feedback->get_frame_index(), p_index);
	}
	last_captured_page_heap.add(uniforms.update_frame_index, p_index);
	dirty_gpu_pages.add(p_index);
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
			if (entry.ready && entry.level >= p_level && entry.cards_variant_id == variant_id &&
					entry.card < card_spans.end && cards[entry.card].instance_slot != UINT32_MAX && cards[entry.card].sharing_slot >= 0) {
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

void LumenScene::remove_mesh_cards(uint32_t p_slot) {
	MeshCards &mesh = meshes[p_slot];
	PrimitiveCullingInfo &cull = primitive_culling_infos[p_slot];
	if (!cull.cards_active && mesh.gpu.card_count == 0) {
		return;
	}
	const uint32_t first_card = mesh.gpu.first_card;
	const uint32_t card_count = mesh.gpu.card_count;
	for (uint32_t i = 0; i < card_count; ++i) {
		const uint32_t card_idx = first_card + i;
		for (int level = MIN_LEVEL; level <= MAX_LEVEL; ++level) {
			free_mip(card_idx, level);
		}
		cards[card_idx] = {};
		card_culling_infos[card_idx] = {};
		dirty_gpu_cards.add(card_idx);
	}
	if (card_count) {
		card_spans.release(first_card, card_count);
		++card_mapping_generation;
	}
	if (mesh.active_list_index != UINT32_MAX) {
		const uint32_t last_idx = active_mesh_card_slots.size() - 1;
		const uint32_t moved_slot = active_mesh_card_slots[last_idx];
		active_mesh_card_slots[mesh.active_list_index] = moved_slot;
		meshes[moved_slot].active_list_index = mesh.active_list_index;
		active_mesh_card_slots.resize(last_idx);
		mesh.active_list_index = UINT32_MAX;
	}
	mesh.gpu = {};
	cull.cards_active = false;
	scene_instance_to_mesh_cards[p_slot] = LUMEN_INVALID_MESH_CARDS_INDEX;
	dirty_gpu_meshes.add(p_slot);
	dirty_gpu_instances.add(p_slot);
}

void LumenScene::release_instance(uint32_t p_slot) {
	pending_card_slots.erase(p_slot);
	remove_mesh_cards(p_slot);
	meshes[p_slot] = {};
	primitive_culling_infos[p_slot] = {};
	scene_instance_to_mesh_cards[p_slot] = LUMEN_INVALID_MESH_CARDS_INDEX;
	dirty_gpu_meshes.add(p_slot);
	dirty_gpu_instances.add(p_slot);
}

void LumenScene::add_mesh_cards(uint32_t p_slot, const YutrelSceneInstanceSnapshot &p_instance, LumenMeshCardsCache &p_cache, YutrelMaterialBridge &p_bridge, const YutrelRayTracingScene &p_rt_scene) {
	MeshCards &mesh = meshes[p_slot];
	PrimitiveCullingInfo &cull = primitive_culling_infos[p_slot];
	if (cull.cards_active || !cull.valid_mesh_cards || !p_instance.active || !p_instance.geometry) {
		return;
	}
	const LumenMeshCardsBuildData *build = nullptr;
	uint64_t cards_version = 0, cards_variant_id = 0;
	const auto status = p_cache.request_or_get(p_instance.mesh_rid, p_bridge, &p_rt_scene, build, {}, true, p_instance.geometry, &cards_version, &cards_variant_id);
	if (status != LumenMeshCardsCache::QueryStatus::READY || !build) {
		return;
	}
	const float min_area = mesh.emissive ? 0.002f : 0.01f;
	const LumenCardBuildData *kept[MAX_LOOKUP_CARDS];
	uint32_t card_count = 0;
	for (const LumenCardBuildData &source : build->cards) {
		const Vector3 extent = source.obb.extent * source.obb.rotate_local_to_card(mesh.scale).abs();
		if (4 * extent.x * extent.y > min_area) {
			kept[card_count++] = &source;
			if (card_count == MAX_LOOKUP_CARDS) {
				break;
			}
		}
	}
	if (!card_count) {
		cull.valid_mesh_cards = false;
		return;
	}

	mesh.gpu = {};
	mesh.gpu.flags = uint32_t(mesh.mostly_two_sided);
	mesh.gpu.card_count = card_count;
	mesh.gpu.first_card = card_spans.allocate(card_count);
	++card_mapping_generation;
	if (cards.size() < card_spans.end) {
		cards.resize(card_spans.end);
	}
	if (card_culling_infos.size() < card_spans.end) {
		card_culling_infos.resize(card_spans.end);
	}
	store_xyz(mesh.gpu.world_origin, mesh.transform.origin);
	for (int i = 0; i < 3; ++i) {
		store_xyz(mesh.gpu.world_to_local_rotation[i], mesh.transform.basis.get_column(i) / mesh.scale[i]);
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
	for (uint32_t i = 0; i < card_count; ++i) {
		const uint32_t index = mesh.gpu.first_card + i;
		LumenCard &card = cards[index];
		card = {};
		card.instance_slot = p_slot;
		card.allocation_generation = card_mapping_generation;
		card.local = kept[i]->obb;
		card.axis_aligned_direction_index = kept[i]->axis_aligned_direction_index;
		card.set_transform(mesh.transform, mesh.scale);
		card.sharing_id = custom_id == UINT32_MAX ? UINT64_MAX :
				(uint64_t(custom_id) << 32) | (uint64_t(i) << 11) | (card.axis_aligned_direction_index << 8) | (card.res_level_xy_bias.y << 4) | card.res_level_xy_bias.x;
		mesh.gpu.card_lookup[card.axis_aligned_direction_index] |= 1u << i;

		CardCullingInfo &ci = card_culling_infos[index];
		ci = {};
		ci.mesh_cards_origin = card.mesh_cards_origin;
		ci.mesh_cards_extent = card.mesh_cards_extent;
		ci.max_card_extent = float(MAX(card.world.extent.x, card.world.extent.y));
		dirty_gpu_cards.add(index);
	}
	cull.cards_active = true;
	mesh.active_list_index = active_mesh_card_slots.size();
	active_mesh_card_slots.push_back(p_slot);
	scene_instance_to_mesh_cards[p_slot] = p_slot;
	dirty_gpu_meshes.add(p_slot);
	dirty_gpu_instances.add(p_slot);
}

void LumenScene::sync_instance(uint32_t p_slot, const YutrelSceneInstanceSnapshot &p_instance, LumenMeshCardsCache &p_cache, YutrelMaterialBridge &p_bridge, const YutrelRayTracingScene &p_rt_scene) {
	constexpr uint32_t mask_surface = 2;
	MeshCards &mesh = meshes[p_slot];
	PrimitiveCullingInfo &cull = primitive_culling_infos[p_slot];
	if (!p_instance.active || p_instance.is_dynamic_skinned || !(p_instance.ray_mask & mask_surface) || !p_instance.geometry) {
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
			if (cull.cards_active) {
				for (uint32_t i = 0; i < mesh.gpu.card_count; ++i) {
					dirty_gpu_cards.add(mesh.gpu.first_card + i);
				}
			}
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
		mesh.transform = transform;
		mesh.transform_hash = p_instance.transform_hash;
		mesh.local_bounds = build->bounds;
		mesh.scale = scale;
		mesh.mirrored = mirrored;
		mesh.emissive = emissive;
		mesh.two_sided_foliage = two_sided_foliage;
		mesh.mostly_two_sided = build->mostly_two_sided;

		const float min_area = emissive ? 0.002f : 0.01f;
		const Vector3 scaled_bounds = build->bounds.size * scale;
		bool has_valid_card = false;
		if (MAX(scaled_bounds.x * scaled_bounds.y, MAX(scaled_bounds.y * scaled_bounds.z, scaled_bounds.x * scaled_bounds.z)) > min_area) {
			for (const LumenCardBuildData &source : build->cards) {
				const Vector3 extent = source.obb.extent * source.obb.rotate_local_to_card(scale).abs();
				if (4 * extent.x * extent.y > min_area) {
					has_valid_card = true;
					break;
				}
			}
		}
		const AABB world_aabb = transform.xform(build->bounds);
		cull.bounds_min = world_aabb.position;
		cull.bounds_max = world_aabb.position + world_aabb.size;
		const Vector3 half_ext = world_aabb.size * 0.5f;
		cull.max_extent = float(MAX(half_ext.x, MAX(half_ext.y, half_ext.z)));
		cull.valid_mesh_cards = has_valid_card;
		cull.cards_active = false;
		cull.emissive = emissive;
		return;
	}

	const bool material_changed = mesh.material_hash != p_instance.material_hash;
	const bool transform_changed = mesh.transform_hash != p_instance.transform_hash;
	if (!material_changed && !transform_changed) {
		return;
	}
	if (material_changed) {
		mesh.material_hash = p_instance.material_hash;
		if (cull.cards_active) {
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
		}
	}
	if (transform_changed) {
		mesh.transform = transform;
		mesh.transform_hash = p_instance.transform_hash;
		const AABB world_aabb = transform.xform(mesh.local_bounds);
		cull.bounds_min = world_aabb.position;
		cull.bounds_max = world_aabb.position + world_aabb.size;
		const Vector3 half_ext = world_aabb.size * 0.5f;
		cull.max_extent = float(MAX(half_ext.x, MAX(half_ext.y, half_ext.z)));
	}
	if (!cull.cards_active) {
		return;
	}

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
		CardCullingInfo &ci = card_culling_infos[index];
		ci.mesh_cards_origin = card.mesh_cards_origin;
		ci.mesh_cards_extent = card.mesh_cards_extent;
		ci.max_card_extent = float(MAX(card.world.extent.x, card.world.extent.y));
		const LumenCardSharingId id = custom_id == UINT32_MAX ? UINT64_MAX :
				(uint64_t(custom_id) << 32) | (uint64_t(i) << 11) | (card.axis_aligned_direction_index << 8) | (card.res_level_xy_bias.y << 4) | card.res_level_xy_bias.x;
		if (card.sharing_id != id) {
			remove_card_sharing(card);
			card.sharing_id = id;
			if (card.min_allocated_res_level != INT32_MAX) {
				pending_add_sharing.insert(index);
			}
		}
		dirty_gpu_cards.add(index);
	}
	dirty_gpu_meshes.add(p_slot);
}

// These passes stream contiguous arrays. Avoid waking the whole pool for a
// short scan, and always reduce in packet order regardless of completion order.
static void run_culling_packets(void (*p_func)(void *, uint32_t), void *p_context, uint32_t p_count, const char *p_name) {
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	const int workers = pool ? MIN(4, pool->get_thread_count()) : 0;
	if (p_count >= 4 && workers > 1) {
		const WorkerThreadPool::GroupID gid = pool->add_native_group_task(p_func, p_context, int(p_count), workers, true, p_name);
		pool->wait_for_group_task_completion(gid);
	} else {
		for (uint32_t i = 0; i < p_count; ++i) {
			p_func(p_context, i);
		}
	}
}

// Match UE 5.8.4 UpdateSurfaceCachePrimitives / FLumenSurfaceCacheCullPrimitivesTask:
// cull instances in parallel, stream in closest visible MeshCards (up to 2 * CardCapturesPerFrame),
// and retire distant/sub-min-resolution MeshCards (up to 512/frame).
void LumenScene::cull_primitives(const IndirectLightingInputs &p_inputs, LumenMeshCardsCache &p_cache) {
	has_pending_primitive_ops = false;
	const uint32_t total = primitive_culling_infos.size();
	if (total == 0 || active_views.is_empty()) {
		return;
	}
	struct CullTaskContext {
		const PrimitiveCullingInfo *infos = nullptr;
		uint32_t total = 0;
		uint32_t per_task = PRIMITIVES_PER_TASK;
		const ActiveView *views = nullptr;
		uint32_t view_count = 0;
		CullTaskOutput *tasks = nullptr;
	};

	const uint32_t num_tasks = (total + PRIMITIVES_PER_TASK - 1u) / PRIMITIVES_PER_TASK;
	CullTaskContext ctx;
	ctx.infos = primitive_culling_infos.ptr();
	ctx.total = total;
	ctx.per_task = PRIMITIVES_PER_TASK;
	ctx.views = active_views.ptr();
	ctx.view_count = active_views.size();
	if (cull_tasks.size() < num_tasks) {
		cull_tasks.resize(num_tasks);
	}
	ctx.tasks = cull_tasks.ptr();

	auto run_packet = [](void *p_userdata, uint32_t p_task_idx) {
		CullTaskContext &c = *static_cast<CullTaskContext *>(p_userdata);
		CullTaskOutput &out = c.tasks[p_task_idx];
		out.adds.clear();
		out.removes.clear();
		const uint32_t first = p_task_idx * c.per_task;
		const uint32_t last = MIN(first + c.per_task, c.total);
		for (uint32_t slot = first; slot < last; ++slot) {
			const PrimitiveCullingInfo &info = c.infos[slot];
			if (!info.valid_mesh_cards && !info.cards_active) {
				continue;
			}
			float min_dist_sq = FLT_MAX;
			bool visible = false;
			for (uint32_t v = 0; v < c.view_count; ++v) {
				const ActiveView &view = c.views[v];
				const Vector3 clamped = view.origin.clamp(info.bounds_min, info.bounds_max);
				const float d2 = float(view.origin.distance_squared_to(clamped));
				min_dist_sq = MIN(min_dist_sq, d2);
				const float max_dist_sq = view.max_trace_distance * view.max_trace_distance;
				if (d2 <= max_dist_sq) {
					const float dist = MAX(Math::sqrt(d2), 1.0f);
					const float max_res = (CARD_TEXEL_DENSITY_SCALE * info.max_extent) / dist + 0.01f;
					const float min_res = (view.ortho || info.emissive) ? 1.0f : float(CARD_MIN_RESOLUTION);
					if (max_res >= min_res) {
						visible = true;
					}
				}
			}
			if (visible) {
				if (!info.cards_active && info.valid_mesh_cards) {
					out.adds.push_back({ slot, min_dist_sq });
				}
			} else if (info.cards_active && out.removes.size() <= MAX_MESH_CARDS_REMOVES_PER_FRAME) {
				// One extra removal preserves the pending-work flag even in a single packet.
				out.removes.push_back(slot);
			}
		}
	};

	run_culling_packets(run_packet, &ctx, num_tasks, "LumenCullPrimitives");

	const Span<CullTaskOutput> outputs(ctx.tasks, num_tasks);
	uint32_t total_adds = 0;
	uint32_t total_removes = 0;
	for (const CullTaskOutput &out : outputs) {
		total_adds += out.adds.size();
		total_removes += out.removes.size();
	}

	uint32_t removed = 0;
	for (const CullTaskOutput &out : outputs) {
		for (uint32_t slot : out.removes) {
			if (removed >= MAX_MESH_CARDS_REMOVES_PER_FRAME) {
				break;
			}
			remove_mesh_cards(slot);
			++removed;
		}
		if (removed >= MAX_MESH_CARDS_REMOVES_PER_FRAME) {
			break;
		}
	}
	if (total_removes > MAX_MESH_CARDS_REMOVES_PER_FRAME) {
		has_pending_primitive_ops = true;
	}

	if (total_adds > 0) {
		all_adds.clear();
		all_adds.reserve(total_adds);
		for (const CullTaskOutput &out : outputs) {
			for (const MeshCardsAdd &add : out.adds) {
				all_adds.push_back(add);
			}
		}
		uint32_t to_add = all_adds.size();
		if (to_add > MAX_MESH_CARDS_TO_ADD_PER_FRAME) {
			std::partial_sort(all_adds.ptr(), all_adds.ptr() + MAX_MESH_CARDS_TO_ADD_PER_FRAME, all_adds.ptr() + all_adds.size(),
					[](const MeshCardsAdd &a, const MeshCardsAdd &b) { return a.dist_sq < b.dist_sq; });
			to_add = MAX_MESH_CARDS_TO_ADD_PER_FRAME;
			has_pending_primitive_ops = true;
		}
		const auto &instances = p_inputs.rt_scene.get_snapshot().instances;
		for (uint32_t i = 0; i < to_add; ++i) {
			const uint32_t slot = all_adds[i].slot;
			add_mesh_cards(slot, instances[slot], p_cache, *p_inputs.material_bridge, p_inputs.rt_scene);
		}
	}
}

// The projected size is truncated and capped before power-of-two snapping.
// Tabulate both visibility thresholds to avoid a shift search for every card.
static constexpr auto card_resolution_levels = [] {
	std::array<std::array<int8_t, CARD_MAX_RESOLUTION + 1>, 2> levels = {};
	for (uint32_t i = 0; i <= CARD_MAX_RESOLUTION; ++i) {
		const uint32_t snapped = Math::next_power_of_2(i);
		const int level = CLAMP(Math::get_shift_from_power_of_2(MAX(snapped, MIN_CARD_RESOLUTION)), MIN_LEVEL, MAX_LEVEL);
		levels[0][i] = snapped >= CARD_MIN_RESOLUTION ? level : -1;
		levels[1][i] = snapped >= 1 ? level : -1;
	}
	return levels;
}();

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

void LumenScene::process_requests(const LocalVector<SurfaceCacheRequest> &p_sorted_requests, bool p_had_truncated_locked) {
	LocalVector<SurfaceCacheRequest> hi_res;
	LocalVector<uint32_t> invalidated_copies;

	LumenSurfaceCacheAllocator capture;
	constexpr int side = CAPTURE_SIZE / PHYSICAL_PAGE_SIZE;
	capture.init(Size2i(side, side));
	last_process_had_unsatisfied_locked = p_had_truncated_locked;
	const uint32_t budget = captures_this_frame < CARD_CAPTURES_PER_FRAME ? CARD_CAPTURES_PER_FRAME - captures_this_frame : 0;
	for (uint32_t req_idx = 0; req_idx < p_sorted_requests.size(); ++req_idx) {
		const auto &request = p_sorted_requests[req_idx];
		if (card_pages_to_render.size() + hi_res.size() >= budget) {
			for (uint32_t rem = req_idx; rem < p_sorted_requests.size(); ++rem) {
				if (p_sorted_requests[rem].local_page < 0) {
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
			free_mip(request.card, previous);
		}
		for (int lower = MIN_LEVEL; lower < level; ++lower) {
			free_mip(request.card, lower);
		}
		auto &mip = allocate_mip(request.card, level, true);
		card.last_requested_level = request.level;
		card_culling_infos[request.card].last_requested_level = request.level;
		card_culling_infos[request.card].visible = true;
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
			update_card_mip_map_hierarchy(index);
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
		card_culling_infos.clear();
		pages.clear();
		meshes.clear();
		primitive_culling_infos.clear();
		active_mesh_card_slots.clear();
		pending_card_slots.clear();
		scene_instance_to_mesh_cards.clear();
		dirty_gpu_meshes.reset();
		dirty_gpu_cards.reset();
		dirty_gpu_pages.reset();
		dirty_gpu_instances.reset();
		card_spans = SpanPool();
		page_spans = SpanPool();
		mapped_tiles = 0;
		++card_mapping_generation;
		revision = UINT64_MAX;
		last_locked_eval_views.clear();
		locked_levels_converged = false;
		has_pending_primitive_ops = false;
		full_reupload = true;
	}
	const uint32_t old_size = meshes.size();
	for (uint32_t i = snapshot.instances.size(); i < old_size; ++i) {
		release_instance(i);
	}
	meshes.resize(snapshot.instances.size());
	primitive_culling_infos.resize(meshes.size());
	scene_instance_to_mesh_cards.resize(meshes.size());
	for (uint32_t i = old_size; i < meshes.size(); ++i) {
		scene_instance_to_mesh_cards[i] = LUMEN_INVALID_MESH_CARDS_INDEX;
		dirty_gpu_meshes.add(i);
		dirty_gpu_instances.add(i);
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

	// Stage 1 (UE 5.8.4 UpdateSurfaceCachePrimitives): cull instances and add/remove MeshCards lazily.
	const bool evaluated_locked_cards = !locked_levels_converged || has_pending_primitive_ops;
	if (evaluated_locked_cards) {
		cull_primitives(p_inputs, p_cache);
	}

	// Stage 2 (UE 5.8.4 UpdateSurfaceCacheMeshCards): evaluate active MeshCards in parallel using
	// MeshCards-space view transforms and compact CardCullingInfo, then truncate by distance histogram.
	struct UpdateMeshCardsContext {
		const uint32_t *active_slots = nullptr;
		uint32_t active_count = 0;
		uint32_t per_task = MESH_CARDS_PER_TASK;
		const MeshCards *meshes = nullptr;
		const CardCullingInfo *card_infos = nullptr;
		const ActiveView *views = nullptr;
		uint32_t view_count = 0;
		UpdateMeshCardsOutput *tasks = nullptr;
	};

	UpdateMeshCardsContext mc_ctx;
	Span<UpdateMeshCardsOutput> mc_outputs;
	uint32_t total_histogram[NUM_DISTANCE_BUCKETS] = {};
	if (evaluated_locked_cards && !active_mesh_card_slots.is_empty() && !active_views.is_empty()) {
		const uint32_t active_count = active_mesh_card_slots.size();
		const uint32_t num_tasks = (active_count + MESH_CARDS_PER_TASK - 1u) / MESH_CARDS_PER_TASK;
		mc_ctx.active_slots = active_mesh_card_slots.ptr();
		mc_ctx.active_count = active_count;
		mc_ctx.per_task = MESH_CARDS_PER_TASK;
		mc_ctx.meshes = meshes.ptr();
		mc_ctx.card_infos = card_culling_infos.ptr();
		mc_ctx.views = active_views.ptr();
		mc_ctx.view_count = active_views.size();
		if (mesh_card_tasks.size() < num_tasks) {
			mesh_card_tasks.resize(num_tasks);
		}
		mc_ctx.tasks = mesh_card_tasks.ptr();
		mc_outputs = Span<UpdateMeshCardsOutput>(mc_ctx.tasks, num_tasks);

		auto run_mc_packet = [](void *p_userdata, uint32_t p_task_idx) {
			UpdateMeshCardsContext &c = *static_cast<UpdateMeshCardsContext *>(p_userdata);
			UpdateMeshCardsOutput &out = c.tasks[p_task_idx];
			out.requests.clear();
			out.cards_to_hide.clear();
			memset(out.histogram, 0, sizeof(out.histogram));
			const uint32_t first = p_task_idx * c.per_task;
			const uint32_t last = MIN(first + c.per_task, c.active_count);
			LocalVector<Vector3> &local_views = out.local_views;
			local_views.resize(c.view_count);

			for (uint32_t idx = first; idx < last; ++idx) {
				const MeshCards &mc = c.meshes[c.active_slots[idx]];
				const Vector3 mesh_origin(mc.gpu.world_origin[0], mc.gpu.world_origin[1], mc.gpu.world_origin[2]);
				const auto &rot = mc.gpu.world_to_local_rotation;
				for (uint32_t v = 0; v < c.view_count; ++v) {
					const Vector3 d = c.views[v].origin - mesh_origin;
					local_views[v] = Vector3(
							d.x * rot[0][0] + d.y * rot[0][1] + d.z * rot[0][2],
							d.x * rot[1][0] + d.y * rot[1][1] + d.z * rot[1][2],
							d.x * rot[2][0] + d.y * rot[2][1] + d.z * rot[2][2]);
				}
				const bool is_emissive_mesh = mc.emissive;
				const uint32_t first_card = mc.gpu.first_card;
				const uint32_t end_card = first_card + mc.gpu.card_count;
				for (uint32_t card_idx = first_card; card_idx < end_card; ++card_idx) {
					const CardCullingInfo &info = c.card_infos[card_idx];
					int level = -1;
					float min_distance = FLT_MAX;
					for (uint32_t v = 0; v < c.view_count; ++v) {
						const Vector3 delta = (local_views[v] - info.mesh_cards_origin).abs() - info.mesh_cards_extent;
						const float dx = MAX(0.0f, float(delta.x));
						const float dy = MAX(0.0f, float(delta.y));
						const float dz = MAX(0.0f, float(delta.z));
						const float dist = Math::sqrt(dx * dx + dy * dy + dz * dz);
						const float clamped_dist = MAX(1.0f, dist);
						const float projected = MIN(CARD_TEXEL_DENSITY_SCALE * info.max_card_extent / clamped_dist, CARD_MAX_TEXEL_DENSITY_M * info.max_card_extent);
						if (clamped_dist < c.views[v].max_trace_distance) {
							const uint32_t size_px = uint32_t(MIN(projected, float(CARD_MAX_RESOLUTION)));
							const int view_level = card_resolution_levels[c.views[v].ortho || is_emissive_mesh][size_px];
							level = MAX(level, view_level);
						}
						min_distance = MIN(min_distance, dist);
					}
					if (level == info.last_requested_level) {
						continue;
					}
					if (level < 0) {
						if (info.visible || info.last_requested_level >= 0) {
							out.cards_to_hide.push_back(card_idx);
						}
					} else {
						float distance = MAX(1.0f, min_distance);
						if (info.last_requested_level >= 0) {
							const int delta_level = Math::abs(level - info.last_requested_level);
							distance += (1.0f - MIN((delta_level + 1.0f) / 3.0f, 1.0f)) * 25.0f;
						}
						const uint32_t bin = get_mesh_card_distance_bin(distance);
						++out.histogram[bin];
						out.requests.push_back({ card_idx, level, -1, bin });
					}
				}
			}
		};

		run_culling_packets(run_mc_packet, &mc_ctx, num_tasks, "LumenUpdateMeshCards");

		for (const UpdateMeshCardsOutput &out : mc_outputs) {
			for (uint32_t b = 0; b < NUM_DISTANCE_BUCKETS; ++b) {
				total_histogram[b] += out.histogram[b];
			}
			for (uint32_t card_idx : out.cards_to_hide) {
				LumenCard &card = cards[card_idx];
				for (int mip = MIN_LEVEL; mip <= MAX_LEVEL; ++mip) {
					free_mip(card_idx, mip);
				}
				card.min_allocated_res_level = INT32_MAX;
				card.max_allocated_res_level = -1;
				card.last_requested_level = -1;
				card_culling_infos[card_idx].last_requested_level = -1;
				card_culling_infos[card_idx].visible = false;
				dirty_gpu_cards.add(card_idx);
			}
		}
		last_locked_eval_views.resize(active_views.size());
		for (uint32_t v = 0; v < active_views.size(); ++v) {
			last_locked_eval_views[v] = { active_views[v].origin, active_views[v].max_trace_distance, active_views[v].ortho };
		}
	} else if (evaluated_locked_cards) {
		last_locked_eval_views.resize(active_views.size());
		for (uint32_t v = 0; v < active_views.size(); ++v) {
			last_locked_eval_views[v] = { active_views[v].origin, active_views[v].max_trace_distance, active_views[v].ortho };
		}
	}

	feedback_requests.entries.clear();
	memset(feedback_requests.histogram, 0, sizeof(feedback_requests.histogram));
	update_surface_cache_feedback(feedback_requests);
	for (uint32_t b = 0; b < NUM_DISTANCE_BUCKETS; ++b) {
		total_histogram[b] += feedback_requests.histogram[b];
	}

	// Histogram-truncated selection (UE 5.8.4 LumenSceneRendering.cpp:1591-1646):
	// never sort all pending requests; select and sort only up to the per-frame capture budget.
	const uint32_t budget = captures_this_frame < CARD_CAPTURES_PER_FRAME ? CARD_CAPTURES_PER_FRAME - captures_this_frame : 0;
	uint32_t selected_count = 0;
	uint32_t last_bucket = 0;
	uint32_t last_bucket_remaining = 0;
	uint32_t selected_histogram[NUM_DISTANCE_BUCKETS] = {};
	for (; last_bucket < NUM_DISTANCE_BUCKETS; ++last_bucket) {
		const uint32_t bin_count = total_histogram[last_bucket];
		if (selected_count + bin_count >= budget) {
			last_bucket_remaining = budget - selected_count;
			selected_histogram[last_bucket] = last_bucket_remaining;
			selected_count = budget;
			break;
		}
		selected_histogram[last_bucket] = bin_count;
		selected_count += bin_count;
	}
	if (last_bucket == NUM_DISTANCE_BUCKETS) {
		last_bucket = NUM_DISTANCE_BUCKETS - 1;
		last_bucket_remaining = selected_histogram[last_bucket];
	}

	uint32_t offsets[NUM_DISTANCE_BUCKETS] = {};
	for (uint32_t b = 1; b < NUM_DISTANCE_BUCKETS; ++b) {
		offsets[b] = offsets[b - 1] + selected_histogram[b - 1];
	}
	selected_sorted.resize(selected_count);
	bool had_truncated_locked = false;
	auto accept_request = [&](const SurfaceCacheRequest &p_req) {
		if (p_req.distance_bin > last_bucket) {
			if (p_req.local_page < 0) {
				had_truncated_locked = true;
			}
			return;
		}
		if (p_req.distance_bin == last_bucket) {
			if (last_bucket_remaining == 0) {
				if (p_req.local_page < 0) {
					had_truncated_locked = true;
				}
				return;
			}
			--last_bucket_remaining;
		}
		selected_sorted[offsets[p_req.distance_bin]++] = p_req;
	};
	for (const UpdateMeshCardsOutput &out : mc_outputs) {
		for (const SurfaceCacheRequest &req : out.requests) {
			accept_request(req);
		}
	}
	for (const SurfaceCacheRequest &req : feedback_requests.entries) {
		accept_request(req);
	}

	process_requests(selected_sorted, had_truncated_locked);
	if (evaluated_locked_cards && !has_pending_primitive_ops && !last_process_had_unsatisfied_locked) {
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
	if (!mesh_buffer.ensure_capacity(MAX(1u, meshes.size()), sizeof(LumenMeshCardsDataGPU), "Lumen Mesh Cards") ||
			!card_buffer.ensure_capacity(MAX(1u, card_spans.end), sizeof(LumenCardDataGPU), "Lumen Cards") ||
			!page_buffer.ensure_capacity(MAX(1u, page_spans.end), sizeof(LumenCardPageDataGPU), "Lumen Card Pages") ||
			!table_buffer.ensure_capacity(MAX(1u, page_spans.end), sizeof(LumenPageTableEntryGPU), "Lumen Virtual Page Table") ||
			!instance_buffer.ensure_capacity(MAX(1u, scene_instance_to_mesh_cards.size()), sizeof(uint32_t), "Lumen Scene Instance To Mesh Cards")) {
		return false;
	}

	if (full_reupload) {
		dirty_gpu_meshes.clear();
		dirty_gpu_cards.clear();
		dirty_gpu_pages.clear();
		dirty_gpu_instances.clear();
		const uint32_t mesh_count = MAX(1u, meshes.size());
		for (uint32_t i = 0; i < mesh_count; ++i) {
			dirty_gpu_meshes.add(i);
		}
		const uint32_t card_count = MAX(1u, card_spans.end);
		for (uint32_t i = 0; i < card_count; ++i) {
			dirty_gpu_cards.add(i);
		}
		const uint32_t page_count_val = MAX(1u, page_spans.end);
		for (uint32_t i = 0; i < page_count_val; ++i) {
			dirty_gpu_pages.add(i);
		}
		const uint32_t inst_count = MAX(1u, scene_instance_to_mesh_cards.size());
		for (uint32_t i = 0; i < inst_count; ++i) {
			dirty_gpu_instances.add(i);
		}
		full_reupload = false;
	}

	if (dirty_gpu_meshes.is_empty() && dirty_gpu_cards.is_empty() && dirty_gpu_pages.is_empty() && dirty_gpu_instances.is_empty()) {
		return true;
	}
	ERR_FAIL_COND_V(!scatter_shader.prepare("lumen/lumen_scatter_u32.slang", nullptr, 0), false);

	LocalVector<uint32_t> mesh_indices;
	LocalVector<LumenMeshCardsDataGPU> mesh_data;
	if (!dirty_gpu_meshes.is_empty()) {
		mesh_indices.reserve(dirty_gpu_meshes.indices.size());
		mesh_data.reserve(dirty_gpu_meshes.indices.size());
		for (uint32_t i : dirty_gpu_meshes.indices) {
			if (i >= mesh_buffer.capacity) {
				continue;
			}
			mesh_indices.push_back(i);
			mesh_data.push_back(i < meshes.size() ? meshes[i].gpu : LumenMeshCardsDataGPU{});
		}
	}

	LocalVector<uint32_t> card_indices;
	LocalVector<LumenCardDataGPU> card_data;
	if (!dirty_gpu_cards.is_empty()) {
		card_indices.reserve(dirty_gpu_cards.indices.size());
		card_data.reserve(dirty_gpu_cards.indices.size());
		for (uint32_t i : dirty_gpu_cards.indices) {
			if (i >= card_buffer.capacity) {
				continue;
			}
			card_indices.push_back(i);
			LumenCardDataGPU out = {};
			if (i < card_spans.end && cards[i].instance_slot != UINT32_MAX) {
				const LumenCard &card = cards[i];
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
			card_data.push_back(out);
		}
	}

	LocalVector<uint32_t> page_indices;
	LocalVector<LumenCardPageDataGPU> page_data;
	LocalVector<LumenPageTableEntryGPU> table_data;
	if (!dirty_gpu_pages.is_empty()) {
		const float inv_size = atlas_size > 0 ? (1.0f / atlas_size) : 0.0f;
		page_indices.reserve(dirty_gpu_pages.indices.size());
		page_data.reserve(dirty_gpu_pages.indices.size());
		table_data.reserve(dirty_gpu_pages.indices.size());
		for (uint32_t i : dirty_gpu_pages.indices) {
			if (i >= page_buffer.capacity || i >= table_buffer.capacity) {
				continue;
			}
			page_indices.push_back(i);
			LumenCardPageDataGPU out = {};
			out.card_index = UINT32_MAX;
			LumenPageTableEntryGPU tbl = { { 0u, UINT32_MAX } };
			if (i < page_spans.end) {
				const LumenVirtualPage &page = pages[i];
				const auto &sample = page.sample;
				tbl.packed[0] = (uint32_t(sample.atlas_bias.x) & 0xfffu) | ((uint32_t(sample.atlas_bias.y) & 0xfffu) << 12) |
						((uint32_t(sample.card_res_level.x) & 15u) << 24) | ((uint32_t(sample.card_res_level.y) & 15u) << 28);
				tbl.packed[1] = sample.page_index;
				out.card_index = page.card_index;
				if (page.card_index != UINT32_MAX) {
					const auto &mip = cards[page.card_index].surface_mip_maps[page.res_level - MIN_LEVEL];
					const Rect2i &rect = page.allocation.phys_atlas_rect;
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
			}
			page_data.push_back(out);
			table_data.push_back(tbl);
		}
	}

	LocalVector<uint32_t> inst_indices;
	LocalVector<uint32_t> inst_data;
	if (!dirty_gpu_instances.is_empty()) {
		inst_indices.reserve(dirty_gpu_instances.indices.size());
		inst_data.reserve(dirty_gpu_instances.indices.size());
		for (uint32_t i : dirty_gpu_instances.indices) {
			if (i >= instance_buffer.capacity) {
				continue;
			}
			inst_indices.push_back(i);
			inst_data.push_back(i < scene_instance_to_mesh_cards.size() ? scene_instance_to_mesh_cards[i] : LUMEN_INVALID_MESH_CARDS_INDEX);
		}
	}

	if (!mesh_indices.is_empty()) {
		ERR_FAIL_COND_V(!mesh_buffer.upload_indices.upload(mesh_indices, "Lumen Scatter Mesh Indices") ||
						!mesh_buffer.upload_data.upload(mesh_data, "Lumen Scatter Mesh Data"),
				false);
	}
	if (!card_indices.is_empty()) {
		ERR_FAIL_COND_V(!card_buffer.upload_indices.upload(card_indices, "Lumen Scatter Card Indices") ||
						!card_buffer.upload_data.upload(card_data, "Lumen Scatter Card Data"),
				false);
	}
	if (!page_indices.is_empty()) {
		ERR_FAIL_COND_V(!page_buffer.upload_indices.upload(page_indices, "Lumen Scatter Page Indices") ||
						!page_buffer.upload_data.upload(page_data, "Lumen Scatter Page Data") ||
						!table_buffer.upload_data.upload(table_data, "Lumen Scatter Table Data"),
				false);
	}
	if (!inst_indices.is_empty()) {
		ERR_FAIL_COND_V(!instance_buffer.upload_indices.upload(inst_indices, "Lumen Scatter Instance Indices") ||
						!instance_buffer.upload_data.upload(inst_data, "Lumen Scatter Instance Data"),
				false);
	}

	if (!mesh_indices.is_empty() || !card_indices.is_empty() || !page_indices.is_empty() || !inst_indices.is_empty()) {
		struct ScatterParams {
			uint32_t count;
			uint32_t dwords_per_item;
			uint32_t pad0;
			uint32_t pad1;
		};
		RD *rd = RD::get_singleton();
		const YutrelScopedLabel label("Lumen Scene Scatter Upload", Color(0.35, 0.7, 0.75));
		const RD::ComputeListID cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, scatter_shader.pipeline);
		auto dispatch_scatter = [&](RID p_indices, RID p_src, RID p_dst, uint32_t p_count, uint32_t p_stride_bytes) {
			const uint32_t dwords_per_item = p_stride_bytes / sizeof(uint32_t);
			const RD::Uniform uniforms[3] = {
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, p_indices),
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_src),
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_dst),
			};
			const ScatterParams sp = { p_count, dwords_per_item, 0, 0 };
			rd->compute_list_push_descriptors(cl, uniforms, 0);
			rd->compute_list_set_push_constant(cl, &sp, sizeof(sp));
			rd->compute_list_dispatch(cl, (p_count * dwords_per_item + 63u) / 64u, 1, 1);
		};
		if (!mesh_indices.is_empty()) {
			dispatch_scatter(mesh_buffer.upload_indices.get_buffer(), mesh_buffer.upload_data.get_buffer(), mesh_buffer.buffer, mesh_indices.size(), sizeof(LumenMeshCardsDataGPU));
		}
		if (!card_indices.is_empty()) {
			dispatch_scatter(card_buffer.upload_indices.get_buffer(), card_buffer.upload_data.get_buffer(), card_buffer.buffer, card_indices.size(), sizeof(LumenCardDataGPU));
		}
		if (!page_indices.is_empty()) {
			dispatch_scatter(page_buffer.upload_indices.get_buffer(), page_buffer.upload_data.get_buffer(), page_buffer.buffer, page_indices.size(), sizeof(LumenCardPageDataGPU));
			dispatch_scatter(page_buffer.upload_indices.get_buffer(), table_buffer.upload_data.get_buffer(), table_buffer.buffer, page_indices.size(), sizeof(LumenPageTableEntryGPU));
		}
		if (!inst_indices.is_empty()) {
			dispatch_scatter(instance_buffer.upload_indices.get_buffer(), instance_buffer.upload_data.get_buffer(), instance_buffer.buffer, inst_indices.size(), sizeof(uint32_t));
		}
		rd->compute_list_end();
	}

	dirty_gpu_meshes.clear();
	dirty_gpu_cards.clear();
	dirty_gpu_pages.clear();
	dirty_gpu_instances.clear();
	return true;
}

bool LumenScene::upload_lighting_state() {
	RD *rd = RD::get_singleton();
	const uint32_t required = MAX(1u, page_count());
	if (required <= lighting_state_capacity && lighting_state_resets.is_empty()) {
		return true;
	}
	const YutrelScopedLabel label("Lumen Page Lighting State Reset");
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
			update_card_mip_map_hierarchy(card);
			update_sharing_readiness(card);
		}
	}
	dirty_cards.clear();
	if (!upload_lighting_state() || !upload_tables()) {
		return false;
	}
	RD *rd = RD::get_singleton();
	if (uniform_buffer.is_null()) {
		uniform_buffer = rd->uniform_buffer_create(sizeof(uniforms));
		ERR_FAIL_COND_V(uniform_buffer.is_null(), false);
		rd->set_resource_name(uniform_buffer, "Lumen Scene Uniforms");
	}
	const YutrelScopedLabel upload_label("Lumen Scene Uniforms");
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
	print_line(vformat("Lumen L3 frame=%d num_locked_pages=%d num_hi_res_pages=%d num_shared_copies=%d num_self_downsamples=%d num_evicted_pages=%d num_feedback_elements=%d compressed_active=%d active_meshes=%d cards=%d",
			uniforms.update_frame_index, stats.num_locked_pages, stats.num_hi_res_pages, stats.num_shared_copies, stats.num_self_downsamples,
			stats.num_evicted_pages, stats.num_feedback_elements, int(p_compressed), active_mesh_card_slots.size(), card_spans.end));
}
#endif

LumenScene::~LumenScene() {
	mesh_buffer.free_gpu();
	card_buffer.free_gpu();
	page_buffer.free_gpu();
	table_buffer.free_gpu();
	instance_buffer.free_gpu();
	if (page_lighting_state_buffer.is_valid()) {
		RD::get_singleton()->free_rid(page_lighting_state_buffer);
	}
	if (uniform_buffer.is_valid()) {
		RD::get_singleton()->free_rid(uniform_buffer);
	}
}

} // namespace RendererSceneRenderImplementation
