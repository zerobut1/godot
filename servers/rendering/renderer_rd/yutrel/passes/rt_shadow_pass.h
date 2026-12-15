/**************************************************************************/
/*  rt_shadow_pass.h                                                      */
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

#include "rt_geometry_history_pass.h"

#include "servers/rendering/renderer_rd/yutrel/environment_settings.h"
#include "servers/rendering/renderer_rd/yutrel/gpu_types.h"
#include "servers/rendering/renderer_rd/yutrel/ray_tracing_scene.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"

namespace yutrel {

struct DirectionalLightItem;

class RTShadowPass {
	ComputePipeline trace, temporal, denoise, upsample;

	struct LightHistory {
		RID visibility[2];
		float direction[4] = {};
		float fade_start = 0.0f;
		float max_distance = 0.0f;
		int samples = 0;
		uint32_t frame_index = 0;
		uint64_t shader_version = 0;
		uint64_t last_scene_hash = 0;
		bool rendered = false;
#ifdef TOOLS_ENABLED
		uint32_t converged_frames = 0;
#endif
		void clear();
	};

public:
	static constexpr uint32_t RT_SAMPLED_IMAGES = 5; // Geometric surface, STBN and G-buffers B/C/D.

	struct History {
		HashMap<RID, LightHistory> lights;
		RID raw_shadow, tile_minmax, tile_visibility, filtered_shadow;
		Size2i full_size;
		bool half_resolution = true;
		uint32_t slot = 0;
		bool has_history = false;

		bool ensure_size(Size2i p_full_size, const RTGeometryHistoryPass::View &p_geo, bool p_soft);
		void finish_frame();
		void invalidate();
		void clear();
		~History() { clear(); }
	};

	bool render(History &r_history, const RTGeometryHistoryPass::View &p_geo, const DirectionalLightItem &p_light, const SceneTextures &p_targets,
			RID p_frame_buffer, const FrameData &p_frame, const EnvironmentSettings &p_environment,
			RID p_blue_noise, RayTracingScene &p_scene, double p_time_step);
};

} // namespace yutrel
