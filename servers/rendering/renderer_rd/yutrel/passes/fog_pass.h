/**************************************************************************/
/*  fog_pass.h                                                            */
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
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"

namespace RendererSceneRenderImplementation {


// Bitmask flags matching FOG_FLAG_* in fog_common.slang.
enum FogUniformFlags : uint32_t {
	FOG_FLAG_ENABLED = 1u << 0,
	FOG_FLAG_AFFECTS_SKY = 1u << 1,
	FOG_FLAG_VOLUMETRIC_ENABLED = 1u << 2,
	FOG_FLAG_COLORED_TRANSMITTANCE = 1u << 3,
	FOG_FLAG_AP_ENABLED = 1u << 4,
	FOG_FLAG_HAS_SUN = 1u << 5,
	FOG_FLAG_HAS_HEIGHTMAP = 1u << 6,
	FOG_FLAG_TEMPORAL_VALID = 1u << 7,
	FOG_FLAG_HAS_LIGHT_FUNCTION = 1u << 8,
	FOG_FLAG_HAS_LOCAL_LIGHTS = 1u << 9,
	FOG_FLAG_HAS_LUMEN_TV = 1u << 10,
	FOG_FLAG_HAS_DDGI = 1u << 11,
	FOG_FLAG_HAS_IBL = 1u << 12,
	FOG_FLAG_HAS_RT_SHADOWS = 1u << 13,
	FOG_FLAG_HAS_CSM = 1u << 14,
	FOG_FLAG_HAS_HZB = 1u << 15,
};

// Must match FogUniforms in fog_common.slang (512 bytes, 32 x 16B).
struct alignas(16) FogUniformsGPU {
	float unjittered_inv_view_projection[4][4] = {};
	float prev_unjittered_view_projection[4][4] = {};
	float depth_params[4] = {};
	float prev_camera_forward[4] = {};
	float prev_camera_position[4] = {};

	float layer0[4] = {};
	float layer1[4] = {};
	float inscattering_color[4] = {};
	float directional_inscattering[4] = {};
	float sun_dir_and_dir_start[4] = {};
	float sun_radiance_and_sky[4] = {};

	uint32_t grid_size_flags[4] = {};
	float inv_grid_size_dist_scale[4] = {};
	float froxel_depth_params[4] = {};
	float prev_froxel_depth_params[4] = {};
	float volumetric_albedo_ext[4] = {};
	float volumetric_absorption_g[4] = {};
	float volumetric_emissive_hist[4] = {};
	float volumetric_intensities[4] = {};
	float noise_params[4] = {};
	float noise_and_sky_rot[4] = {};
	float heightmap_bounds[4] = {};
	float heightmap_params[4] = {};
	float ap_depth_params[4] = {};
	uint32_t counts_and_ids[4] = {};
	uint32_t hzb_params[4] = {}; // xy = HZB size, z = mip count, w = require full-depth medium for forward draws
};
static_assert(sizeof(FogUniformsGPU) == 512);

class FogPass {
	YutrelShaderProgram composite_shader;
	PipelineCacheRD composite_pipeline;

	YutrelShaderProgram dual_src_shader;
	PipelineCacheRD dual_src_pipeline;

	RID uniforms_buffer;
	RID dummy_inscatter_3d;
	RID dummy_transmittance_3d;
	RID dummy_ap_3d;
	RID linear_clamp_sampler;

	RID active_inscatter_3d;
	RID active_transmittance_3d;
	RID active_ap_3d;
	bool active_colored_transmittance = false;
	bool is_disabled_state = false;

	bool _initialize_resources();
	bool _prepare_shaders();

public:
	static constexpr uint32_t INLINE_SAMPLED_IMAGES = 3; // inscatter_3d, transmittance_3d, ap_volume at set 0 bindings 28..30.

	~FogPass();

	bool ensure_resources();
	void update_disabled();
	void update_uniforms(const FogUniformsGPU &p_uniforms, RID p_inscatter_3d, RID p_transmittance_3d, RID p_ap_3d, bool p_colored_transmittance);

	void render(const SceneTextures &p_targets, RID p_frame_buffer);

	// Appends fog bindings at set 0 bindings 27..30 for TransparentPass & ForwardPass.
	void append_inline_uniforms(LocalVector<RD::Uniform> &r_uniforms) const;

	RID get_uniforms_buffer() const { return uniforms_buffer; }
	RID get_linear_clamp_sampler() const { return linear_clamp_sampler; }
	RID get_dummy_inscatter_3d() const { return dummy_inscatter_3d; }
	RID get_dummy_transmittance_3d() const { return dummy_transmittance_3d; }
};

} // namespace RendererSceneRenderImplementation
