/**************************************************************************/
/*  lumen_types.h                                                         */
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

#include <cstddef>
#include <cstdint>

namespace RendererSceneRenderImplementation {

// std430 storage buffer elements shared with lumen_common.slang.
struct LumenDispatchIndirectArgs {
	uint32_t x;
	uint32_t y;
	uint32_t z;
};
static_assert(sizeof(LumenDispatchIndirectArgs) == 12);
static_assert(offsetof(LumenDispatchIndirectArgs, x) == 0);
static_assert(offsetof(LumenDispatchIndirectArgs, y) == 4);
static_assert(offsetof(LumenDispatchIndirectArgs, z) == 8);

struct LumenPageTableEntryGPU {
	uint32_t packed[2];
};
static_assert(sizeof(LumenPageTableEntryGPU) == 8);
static_assert(offsetof(LumenPageTableEntryGPU, packed) == 0);

struct alignas(16) LumenCardDataGPU {
	float world_origin[3];
	uint32_t flags;
	float world_to_card_x[4];
	float world_to_card_y[4];
	float world_to_card_z[4];
	float world_extent[3];
	uint32_t axis_aligned_dir;
	float mesh_cards_origin[3];
	uint32_t page_table_offset;
	float mesh_cards_extent[3];
	uint32_t hi_res_page_table_offset;
	uint32_t size_in_pages[2];
	uint32_t hi_res_size_in_pages[2];
	uint32_t res_level_xy_bias[2];
	uint32_t padding[2];
};
static_assert(sizeof(LumenCardDataGPU) == 144);
static_assert(offsetof(LumenCardDataGPU, world_origin) == 0);
static_assert(offsetof(LumenCardDataGPU, flags) == 12);
static_assert(offsetof(LumenCardDataGPU, world_to_card_x) == 16);
static_assert(offsetof(LumenCardDataGPU, world_to_card_y) == 32);
static_assert(offsetof(LumenCardDataGPU, world_to_card_z) == 48);
static_assert(offsetof(LumenCardDataGPU, world_extent) == 64);
static_assert(offsetof(LumenCardDataGPU, axis_aligned_dir) == 76);
static_assert(offsetof(LumenCardDataGPU, mesh_cards_origin) == 80);
static_assert(offsetof(LumenCardDataGPU, page_table_offset) == 92);
static_assert(offsetof(LumenCardDataGPU, mesh_cards_extent) == 96);
static_assert(offsetof(LumenCardDataGPU, hi_res_page_table_offset) == 108);
static_assert(offsetof(LumenCardDataGPU, size_in_pages) == 112);
static_assert(offsetof(LumenCardDataGPU, hi_res_size_in_pages) == 120);
static_assert(offsetof(LumenCardDataGPU, res_level_xy_bias) == 128);
static_assert(offsetof(LumenCardDataGPU, padding) == 136);

struct alignas(16) LumenMeshCardsDataGPU {
	float world_origin[3];
	uint32_t first_card;
	float world_to_local_rotation[3][4];
	uint32_t card_lookup[6];
	uint32_t card_count;
	uint32_t flags;
};
static_assert(sizeof(LumenMeshCardsDataGPU) == 96);
static_assert(offsetof(LumenMeshCardsDataGPU, world_origin) == 0);
static_assert(offsetof(LumenMeshCardsDataGPU, first_card) == 12);
static_assert(offsetof(LumenMeshCardsDataGPU, world_to_local_rotation) == 16);
static_assert(offsetof(LumenMeshCardsDataGPU, card_lookup) == 64);
static_assert(offsetof(LumenMeshCardsDataGPU, card_count) == 88);
static_assert(offsetof(LumenMeshCardsDataGPU, flags) == 92);

struct alignas(16) LumenCardPageDataGPU {
	uint32_t card_index;
	uint32_t res_level_page_table_offset;
	float size_in_texels[2];
	float card_uv_rect[4];
	float physical_atlas_uv_rect[4];
	float card_uv_texel_scale[2];
	uint32_t res_level_size_in_tiles[2];
};
static_assert(sizeof(LumenCardPageDataGPU) == 64);
static_assert(offsetof(LumenCardPageDataGPU, card_index) == 0);
static_assert(offsetof(LumenCardPageDataGPU, res_level_page_table_offset) == 4);
static_assert(offsetof(LumenCardPageDataGPU, size_in_texels) == 8);
static_assert(offsetof(LumenCardPageDataGPU, card_uv_rect) == 16);
static_assert(offsetof(LumenCardPageDataGPU, physical_atlas_uv_rect) == 32);
static_assert(offsetof(LumenCardPageDataGPU, card_uv_texel_scale) == 48);
static_assert(offsetof(LumenCardPageDataGPU, res_level_size_in_tiles) == 56);

// GPU-owned after initialization. CPU page-table uploads never contain these counters.
struct alignas(16) LumenPageLightingStateGPU {
	uint32_t last_direct_lighting_update_frame_index;
	uint32_t last_indirect_lighting_update_frame_index;
	uint32_t indirect_lighting_temporal_index;
	uint32_t direct_lighting_temporal_index;
};
static_assert(sizeof(LumenPageLightingStateGPU) == 16);
static_assert(offsetof(LumenPageLightingStateGPU, last_direct_lighting_update_frame_index) == 0);
static_assert(offsetof(LumenPageLightingStateGPU, last_indirect_lighting_update_frame_index) == 4);
static_assert(offsetof(LumenPageLightingStateGPU, indirect_lighting_temporal_index) == 8);
static_assert(offsetof(LumenPageLightingStateGPU, direct_lighting_temporal_index) == 12);

struct alignas(16) LumenSceneUniformsGPU {
	uint32_t num_cards;
	uint32_t num_mesh_cards;
	uint32_t num_card_pages;
	uint32_t num_scene_instances;
	float physical_atlas_size[2];
	float inv_physical_atlas_size[2];
	float diffuse_color_boost;
	uint32_t update_frame_index;
	uint32_t padding[2];
};
static_assert(sizeof(LumenSceneUniformsGPU) == 48);
static_assert(offsetof(LumenSceneUniformsGPU, num_cards) == 0);
static_assert(offsetof(LumenSceneUniformsGPU, num_mesh_cards) == 4);
static_assert(offsetof(LumenSceneUniformsGPU, num_card_pages) == 8);
static_assert(offsetof(LumenSceneUniformsGPU, num_scene_instances) == 12);
static_assert(offsetof(LumenSceneUniformsGPU, physical_atlas_size) == 16);
static_assert(offsetof(LumenSceneUniformsGPU, inv_physical_atlas_size) == 24);
static_assert(offsetof(LumenSceneUniformsGPU, diffuse_color_boost) == 32);
static_assert(offsetof(LumenSceneUniformsGPU, update_frame_index) == 36);
static_assert(offsetof(LumenSceneUniformsGPU, padding) == 40);

struct LumenSurfaceCacheFeedbackGPU {
	uint32_t card_index_and_res;
	uint32_t local_page_coord;
};
static_assert(sizeof(LumenSurfaceCacheFeedbackGPU) == 8);
static_assert(offsetof(LumenSurfaceCacheFeedbackGPU, card_index_and_res) == 0);
static_assert(offsetof(LumenSurfaceCacheFeedbackGPU, local_page_coord) == 4);

} // namespace RendererSceneRenderImplementation
