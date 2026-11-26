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

#include "servers/rendering/renderer_rd/yutrel/yutrel_offscreen_capture.h"

namespace RendererSceneRenderImplementation {

class LumenScene;
struct IndirectLightingInputs;

class LumenSurfaceCache {
public:
	enum Layer { ALBEDO, NORMAL, EMISSIVE, DEPTH, LAYER_COUNT };

private:
	static constexpr int CAPTURE_SIZE = 1024;
	struct Atlas {
		RID layers[LAYER_COUNT];
		RID framebuffer;
		void clear();
		bool create(int p_size, bool p_physical);
		~Atlas() { clear(); }
	};

	Atlas physical, staging;
	int atlas_size = 0;
	uint64_t capture_frame = UINT64_MAX;
	uint32_t captures_this_frame = 0;
	uint32_t capture_cursor = 0;
	YutrelOffscreenCaptureBatch batch;
	YutrelShader copy_shader;
	PipelineCacheRD copy_pipeline;
	YutrelStorageBuffer rect_buffer;

	bool capture_pages(const IndirectLightingInputs &p_inputs, LumenScene &r_scene);

public:
	bool update_and_capture(const IndirectLightingInputs &p_inputs, LumenScene &r_scene);
	RID get_atlas(Layer p_layer) const { return physical.layers[p_layer]; }
};

} // namespace RendererSceneRenderImplementation
