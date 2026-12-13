/**************************************************************************/
/*  volumetric_cloud_pass.h                                               */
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
#include "servers/rendering/renderer_rd/yutrel/environment_settings.h"
#include "servers/rendering/renderer_rd/yutrel/gpu_types.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"

namespace yutrel {

struct AtmosphereSunLight;
class SkyAtmospherePass;

// Matches VolumetricCloudParams in volumetric_cloud_common.slang.
struct VolumetricCloudParamsGPU {
	float layer[4];
	float shape[4];
	float scales[4];
	float albedo[4];
	float scattering[4];
	float phase[4];
	float wind[4];
	float camera[4];
};
static_assert(sizeof(VolumetricCloudParamsGPU) == 128);

// Shared by the shadow map, screen mask and both froxel lighting variants.
struct CloudShadowProjection {
	float footprint[4] = {}; // Snapped center XZ (m), inverse width, strength.
	float slope_layer[4] = {}; // Sun XZ/Y, layer bottom (world m), inverse thickness.
};
static_assert(sizeof(CloudShadowProjection) == 32);

class VolumetricCloudPass {
	static constexpr uint32_t SHADOW_SIZE = 512;

	ComputePipeline noise_bake;
	ComputePipeline shadow;
	ComputePipeline shadow_apply;
	ComputePipeline trace;
	ComputePipeline reproject;
	ComputePipeline to_cube;
	ShaderProgram composite;
	PipelineCacheRD composite_pipeline;

	MultiUmaBuffer<1, 8> params_buffer{ "Yutrel Volumetric Cloud Params UBO" };
	RID active_params_buffer;
	RID base_noise;
	RID detail_noise;
	RID procedural_weather;
	RID linear_repeat;
	RID weather_map; // Borrowed custom texture or procedural_weather.
	RID shadow_map;
	CloudShadowProjection shadow_projection;
	const SkyAtmospherePass *atmosphere = nullptr;
	uint64_t noise_version = 0;
	uint64_t ibl_bake_hash = 0;
	uint64_t history_hash = 0;
	float sky_rotation = 0.0f;

	bool _prepare_shaders();
	bool _ensure_noise();
	void _render_shadow();
	LocalVector<RD::Uniform> _cloud_uniforms(bool p_lighting) const;

public:
	struct History {
		Size2i size;
		bool quarter = false;
		bool temporal = false;
		uint32_t ping = 0;
		uint64_t hash = 0;
		bool valid = false;
		RID traced;
		RID hit_distance;
		RID color[2];
		RID depth[2];

		~History() { clear(); }
		void clear();
		bool ensure(Size2i p_size, bool p_quarter, bool p_temporal);
	};

	~VolumetricCloudPass();

	bool prepare(const EnvironmentSettings &p_env, const AtmosphereSunLight &p_sun, const FrameData &p_frame, const SkyAtmospherePass &p_atmosphere, bool p_render_shadows);
	bool has_shadow() const { return shadow_projection.footprint[3] > 0.0f; }
	RID get_shadow_map() const { return shadow_map; }
	const CloudShadowProjection &get_shadow_projection() const { return shadow_projection; }
	void apply_shadow_mask(const SceneTextures &p_targets, RID p_frame_buffer, bool p_has_existing_shadow) const;
	void render(const SceneTextures &p_targets, RID p_frame_buffer, const FrameData &p_frame, const VolumetricCloudSettings &p_settings, RID p_blue_noise, History &r_history, bool p_reset_history);

	uint64_t get_ibl_bake_hash() const { return ibl_bake_hash; }
	bool capture_to_cubemap(const LocalVector<RID> &p_cube_faces, uint32_t p_size) const;
};

} // namespace yutrel
