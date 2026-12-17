/**************************************************************************/
/*  tonemap_pass.h                                                        */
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
#include "servers/rendering/renderer_rd/yutrel/environment_settings.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"

namespace yutrel {

class TonemapPass {
	ShaderProgram output_shader;
	PipelineCacheRD output_pipeline;
	ComputePipeline bake;
	MultiUmaBuffer<1, 8> uniform_buffer{ "Yutrel Output UBO" };
	RID black_fallback;

public:
	struct LutCache {
		RID texture;
		uint64_t hash = 0;
		void clear();
		~LutCache() { clear(); }
	};

	~TonemapPass();
	bool prepare();
	void render(const SceneTextures &p_targets, const EnvironmentSettings &p_environment, RID p_hdr, Rect2i p_hdr_region, uint32_t p_frame_index,
			LutCache *p_full_post = nullptr, RID p_exposure = RID(), RID p_bloom = RID(), RID p_lens_flare = RID(),
			RID p_alpha_source = RID(), Vector2 p_alpha_uv_offset = Vector2(), bool p_transparent_bg = false);
};

} // namespace yutrel
