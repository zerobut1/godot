/**************************************************************************/
/*  volumetric_cloud_pass.cpp                                             */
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

#include "volumetric_cloud_pass.h"

#include "directional_light_pass.h"
#include "sky_atmosphere_pass.h"

#include "core/templates/hashfuncs.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/rendering_server_globals.h"
#include "servers/rendering/storage/utilities.h"

#include <cmath>

namespace yutrel {

namespace {

using Uniform = RD::Uniform;

struct ViewParams {
	uint32_t size[2];
	uint32_t trace_size[2];
	uint32_t scale;
	uint32_t noise_frame;
	float history_weight;
	uint32_t padding;
};
static_assert(sizeof(ViewParams) == 32);

struct MaskParams {
	CloudShadowProjection projection;
	uint32_t size[2];
	uint32_t has_existing_shadow;
	uint32_t padding;
};
static_assert(sizeof(MaskParams) == 48);

struct CubeParams {
	uint32_t face;
	uint32_t size;
	float sin_rot;
	float cos_rot;
};
static_assert(sizeof(CubeParams) == 16);

RID create_cloud_texture(RD::DataFormat p_format, Size2i p_size, const char *p_name, uint32_t p_depth = 1, bool p_clearable = false) {
	RD *rd = RD::get_singleton();
	RD::TextureFormat fmt;
	fmt.width = p_size.x;
	fmt.height = p_size.y;
	fmt.depth = p_depth;
	fmt.texture_type = p_depth == 1 ? RD::TEXTURE_TYPE_2D : RD::TEXTURE_TYPE_3D;
	fmt.format = p_format;
	fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
	if (p_clearable) {
		fmt.usage_bits |= RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
	}
	const RID texture = rd->texture_create(fmt, {});
	if (texture.is_valid()) {
		rd->set_resource_name(texture, p_name);
	}
	return texture;
}

// Use a separate RD list at every producer/consumer boundary, including individual cube faces.
void dispatch_cloud(RID p_pipeline, VectorView<Uniform> p_uniforms, Size2i p_size, const void *p_push, uint32_t p_bytes, uint32_t p_depth = 1) {
	RD *rd = RD::get_singleton();
	const RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, p_pipeline);
	rd->compute_list_push_descriptors(list, p_uniforms, 0);
	if (p_bytes > 0) {
		rd->compute_list_set_push_constant(list, p_push, p_bytes);
	}
	rd->compute_list_dispatch_threads(list, p_size.x, p_size.y, p_depth);
	rd->compute_list_end();
}

} // namespace

void VolumetricCloudPass::History::clear() {
	if (RD *rd = RD::get_singleton()) {
		for (RID *rid : { &traced, &hit_distance, &color[0], &color[1], &depth[0], &depth[1] }) {
			if (rid->is_valid()) {
				rd->free_rid(*rid);
				*rid = RID();
			}
		}
	}
	size = Size2i();
	valid = false;
	ping = 0;
	hash = 0;
}

bool VolumetricCloudPass::History::ensure(Size2i p_size, bool p_quarter, bool p_temporal) {
	if (size == p_size && quarter == p_quarter && temporal == p_temporal) {
		return true;
	}
	clear();
	const Size2i trace_size = p_quarter ? (p_size + Size2i(1, 1)) / 2 : p_size;
	traced = create_cloud_texture(RD::DATA_FORMAT_R16G16B16A16_SFLOAT, trace_size, "Yutrel Cloud Trace");
	hit_distance = create_cloud_texture(RD::DATA_FORMAT_R32_SFLOAT, trace_size, "Yutrel Cloud Mean Hit Distance");
	ERR_FAIL_COND_V(traced.is_null() || hit_distance.is_null(), false);
	RD *rd = RD::get_singleton();
	for (int i = 0; i < 2; i++) {
		color[i] = create_cloud_texture(RD::DATA_FORMAT_R16G16B16A16_SFLOAT, p_size, "Yutrel Cloud History", 1, true);
		depth[i] = create_cloud_texture(RD::DATA_FORMAT_R32_SFLOAT, p_size, "Yutrel Cloud Opaque Depth History", 1, true);
		// Both slots are bound from frame one. Initialize even when blending is disabled.
		ERR_FAIL_COND_V(color[i].is_null() || depth[i].is_null(), false);
		ERR_FAIL_COND_V(rd->texture_clear(color[i], Color(0, 0, 0, 1), 0, 1, 0, 1) != OK, false);
		ERR_FAIL_COND_V(rd->texture_clear(depth[i], Color(0, 0, 0, 0), 0, 1, 0, 1) != OK, false);
	}
	size = p_size;
	quarter = p_quarter;
	temporal = p_temporal;
	return true;
}

VolumetricCloudPass::~VolumetricCloudPass() {
	params_buffer.uninit();
	if (RD *rd = RD::get_singleton()) {
		for (const RID rid : { base_noise, detail_noise, procedural_weather, linear_repeat, shadow_map }) {
			if (rid.is_valid()) {
				rd->free_rid(rid);
			}
		}
	}
}

bool VolumetricCloudPass::_prepare_shaders() {
	const bool noise_ready = noise_bake.prepare("sky_clouds/volumetric_cloud_noise_bake.slang", nullptr, 0);
	const bool shadow_ready = shadow.prepare("sky_clouds/volumetric_cloud_shadow.slang", nullptr, 0);
	const bool mask_ready = shadow_apply.prepare("sky_clouds/volumetric_cloud_shadow_apply.slang", nullptr, 0);
	const bool trace_ready = trace.prepare("sky_clouds/volumetric_cloud_render.slang", nullptr, 0);
	const bool reproject_ready = reproject.prepare("sky_clouds/volumetric_cloud_reproject.slang", nullptr, 0);
	const bool cube_ready = to_cube.prepare("sky_clouds/volumetric_cloud_to_cube.slang", nullptr, 0);
	if (refresh_shader(composite, "sky_clouds/volumetric_cloud_composite.slang", false, {}, 0)) {
		RD::PipelineColorBlendState blend;
		RD::PipelineColorBlendState::Attachment att;
		att.enable_blend = true;
		att.src_color_blend_factor = RD::BLEND_FACTOR_ONE;
		att.dst_color_blend_factor = RD::BLEND_FACTOR_SRC_ALPHA;
		att.color_blend_op = RD::BLEND_OP_ADD;
		att.write_a = false;
		blend.attachments.push_back(att);
		composite_pipeline.setup(composite.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, blend);
	}
	return noise_ready && shadow_ready && mask_ready && trace_ready && reproject_ready && cube_ready && composite.get_shader().is_valid();
}

bool VolumetricCloudPass::_ensure_noise() {
	RD *rd = RD::get_singleton();
	if (linear_repeat.is_null()) {
		RD::SamplerState state;
		state.min_filter = RD::SAMPLER_FILTER_LINEAR;
		state.mag_filter = RD::SAMPLER_FILTER_LINEAR;
		state.repeat_u = RD::SAMPLER_REPEAT_MODE_REPEAT;
		state.repeat_v = RD::SAMPLER_REPEAT_MODE_REPEAT;
		state.repeat_w = RD::SAMPLER_REPEAT_MODE_REPEAT;
		linear_repeat = rd->sampler_create(state);
		ERR_FAIL_COND_V(linear_repeat.is_null(), false);
		rd->set_resource_name(linear_repeat, "Yutrel Cloud Linear Repeat");
	}
	if (base_noise.is_valid() && detail_noise.is_valid() && procedural_weather.is_valid() && noise_version == noise_bake.shader.get_version()) {
		return true;
	}

	RENDER_TIMESTAMP("Yutrel Volumetric Cloud Noise");
	const ScopedGpuLabel label("Yutrel Volumetric Cloud Noise");
	// One workgroup lattice supplies both volumes. The first four Z slices
	// also fill the four quadrants of the procedural weather map.
	constexpr int BASE_SIZE = 128;
	constexpr int DETAIL_SIZE = BASE_SIZE / 2;
	constexpr int WEATHER_SIZE = BASE_SIZE * 2;
	if (base_noise.is_null()) {
		base_noise = create_cloud_texture(RD::DATA_FORMAT_R8G8B8A8_UNORM, Size2i(BASE_SIZE, BASE_SIZE), "Yutrel Cloud Perlin-Worley", BASE_SIZE);
	}
	if (detail_noise.is_null()) {
		detail_noise = create_cloud_texture(RD::DATA_FORMAT_R8G8B8A8_UNORM, Size2i(DETAIL_SIZE, DETAIL_SIZE), "Yutrel Cloud Erosion", DETAIL_SIZE);
	}
	if (procedural_weather.is_null()) {
		procedural_weather = create_cloud_texture(RD::DATA_FORMAT_R8G8B8A8_UNORM, Size2i(WEATHER_SIZE, WEATHER_SIZE), "Yutrel Cloud Weather");
	}
	ERR_FAIL_COND_V(base_noise.is_null() || detail_noise.is_null() || procedural_weather.is_null(), false);
	const Uniform uniforms[] = {
		Uniform(RD::UNIFORM_TYPE_IMAGE, 0, base_noise),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 1, detail_noise),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 2, procedural_weather),
	};
	dispatch_cloud(noise_bake.pipeline, uniforms, Size2i(BASE_SIZE, BASE_SIZE), nullptr, 0, BASE_SIZE);
	noise_version = noise_bake.shader.get_version();
	return true;
}

LocalVector<RD::Uniform> VolumetricCloudPass::_cloud_uniforms(bool p_lighting) const {
	LocalVector<Uniform> uniforms = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, active_params_buffer),
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, atmosphere->get_params_buffer()),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, base_noise),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, detail_noise),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, weather_map),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 5, linear_repeat),
	};
	if (p_lighting) {
		uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, atmosphere->get_transmittance_lut()));
		uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, atmosphere->get_multiscatter_lut()));
		uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 8, atmosphere->get_skyview_lut()));
		uniforms.push_back(Uniform(RD::UNIFORM_TYPE_SAMPLER, 9, atmosphere->get_linear_clamp_sampler()));
	}
	return uniforms;
}

bool VolumetricCloudPass::prepare(const EnvironmentSettings &p_env, const AtmosphereSunLight &p_sun, const FrameData &p_frame, const SkyAtmospherePass &p_atmosphere, bool p_render_shadows) {
	shadow_projection = {};
	ibl_bake_hash = 0;
	if (!p_atmosphere.is_ready() || !_prepare_shaders() || !_ensure_noise()) {
		return false;
	}
	atmosphere = &p_atmosphere;
	const VolumetricCloudSettings &c = p_env.clouds;
	RD *rd = RD::get_singleton();
	auto *textures = RendererRD::TextureStorage::get_singleton();
	weather_map = c.weather_map_rid.is_valid() ? textures->texture_get_rd_texture(c.weather_map_rid, false) : RID();
	const bool custom_weather = weather_map.is_valid() && rd->texture_is_valid(weather_map) && rd->texture_get_format(weather_map).texture_type == RD::TEXTURE_TYPE_2D;
	if (!custom_weather) {
		weather_map = procedural_weather;
	}

	VolumetricCloudParamsGPU params = {
		{ c.layer_bottom_km, c.layer_height_km, c.max_trace_distance_km, p_env.atmosphere.altitude_offset_km },
		{ c.coverage, c.type, c.density, c.erosion_strength },
		{ c.shape_scale, c.detail_scale, c.weather_scale_km, custom_weather ? 1.0f : 0.0f },
		{ c.linear_albedo.r, c.linear_albedo.g, c.linear_albedo.b, c.aerial_perspective_scale },
		{ c.multi_scattering_contribution, c.multi_scattering_occlusion, c.multi_scattering_eccentricity, c.powder_strength },
		{ c.phase_g1, c.phase_g2, c.phase_blend, c.ambient_intensity },
		{ c.wind_velocity.x, c.wind_velocity.y, c.ground_bounce_intensity, 0.0f },
		{},
	};
	// Hash the structural inputs before adding the view position or animation time.
	// Advection must not prevent temporal convergence in the main view.
	uint64_t structural_hash = hash_murmur3_buffer(&params, sizeof(params));
	structural_hash = hash_djb2_one_64(c.weather_map_rid.get_id(), structural_hash);
	structural_hash = hash_djb2_one_64(c.weather_map_revision, structural_hash);
	structural_hash = hash_djb2_one_64(noise_version, structural_hash);
	history_hash = hash_djb2_one_64(trace.shader.get_version(), structural_hash);
	history_hash = hash_djb2_one_64(reproject.shader.get_version(), history_hash);
	history_hash = hash_djb2_one_64(uint32_t(p_env.sky_mode), history_hash);

	sky_rotation = (p_env.sky_mode == SkyMode::ATMOSPHERE || p_env.sky_mode == SkyMode::CUSTOM_SHADER) ? 0.0f : p_env.sky_rotation_radians;
	// The atmosphere hash includes sun direction, illuminance, medium and quantized altitude.
	uint64_t cube_hash = hash_djb2_one_64(atmosphere->get_ibl_bake_hash(), structural_hash);
	cube_hash = hash_djb2_one_64(to_cube.shader.get_version(), cube_hash);
	cube_hash = hash_djb2_one_64(hash_murmur3_buffer(&sky_rotation, sizeof(sky_rotation)), cube_hash);
	// Share the exact advection phase with the visible clouds. A stationary
	// layer has no time dependency and retains the baked IBL indefinitely.
	params.wind[3] = c.wind_velocity.length_squared() > 0.0f ? p_frame.time : 0.0f;
	ibl_bake_hash = hash_djb2_one_64(hash_murmur3_buffer(&params.wind[3], sizeof(float)), cube_hash);
	params.camera[0] = p_frame.camera_position[0];
	params.camera[1] = p_frame.camera_position[1];
	params.camera[2] = p_frame.camera_position[2];
	if (params_buffer.get_size(0) == 0) {
		params_buffer.set_uniform_size(0, sizeof(params));
	}
	params_buffer.prepare_for_upload();
	params_buffer.upload(0, &params, sizeof(params));
	active_params_buffer = params_buffer._get(0);
	ERR_FAIL_COND_V(active_params_buffer.is_null(), false);

	if (p_render_shadows && c.shadow_enabled && c.shadow_strength > 0.0f && p_sun.direction.y > 0.02f) {
		if (shadow_map.is_null()) {
			shadow_map = create_cloud_texture(RD::DATA_FORMAT_R16G16_SFLOAT, Size2i(SHADOW_SIZE, SHADOW_SIZE), "Yutrel Cloud Shadow Map");
			ERR_FAIL_COND_V(shadow_map.is_null(), false);
		}
		const float grazing_t = CLAMP((p_sun.direction.y - 0.03f) / 0.11f, 0.0f, 1.0f);
		const float grazing_fade = grazing_t * grazing_t * (3.0f - 2.0f * grazing_t);
		const float effective_strength = c.shadow_strength * grazing_fade;
		if (effective_strength > 1e-4f) {
			const float width_m = c.shadow_extent_km * 1000.0f;
			const float texel_m = width_m / float(SHADOW_SIZE);
			const float proj_sin_y = MAX(p_sun.direction.y, 0.12f);
			const float slope_x = p_sun.direction.x / proj_sin_y;
			const float slope_z = p_sun.direction.z / proj_sin_y;
			const float layer_bottom_m = (c.layer_bottom_km - p_env.atmosphere.altitude_offset_km) * 1000.0f;
			const float ref_y = MIN(0.0f, layer_bottom_m);
			const float cam_shift = MAX(0.0f, params.camera[1] - ref_y);
			const float anchor_x = params.camera[0] - cam_shift * slope_x;
			const float anchor_z = params.camera[2] - cam_shift * slope_z;
			shadow_projection.footprint[0] = std::round(anchor_x / texel_m) * texel_m;
			shadow_projection.footprint[1] = std::round(anchor_z / texel_m) * texel_m;
			shadow_projection.footprint[2] = 1.0f / width_m;
			shadow_projection.footprint[3] = effective_strength;
			shadow_projection.slope_layer[0] = slope_x;
			shadow_projection.slope_layer[1] = slope_z;
			shadow_projection.slope_layer[2] = layer_bottom_m;
			shadow_projection.slope_layer[3] = 0.001f / c.layer_height_km;
			_render_shadow();
		}
	}
	return true;
}

void VolumetricCloudPass::_render_shadow() {
	RENDER_TIMESTAMP("Yutrel Volumetric Cloud Shadow");
	const ScopedGpuLabel label("Yutrel Volumetric Cloud Shadow");
	LocalVector<Uniform> uniforms = _cloud_uniforms(false);
	uniforms.push_back(Uniform(RD::UNIFORM_TYPE_IMAGE, 6, shadow_map));
	dispatch_cloud(shadow.pipeline, uniforms, Size2i(SHADOW_SIZE, SHADOW_SIZE), &shadow_projection, sizeof(shadow_projection));
}

void VolumetricCloudPass::apply_shadow_mask(const SceneTextures &p_targets, RID p_frame_buffer, bool p_has_existing_shadow) const {
	RENDER_TIMESTAMP("Yutrel Volumetric Cloud Shadow Mask");
	const ScopedGpuLabel label("Yutrel Volumetric Cloud Shadow Mask");
	const Uniform uniforms[] = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.scene_depth),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 2, p_targets.shadow_mask),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, shadow_map),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 4, atmosphere->get_linear_clamp_sampler()),
	};
	const Size2i size = p_targets.region.size;
	const MaskParams push = { shadow_projection, { uint32_t(size.x), uint32_t(size.y) }, p_has_existing_shadow ? 1u : 0u, 0 };
	dispatch_cloud(shadow_apply.pipeline, uniforms, size, &push, sizeof(push));
}

bool VolumetricCloudPass::capture_to_cubemap(const LocalVector<RID> &p_cube_faces, uint32_t p_size) const {
	ERR_FAIL_COND_V(p_cube_faces.size() < 6 || to_cube.pipeline.is_null() || active_params_buffer.is_null(), false);
	RENDER_TIMESTAMP("Yutrel Volumetric Cloud Cubemap");
	const ScopedGpuLabel label("Yutrel Volumetric Cloud Cubemap");
	LocalVector<Uniform> uniforms = _cloud_uniforms(true);
	uniforms.push_back(Uniform(RD::UNIFORM_TYPE_IMAGE, 10, p_cube_faces[0]));
	for (uint32_t face = 0; face < 6; face++) {
		uniforms[10].set_id(0, p_cube_faces[face]);
		const CubeParams push = { face, p_size, Math::sin(sky_rotation), Math::cos(sky_rotation) };
		dispatch_cloud(to_cube.pipeline, uniforms, Size2i(p_size, p_size), &push, sizeof(push));
	}
	return true;
}

void VolumetricCloudPass::render(const SceneTextures &p_targets, RID p_frame_buffer, const FrameData &p_frame, const VolumetricCloudSettings &p_settings, RID p_blue_noise, History &r_history, bool p_reset_history) {
	const Size2i size = p_targets.region.size;
	const bool quarter = p_settings.tracing_resolution == CloudTraceResolution::QUARTER;
	const bool temporal = p_settings.temporal_reprojection;
	ERR_FAIL_COND(p_blue_noise.is_null() || !r_history.ensure(size, quarter, temporal));
	const uint32_t scale = quarter ? 2 : 1;
	const Size2i trace_size = quarter ? (size + Size2i(1, 1)) / 2 : size;
	const bool reuse = temporal && !p_reset_history && p_frame.history_valid && r_history.valid && r_history.hash == history_hash;
	const ViewParams push = {
		{ uint32_t(size.x), uint32_t(size.y) },
		{ uint32_t(trace_size.x), uint32_t(trace_size.y) },
		scale,
		temporal ? p_frame.frame_index : 0u,
		reuse ? p_settings.temporal_blend_weight : 0.0f,
		0,
	};
	{
		RENDER_TIMESTAMP("Yutrel Volumetric Cloud Trace");
		const ScopedGpuLabel label("Yutrel Volumetric Cloud Trace");
		LocalVector<Uniform> uniforms = _cloud_uniforms(true);
		uniforms.push_back(Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 10, p_frame_buffer));
		uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 11, p_targets.scene_depth));
		uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 12, p_blue_noise));
		uniforms.push_back(Uniform(RD::UNIFORM_TYPE_IMAGE, 13, r_history.traced));
		uniforms.push_back(Uniform(RD::UNIFORM_TYPE_IMAGE, 14, r_history.hit_distance));
		dispatch_cloud(trace.pipeline, uniforms, trace_size, &push, sizeof(push));
	}
	const uint32_t prev = r_history.ping;
	const uint32_t curr = 1 - prev;
	{
		RENDER_TIMESTAMP("Yutrel Volumetric Cloud Reproject");
		const ScopedGpuLabel label("Yutrel Volumetric Cloud Reproject");
		const Uniform uniforms[] = {
			Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, active_params_buffer),
			Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, atmosphere->get_params_buffer()),
			Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 2, p_frame_buffer),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_targets.scene_depth),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, r_history.traced),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, r_history.hit_distance),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, r_history.color[prev]),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, r_history.depth[prev]),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 8, r_history.color[curr]),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 9, r_history.depth[curr]),
		};
		dispatch_cloud(reproject.pipeline, uniforms, size, &push, sizeof(push));
	}
	r_history.ping = curr;
	r_history.valid = temporal;
	r_history.hash = history_hash;

	// Scene color is not necessarily storage-capable. Fixed-function blending
	// evaluates L_cloud + T_cloud * L_scene and preserves the attachment alpha.
	RENDER_TIMESTAMP("Yutrel Volumetric Cloud Composite");
	const Uniform uniforms[] = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, r_history.color[curr]),
	};
	draw_fullscreen_push("Yutrel Volumetric Cloud Composite", Color(0.6, 0.8, 0.95), p_targets.region, p_targets.lighting_framebuffer, composite_pipeline, uniforms);
}

} // namespace yutrel
