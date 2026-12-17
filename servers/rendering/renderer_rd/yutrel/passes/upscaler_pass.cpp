/**************************************************************************/
/*  upscaler_pass.cpp                                                     */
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

#include "upscaler_pass.h"

#ifdef VULKAN_ENABLED
#include "drivers/vulkan/yutrel_dlss_vulkan.h"
#endif

#include "servers/rendering/renderer_rd/effects/fsr2.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"
#include "servers/rendering/rendering_server_globals.h"

namespace yutrel {

#ifdef VULKAN_ENABLED
static YutrelDLSS::Quality to_dlss_quality(UpscalerQuality p_quality) {
	switch (p_quality) {
		case UpscalerQuality::QUALITY:
			return YutrelDLSS::Quality::QUALITY;
		case UpscalerQuality::BALANCED:
			return YutrelDLSS::Quality::BALANCED;
		case UpscalerQuality::PERFORMANCE:
			return YutrelDLSS::Quality::PERFORMANCE;
		case UpscalerQuality::NATIVE_AA:
		default:
			return YutrelDLSS::Quality::NATIVE_AA;
	}
}
#endif

bool UpscalerPass::is_dlss_available() {
#ifdef VULKAN_ENABLED
	return YutrelDLSS::is_available();
#else
	return false;
#endif
}

bool UpscalerPass::is_dlss_ray_reconstruction_available() {
#ifdef VULKAN_ENABLED
	return YutrelDLSS::is_ray_reconstruction_available();
#else
	return false;
#endif
}

float UpscalerPass::get_render_scale(UpscalerQuality p_quality) {
	switch (p_quality) {
		case UpscalerQuality::QUALITY: return 1.0f / 1.5f;
		case UpscalerQuality::BALANCED: return 1.0f / 1.7f;
		case UpscalerQuality::PERFORMANCE: return 0.5f;
		default: return 1.0f;
	}
}

Size2i UpscalerPass::get_render_size(Size2i p_display_size, UpscalerMode p_mode, UpscalerQuality p_quality, bool p_ray_reconstruction) {
#ifdef VULKAN_ENABLED
	if (p_mode == UpscalerMode::DLSS) {
		return YutrelDLSS::get_optimal_render_size(p_display_size, to_dlss_quality(p_quality), p_ray_reconstruction);
	}
#endif
	const float scale = get_render_scale(p_quality);
	return Size2i(MAX(1, int(Math::round(p_display_size.x * scale))), MAX(1, int(Math::round(p_display_size.y * scale))));
}

bool UpscalerPass::is_size_supported(Size2i p_render_size, Size2i p_display_size, UpscalerMode p_mode) {
	if (p_mode == UpscalerMode::DLSS) {
		// NVIDIA NGX DLSS / DLSS-RR requires at least 32x32 input and target extents.
		return p_render_size.x >= 32 && p_render_size.y >= 32 && p_display_size.x >= 32 && p_display_size.y >= 32;
	}
	return p_render_size.x >= 1 && p_render_size.y >= 1 && p_display_size.x >= 1 && p_display_size.y >= 1;
}

uint32_t UpscalerPass::get_phase_count(Size2i p_render_size, Size2i p_display_size) {
	return MAX(8, ffxFsr2GetJitterPhaseCount(p_render_size.x, p_display_size.x));
}

Vector2 UpscalerPass::get_jitter(uint32_t p_index, uint32_t p_phases) {
	float x, y;
	ffxFsr2GetJitterOffset(&x, &y, p_index % p_phases, p_phases);
	return Vector2(x, y);
}

void UpscalerPass::History::clear_rr_guides() {
	RD *rd = RD::get_singleton();
	for (RID *rid : { &rr_diffuse_albedo, &rr_specular_albedo, &rr_normals_roughness, &rr_specular_hit_distance }) {
		if (rid->is_valid()) {
			if (rd) {
				rd->free_rid(*rid);
			}
			*rid = RID();
		}
	}
	rr_guide_size = Size2i();
}

bool UpscalerPass::History::ensure_rr_guides(Size2i p_size) {
	if (rr_guide_size == p_size && rr_diffuse_albedo.is_valid() && rr_specular_albedo.is_valid() &&
			rr_normals_roughness.is_valid() && rr_specular_hit_distance.is_valid()) {
		return true;
	}
	clear_rr_guides();
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL_V(rd, false);
	const auto make_guide = [&](RD::DataFormat p_format, const char *p_name) {
		RD::TextureFormat fmt;
		fmt.width = p_size.x;
		fmt.height = p_size.y;
		fmt.format = p_format;
		fmt.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
		RID tex = rd->texture_create(fmt, {});
		if (tex.is_valid()) {
			rd->set_resource_name(tex, p_name);
		}
		return tex;
	};
	rr_diffuse_albedo = make_guide(RD::DATA_FORMAT_R8G8B8A8_UNORM, "Yutrel DLSS-RR Diffuse Albedo");
	rr_specular_albedo = make_guide(RD::DATA_FORMAT_R8G8B8A8_UNORM, "Yutrel DLSS-RR Specular Albedo");
	rr_normals_roughness = make_guide(RD::DATA_FORMAT_R16G16B16A16_SFLOAT, "Yutrel DLSS-RR Normals Roughness");
	rr_specular_hit_distance = make_guide(RD::DATA_FORMAT_R16_SFLOAT, "Yutrel DLSS-RR Specular Hit Distance");
	if (rr_diffuse_albedo.is_null() || rr_specular_albedo.is_null() ||
			rr_normals_roughness.is_null() || rr_specular_hit_distance.is_null()) {
		clear_rr_guides();
		return false;
	}
	rr_guide_size = p_size;
	return true;
}

void UpscalerPass::History::clear_alpha_history() {
	RD *rd = RD::get_singleton();
	for (RID &rid : alpha_history) {
		if (rid.is_valid()) {
			if (rd) {
				rd->free_rid(rid);
			}
			rid = RID();
		}
	}
	alpha_history_size = Size2i();
	alpha_ping = 0;
	alpha_history_valid = false;
}

bool UpscalerPass::History::ensure_alpha_history(Size2i p_size) {
	if (alpha_history_size == p_size && alpha_history[0].is_valid() && alpha_history[1].is_valid()) {
		return true;
	}
	clear_alpha_history();
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL_V(rd, false);
	for (int i = 0; i < 2; ++i) {
		RD::TextureFormat fmt;
		fmt.width = p_size.x;
		fmt.height = p_size.y;
		fmt.format = RD::DATA_FORMAT_R8_UNORM;
		fmt.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
		alpha_history[i] = rd->texture_create(fmt, {});
		if (alpha_history[i].is_null()) {
			clear_alpha_history();
			return false;
		}
		rd->set_resource_name(alpha_history[i], i == 0 ? "Yutrel Upscaled Alpha History 0" : "Yutrel Upscaled Alpha History 1");
	}
	alpha_history_size = p_size;
	alpha_history_valid = false;
	return true;
}

void UpscalerPass::History::clear() {
	if (fsr2_context) {
		memdelete(fsr2_context);
		fsr2_context = nullptr;
	}
#ifdef VULKAN_ENABLED
	if (dlss_context) {
		YutrelDLSS::destroy_context(dlss_context);
	}
#endif
	clear_rr_guides();
	clear_alpha_history();
	if (exposure_texture.is_valid()) {
		RD::get_singleton()->free_rid(exposure_texture);
		exposure_texture = RID();
	}
	exposure = 0;
}

UpscalerPass::~UpscalerPass() {
	if (fsr2) {
		memdelete(fsr2);
	}
}

bool UpscalerPass::render(History &h, const SceneTextures &p_targets, const Camera &p_camera,
		const EnvironmentSettings &p_environment, bool p_has_transparency, RID p_exposure_override,
		const RayReconstructionInputs &p_rr_inputs, bool p_upscale_alpha) {
	const Size2i size = p_targets.region.size;
	const Size2i display_size = p_targets.output_region.size;
	const auto finalize_alpha = [&]() -> bool {
		if (!p_upscale_alpha) {
			if (h.alpha_history[0].is_valid() || h.alpha_history[1].is_valid()) {
				h.clear_alpha_history();
			}
			return true;
		}
		ERR_FAIL_COND_V(!alpha_upscale_shader.prepare("post/alpha_upscale.slang", nullptr, 0), false);
		ERR_FAIL_COND_V(!h.ensure_alpha_history(display_size), false);
		RD *rd = RD::get_singleton();
		const uint32_t prev_idx = h.alpha_ping;
		const uint32_t next_idx = 1u - prev_idx;
		const RID linear_sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(
				RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
		const RID black = RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(
				RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
		const RD::Uniform uniforms[] = {
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, p_targets.scene_color),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.scene_depth),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_targets.velocity),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_has_transparency ? p_targets.reactive_mask : black),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, h.alpha_history[prev_idx]),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 5, linear_sampler),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 6, h.alpha_history[next_idx]),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 7, p_targets.upscaled_color),
		};
		struct AlphaUpscalePush {
			int32_t render_origin[2];
			int32_t render_size[2];
			int32_t display_size[2];
			float jitter_px[2];
			uint32_t reset_history;
			uint32_t has_reactive;
		} push = {
			{ p_targets.region.position.x, p_targets.region.position.y },
			{ size.x, size.y },
			{ display_size.x, display_size.y },
			{ float(p_camera.jitter_px.x), float(p_camera.jitter_px.y) },
			(!h.alpha_history_valid || p_camera.reset) ? 1u : 0u,
			p_has_transparency ? 1u : 0u,
		};
		static_assert(sizeof(AlphaUpscalePush) == 40);
		const ScopedGpuLabel alpha_label("Yutrel Temporal Alpha Upscale", Color(0.35, 0.75, 0.85));
		const RD::ComputeListID list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, alpha_upscale_shader.pipeline);
		rd->compute_list_push_descriptors(list, uniforms, 0);
		rd->compute_list_set_push_constant(list, &push, sizeof(push));
		rd->compute_list_dispatch(list, Math::division_round_up(display_size.x, 8), Math::division_round_up(display_size.y, 8), 1);
		rd->compute_list_end();
		h.alpha_ping = next_idx;
		h.alpha_history_valid = true;
		return true;
	};

	if (p_environment.upscaler_mode == UpscalerMode::DLSS) {
#ifdef VULKAN_ENABLED
		if (h.fsr2_context) {
			memdelete(h.fsr2_context);
			h.fsr2_context = nullptr;
		}
		const bool use_rr = p_rr_inputs.enabled && p_rr_inputs.frame_buffer.is_valid() && p_rr_inputs.dfg_lut.is_valid() && is_dlss_ray_reconstruction_available();
		YutrelDLSS::EvalParams params;
		if (use_rr && rr_guides_shader.prepare("post/dlss_rr_guides.slang", nullptr, 0) && h.ensure_rr_guides(size)) {
			const ScopedGpuLabel guides_label("Yutrel DLSS-RR Guides", Color(0.35, 0.8, 0.55));
			RD *rd = RD::get_singleton();
			const RID linear_sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			const RID black = RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
			const bool has_hit = p_rr_inputs.specular_hit_texture.is_valid();
			// Both providers store distance in R. Only Lumen chooses a fixed reflection lobe.
			const uint32_t red_hit_mode = p_environment.gi_mode == GIMode::PATH_TRACING ? 3u : 1u;
			const RD::Uniform uniforms[] = {
				RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_rr_inputs.frame_buffer),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.scene_depth),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_targets.gbuffer_a),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_targets.gbuffer_b),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_targets.gbuffer_c),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_targets.gbuffer_d),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, p_rr_inputs.dfg_lut),
				RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 7, linear_sampler),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 8, has_hit ? p_rr_inputs.specular_hit_texture : black),
				RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, h.rr_diffuse_albedo),
				RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 10, h.rr_specular_albedo),
				RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 11, h.rr_normals_roughness),
				RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 12, h.rr_specular_hit_distance),
			};
			struct GuidesParams {
				uint32_t width, height, hit_source_mode;
				float reflection_max_roughness;
			} push = {
				uint32_t(size.x),
				uint32_t(size.y),
				has_hit ? (p_rr_inputs.specular_hit_in_alpha ? 2u : red_hit_mode) : 0u,
				p_rr_inputs.specular_hit_in_alpha ? p_environment.rt_reflection_max_roughness : p_environment.lumen.reflection_max_roughness,
			};
			const RD::ComputeListID list = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(list, rr_guides_shader.pipeline);
			rd->compute_list_push_descriptors(list, uniforms, 0);
			rd->compute_list_set_push_constant(list, &push, sizeof(push));
			rd->compute_list_dispatch(list, Math::division_round_up(size.x, 8), Math::division_round_up(size.y, 8), 1);
			rd->compute_list_end();

			params.use_ray_reconstruction = true;
			params.diffuse_albedo = h.rr_diffuse_albedo;
			params.specular_albedo = h.rr_specular_albedo;
			params.normals_roughness = h.rr_normals_roughness;
			params.specular_hit_distance = has_hit ? h.rr_specular_hit_distance : RID();
			params.sss_guide = p_targets.sss_guide;

			const Projection world_to_view(p_camera.transform.affine_inverse());
			Projection correction;
			correction.set_depth_correction(p_camera.flip_y);
			const Projection view_to_clip = correction * p_camera.projection;
			for (int c = 0; c < 4; ++c) {
				for (int r = 0; r < 4; ++r) {
					params.world_to_view[c * 4 + r] = float(world_to_view.columns[c][r]);
					params.view_to_clip[c * 4 + r] = float(view_to_clip.columns[c][r]);
				}
			}
			params.has_matrices = true;
		} else {
			h.clear_rr_guides();
		}

		const ScopedGpuLabel pass_label(params.use_ray_reconstruction ? Span<char>("Yutrel DLSS-RR Upscale") : Span<char>("Yutrel DLSS Upscale"), Color(0.45, 0.85, 0.25));
		params.color = p_targets.scene_color;
		params.depth = p_targets.scene_depth;
		params.velocity = p_targets.velocity;
		params.bias_current_color_mask = p_has_transparency ? p_targets.reactive_mask : RID();
		params.output = p_targets.upscaled_color;
		params.render_origin = p_targets.region.position;
		params.render_size = size;
		params.display_size = display_size;
		params.quality = to_dlss_quality(p_environment.upscaler_quality);
		params.jitter_px = p_camera.jitter_px;
		params.pre_exposure = p_camera.pre_exposure;
		params.delta_time_ms = p_camera.time_step > 0 ? CLAMP(float(p_camera.time_step * 1000.0), 1.0f, 1000.0f) : 16.6667f;
		params.reset = p_camera.reset;
		h.render_size = size;
		h.display_size = display_size;
		if (params.use_ray_reconstruction) {
			RENDER_TIMESTAMP("Yutrel DLSS-RR");
		}
		ERR_FAIL_COND_V(!YutrelDLSS::evaluate(h.dlss_context, params), false);
		return finalize_alpha();
#else
		ERR_FAIL_V_MSG(false, "Yutrel DLSS requires the Vulkan driver.");
#endif
	}

	ERR_FAIL_COND_V(p_environment.upscaler_mode != UpscalerMode::FSR2, false);
	h.clear_rr_guides();
#ifdef VULKAN_ENABLED
	if (h.dlss_context) {
		YutrelDLSS::destroy_context(h.dlss_context);
	}
#endif
	if (!fsr2) {
		fsr2 = memnew(RendererRD::FSR2Effect);
	}
	const bool recreate = !h.fsr2_context || size != h.render_size || display_size != h.display_size;
	if (recreate) {
		h.clear();
		// SPD binds mip 5 of a half-resolution pyramid, even for tiny viewports.
		const Size2i capacity(MAX(size.x, 64), MAX(size.y, 16));
		h.fsr2_context = fsr2->create_context(capacity, display_size);
		ERR_FAIL_NULL_V(h.fsr2_context, false);
		h.render_size = size;
		h.display_size = display_size;
	}

	const ScopedGpuLabel pass_label("Yutrel FSR 2 Upscale", Color(0.85, 0.45, 0.75));
	const float exposure = MAX(p_environment.exposure, 1e-4f);
	if (p_exposure_override.is_null() && h.exposure != exposure) {
		Vector<uint8_t> data;
		const float values[] = { exposure, 0 };
		data.resize(sizeof(values));
		memcpy(data.ptrw(), values, sizeof(values));
		RD *rd = RD::get_singleton();
		if (h.exposure_texture.is_null()) {
			RD::TextureFormat format;
			format.format = RD::DATA_FORMAT_R32G32_SFLOAT;
			format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_UPDATE_BIT;
			h.exposure_texture = rd->texture_create(format, {}, { data });
			ERR_FAIL_COND_V(h.exposure_texture.is_null(), false);
			rd->set_resource_name(h.exposure_texture, "Yutrel FSR2 Exposure");
		} else {
			ERR_FAIL_COND_V(rd->texture_update(h.exposure_texture, 0, data) != OK, false);
		}
		h.exposure = exposure;
	}

	RendererRD::FSR2Effect::Parameters params;
	params.context = h.fsr2_context;
	params.internal_size = size;
	params.color = p_targets.scene_color;
	params.depth = p_targets.scene_depth;
	params.velocity = p_targets.velocity;
	params.reactive = p_has_transparency ? p_targets.reactive_mask : RID();
	params.exposure = p_exposure_override.is_valid() ? p_exposure_override : h.exposure_texture;
	params.output = p_targets.upscaled_color;
	params.z_near = p_camera.z_far;
	params.z_far = p_camera.z_near;
	params.fovy = CLAMP(2.0f * Math::atan(1.0f / MAX(Math::abs(float(p_camera.projection.columns[1][1])), 1e-4f)), 0.01f, float(Math::PI) - 0.01f);
	params.jitter = p_camera.jitter_px;
	params.delta_time = p_camera.time_step > 0 ? CLAMP(float(p_camera.time_step * 1000.0), 1.0f, 1000.0f) : 16.6667f;
	params.sharpness = CLAMP(p_environment.upscaler_sharpness, 0.0f, 1.0f);
	params.reset_accumulation = recreate || p_camera.reset;
	Projection correction;
	correction.set_depth_correction(true, true, false);
	params.reprojection = (correction * p_camera.prev_projection) * Projection(p_camera.prev_transform.affine_inverse() * p_camera.transform) * (correction * p_camera.projection).inverse();
	fsr2->upscale(params);
	return finalize_alpha();
}

} // namespace yutrel
