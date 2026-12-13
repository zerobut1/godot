/**************************************************************************/
/*  rt_reflection_pass.h                                                  */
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

#include "ibl_pass.h"
#include "rt_geometry_history_pass.h"

#include "servers/rendering/multi_uma_buffer.h"
#include "servers/rendering/renderer_rd/yutrel/gpu_types.h"
#include "servers/rendering/renderer_rd/yutrel/light_snapshot.h"
#include "servers/rendering/renderer_rd/yutrel/ray_tracing_scene.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"
#include "servers/rendering/renderer_rd/yutrel/world_gi.h"

namespace yutrel {

class RTReflectionPass {
	ComputePipeline classify;
	ComputePipeline trace;
	ComputePipeline temporal;
	ComputePipeline reproject;
	ComputePipeline prefilter;
	ComputePipeline upsample;
	RID fallback_reflection;
	RID dummy_surface, dummy_velocity;

public:
	// Trace samples G-buffer B/C/D, depth, the quad offset, DFG, two sky maps and the world GI textures.
	static constexpr uint32_t RT_SAMPLED_IMAGES = 8 + WorldGIBindings::TEXTURE_COUNT;

	struct History {
		RID quad_offset, raw_reflection, reprojected, variance, average, filtered;
		RID history[2], guide[2], stats[2];
		RID full_reflection[2], mirror_guide[2];
		MultiUmaBuffer<1, 4> prev_frame_buffer{ "Yutrel RT Reflection PrevFrame UBO" };
		RID ray_list, indirect_buffer, mirror_flags;
		FrameData prev_frame;
		bool has_history = false;
		uint32_t frame_index = 0;
		uint32_t history_slot = 0;
		Size2i full_size, work_size;
		uint64_t shader_version = 0;
		uint64_t lighting_layout_hash = 0;
		float last_sky_brightness = 0.0f;
		float last_dir_brightness = 0.0f;
		float last_max_roughness = 0;
		int last_samples = 0;
		bool last_half_resolution = true;
		bool last_bypass_denoiser = false;
		uint64_t last_scene_hash = 0;
#ifdef TOOLS_ENABLED
		uint64_t last_lighting_hash = 0;
		uint32_t converged_frames = 0;
#endif

		RID get_output() const { return last_bypass_denoiser ? raw_reflection : (last_half_resolution ? full_reflection[history_slot] : history[history_slot]); }
		bool ensure_size(Size2i p_full_size, Size2i p_work_size, bool p_half_res);
		void clear();
		~History() { clear(); }
	};

	~RTReflectionPass();
	RID get_fallback_reflection();
	bool render(History &r_history, const RTGeometryHistoryPass::View *p_half_geo, const SceneTextures &p_targets, RID p_frame_buffer, const FrameData &p_frame,
			const EnvironmentSettings &p_environment, const LightSnapshot &p_lights, RID p_dfg_lut, const IBLPass &p_ibl,
			const SkyParams &p_sky, const WorldGIBindings &p_world_gi, RayTracingScene &p_scene, double p_time_step,
			bool p_bypass_denoiser = false);
};

} // namespace yutrel
