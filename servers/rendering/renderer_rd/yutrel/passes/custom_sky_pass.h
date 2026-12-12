/**************************************************************************/
/*  custom_sky_pass.h                                                     */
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

#include "core/templates/local_vector.h"
#include "servers/rendering/renderer_rd/pipeline_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/gpu_types.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_custom_material.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_environment_settings.h"

namespace RendererSceneRenderImplementation {

struct AtmosphereSunLight;

// Must match CustomSkyUniforms in yutrel_custom_material.cpp (64 bytes, 4 x float4).
struct CustomSkyGPUParams {
	float sun_dir_cos_half[4] = {};
	float sun_color_intensity[4] = {};
	float camera_pos_time[4] = {};
	uint32_t frame_index = 0;
	uint32_t has_sun = 0;
	uint32_t pad[2] = {};
};
static_assert(sizeof(CustomSkyGPUParams) == 64);

class CustomSkyPass {
	struct CachedMaterialBuffer {
		DynamicStorageBuffer buffer;
		uint64_t revision = 0;
		uint64_t shader_version = 0;
		uint64_t tex_gen = 0;
		uint64_t arr_gen = 0;
		uint64_t t3d_gen = 0;
	};

	struct SkyScreenPipelines {
		uint64_t version = 0;
		PipelineCacheRD pipeline;
		PipelineCacheRD velocity_only;
	};

	YutrelCustomProgramCache programs;
	HashMap<RID, CachedMaterialBuffer *> material_buffers;
	HashMap<RID, SkyScreenPipelines *> screen_pipelines;
	RID params_buffer;

	YutrelCustomProgram *prepared_ibl_program = nullptr;
	YutrelCustomProgram *prepared_screen_program = nullptr;
	RID prepared_shader_rid;
	uint64_t prepared_shader_version = 0;
	RID prepared_param_buffer;
	uint64_t ibl_bake_hash = 0;
	bool ready = false;

	bool _ensure_params_buffer();
	bool _pack_material_params(RID p_material_rid, const YutrelMaterialBridge::Material &p_material, YutrelMaterialBridge &p_bridge, RID &r_param_buffer);
	SkyScreenPipelines *_get_screen_pipelines(RID p_shader_rid, uint64_t p_shader_version, RID p_rd_shader);

public:
	~CustomSkyPass();

	void begin_frame();
	bool prepare(const YutrelEnvironmentSettings &p_env, const AtmosphereSunLight &p_sun, const FrameData &p_frame,
			YutrelMaterialBridge &p_bridge, bool p_need_screen = true);
	bool is_ready() const { return ready; }
	uint64_t get_ibl_bake_hash() const { return ibl_bake_hash; }
	bool bake_to_cubemap(const LocalVector<RID> &p_cube_faces, uint32_t p_size, YutrelMaterialBridge &p_bridge) const;
	void render_sky(const SceneTextures &p_targets, RID p_frame_buffer, bool p_draw_color, YutrelMaterialBridge &p_bridge);
};

} // namespace RendererSceneRenderImplementation
