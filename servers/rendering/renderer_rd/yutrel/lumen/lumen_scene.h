/**************************************************************************/
/*  lumen_scene.h                                                       */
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

#include "lumen_mesh_cards_builder.h"
#include "lumen_surface_cache_allocator.h"
#include "lumen_types.h"

#include "servers/rendering/renderer_rd/yutrel/yutrel_render_data.h"

namespace RendererSceneRenderImplementation {

struct IndirectLightingInputs;
struct YutrelSceneInstanceSnapshot;

constexpr uint32_t LUMEN_INVALID_MESH_CARDS_INDEX = UINT32_MAX;

struct LumenSurfaceMipMap {
	LumenMipMapDesc desc;
	uint32_t page_table_offset = 0;
	uint32_t page_count = 0;
	bool locked = false;
};

struct LumenCard {
	LumenCardOBB local;
	LumenCardOBB world;
	Vector3 mesh_cards_origin;
	Vector3 mesh_cards_extent;
	uint32_t instance_slot = UINT32_MAX;
	uint32_t axis_aligned_direction_index = 0;
	bool axis_x_flipped = false;
	Size2i res_level_xy_bias;
	LumenSurfaceMipMap surface_mip_maps[LumenConstants::NUM_RES_LEVELS];
	int min_allocated_res_level = INT32_MAX;
	int max_allocated_res_level = -1;

	void set_transform(const Transform3D &p_transform, const Vector3 &p_scale);
	LumenMipMapDesc get_mip_map_desc(int p_level) const;
	int desired_locked_level(const Vector3 &p_camera, float p_max_distance, bool p_ortho) const;
};

struct LumenVirtualPage {
	uint32_t card_index = UINT32_MAX;
	int res_level = 0;
	Vector4 card_uv_rect;
	LumenSurfaceCacheAllocator::Allocation allocation;
	bool captured = false;
	struct Sample {
		uint32_t page_index = UINT32_MAX;
		Point2i atlas_bias;
		Size2i card_res_level;
	} sample;
};

class LumenScene {
	// Reuse contiguous spans without moving live card or virtual page indices.
	struct SpanPool {
		struct Range {
			uint32_t start, count;
		};
		LocalVector<Range> holes;
		uint32_t end = 0;
		uint32_t allocate(uint32_t p_count);
		void release(uint32_t p_start, uint32_t p_count);
	};

	struct MeshCards {
		LumenMeshCardsDataGPU gpu = {};
		Vector3 scale;
		bool mirrored = false;
		uint32_t generation = 0;
		RID mesh;
		uint64_t mesh_version = 0;
		uint64_t material_hash = 0;
		uint64_t transform_hash = 0;
	};

	LocalVector<MeshCards> meshes;
	LocalVector<uint32_t> scene_instance_to_mesh_cards;
	SpanPool card_spans, page_spans;
	LocalVector<LumenCard> cards;
	LocalVector<LumenVirtualPage> pages;
	LumenSurfaceCacheAllocator allocator;
	uint32_t pending_capture_count = 0;
	uint64_t revision = UINT64_MAX;
	int atlas_size = 0;
	bool gpu_dirty = true;
	YutrelStorageBuffer mesh_buffer, card_buffer, page_buffer, table_buffer, instance_buffer;
	RID uniform_buffer;
	LumenSceneUniformsGPU uniforms = {};

	void release_instance(uint32_t p_slot);
	void sync_instance(uint32_t p_slot, const YutrelSceneInstanceSnapshot &p_instance, LumenMeshCardsCache &p_cache, YutrelMaterialBridge &p_bridge);
	void free_mip(LumenCard &r_card, int p_level);
	void allocate_locked_mip(uint32_t p_card, int p_level);
	void update_card_mip_map_hierarchy(LumenCard &r_card);
	bool upload_tables();

public:
	~LumenScene();
	void update(const IndirectLightingInputs &p_inputs, LumenMeshCardsCache &p_cache);
	bool upload();
	int get_atlas_size() const { return atlas_size; }
	bool has_pending_captures() const { return pending_capture_count != 0; }
	uint32_t page_count() const { return page_spans.end; }
	const LumenVirtualPage &get_page(uint32_t p_index) const { return pages[p_index]; }
	const LumenCard &get_card(uint32_t p_index) const { return cards[p_index]; }
	void mark_captured(uint32_t p_page);

	RID get_card_buffer() const { return card_buffer.get_buffer(); }
	RID get_mesh_buffer() const { return mesh_buffer.get_buffer(); }
	RID get_page_buffer() const { return page_buffer.get_buffer(); }
	RID get_table_buffer() const { return table_buffer.get_buffer(); }
	RID get_instance_buffer() const { return instance_buffer.get_buffer(); }
	RID get_uniform_buffer() const { return uniform_buffer; }
};

} // namespace RendererSceneRenderImplementation
