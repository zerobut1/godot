/**************************************************************************/
/*  geometry_pool.h                                                       */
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

#pragma once

#include "rd_helpers.h"

#include "core/math/aabb.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "servers/rendering/storage/utilities.h"

namespace yutrel {

// Global split-stream Mega-Buffer for GPU-Driven vertex pulling + indirect indexed draws.
// Stream 0: GpuVertexPosition  (16 B/vert: float3 pos + float tangent_sign)
// Stream 1: GpuVertexAttributes (64 B/vert: normal, color_rgba, tangent, flags, uv0, uv1, custom0)
// Stream 2: uint32 index buffer (unified uint32 indices for all rigid meshes)
class GeometryPool {
public:
	static constexpr uint32_t POSITION_STRIDE = 16;
	static constexpr uint32_t ATTRIBUTE_STRIDE = 64;
	static constexpr uint32_t INITIAL_VERTEX_CAPACITY = 65536;
	static constexpr uint32_t INITIAL_INDEX_CAPACITY = 262144;

	struct SurfaceRange {
		uint32_t first_vertex = 0;
		uint32_t vertex_count = 0;
		uint32_t first_index = 0;
		uint32_t index_count = 0;
		AABB local_aabb;
		bool valid = false;
	};

	struct MeshEntry {
		LocalVector<SurfaceRange> surfaces;
		uint64_t geometry_version = 0;
		uint64_t pool_version = 0;
		GeometryPool *owner = nullptr;
		DependencyTracker dependency;
		bool dirty = false;
		bool has_blend_shapes = false;
	};

private:
	struct Range {
		uint32_t offset = 0;
		uint32_t count = 0;
	};

	struct DeferredFree {
		Range range;
		uint64_t free_frame = 0;
	};

	class RangeAllocator {
		LocalVector<Range> free_ranges;
		LocalVector<DeferredFree> deferred_frees;
		uint32_t used_end = 0;

	public:
		uint32_t allocate(uint32_t p_count, uint32_t p_limit = UINT32_MAX);
		void free_deferred(Range p_range, uint64_t p_frame);
		void reclaim(uint64_t p_current_frame);
		uint32_t get_used_end() const { return used_end; }
		void clear();
	};

	struct PendingPack {
		RID src_vertex;
		RID src_attrib;
		RID src_index;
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
		AABB aabb;
		Vector4 uv_scale;
	};

	ComputePipeline pack_shader;
	RID mega_positions;
	RID mega_attributes;
	RID mega_indices;
	RID mega_index_array;
	RID dummy_buffer;
	uint32_t vertex_capacity = 0;
	uint32_t index_capacity = 0;
	uint64_t current_frame = 0;
	uint64_t next_pool_version = 1;

	RangeAllocator vertex_allocator;
	RangeAllocator index_allocator;
	HashMap<RID, MeshEntry *> meshes;
	LocalVector<RID> deleted_meshes;
	LocalVector<PendingPack> pending_packs;

	bool _ensure_buffers(uint32_t p_min_vertices, uint32_t p_min_indices);
	void _release_mesh_ranges(MeshEntry &p_entry);
	void _rebuild_mesh(RID p_mesh, MeshEntry &p_entry);
	void _mark_mesh_deleted(RID p_mesh);

public:
	GeometryPool() = default;
	~GeometryPool();

	bool prepare();
	void begin_frame(uint64_t p_frame);
	const MeshEntry *ensure_mesh(RID p_mesh);
	bool flush_packs();

	RID get_position_buffer() const { return mega_positions; }
	RID get_attribute_buffer() const { return mega_attributes; }
	RID get_index_array() const { return mega_index_array; }
	RID get_dummy_buffer() const { return dummy_buffer; }

	// Bounded requests return UINT32_MAX if even reusing a hole cannot fit the range.
	uint32_t allocate_dynamic_vertices(uint32_t p_count, uint32_t p_limit = UINT32_MAX);
	void free_dynamic_vertices(uint32_t p_offset, uint32_t p_count);
	bool ensure_capacity();
};

} // namespace yutrel
