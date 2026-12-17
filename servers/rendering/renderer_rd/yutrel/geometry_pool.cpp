/**************************************************************************/
/*  geometry_pool.cpp                                                     */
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

#include "geometry_pool.h"

#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"

namespace yutrel {

namespace {

constexpr uint32_t PACK_COMPRESSED = 1u;
constexpr uint32_t PACK_HAS_TANGENT = 2u;
constexpr uint32_t PACK_HAS_COLOR = 4u;
constexpr uint32_t PACK_HAS_UV = 8u;
constexpr uint32_t PACK_HAS_UV2 = 16u;
constexpr uint32_t PACK_HAS_NORMAL = 32u;
constexpr uint32_t PACK_HAS_CUSTOM0 = 64u;
constexpr uint32_t PACK_CUSTOM0_FMT_SHIFT = 8u;

struct PackParams {
	uint32_t vertex_count = 0;
	uint32_t index_count = 0;
	uint32_t dst_vertex_offset = 0;
	uint32_t dst_index_offset = 0;
	uint32_t src_index_count = 0;
	uint32_t is_index_16 = 0;
	uint32_t format_flags = 0;
	uint32_t normal_word_offset = 0;
	uint32_t attrib_word_stride = 0;
	uint32_t color_word_offset = 0;
	uint32_t uv_word_offset = 0;
	uint32_t uv2_word_offset = 0;
	uint32_t custom0_word_offset = 0;
	uint32_t _pad[3] = {};
	float aabb_pos[4] = {};
	float aabb_size[4] = {};
	float uv_scale[4] = {};
};

static_assert(sizeof(PackParams) == 112);

} // namespace

uint32_t GeometryPool::RangeAllocator::allocate(uint32_t p_count, uint32_t p_limit) {
	if (p_count == 0) {
		return 0;
	}
	for (uint32_t i = 0; i < free_ranges.size(); ++i) {
		if (free_ranges[i].count >= p_count && uint64_t(free_ranges[i].offset) + p_count <= p_limit) {
			const uint32_t offset = free_ranges[i].offset;
			if (free_ranges[i].count == p_count) {
				free_ranges.remove_at(i);
			} else {
				free_ranges[i].offset += p_count;
				free_ranges[i].count -= p_count;
			}
			return offset;
		}
	}
	if (uint64_t(used_end) + p_count > p_limit) {
		return UINT32_MAX;
	}
	const uint32_t offset = used_end;
	used_end += p_count;
	return offset;
}

void GeometryPool::RangeAllocator::free_deferred(Range p_range, uint64_t p_frame) {
	if (p_range.count == 0) {
		return;
	}
	deferred_frees.push_back({ p_range, p_frame });
}

void GeometryPool::RangeAllocator::reclaim(uint64_t p_current_frame) {
	constexpr uint64_t DEFER_FRAMES = 3;
	uint32_t write = 0;
	for (uint32_t i = 0; i < deferred_frees.size(); ++i) {
		const DeferredFree &df = deferred_frees[i];
		if (p_current_frame < df.free_frame + DEFER_FRAMES) {
			if (write != i) {
				deferred_frees[write] = df;
			}
			++write;
			continue;
		}
		// Insert sorted by offset and coalesce adjacent blocks.
		Range r = df.range;
		uint32_t pos = 0;
		while (pos < free_ranges.size() && free_ranges[pos].offset < r.offset) {
			++pos;
		}
		if (pos > 0 && free_ranges[pos - 1].offset + free_ranges[pos - 1].count == r.offset) {
			free_ranges[pos - 1].count += r.count;
			if (pos < free_ranges.size() && free_ranges[pos - 1].offset + free_ranges[pos - 1].count == free_ranges[pos].offset) {
				free_ranges[pos - 1].count += free_ranges[pos].count;
				free_ranges.remove_at(pos);
			}
		} else if (pos < free_ranges.size() && r.offset + r.count == free_ranges[pos].offset) {
			free_ranges[pos].offset = r.offset;
			free_ranges[pos].count += r.count;
		} else {
			free_ranges.insert(pos, r);
		}
	}
	deferred_frees.resize(write);
	// Shrink high-water mark if trailing free block reaches used_end.
	while (!free_ranges.is_empty()) {
		const Range &back = free_ranges[free_ranges.size() - 1];
		if (back.offset + back.count == used_end) {
			used_end = back.offset;
			free_ranges.remove_at(free_ranges.size() - 1);
		} else {
			break;
		}
	}
}

void GeometryPool::RangeAllocator::clear() {
	free_ranges.clear();
	deferred_frees.clear();
	used_end = 0;
}

GeometryPool::~GeometryPool() {
	for (KeyValue<RID, MeshEntry *> &kv : meshes) {
		if (kv.value) {
			kv.value->owner = nullptr;
			memdelete(kv.value);
		}
	}
	meshes.clear();
	RD *rd = RD::get_singleton();
	if (rd) {
		if (mega_index_array.is_valid()) {
			rd->free_rid(mega_index_array);
		}
		if (mega_indices.is_valid()) {
			rd->free_rid(mega_indices);
		}
		if (mega_attributes.is_valid()) {
			rd->free_rid(mega_attributes);
		}
		if (mega_positions.is_valid()) {
			rd->free_rid(mega_positions);
		}
		if (dummy_buffer.is_valid()) {
			rd->free_rid(dummy_buffer);
		}
	}
}

bool GeometryPool::prepare() {
	if (!pack_shader.prepare("common/geometry_pool_pack.slang", nullptr, 0)) {
		return false;
	}
	return _ensure_buffers(INITIAL_VERTEX_CAPACITY, INITIAL_INDEX_CAPACITY);
}

bool GeometryPool::_ensure_buffers(uint32_t p_min_vertices, uint32_t p_min_indices) {
	RD *rd = RD::get_singleton();
	if (dummy_buffer.is_null()) {
		const uint32_t zeros[4] = {};
		const ScopedGpuLabel init_label("Yutrel GeometryPool Init");
		dummy_buffer = rd->storage_buffer_create(sizeof(zeros), { reinterpret_cast<const uint8_t *>(zeros), sizeof(zeros) });
		ERR_FAIL_COND_V(dummy_buffer.is_null(), false);
		rd->set_resource_name(dummy_buffer, "Yutrel GeometryPool Dummy");
	}

	if (p_min_vertices > vertex_capacity) {
		uint32_t new_cap = MAX(vertex_capacity, INITIAL_VERTEX_CAPACITY);
		while (new_cap < p_min_vertices) {
			new_cap *= 2;
		}
		const RID new_pos = rd->storage_buffer_create(new_cap * POSITION_STRIDE);
		const RID new_att = rd->storage_buffer_create(new_cap * ATTRIBUTE_STRIDE);
		ERR_FAIL_COND_V(new_pos.is_null() || new_att.is_null(), false);
		rd->set_resource_name(new_pos, "Yutrel Mega Positions");
		rd->set_resource_name(new_att, "Yutrel Mega Attributes");
		if (mega_positions.is_valid()) {
			const uint32_t copy_verts = MIN(vertex_capacity, vertex_allocator.get_used_end());
			if (copy_verts > 0) {
				const ScopedGpuLabel label("Yutrel Geometry Pool Grow Vertices");
				rd->buffer_copy(mega_positions, new_pos, 0, 0, copy_verts * POSITION_STRIDE);
				rd->buffer_copy(mega_attributes, new_att, 0, 0, copy_verts * ATTRIBUTE_STRIDE);
			}
			rd->free_rid(mega_positions);
			rd->free_rid(mega_attributes);
		}
		mega_positions = new_pos;
		mega_attributes = new_att;
		vertex_capacity = new_cap;
	}

	if (p_min_indices > index_capacity) {
		uint32_t new_cap = MAX(index_capacity, INITIAL_INDEX_CAPACITY);
		while (new_cap < p_min_indices) {
			new_cap *= 2;
		}
		const RID new_idx = rd->index_buffer_create(new_cap, RD::INDEX_BUFFER_FORMAT_UINT32, {}, false, RD::BUFFER_CREATION_AS_STORAGE_BIT);
		ERR_FAIL_COND_V(new_idx.is_null(), false);
		rd->set_resource_name(new_idx, "Yutrel Mega Indices");
		const RID new_ia = rd->index_array_create(new_idx, 0, new_cap);
		ERR_FAIL_COND_V(new_ia.is_null(), false);
		if (mega_indices.is_valid()) {
			const uint32_t copy_idx = MIN(index_capacity, index_allocator.get_used_end());
			if (copy_idx > 0) {
				const ScopedGpuLabel label("Yutrel Geometry Pool Grow Indices");
				rd->buffer_copy(mega_indices, new_idx, 0, 0, copy_idx * sizeof(uint32_t));
			}
			rd->free_rid(mega_index_array);
			rd->free_rid(mega_indices);
		}
		mega_indices = new_idx;
		mega_index_array = new_ia;
		index_capacity = new_cap;
	}

	return mega_positions.is_valid() && mega_attributes.is_valid() && mega_indices.is_valid() && mega_index_array.is_valid();
}

void GeometryPool::_release_mesh_ranges(MeshEntry &p_entry) {
	for (const SurfaceRange &sr : p_entry.surfaces) {
		if (!sr.valid) {
			continue;
		}
		vertex_allocator.free_deferred({ sr.first_vertex, sr.vertex_count }, current_frame);
		index_allocator.free_deferred({ sr.first_index, sr.index_count }, current_frame);
	}
	p_entry.surfaces.clear();
}

void GeometryPool::_mark_mesh_deleted(RID p_mesh) {
	deleted_meshes.push_back(p_mesh);
}

void GeometryPool::begin_frame(uint64_t p_frame) {
	current_frame = p_frame;
	if (!deleted_meshes.is_empty()) {
		for (RID rid : deleted_meshes) {
			MeshEntry **ptr = meshes.getptr(rid);
			if (ptr && *ptr) {
				MeshEntry *entry = *ptr;
				_release_mesh_ranges(*entry);
				entry->owner = nullptr;
				memdelete(entry);
				meshes.erase(rid);
			}
		}
		deleted_meshes.clear();
	}
	vertex_allocator.reclaim(current_frame);
	index_allocator.reclaim(current_frame);
}

void GeometryPool::_rebuild_mesh(RID p_mesh, MeshEntry &p_entry) {
	_release_mesh_ranges(p_entry);
	auto *storage = RendererRD::MeshStorage::get_singleton();
	void *const *surfaces = nullptr;
	uint32_t surface_count = 0;
	storage->mesh_get_surfaces(p_mesh, surfaces, surface_count);
	p_entry.geometry_version = storage->mesh_get_geometry_version(p_mesh);
	p_entry.pool_version = next_pool_version++;
	p_entry.dirty = false;
	p_entry.has_blend_shapes = storage->mesh_get_blend_shape_count(p_mesh) > 0;
	if (surface_count == 0) {
		return;
	}

	p_entry.surfaces.resize_initialized(surface_count);
	constexpr uint64_t required = RSE::ARRAY_FORMAT_VERTEX;
	constexpr uint64_t unsupported = RSE::ARRAY_FLAG_USE_2D_VERTICES;

	for (uint32_t s_idx = 0; s_idx < surface_count; ++s_idx) {
		void *surface = surfaces[s_idx];
		const uint64_t format = storage->mesh_surface_get_format(surface);
		const uint32_t vertex_count = storage->mesh_surface_get_vertex_count(surface);
		const uint32_t src_index_count = storage->mesh_surface_get_index_count(surface);
		const uint32_t drawn_count = src_index_count ? src_index_count : vertex_count;
		if ((format & required) != required || (format & unsupported) ||
				storage->mesh_surface_get_primitive(surface) != RSE::PRIMITIVE_TRIANGLES ||
				vertex_count == 0 || drawn_count == 0) {
			continue;
		}
		const RID src_vb = storage->mesh_surface_get_vertex_buffer(surface);
		if (src_vb.is_null()) {
			continue;
		}
		const RID src_ab = storage->mesh_surface_get_attribute_buffer(surface);
		const RID src_ib = src_index_count ? storage->mesh_surface_get_index_buffer(surface) : RID();
		if (src_index_count && src_ib.is_null()) {
			continue;
		}

		const bool compressed = (format & RSE::ARRAY_FLAG_COMPRESS_ATTRIBUTES) != 0;
		const bool has_normal = (format & RSE::ARRAY_FORMAT_NORMAL) != 0;
		const bool has_tangent = has_normal && ((format & RSE::ARRAY_FORMAT_TANGENT) != 0);
		const bool has_color = (format & RSE::ARRAY_FORMAT_COLOR) != 0;
		const bool has_uv = (format & RSE::ARRAY_FORMAT_TEX_UV) != 0;
		const bool has_uv2 = (format & RSE::ARRAY_FORMAT_TEX_UV2) != 0;
		const bool has_custom0 = (format & RSE::ARRAY_FORMAT_CUSTOM0) != 0;

		const uint32_t pos_word_stride = compressed ? 2u : 3u;
		uint32_t attrib_bytes = 0;
		uint32_t color_word_offset = 0;
		uint32_t uv_word_offset = 0;
		uint32_t uv2_word_offset = 0;
		uint32_t custom0_word_offset = 0;
		uint32_t custom0_format = 0;
		for (int i = RSE::ARRAY_COLOR; i < RSE::ARRAY_BONES; ++i) {
			if (!(format & (1ULL << i))) {
				continue;
			}
			switch (i) {
				case RSE::ARRAY_COLOR:
					color_word_offset = attrib_bytes / 4u;
					attrib_bytes += 4u;
					break;
				case RSE::ARRAY_TEX_UV:
					uv_word_offset = attrib_bytes / 4u;
					attrib_bytes += compressed ? 4u : 8u;
					break;
				case RSE::ARRAY_TEX_UV2:
					uv2_word_offset = attrib_bytes / 4u;
					attrib_bytes += compressed ? 4u : 8u;
					break;
				case RSE::ARRAY_CUSTOM0:
				case RSE::ARRAY_CUSTOM1:
				case RSE::ARRAY_CUSTOM2:
				case RSE::ARRAY_CUSTOM3: {
					const int idx = i - RSE::ARRAY_CUSTOM0;
					constexpr uint32_t fmt_shift[RSE::ARRAY_CUSTOM_COUNT] = {
						RSE::ARRAY_FORMAT_CUSTOM0_SHIFT, RSE::ARRAY_FORMAT_CUSTOM1_SHIFT,
						RSE::ARRAY_FORMAT_CUSTOM2_SHIFT, RSE::ARRAY_FORMAT_CUSTOM3_SHIFT
					};
					constexpr uint32_t fmtsize[RSE::ARRAY_CUSTOM_MAX] = { 4, 4, 4, 8, 4, 8, 12, 16 };
					const uint32_t fmt = (format >> fmt_shift[idx]) & RSE::ARRAY_FORMAT_CUSTOM_MASK;
					if (i == RSE::ARRAY_CUSTOM0) {
						custom0_word_offset = attrib_bytes / 4u;
						custom0_format = fmt;
					}
					attrib_bytes += fmtsize[fmt];
				} break;
			}
		}

		const uint32_t first_vertex = vertex_allocator.allocate(vertex_count);
		const uint32_t first_index = index_allocator.allocate(drawn_count);

		SurfaceRange &sr = p_entry.surfaces[s_idx];
		sr.first_vertex = first_vertex;
		sr.vertex_count = vertex_count;
		sr.first_index = first_index;
		sr.index_count = drawn_count;
		sr.local_aabb = storage->mesh_surface_get_aabb(surface);
		sr.valid = true;

		PendingPack pack;
		pack.src_vertex = src_vb;
		pack.src_attrib = src_ab;
		pack.src_index = src_ib;
		pack.vertex_count = vertex_count;
		pack.index_count = drawn_count;
		pack.dst_vertex_offset = first_vertex;
		pack.dst_index_offset = first_index;
		pack.src_index_count = src_index_count;
		pack.is_index_16 = (src_index_count > 0 && vertex_count <= 65536) ? 1u : 0u;
		pack.format_flags = (compressed ? PACK_COMPRESSED : 0u) |
				(has_normal ? PACK_HAS_NORMAL : 0u) |
				(has_tangent ? PACK_HAS_TANGENT : 0u) |
				(has_color && src_ab.is_valid() ? PACK_HAS_COLOR : 0u) |
				(has_uv && src_ab.is_valid() ? PACK_HAS_UV : 0u) |
				(has_uv2 && src_ab.is_valid() ? PACK_HAS_UV2 : 0u) |
				(has_custom0 && src_ab.is_valid() ? (PACK_HAS_CUSTOM0 | (custom0_format << PACK_CUSTOM0_FMT_SHIFT)) : 0u);
		pack.normal_word_offset = pos_word_stride * vertex_count;
		pack.attrib_word_stride = attrib_bytes / 4u;
		pack.color_word_offset = color_word_offset;
		pack.uv_word_offset = uv_word_offset;
		pack.uv2_word_offset = uv2_word_offset;
		pack.custom0_word_offset = custom0_word_offset;
		pack.aabb = sr.local_aabb;
		pack.uv_scale = storage->mesh_surface_get_uv_scale(surface);
		pending_packs.push_back(pack);
	}
}

const GeometryPool::MeshEntry *GeometryPool::ensure_mesh(RID p_mesh) {
	if (p_mesh.is_null()) {
		return nullptr;
	}
	auto *storage = RendererRD::MeshStorage::get_singleton();
	MeshEntry **existing = meshes.getptr(p_mesh);
	if (existing && *existing) {
		MeshEntry *entry = *existing;
		if (entry->dirty || entry->geometry_version != storage->mesh_get_geometry_version(p_mesh)) {
			_rebuild_mesh(p_mesh, *entry);
		}
		return entry;
	}

	Dependency *dep = storage->mesh_get_dependency(p_mesh);
	if (!dep) {
		return nullptr;
	}
	MeshEntry *entry = memnew(MeshEntry);
	entry->owner = this;
	entry->dependency.userdata = entry;
	entry->dependency.changed_callback = [](Dependency::DependencyChangedNotification p_change, DependencyTracker *p_tracker) {
		MeshEntry *e = static_cast<MeshEntry *>(p_tracker->userdata);
		if (p_change == Dependency::DEPENDENCY_CHANGED_MESH) {
			e->dirty = true;
		}
	};
	entry->dependency.deleted_callback = [](const RID &p_rid, DependencyTracker *p_tracker) {
		MeshEntry *e = static_cast<MeshEntry *>(p_tracker->userdata);
		if (e->owner) {
			e->owner->_mark_mesh_deleted(p_rid);
		}
	};
	entry->dependency.update_dependency(dep);
	meshes.insert(p_mesh, entry);
	_rebuild_mesh(p_mesh, *entry);
	return entry;
}

bool GeometryPool::flush_packs() {
	if (pending_packs.is_empty()) {
		return true;
	}
	ERR_FAIL_COND_V(!prepare(), false);
	ERR_FAIL_COND_V(!_ensure_buffers(vertex_allocator.get_used_end(), index_allocator.get_used_end()), false);

	RD *rd = RD::get_singleton();
	const ScopedGpuLabel label("Yutrel GeometryPool Pack", Color(0.45, 0.75, 0.55));
	const RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, pack_shader.pipeline);
	for (const PendingPack &p : pending_packs) {
		const RD::Uniform uniforms[6] = {
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, p.src_vertex),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p.src_attrib.is_valid() ? p.src_attrib : dummy_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p.src_index.is_valid() ? p.src_index : dummy_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, mega_positions),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, mega_attributes),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, mega_indices),
		};
		PackParams pc;
		pc.vertex_count = p.vertex_count;
		pc.index_count = p.index_count;
		pc.dst_vertex_offset = p.dst_vertex_offset;
		pc.dst_index_offset = p.dst_index_offset;
		pc.src_index_count = p.src_index_count;
		pc.is_index_16 = p.is_index_16;
		pc.format_flags = p.format_flags;
		pc.normal_word_offset = p.normal_word_offset;
		pc.attrib_word_stride = p.attrib_word_stride;
		pc.color_word_offset = p.color_word_offset;
		pc.uv_word_offset = p.uv_word_offset;
		pc.uv2_word_offset = p.uv2_word_offset;
		pc.custom0_word_offset = p.custom0_word_offset;
		pc.aabb_pos[0] = p.aabb.position.x;
		pc.aabb_pos[1] = p.aabb.position.y;
		pc.aabb_pos[2] = p.aabb.position.z;
		pc.aabb_size[0] = p.aabb.size.x;
		pc.aabb_size[1] = p.aabb.size.y;
		pc.aabb_size[2] = p.aabb.size.z;
		pc.uv_scale[0] = p.uv_scale.x;
		pc.uv_scale[1] = p.uv_scale.y;
		pc.uv_scale[2] = p.uv_scale.z;
		pc.uv_scale[3] = p.uv_scale.w;

		rd->compute_list_push_descriptors(cl, uniforms, 0);
		rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
		const uint32_t count = MAX(p.vertex_count, p.index_count);
		rd->compute_list_dispatch(cl, (count + 63u) / 64u, 1, 1);
	}
	rd->compute_list_end();
	pending_packs.clear();
	return true;
}

uint32_t GeometryPool::allocate_dynamic_vertices(uint32_t p_count, uint32_t p_limit) {
	return vertex_allocator.allocate(p_count, p_limit);
}

void GeometryPool::free_dynamic_vertices(uint32_t p_offset, uint32_t p_count) {
	vertex_allocator.free_deferred({ p_offset, p_count }, current_frame);
}

bool GeometryPool::ensure_capacity() {
	ERR_FAIL_COND_V(!prepare(), false);
	return _ensure_buffers(vertex_allocator.get_used_end(), index_allocator.get_used_end());
}

} // namespace yutrel
