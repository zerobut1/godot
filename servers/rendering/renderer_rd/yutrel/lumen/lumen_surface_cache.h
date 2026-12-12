/**************************************************************************/
/*  lumen_surface_cache.h                                               */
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

#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_offscreen_capture.h"

namespace RendererSceneRenderImplementation {

class LumenScene;
struct IndirectLightingInputs;

class LumenSurfaceCache {
public:
	enum Layer { ALBEDO, NORMAL, EMISSIVE, DEPTH, LAYER_COUNT };

private:
	struct CardCopyRect {
		int32_t src[2], dst[2], size[2];
		uint32_t dilate = 0;
		uint32_t has_history = 0;
	};
	static_assert(sizeof(CardCopyRect) == 32);
	static_assert(offsetof(CardCopyRect, dilate) == 24);

	struct ResampleRect {
		int32_t dst[2], size[2];
		float uv[4];
		uint32_t card, flip;
		uint32_t padding[2];
	};
	static_assert(sizeof(ResampleRect) == 48);
	static_assert(offsetof(ResampleRect, uv) == 16);
	static_assert(offsetof(ResampleRect, card) == 32);
	struct Atlas {
		RID layers[LAYER_COUNT];
		RID framebuffer;
		RID depth_framebuffer;
		void clear();
		bool create(int p_size, bool p_physical, bool p_compressed = false);
		~Atlas() { clear(); }
	};

	Atlas physical, staging;
	RID direct_lighting, indirect_lighting, final_lighting, tile_history, radiosity_num_frames;
	RID capture_direct, capture_indirect, capture_history, capture_radiosity_frames;
	bool r8_frames = false;
	uint64_t lighting_generation = 0;
	bool packed_lighting = false;
	ComputePipeline history_resample, lighting_copy;
	bool create_lighting();
	void free_lighting();
	bool resample_lighting(const LocalVector<ResampleRect> &p_rects, const LumenScene &p_scene);
	bool copy_lighting(const LocalVector<CardCopyRect> &p_rects, float p_boost);
	int atlas_size = 0;
	bool compress_requested = false;
	bool compressed = false;
	RID temp_compressed;
	YutrelOffscreenCaptureBatch batch;
	YutrelShaderProgram copy_shader, depth_copy_shader, resample_shader;
	PipelineCacheRD copy_pipeline, depth_copy_pipeline, resample_pipeline;
	ComputePipeline compress_shader;
	DynamicStorageBuffer rect_buffer, resample_buffer, lighting_resample_buffer, resample_tile_buffer;

	bool copy_material(uint32_t p_count);
	bool compress_material(const LocalVector<CardCopyRect> &p_rects, bool p_clear);
	bool resample_cards(const LocalVector<ResampleRect> &p_rects, const LumenScene &p_scene);
	bool capture_pages(const IndirectLightingInputs &p_inputs, LumenScene &r_scene);

public:
	~LumenSurfaceCache();
	uint64_t get_lighting_generation() const { return lighting_generation; }
	bool clear_indirect_history() const;
	RID get_radiosity_num_frames() const { return radiosity_num_frames; }
	RID get_indirect_lighting() const { return indirect_lighting; }
	RID get_direct_lighting() const { return direct_lighting; }
	RID get_final_lighting() const { return final_lighting; }
	RID get_tile_shadow_history() const { return tile_history; }
	bool uses_packed_lighting() const { return packed_lighting; }
	bool uses_r8_frames() const { return r8_frames; }
	bool update_and_capture(const IndirectLightingInputs &p_inputs, LumenScene &r_scene);
	RID get_atlas(Layer p_layer) const { return physical.layers[p_layer]; }
	RID get_lookup_uniform_set(RID p_shader, const LumenScene &p_scene, RID p_lighting_atlas, uint32_t p_set = 2) const;
	RID get_read_uniform_set(RID p_shader, const LumenScene &p_scene, uint32_t p_set = 2) const;
};

} // namespace RendererSceneRenderImplementation
