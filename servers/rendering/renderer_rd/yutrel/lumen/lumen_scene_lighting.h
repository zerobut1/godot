/**************************************************************************/
/*  lumen_scene_lighting.h                                              */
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

#include "servers/rendering/multi_uma_buffer.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_render_data.h"

namespace RendererSceneRenderImplementation {

class LumenScene;
class LumenSurfaceCache;
struct IndirectLightingInputs;

struct LumenLightingBuffer {
	RID rid;
	uint32_t capacity = 0;

	bool ensure(uint32_t p_bytes, bool p_indirect = false);
	LumenLightingBuffer() = default;
	LumenLightingBuffer(const LumenLightingBuffer &) = delete;
	LumenLightingBuffer &operator=(const LumenLightingBuffer &) = delete;
	~LumenLightingBuffer();
};

struct LumenCardUpdateContext {
	uint32_t update_factor = 1;
	Size2i update_atlas_size;
	uint32_t max_update_tiles = 0;
	LumenLightingBuffer page_count, page_indices, dispatch_args;

	bool prepare(uint32_t p_atlas_size, uint32_t p_factor, uint32_t p_pages);
};

class LumenSceneLighting {
	enum Pass {
		CLEAR_CONTEXT, BUILD_HISTOGRAM, SELECT_BUCKET, BUILD_PAGE_LIST, PAGE_ARGS,
		SPLICE_TILES, CARD_TILE_ARGS, DEPTH_RANGES, BUILD_LIGHT_TILES, LIGHT_OFFSETS,
		LIGHT_ARGS, COMPACT_TILES, SHADOW_MASK, SHADOW_ARGS, SHADOW_HWRT, BATCH_DIRECT, COMBINE, PASS_COUNT
	};
	YutrelComputeShader shaders[PASS_COUNT];
	LumenCardUpdateContext direct_update_context, indirect_update_context;
	LumenLightingBuffer histogram, max_bucket, tile_allocators;
	LumenLightingBuffer card_count, card_tiles, card_args, depth_ranges;
	LumenLightingBuffer light_count, light_tiles, slot_counts, slot_offsets, slot_args, light_args;
	LumenLightingBuffer per_card_allocator, offset_num_per_tile, compact_counts, compact_tiles, lights_per_tile;
	LumenLightingBuffer masks, trace_count, traces, trace_args;
	YutrelStorageBuffer packed_lights, influence_spheres;
	RID black_indirect;
	MultiUmaBuffer<1, 4> priority_uniform_buffer{ "Lumen Scene Lighting Priority UBO" };

	bool prepare_buffers(uint32_t p_tiles, uint32_t p_lights, uint32_t p_shadowed);
	bool prepare_shaders();
	bool gather_lights(const IndirectLightingInputs &p_inputs, LocalVector<uint32_t> &r_shadow_slots, uint32_t &r_shadowed);

public:
	const LumenCardUpdateContext &get_indirect_update_context() const { return indirect_update_context; }
	bool combine_lighting(RID p_card_count, RID p_card_tiles, RID p_card_args, const LumenScene &p_scene, const LumenSurfaceCache &p_cache, RID p_indirect_tex, uint32_t p_frame_index);
	bool render(const IndirectLightingInputs &p_inputs, LumenScene &p_scene, const LumenSurfaceCache &p_cache, bool p_radiosity_enabled, bool p_indirect_history_valid);
	~LumenSceneLighting();
};

} // namespace RendererSceneRenderImplementation
