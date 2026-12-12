/**************************************************************************/
/*  sky_atmosphere_pass.h                                                 */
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
#include "servers/rendering/multi_uma_buffer.h"
#include "servers/rendering/renderer_rd/pipeline_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/gpu_types.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_environment_settings.h"

namespace RendererSceneRenderImplementation {

struct AtmosphereSunLight;

// Must match SkyAtmosphereParams in sky_atmosphere_common.slang (240 bytes, 15 x float4).
struct SkyAtmosphereGPUParams {
	float rayleigh_scattering_density[4] = {};
	float mie_scattering_density[4] = {};
	float mie_extinction_phase[4] = {};
	float ozone_absorption_center[4] = {};
	float ozone_tent_and_planet[4] = {};
	float ground_albedo_altitude[4] = {};
	float sky_luminance_intensity[4] = {};
	float sun_direction_cos_half[4] = {};
	float sun_illuminance_disc[4] = {};
	float transmittance_size_inv[4] = {};
	float multiscatter_size_inv[4] = {};
	float skyview_size_inv[4] = {};
	float ap_size_inv[4] = {};
	float ap_depth_params[4] = {};
	float ap_control_params[4] = {};
};
static_assert(sizeof(SkyAtmosphereGPUParams) == 240);

class SkyAtmospherePass {
	static constexpr uint32_t TRANSMITTANCE_W = 256;
	static constexpr uint32_t TRANSMITTANCE_H = 64;
	static constexpr uint32_t MULTISCATTER_SIZE = 32;
	static constexpr uint32_t SKYVIEW_W = 192;
	static constexpr uint32_t SKYVIEW_H = 108;
	static constexpr uint32_t AP_VOLUME_W = 32;
	static constexpr uint32_t AP_VOLUME_H = 32;
	static constexpr uint32_t AP_VOLUME_D = 32;

	ComputePipeline transmittance_shader;
	ComputePipeline multiscatter_shader;
	ComputePipeline skyview_shader;
	ComputePipeline to_cube_shader;
	ComputePipeline ap_volume_shader;

	YutrelShaderProgram sky_shader;
	PipelineCacheRD sky_pipeline;
	PipelineCacheRD sky_velocity_only;

	YutrelShaderProgram ap_apply_shader;
	PipelineCacheRD ap_apply_pipeline;

	MultiUmaBuffer<1, 8> params_buffer{ "Yutrel SkyAtmosphere Params UBO" };
	RID active_params_buffer;
	RID transmittance_lut;
	RID multiscatter_lut;
	RID skyview_lut;
	RID ap_volume_lut;
	RID linear_clamp_sampler;
	RID skyview_sampler;

	uint64_t cached_medium_hash = 0;
	uint64_t cached_skyview_hash = 0;
	uint64_t cached_ap_hash = 0;
	uint64_t ibl_bake_hash = 0;
	bool medium_valid = false;
	bool skyview_valid = false;
	bool ap_valid = false;
	bool ready = false;

	bool _initialize_resources();
	bool _prepare_shaders();
	SkyAtmosphereGPUParams _build_params(const YutrelEnvironmentSettings &p_env, const AtmosphereSunLight &p_sun, float p_camera_altitude_km) const;
	uint64_t _hash_medium(const YutrelSkyAtmosphereSettings &p_atmo) const;
	uint64_t _hash_skyview(uint64_t p_medium_hash, const YutrelSkyAtmosphereSettings &p_atmo, const AtmosphereSunLight &p_sun, float p_quantized_altitude_km) const;
	uint64_t _hash_ap(uint64_t p_skyview_hash, const YutrelEnvironmentSettings &p_env, const FrameData &p_frame) const;

public:
	~SkyAtmospherePass();

	bool prepare(const YutrelEnvironmentSettings &p_environment, const AtmosphereSunLight &p_sun, RID p_frame_buffer, const FrameData &p_frame, bool p_update_aerial_perspective);
	bool is_ready() const { return ready; }
	uint64_t get_ibl_bake_hash() const { return ibl_bake_hash; }

	// Writes distant atmosphere sky (without sun disc) into mip 0 faces 0..5 of IBLPass::source.
	bool bake_to_cubemap(const LocalVector<RID> &p_cube_faces, uint32_t p_size) const;

	void render_sky(const SceneTextures &p_targets, RID p_frame_buffer, bool p_draw_color);
	void render_aerial_perspective(const SceneTextures &p_targets, RID p_frame_buffer);

	// Exposed for future HeightFog / VolumetricFog passes (Phase 2B-2).
	RID get_params_buffer() const { return active_params_buffer; }
	RID get_transmittance_lut() const { return transmittance_lut; }
	RID get_multiscatter_lut() const { return multiscatter_lut; }
	RID get_skyview_lut() const { return skyview_lut; }
	RID get_aerial_perspective_lut() const { return ap_volume_lut; }
	RID get_linear_clamp_sampler() const { return linear_clamp_sampler; }
	RID get_skyview_sampler() const { return skyview_sampler; }
};

} // namespace RendererSceneRenderImplementation
