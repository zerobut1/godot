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
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_rt_scene.h"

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
			if ((data.flags & YutrelMaterialData::UNLIT) || (data.emission_energy > 0 && (texture_emission || data.emission[0] > 0 || data.emission[1] > 0 || data.emission[2] > 0))) {
				return true;
			}
		}
	}
	return false;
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

int LumenCard::desired_locked_level(const Vector3 &p_camera, float p_max_distance, bool p_ortho) const {
	const Vector3 outside = (world.rotate_local_to_card(p_camera - world.origin).abs() - world.extent).max(Vector3());
	const float distance = MAX(1.0f, float(outside.length()));
	const float extent = float(MAX(world.extent.x, world.extent.y));
	const float projected = MIN(100.0f * extent / distance, 20.0f * extent);
	const uint32_t snapped = Math::next_power_of_2(uint32_t(MIN(projected, float(CARD_MAX_RESOLUTION))));
	if (distance >= p_max_distance || snapped < (p_ortho ? 1u : 4u)) {
		return -1;
	}
	return CLAMP(Math::get_shift_from_power_of_2(MAX(snapped, MIN_CARD_RESOLUTION)), MIN_LEVEL, MAX_LEVEL);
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

void LumenScene::free_mip(LumenCard &r_card, int p_level) {
	LumenSurfaceMipMap &mip = r_card.surface_mip_maps[p_level - MIN_LEVEL];
	if (!mip.page_count) {
		return;
	}
	for (uint32_t i = 0; i < mip.page_count; ++i) {
		LumenVirtualPage &page = pages[mip.page_table_offset + i];
		const auto &a = page.allocation;
		if (a.phys_page_coord.x >= 0) {
			if (!page.captured) {
				--pending_capture_count;
			}
			allocator.free(mip.desc.sub_allocation, mip.desc.page_resolution, a.phys_page_coord, a.phys_atlas_rect);
		}
		page = {};
	}
	page_spans.release(mip.page_table_offset, mip.page_count);
	mip = {};
	gpu_dirty = true;
}

void LumenScene::update_card_mip_map_hierarchy(LumenCard &r_card) {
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
		}
		if (!mapped) {
			free_mip(r_card, level);
			continue;
		}
		r_card.min_allocated_res_level = MIN(r_card.min_allocated_res_level, level);
		r_card.max_allocated_res_level = level;
		parent = &mip;
	}
	gpu_dirty = true;
}

void LumenScene::allocate_locked_mip(uint32_t p_card, int p_level) {
	LumenCard &card = cards[p_card];
	const int previous = card.min_allocated_res_level;
	if (p_level == previous || (p_level < 0 && previous == INT32_MAX)) {
		return;
	}
	if (previous != INT32_MAX && p_level < previous) {
		free_mip(card, previous);
		update_card_mip_map_hierarchy(card);
	}
	for (int level = p_level; level >= MIN_LEVEL && level != card.min_allocated_res_level; --level) {
		const LumenMipMapDesc desc = card.get_mip_map_desc(level);
		if (!allocator.is_space_available(desc, false)) {
			continue;
		}
		LumenSurfaceMipMap &mip = card.surface_mip_maps[level - MIN_LEVEL];
		mip.desc = desc;
		mip.locked = true;
		mip.page_count = desc.size_in_pages.x * desc.size_in_pages.y;
		mip.page_table_offset = page_spans.allocate(mip.page_count);
		if (pages.size() < page_spans.end) {
			pages.resize(page_spans.end);
		}
		for (uint32_t i = 0; i < mip.page_count; ++i) {
			LumenVirtualPage &page = pages[mip.page_table_offset + i];
			page.card_index = p_card;
			page.res_level = level;
			page.card_uv_rect = page_card_uv(Point2i(i % desc.size_in_pages.x, i / desc.size_in_pages.x), desc.size_in_pages);
			if (!allocator.allocate(desc.sub_allocation, desc.page_resolution, page.allocation)) {
				free_mip(card, level);
				return;
			}
			++pending_capture_count;
		}
		if (card.min_allocated_res_level != INT32_MAX) {
			free_mip(card, card.min_allocated_res_level);
		}
		update_card_mip_map_hierarchy(card);
		return;
	}
}

void LumenScene::release_instance(uint32_t p_slot) {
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
	}
	meshes[p_slot] = {};
	scene_instance_to_mesh_cards[p_slot] = LUMEN_INVALID_MESH_CARDS_INDEX;
	gpu_dirty = true;
}

void LumenScene::sync_instance(uint32_t p_slot, const YutrelSceneInstanceSnapshot &p_instance, LumenMeshCardsCache &p_cache, YutrelMaterialBridge &p_bridge) {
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
	const bool rebuild = mesh.generation != p_instance.generation || mesh.mesh != p_instance.mesh_rid ||
			mesh.mesh_version != p_instance.mesh_version || mesh.material_hash != p_instance.material_hash ||
			mesh.mirrored != mirrored || !mesh.scale.is_equal_approx(scale);
	if (rebuild) {
		release_instance(p_slot);
		const LumenMeshCardsBuildData *build = p_cache.get_or_build(p_instance.mesh_rid, p_bridge);
		if (!build) {
			return;
		}
		mesh.generation = p_instance.generation;
		mesh.mesh = p_instance.mesh_rid;
		mesh.mesh_version = p_instance.mesh_version;
		mesh.material_hash = p_instance.material_hash;
		mesh.scale = scale;
		mesh.mirrored = mirrored;
		mesh.gpu.flags = uint32_t(build->mostly_two_sided);
		const float min_area = is_emissive(p_instance, p_bridge) ? 0.002f : 0.01f;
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
		if (cards.size() < card_spans.end) {
			cards.resize(card_spans.end);
		}
		for (uint32_t i = 0; i < mesh.gpu.card_count; ++i) {
			LumenCard &card = cards[mesh.gpu.first_card + i];
			card.instance_slot = p_slot;
			card.local = kept[i]->obb;
			card.axis_aligned_direction_index = kept[i]->axis_aligned_direction_index;
			mesh.gpu.card_lookup[card.axis_aligned_direction_index] |= 1u << i;
		}
		scene_instance_to_mesh_cards[p_slot] = p_slot;
	} else if (mesh.transform_hash == p_instance.transform_hash) {
		return;
	}

	mesh.transform_hash = p_instance.transform_hash;
	store_xyz(mesh.gpu.world_origin, transform.origin);
	for (int i = 0; i < 3; ++i) {
		store_xyz(mesh.gpu.world_to_local_rotation[i], transform.basis.get_column(i) / scale[i]);
	}
	for (uint32_t i = 0; i < mesh.gpu.card_count; ++i) {
		cards[mesh.gpu.first_card + i].set_transform(transform, scale);
	}
	gpu_dirty = true;
}

void LumenScene::update(const IndirectLightingInputs &p_inputs, LumenMeshCardsCache &p_cache) {
	const YutrelSceneSnapshot &snapshot = p_inputs.rt_scene.get_snapshot();
	const YutrelSceneDelta &delta = snapshot.delta;
	const int size = p_inputs.environment.lumen.surface_cache_atlas_size;
	if (size != atlas_size || (revision != delta.revision && delta.full_reset)) {
		atlas_size = size;
		const int side = size / int(PHYSICAL_PAGE_SIZE);
		allocator.init(Size2i(side, side));
		pending_capture_count = 0;
		cards.clear();
		pages.clear();
		meshes.clear();
		scene_instance_to_mesh_cards.clear();
		card_spans = SpanPool();
		page_spans = SpanPool();
		revision = UINT64_MAX;
		gpu_dirty = true;
	}
	const uint32_t old_size = meshes.size();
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
				release_instance(slot);
			}
			for (const auto *slots : { &delta.added_slots, &delta.mesh_changed_slots, &delta.material_changed_slots, &delta.transform_changed_slots }) {
				for (uint32_t slot : *slots) {
					sync_instance(slot, snapshot.instances[slot], p_cache, *p_inputs.material_bridge);
				}
			}
		} else {
			for (uint32_t slot = 0; slot < meshes.size(); ++slot) {
				sync_instance(slot, snapshot.instances[slot], p_cache, *p_inputs.material_bridge);
			}
		}
		revision = delta.revision;
		gpu_dirty = true;
	}
	const float *camera = p_inputs.frame.camera_position;
	const Vector3 origin(camera[0], camera[1], camera[2]);
	for (uint32_t i = 0; i < card_spans.end; ++i) {
		const LumenCard &card = cards[i];
		if (card.instance_slot != UINT32_MAX) {
			allocate_locked_mip(i, card.desired_locked_level(origin, p_inputs.environment.lumen.max_trace_distance, p_inputs.frame.camera_forward[3] != 0));
		}
	}
	uniforms.num_cards = card_spans.end;
	uniforms.num_mesh_cards = meshes.size();
	uniforms.num_card_pages = page_spans.end;
	uniforms.num_scene_instances = scene_instance_to_mesh_cards.size();
	uniforms.physical_atlas_size[0] = uniforms.physical_atlas_size[1] = float(size);
	uniforms.inv_physical_atlas_size[0] = uniforms.inv_physical_atlas_size[1] = 1.0f / size;
	uniforms.diffuse_color_boost = 1.0f / MAX(1.0f, p_inputs.environment.lumen.diffuse_color_boost);
	++uniforms.update_frame_index;
}

void LumenScene::mark_captured(uint32_t p_page) {
	LumenVirtualPage &page = pages[p_page];
	ERR_FAIL_COND(page.captured || page.allocation.phys_page_coord.x < 0);
	page.captured = true;
	--pending_capture_count;
	update_card_mip_map_hierarchy(cards[page.card_index]);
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
		out.flags = uint32_t(card.axis_x_flipped) << 1;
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

bool LumenScene::upload() {
	if (gpu_dirty && !upload_tables()) {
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

LumenScene::~LumenScene() {
	if (uniform_buffer.is_valid()) {
		RD::get_singleton()->free_rid(uniform_buffer);
	}
}

} // namespace RendererSceneRenderImplementation
