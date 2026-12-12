/**************************************************************************/
/*  sky_atmosphere_pass.cpp                                               */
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

#include "sky_atmosphere_pass.h"

#include "core/templates/hashfuncs.h"
#include "servers/rendering/renderer_rd/framebuffer_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/gpu_types.h"
#include "servers/rendering/renderer_rd/yutrel/passes/directional_light_pass.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"

#include <cmath>
#include <cstring>

namespace RendererSceneRenderImplementation {

namespace {

using Uniform = RD::Uniform;

struct CubeBakePushConstants {
	uint32_t face;
	uint32_t size;
};
static_assert(sizeof(CubeBakePushConstants) == 8);

uint64_t hash_bytes_fnv(uint64_t p_seed, const void *p_data, size_t p_size) {
	const uint8_t *bytes = static_cast<const uint8_t *>(p_data);
	uint64_t hash = p_seed;
	for (size_t i = 0; i < p_size; i++) {
		hash ^= bytes[i];
		hash *= 1099511628211ULL;
	}
	return hash;
}

uint64_t hash_float_bits(uint64_t p_seed, float p_value) {
	float normalized = (p_value == 0.0f) ? 0.0f : p_value; // Canonicalize -0.0f.
	uint32_t bits = 0;
	memcpy(&bits, &normalized, sizeof(bits));
	return hash_djb2_one_64(bits, p_seed);
}

uint64_t hash_color_bits(uint64_t p_seed, const Color &p_color) {
	p_seed = hash_float_bits(p_seed, p_color.r);
	p_seed = hash_float_bits(p_seed, p_color.g);
	p_seed = hash_float_bits(p_seed, p_color.b);
	return p_seed;
}

} // namespace

SkyAtmospherePass::~SkyAtmospherePass() {
	params_buffer.uninit();
	RD *rd = RD::get_singleton();
	for (const RID rid : { transmittance_lut, multiscatter_lut, skyview_lut, ap_volume_lut, linear_clamp_sampler, skyview_sampler }) {
		if (rid.is_valid()) {
			rd->free_rid(rid);
		}
	}
}

bool SkyAtmospherePass::_initialize_resources() {
	RD *rd = RD::get_singleton();
	if (params_buffer.get_size(0) == 0) {
		params_buffer.set_uniform_size(0, sizeof(SkyAtmosphereGPUParams));
	}

	auto create_2d_lut = [&](RID &r_tex, uint32_t p_w, uint32_t p_h, const char *p_name) -> bool {
		if (r_tex.is_valid()) {
			return true;
		}
		RD::TextureFormat fmt;
		fmt.width = p_w;
		fmt.height = p_h;
		fmt.texture_type = RD::TEXTURE_TYPE_2D;
		fmt.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
		r_tex = rd->texture_create(fmt, {});
		ERR_FAIL_COND_V(r_tex.is_null(), false);
		rd->set_resource_name(r_tex, p_name);
		return true;
	};

	if (!create_2d_lut(transmittance_lut, TRANSMITTANCE_W, TRANSMITTANCE_H, "Yutrel SkyAtmosphere Transmittance LUT") ||
			!create_2d_lut(multiscatter_lut, MULTISCATTER_SIZE, MULTISCATTER_SIZE, "Yutrel SkyAtmosphere MultiScatter LUT") ||
			!create_2d_lut(skyview_lut, SKYVIEW_W, SKYVIEW_H, "Yutrel SkyAtmosphere SkyView LUT")) {
		return false;
	}

	if (ap_volume_lut.is_null()) {
		RD::TextureFormat fmt;
		fmt.width = AP_VOLUME_W;
		fmt.height = AP_VOLUME_H;
		fmt.depth = AP_VOLUME_D;
		fmt.texture_type = RD::TEXTURE_TYPE_3D;
		fmt.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
		ap_volume_lut = rd->texture_create(fmt, {});
		ERR_FAIL_COND_V(ap_volume_lut.is_null(), false);
		rd->set_resource_name(ap_volume_lut, "Yutrel SkyAtmosphere AerialPerspective Volume");
	}

	if (linear_clamp_sampler.is_null()) {
		RD::SamplerState state;
		state.mag_filter = RD::SAMPLER_FILTER_LINEAR;
		state.min_filter = RD::SAMPLER_FILTER_LINEAR;
		state.mip_filter = RD::SAMPLER_FILTER_LINEAR;
		state.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		state.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		state.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		linear_clamp_sampler = rd->sampler_create(state);
		ERR_FAIL_COND_V(linear_clamp_sampler.is_null(), false);
	}

	if (skyview_sampler.is_null()) {
		RD::SamplerState state;
		state.mag_filter = RD::SAMPLER_FILTER_LINEAR;
		state.min_filter = RD::SAMPLER_FILTER_LINEAR;
		state.mip_filter = RD::SAMPLER_FILTER_LINEAR;
		// Repeat in azimuth (U) to eliminate any vertical seam at +/-PI; clamp zenith (V).
		state.repeat_u = RD::SAMPLER_REPEAT_MODE_REPEAT;
		state.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		state.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		skyview_sampler = rd->sampler_create(state);
		ERR_FAIL_COND_V(skyview_sampler.is_null(), false);
	}

	return true;
}

bool SkyAtmospherePass::_prepare_shaders() {
	const bool t_ok = transmittance_shader.prepare("sky_atmosphere_transmittance.slang", nullptr, 0);
	const bool ms_ok = multiscatter_shader.prepare("sky_atmosphere_multiscatter.slang", nullptr, 0);
	const bool sv_ok = skyview_shader.prepare("sky_atmosphere_skyview.slang", nullptr, 0);
	const bool cube_ok = to_cube_shader.prepare("sky_atmosphere_to_cube.slang", nullptr, 0);
	const bool ap_vol_ok = ap_volume_shader.prepare("sky_atmosphere_aerial_volume.slang", nullptr, 0);

	if (refresh_shader(sky_shader, "sky_atmosphere_sky.slang", false, {}, 0)) {
		RD::PipelineDepthStencilState depth;
		depth.enable_depth_test = true;
		depth.enable_depth_write = false;
		depth.depth_compare_operator = RD::COMPARE_OP_EQUAL;
		auto blend = RD::PipelineColorBlendState::create_disabled(2);
		sky_pipeline.setup(sky_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, depth, blend);
		auto &color = blend.attachments.write[0];
		color.write_r = color.write_g = color.write_b = color.write_a = false;
		sky_velocity_only.setup(sky_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, depth, blend);
	}

	if (refresh_shader(ap_apply_shader, "sky_atmosphere_aerial_apply.slang", false, {}, 0)) {
		RD::PipelineColorBlendState blend;
		RD::PipelineColorBlendState::Attachment att;
		att.enable_blend = true;
		att.src_color_blend_factor = RD::BLEND_FACTOR_ONE;
		att.dst_color_blend_factor = RD::BLEND_FACTOR_SRC_ALPHA;
		att.color_blend_op = RD::BLEND_OP_ADD;
		att.write_a = false;
		blend.attachments.push_back(att);
		ap_apply_pipeline.setup(ap_apply_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, blend);
	}

	return t_ok && ms_ok && sv_ok && cube_ok && ap_vol_ok && sky_shader.get_shader().is_valid() && ap_apply_shader.get_shader().is_valid();
}

SkyAtmosphereGPUParams SkyAtmospherePass::_build_params(const YutrelEnvironmentSettings &p_env, const AtmosphereSunLight &p_sun, float p_camera_altitude_km) const {
	const YutrelSkyAtmosphereSettings &a = p_env.atmosphere;
	SkyAtmosphereGPUParams p;

	const float bottom_r = MAX(a.planet_radius_km, 100.0f);
	const float height_km = MAX(a.atmosphere_height_km, 1.0f);
	const float top_r = bottom_r + height_km;
	const float ray_h = MAX(a.rayleigh_scale_height_km, 0.05f);
	const float mie_h = MAX(a.mie_scale_height_km, 0.05f);
	const float ozo_w = MAX(a.ozone_tent_width_km, 0.1f);

	const float ray_r = MAX(a.linear_rayleigh_scattering.r, 0.0f) * MAX(a.rayleigh_scattering_scale, 0.0f);
	const float ray_g = MAX(a.linear_rayleigh_scattering.g, 0.0f) * MAX(a.rayleigh_scattering_scale, 0.0f);
	const float ray_b = MAX(a.linear_rayleigh_scattering.b, 0.0f) * MAX(a.rayleigh_scattering_scale, 0.0f);
	p.rayleigh_scattering_density[0] = ray_r;
	p.rayleigh_scattering_density[1] = ray_g;
	p.rayleigh_scattering_density[2] = ray_b;
	p.rayleigh_scattering_density[3] = -1.0f / ray_h;

	const float mie_sr = MAX(a.linear_mie_scattering.r, 0.0f) * MAX(a.mie_scattering_scale, 0.0f);
	const float mie_sg = MAX(a.linear_mie_scattering.g, 0.0f) * MAX(a.mie_scattering_scale, 0.0f);
	const float mie_sb = MAX(a.linear_mie_scattering.b, 0.0f) * MAX(a.mie_scattering_scale, 0.0f);
	const float mie_ar = MAX(a.linear_mie_absorption.r, 0.0f) * MAX(a.mie_absorption_scale, 0.0f);
	const float mie_ag = MAX(a.linear_mie_absorption.g, 0.0f) * MAX(a.mie_absorption_scale, 0.0f);
	const float mie_ab = MAX(a.linear_mie_absorption.b, 0.0f) * MAX(a.mie_absorption_scale, 0.0f);
	p.mie_scattering_density[0] = mie_sr;
	p.mie_scattering_density[1] = mie_sg;
	p.mie_scattering_density[2] = mie_sb;
	p.mie_scattering_density[3] = -1.0f / mie_h;

	p.mie_extinction_phase[0] = mie_sr + mie_ar;
	p.mie_extinction_phase[1] = mie_sg + mie_ag;
	p.mie_extinction_phase[2] = mie_sb + mie_ab;
	p.mie_extinction_phase[3] = CLAMP(a.mie_anisotropy, 0.0f, 0.999f);

	p.ozone_absorption_center[0] = MAX(a.linear_ozone_absorption.r, 0.0f) * MAX(a.ozone_absorption_scale, 0.0f);
	p.ozone_absorption_center[1] = MAX(a.linear_ozone_absorption.g, 0.0f) * MAX(a.ozone_absorption_scale, 0.0f);
	p.ozone_absorption_center[2] = MAX(a.linear_ozone_absorption.b, 0.0f) * MAX(a.ozone_absorption_scale, 0.0f);
	p.ozone_absorption_center[3] = MAX(a.ozone_tent_center_km, 0.0f);

	p.ozone_tent_and_planet[0] = 1.0f / ozo_w;
	p.ozone_tent_and_planet[1] = bottom_r;
	p.ozone_tent_and_planet[2] = top_r;
	p.ozone_tent_and_planet[3] = MAX(a.multi_scattering_factor, 0.0f);

	const float altitude_km = MAX(p_camera_altitude_km, 0.001f);
	p.ground_albedo_altitude[0] = CLAMP(a.linear_ground_albedo.r, 0.0f, 1.0f);
	p.ground_albedo_altitude[1] = CLAMP(a.linear_ground_albedo.g, 0.0f, 1.0f);
	p.ground_albedo_altitude[2] = CLAMP(a.linear_ground_albedo.b, 0.0f, 1.0f);
	p.ground_albedo_altitude[3] = altitude_km;

	p.sky_luminance_intensity[0] = MAX(a.linear_sky_luminance_factor.r, 0.0f);
	p.sky_luminance_intensity[1] = MAX(a.linear_sky_luminance_factor.g, 0.0f);
	p.sky_luminance_intensity[2] = MAX(a.linear_sky_luminance_factor.b, 0.0f);
	p.sky_luminance_intensity[3] = MAX(p_env.sky_intensity, 0.0f);

	const Vector3 sun_dir = p_sun.direction.length_squared() > 1e-8f ? p_sun.direction.normalized() : Vector3(0.0f, 1.0f, 0.0f);
	const float disc_half_angle = CLAMP(p_sun.angular_radius_rad * MAX(a.sun_disc_scale, 0.05f), 0.0005f, float(Math::PI) * 0.25f);
	p.sun_direction_cos_half[0] = sun_dir.x;
	p.sun_direction_cos_half[1] = sun_dir.y;
	p.sun_direction_cos_half[2] = sun_dir.z;
	p.sun_direction_cos_half[3] = std::cos(disc_half_angle);

	p.sun_illuminance_disc[0] = MAX(p_sun.illuminance.r, 0.0f);
	p.sun_illuminance_disc[1] = MAX(p_sun.illuminance.g, 0.0f);
	p.sun_illuminance_disc[2] = MAX(p_sun.illuminance.b, 0.0f);
	// Normalized sun disc multiplier calibrated for exposure=1.0 HDR scenes (clamped <=32000 in shader).
	p.sun_illuminance_disc[3] = a.sun_disc_enabled ? MAX(a.sun_disc_intensity, 0.0f) * 25.0f : 0.0f;

	p.transmittance_size_inv[0] = float(TRANSMITTANCE_W);
	p.transmittance_size_inv[1] = float(TRANSMITTANCE_H);
	p.transmittance_size_inv[2] = 1.0f / float(TRANSMITTANCE_W);
	p.transmittance_size_inv[3] = 1.0f / float(TRANSMITTANCE_H);

	p.multiscatter_size_inv[0] = float(MULTISCATTER_SIZE);
	p.multiscatter_size_inv[1] = float(MULTISCATTER_SIZE);
	p.multiscatter_size_inv[2] = 1.0f / float(MULTISCATTER_SIZE);
	p.multiscatter_size_inv[3] = 1.0f / float(MULTISCATTER_SIZE);

	p.skyview_size_inv[0] = float(SKYVIEW_W);
	p.skyview_size_inv[1] = float(SKYVIEW_H);
	p.skyview_size_inv[2] = 1.0f / float(SKYVIEW_W);
	p.skyview_size_inv[3] = 1.0f / float(SKYVIEW_H);

	p.ap_size_inv[0] = float(AP_VOLUME_W);
	p.ap_size_inv[1] = float(AP_VOLUME_H);
	p.ap_size_inv[2] = 1.0f / float(AP_VOLUME_W);
	p.ap_size_inv[3] = 1.0f / float(AP_VOLUME_H);

	const float ap_max_dist = MAX(a.aerial_perspective_max_distance_km, 1.0f);
	const float slice_len = ap_max_dist / float(AP_VOLUME_D);
	p.ap_depth_params[0] = float(AP_VOLUME_D);
	p.ap_depth_params[1] = 1.0f / float(AP_VOLUME_D);
	p.ap_depth_params[2] = slice_len;
	p.ap_depth_params[3] = 1.0f / slice_len;

	p.ap_control_params[0] = MAX(a.aerial_perspective_start_depth_km, 0.0f);
	p.ap_control_params[1] = MAX(a.aerial_perspective_view_distance_scale, 0.0f);
	p.ap_control_params[2] = bottom_r + altitude_km;
	p.ap_control_params[3] = a.sun_disc_enabled ? 1.0f : 0.0f;

	return p;
}

uint64_t SkyAtmospherePass::_hash_medium(const YutrelSkyAtmosphereSettings &p_atmo) const {
	uint64_t h = 14695981039346656037ULL;
	h = hash_float_bits(h, p_atmo.planet_radius_km);
	h = hash_float_bits(h, p_atmo.atmosphere_height_km);
	h = hash_color_bits(h, p_atmo.linear_ground_albedo);
	h = hash_color_bits(h, p_atmo.linear_rayleigh_scattering);
	h = hash_float_bits(h, p_atmo.rayleigh_scattering_scale);
	h = hash_float_bits(h, p_atmo.rayleigh_scale_height_km);
	h = hash_color_bits(h, p_atmo.linear_mie_scattering);
	h = hash_float_bits(h, p_atmo.mie_scattering_scale);
	h = hash_color_bits(h, p_atmo.linear_mie_absorption);
	h = hash_float_bits(h, p_atmo.mie_absorption_scale);
	h = hash_float_bits(h, p_atmo.mie_anisotropy);
	h = hash_float_bits(h, p_atmo.mie_scale_height_km);
	h = hash_color_bits(h, p_atmo.linear_ozone_absorption);
	h = hash_float_bits(h, p_atmo.ozone_absorption_scale);
	h = hash_float_bits(h, p_atmo.ozone_tent_center_km);
	h = hash_float_bits(h, p_atmo.ozone_tent_width_km);
	h = hash_float_bits(h, p_atmo.multi_scattering_factor);
	h = hash_djb2_one_64(transmittance_shader.shader.get_version(), h);
	h = hash_djb2_one_64(multiscatter_shader.shader.get_version(), h);
	return h;
}

uint64_t SkyAtmospherePass::_hash_skyview(uint64_t p_medium_hash, const YutrelSkyAtmosphereSettings &p_atmo, const AtmosphereSunLight &p_sun, float p_quantized_altitude_km) const {
	uint64_t h = p_medium_hash;
	h = hash_color_bits(h, p_atmo.linear_sky_luminance_factor);
	h = hash_float_bits(h, p_sun.direction.x);
	h = hash_float_bits(h, p_sun.direction.y);
	h = hash_float_bits(h, p_sun.direction.z);
	h = hash_color_bits(h, p_sun.illuminance);
	h = hash_float_bits(h, p_quantized_altitude_km);
	h = hash_djb2_one_64(skyview_shader.shader.get_version(), h);
	return h;
}

uint64_t SkyAtmospherePass::_hash_ap(uint64_t p_skyview_hash, const YutrelEnvironmentSettings &p_env, const FrameData &p_frame) const {
	uint64_t h = p_skyview_hash;
	h = hash_float_bits(h, p_env.sky_intensity);
	h = hash_float_bits(h, p_env.atmosphere.aerial_perspective_view_distance_scale);
	h = hash_float_bits(h, p_env.atmosphere.aerial_perspective_start_depth_km);
	h = hash_float_bits(h, p_env.atmosphere.aerial_perspective_max_distance_km);
	h = hash_bytes_fnv(h, p_frame.inv_view_projection, sizeof(p_frame.inv_view_projection));
	h = hash_bytes_fnv(h, p_frame.camera_position, sizeof(float) * 3);
	h = hash_bytes_fnv(h, p_frame.camera_forward, sizeof(p_frame.camera_forward));
	h = hash_bytes_fnv(h, p_frame.viewport_origin, sizeof(p_frame.viewport_origin));
	h = hash_bytes_fnv(h, p_frame.inv_viewport_size, sizeof(p_frame.inv_viewport_size));
	h = hash_djb2_one_64(ap_volume_shader.shader.get_version(), h);
	return h;
}

bool SkyAtmospherePass::prepare(const YutrelEnvironmentSettings &p_environment, const AtmosphereSunLight &p_sun, RID p_frame_buffer, const FrameData &p_frame, bool p_update_aerial_perspective) {
	ready = false;
	if (!_prepare_shaders() || !_initialize_resources()) {
		return false;
	}

	// Quantize camera altitude to 50m buckets so walking over terrain does not trigger
	// unnecessary Sky-View / IBL cubemap rebakes every frame while still responding smoothly at altitude.
	const float raw_altitude_km = p_frame.camera_position[1] * 0.001f + p_environment.atmosphere.altitude_offset_km;
	const float quantized_altitude_km = MAX(std::round(raw_altitude_km * 20.0f) * 0.05f, 0.001f);

	const SkyAtmosphereGPUParams gpu_params = _build_params(p_environment, p_sun, quantized_altitude_km);
	RD *rd = RD::get_singleton();
	params_buffer.prepare_for_upload();
	params_buffer.upload(0, &gpu_params, sizeof(gpu_params));
	active_params_buffer = params_buffer._get(0);
	ERR_FAIL_COND_V(active_params_buffer.is_null(), false);

	const uint64_t medium_hash = _hash_medium(p_environment.atmosphere);
	const uint64_t skyview_hash = _hash_skyview(medium_hash, p_environment.atmosphere, p_sun, quantized_altitude_km);
	const uint64_t ap_hash = p_update_aerial_perspective ? _hash_ap(skyview_hash, p_environment, p_frame) : 0;

	const bool need_medium = !medium_valid || medium_hash != cached_medium_hash;
	const bool need_skyview = need_medium || !skyview_valid || skyview_hash != cached_skyview_hash;
	const bool need_ap = p_update_aerial_perspective && (need_skyview || !ap_valid || ap_hash != cached_ap_hash);

	if (need_medium || need_skyview || need_ap) {
		const ScopedGpuLabel group_label("Yutrel SkyAtmosphere LUTs", Color(0.35, 0.65, 0.95));

		if (need_medium) {
			{
				const ScopedGpuLabel stage("SkyAtmosphere Transmittance LUT", Color(0.35, 0.65, 0.95));
				const Uniform uniforms[] = {
					Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, active_params_buffer),
					Uniform(RD::UNIFORM_TYPE_IMAGE, 1, transmittance_lut),
				};
				const RD::ComputeListID list = rd->compute_list_begin();
				rd->compute_list_bind_compute_pipeline(list, transmittance_shader.pipeline);
				rd->compute_list_push_descriptors(list, uniforms, 0);
				rd->compute_list_dispatch(list, (TRANSMITTANCE_W + 7) / 8, (TRANSMITTANCE_H + 7) / 8, 1);
				rd->compute_list_end();
			}
			{
				const ScopedGpuLabel stage("SkyAtmosphere MultiScatter LUT", Color(0.35, 0.65, 0.95));
				const Uniform uniforms[] = {
					Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, active_params_buffer),
					Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, transmittance_lut),
					Uniform(RD::UNIFORM_TYPE_SAMPLER, 2, linear_clamp_sampler),
					Uniform(RD::UNIFORM_TYPE_IMAGE, 3, multiscatter_lut),
				};
				// Each 8x8 threadgroup integrates 64 sphere directions for a single LUT texel.
				const RD::ComputeListID list = rd->compute_list_begin();
				rd->compute_list_bind_compute_pipeline(list, multiscatter_shader.pipeline);
				rd->compute_list_push_descriptors(list, uniforms, 0);
				rd->compute_list_dispatch(list, MULTISCATTER_SIZE, MULTISCATTER_SIZE, 1);
				rd->compute_list_end();
			}
			cached_medium_hash = medium_hash;
			medium_valid = true;
		}

		if (need_skyview) {
			const ScopedGpuLabel stage("SkyAtmosphere SkyView LUT", Color(0.35, 0.65, 0.95));
			const Uniform uniforms[] = {
				Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, active_params_buffer),
				Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, transmittance_lut),
				Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, multiscatter_lut),
				Uniform(RD::UNIFORM_TYPE_SAMPLER, 3, linear_clamp_sampler),
				Uniform(RD::UNIFORM_TYPE_IMAGE, 4, skyview_lut),
			};
			const RD::ComputeListID list = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(list, skyview_shader.pipeline);
			rd->compute_list_push_descriptors(list, uniforms, 0);
			rd->compute_list_dispatch(list, (SKYVIEW_W + 7) / 8, (SKYVIEW_H + 7) / 8, 1);
			rd->compute_list_end();
			cached_skyview_hash = skyview_hash;
			skyview_valid = true;
		}

		if (need_ap && p_frame_buffer.is_valid()) {
			const ScopedGpuLabel stage("SkyAtmosphere AerialPerspective Volume", Color(0.35, 0.65, 0.95));
			const Uniform uniforms[] = {
				Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
				Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, active_params_buffer),
				Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, transmittance_lut),
				Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, multiscatter_lut),
				Uniform(RD::UNIFORM_TYPE_SAMPLER, 4, linear_clamp_sampler),
				Uniform(RD::UNIFORM_TYPE_IMAGE, 5, ap_volume_lut),
			};
			const RD::ComputeListID list = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(list, ap_volume_shader.pipeline);
			rd->compute_list_push_descriptors(list, uniforms, 0);
			rd->compute_list_dispatch(list, (AP_VOLUME_W + 3) / 4, (AP_VOLUME_H + 3) / 4, (AP_VOLUME_D + 3) / 4);
			rd->compute_list_end();
			cached_ap_hash = ap_hash;
			ap_valid = true;
		}
	}

	ibl_bake_hash = hash_djb2_one_64(to_cube_shader.shader.get_version(), cached_skyview_hash);
	ready = true;
	return true;
}

bool SkyAtmospherePass::bake_to_cubemap(const LocalVector<RID> &p_cube_faces, uint32_t p_size) const {
	ERR_FAIL_COND_V(!ready || p_cube_faces.size() < 6 || to_cube_shader.pipeline.is_null() || active_params_buffer.is_null(), false);
	RD *rd = RD::get_singleton();
	const ScopedGpuLabel stage_label("IBL Atmosphere to Cube", Color(0.35, 0.6, 0.85));
	const uint32_t groups = (p_size + 7) / 8;
	for (uint32_t face = 0; face < 6; face++) {
		const Uniform uniforms[] = {
			Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, active_params_buffer),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, skyview_lut),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, transmittance_lut),
			Uniform(RD::UNIFORM_TYPE_SAMPLER, 3, skyview_sampler),
			Uniform(RD::UNIFORM_TYPE_SAMPLER, 4, linear_clamp_sampler),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 5, p_cube_faces[face]),
		};
		const CubeBakePushConstants push = { face, p_size };
		const RD::ComputeListID list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, to_cube_shader.pipeline);
		rd->compute_list_push_descriptors(list, uniforms, 0);
		rd->compute_list_set_push_constant(list, &push, sizeof(push));
		rd->compute_list_dispatch(list, groups, groups, 1);
		rd->compute_list_end();
	}
	return true;
}

void SkyAtmospherePass::render_sky(const SceneTextures &p_targets, RID p_frame_buffer, bool p_draw_color) {
	if (!ready || sky_shader.get_shader().is_null() || active_params_buffer.is_null()) {
		return;
	}
	const RID framebuffer = FramebufferCacheRD::get_singleton()->get_cache(p_targets.scene_color, p_targets.velocity, p_targets.scene_depth);
	ERR_FAIL_COND(framebuffer.is_null());
	const Uniform uniforms[] = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, active_params_buffer),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, transmittance_lut),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, multiscatter_lut),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, skyview_lut),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 5, linear_clamp_sampler),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 6, skyview_sampler),
	};
	draw_fullscreen_push("Yutrel SkyAtmospherePass", Color(0.4, 0.55, 0.95), p_targets.region, framebuffer,
			p_draw_color ? sky_pipeline : sky_velocity_only, uniforms);
}

void SkyAtmospherePass::render_aerial_perspective(const SceneTextures &p_targets, RID p_frame_buffer) {
	if (!ready || !ap_valid || ap_apply_shader.get_shader().is_null() || active_params_buffer.is_null()) {
		return;
	}
	const Uniform uniforms[] = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, active_params_buffer),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_targets.scene_depth),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, ap_volume_lut),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 4, linear_clamp_sampler),
	};
	draw_fullscreen_push("Yutrel AerialPerspective", Color(0.45, 0.65, 0.9), p_targets.region, p_targets.lighting_framebuffer,
			ap_apply_pipeline, uniforms);
}

} // namespace RendererSceneRenderImplementation
