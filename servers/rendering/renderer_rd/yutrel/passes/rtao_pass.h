/**************************************************************************/
/*  rtao_pass.h                                                          */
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

#include "rt_geometry_pass.h"

#include "servers/rendering/renderer_rd/yutrel/gpu_types.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_environment_settings.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_rt_scene.h"

namespace RendererSceneRenderImplementation {

class RTAOPass {
	ComputePipeline trace;
	ComputePipeline temporal;
	ComputePipeline denoise;
	ComputePipeline upsample;
	RID fallback_ao;

public:
	struct History {
		RID ao_texture, raw_ao, denoise_temp, filtered_ao;
		RID history[2];
		bool has_history = false;
		uint32_t frame_index = 0;
		uint32_t history_slot = 0;
		Size2i full_size, work_size;
		uint64_t shader_version = 0;
		float last_radius = 0;
		int last_samples = 0;
		bool last_half_resolution = true;
#ifdef TOOLS_ENABLED
		uint32_t converged_frames = 0;
		uint64_t last_scene_hash = 0;
		float last_intensity = 0;
#endif

		bool ensure_size(Size2i p_full_size, Size2i p_work_size);
		void clear();
		~History() { clear(); }
	};

	~RTAOPass();
	RID get_fallback_ao();
	bool render(History &r_history, const RTGeometryPass::View &p_geo, const SceneTextures &p_targets, RID p_frame_buffer, const FrameData &p_frame,
			const YutrelEnvironmentSettings &p_environment, YutrelRayTracingScene &p_scene, double p_time_step);
};

} // namespace RendererSceneRenderImplementation
