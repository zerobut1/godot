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
	float local_center[3];
	uint32_t res_level_xy; // X and Y in the low two bytes, flags in the high half.
	float local_extent[3];
	uint32_t axis_aligned_dir_idx;
	float local_axis_x[4];
	float local_axis_y[4];
	float local_axis_z[4];
	uint32_t page_table_offset;
	uint32_t size_in_pages_x;
	uint32_t size_in_pages_y;
	uint32_t res_level_bias;
};
static_assert(sizeof(LumenCardDataGPU) == 96);
static_assert(alignof(LumenCardDataGPU) == 16);
static_assert(offsetof(LumenCardDataGPU, local_center) == 0);
static_assert(offsetof(LumenCardDataGPU, res_level_xy) == 12);
static_assert(offsetof(LumenCardDataGPU, local_extent) == 16);
static_assert(offsetof(LumenCardDataGPU, axis_aligned_dir_idx) == 28);
static_assert(offsetof(LumenCardDataGPU, local_axis_x) == 32);
static_assert(offsetof(LumenCardDataGPU, local_axis_y) == 48);
static_assert(offsetof(LumenCardDataGPU, local_axis_z) == 64);
static_assert(offsetof(LumenCardDataGPU, page_table_offset) == 80);
static_assert(offsetof(LumenCardDataGPU, size_in_pages_x) == 84);
static_assert(offsetof(LumenCardDataGPU, size_in_pages_y) == 88);
static_assert(offsetof(LumenCardDataGPU, res_level_bias) == 92);

struct alignas(16) LumenMeshCardsDataGPU {
	float world_to_local[3][4];
	float local_bounds_min[3];
	uint32_t first_card;
	float local_bounds_max[3];
	uint32_t card_count;
	uint32_t card_lookup[6]; // One card bitmask per axis-aligned direction.
	uint32_t flags;
	uint32_t padding;
};
static_assert(sizeof(LumenMeshCardsDataGPU) == 112);
static_assert(alignof(LumenMeshCardsDataGPU) == 16);
static_assert(offsetof(LumenMeshCardsDataGPU, world_to_local) == 0);
static_assert(offsetof(LumenMeshCardsDataGPU, local_bounds_min) == 48);
static_assert(offsetof(LumenMeshCardsDataGPU, first_card) == 60);
static_assert(offsetof(LumenMeshCardsDataGPU, local_bounds_max) == 64);
static_assert(offsetof(LumenMeshCardsDataGPU, card_count) == 76);
static_assert(offsetof(LumenMeshCardsDataGPU, card_lookup) == 80);
static_assert(offsetof(LumenMeshCardsDataGPU, flags) == 104);
static_assert(offsetof(LumenMeshCardsDataGPU, padding) == 108);

struct LumenSurfaceCacheFeedbackGPU {
	uint32_t card_index_and_res;
	uint32_t local_page_coord;
};
static_assert(sizeof(LumenSurfaceCacheFeedbackGPU) == 8);
static_assert(offsetof(LumenSurfaceCacheFeedbackGPU, card_index_and_res) == 0);
static_assert(offsetof(LumenSurfaceCacheFeedbackGPU, local_page_coord) == 4);

} // namespace RendererSceneRenderImplementation
