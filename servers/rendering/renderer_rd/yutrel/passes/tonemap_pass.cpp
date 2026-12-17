/**************************************************************************/
/*  tonemap_pass.cpp                                                      */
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

#include "tonemap_pass.h"

#include "core/string/print_string.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/rendering_server_globals.h"

#include <cmath>

namespace yutrel {

namespace {

constexpr uint32_t LUT_SIZE = 32;

// Mirrors the std140 blocks in color_grading_common.slang.
struct GradingData {
	float temperature, tint, contrast, saturation;
	Color shadows, midtones, highlights;
	uint32_t tone_mapping;
	float strip_size, strip_intensity;
	uint32_t has_grading;
};

struct OutputUniforms {
	GradingData grade;
	uint32_t output_linear, use_auto_exposure, use_lut_3d, debanding;
	float exposure, bloom_intensity, vignette_intensity, vignette_smoothness;
	float origin[2], inv_size[2];
	uint32_t use_alpha_source, transparent_bg;
	float alpha_uv_offset[2];
	float hdr_origin[2], hdr_size[2];
	float lens_flare_intensity, chromatic_aberration, film_grain_intensity, film_grain_size;
	uint32_t frame_index, subject_lut_mode, subject_lut_shaper;
	float subject_lut_size;
	float subject_lut_intensity, subject_log_bias, subject_log_scale, subject_log_offset;
};
static_assert(sizeof(GradingData) == 80 && offsetof(GradingData, tone_mapping) == 64);
static_assert(sizeof(OutputUniforms) == 208 && offsetof(OutputUniforms, origin) == 112 && offsetof(OutputUniforms, use_alpha_source) == 128);
static_assert(offsetof(OutputUniforms, hdr_origin) == 144 && offsetof(OutputUniforms, lens_flare_intensity) == 160 && offsetof(OutputUniforms, frame_index) == 176);
static_assert(offsetof(OutputUniforms, subject_lut_intensity) == 192);

} // namespace

void TonemapPass::LutCache::clear() {
	if (texture.is_valid()) {
		RD::get_singleton()->free_rid(texture);
		texture = RID();
	}
	hash = 0;
}

TonemapPass::~TonemapPass() {
	if (black_fallback.is_valid()) {
		RD::get_singleton()->free_rid(black_fallback);
	}
	uniform_buffer.uninit();
}

bool TonemapPass::prepare() {
	if (refresh_shader(output_shader, "post/output.slang", false, {}, 0)) {
		output_pipeline.setup(output_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, RD::PipelineColorBlendState::create_disabled());
	}
	if (uniform_buffer.get_size(0) == 0) {
		uniform_buffer.set_uniform_size(0, sizeof(OutputUniforms));
	}
	if (black_fallback.is_null()) {
		const ScopedGpuLabel init_label("Yutrel Output Fallback Init");
		RD::TextureFormat format;
		format.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
		format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		Vector<uint8_t> black = { 0, 0, 0, 255 };
		black_fallback = RD::get_singleton()->texture_create(format, {}, { black });
	}
	return output_shader.get_shader().is_valid() && black_fallback.is_valid();
}

void TonemapPass::render(const SceneTextures &p_targets, const EnvironmentSettings &env, RID p_hdr, Rect2i p_hdr_region, uint32_t p_frame_index,
		LutCache *p_full_post, RID p_exposure, RID p_bloom, RID p_lens_flare, RID p_alpha_source, Vector2 p_alpha_uv_offset, bool p_transparent_bg) {
	using Textures = RendererRD::TextureStorage;
	using Uniform = RD::Uniform;
	RD *rd = RD::get_singleton();
	auto *textures = Textures::get_singleton();
	RID strip;
	uint32_t strip_size = 0;
	if (p_full_post && env.grading_lut_rid.is_valid() && env.grading_lut_intensity > 0) {
		strip = textures->texture_get_rd_texture(env.grading_lut_rid, true);
		if (strip.is_valid() && rd->texture_is_valid(strip)) {
			const RD::TextureFormat format = rd->texture_get_format(strip);
			if (format.texture_type == RD::TEXTURE_TYPE_2D && format.height >= 2 && format.height <= 64 && format.width == format.height * format.height && (format.usage_bits & RD::TEXTURE_USAGE_SAMPLING_BIT)) {
				strip_size = format.height;
			}
		}
	}
	const RID default_3d_black = textures->texture_rd_get_default(Textures::DEFAULT_RD_TEXTURE_3D_BLACK);
	RID subject_strip = black_fallback;
	RID subject_lut_3d = default_3d_black;
	uint32_t subject_lut_mode = 0u;
	float subject_lut_size = 0.0f;
	if (p_full_post && !p_transparent_bg && env.subject_grading_lut_rid.is_valid() && env.subject_grading_lut_intensity > 0.0f) {
		const bool subject_srgb = env.subject_grading_shaper == SubjectGradingShaper::TONEMAPPED_SRGB;
		const RID sub_tex = textures->texture_get_rd_texture(env.subject_grading_lut_rid, subject_srgb);
		if (sub_tex.is_valid() && rd->texture_is_valid(sub_tex)) {
			const RD::TextureFormat fmt = rd->texture_get_format(sub_tex);
			if (fmt.usage_bits & RD::TEXTURE_USAGE_SAMPLING_BIT) {
				if (fmt.texture_type == RD::TEXTURE_TYPE_3D && fmt.width >= 2 && fmt.width <= 128 && fmt.height == fmt.width && fmt.depth == fmt.width) {
					subject_lut_mode = 2u;
					subject_lut_size = float(fmt.width);
					subject_lut_3d = sub_tex;
				} else if (fmt.texture_type == RD::TEXTURE_TYPE_2D && fmt.height >= 2 && fmt.height <= 64 && fmt.width == fmt.height * fmt.height) {
					subject_lut_mode = 1u;
					subject_lut_size = float(fmt.height);
					subject_strip = sub_tex;
				}
			}
		}
	}
	const double sub_min_ev = double(env.subject_grading_log_min_ev);
	const double sub_max_ev = MAX(double(env.subject_grading_log_max_ev), sub_min_ev + 1e-4);
	const double sub_span_ev = sub_max_ev - sub_min_ev;
	const float subject_log_bias = float(std::exp2(sub_min_ev));
	const float subject_log_scale = float(1.0 / sub_span_ev);
	const float subject_log_offset = float(-sub_min_ev / sub_span_ev);

	const Color white(1, 1, 1);
	const bool grade = p_full_post && (env.grading_temperature != 0 || env.grading_tint != 0 || env.grading_contrast != 1 || env.grading_saturation != 1 || env.grading_shadows != white || env.grading_midtones != white || env.grading_highlights != white);
	const bool use_lut = p_full_post && env.tone_mapping != ToneMappingMode::NONE;
	const Rect2i region = p_targets.output_region;
	const bool use_alpha_source = p_alpha_source.is_valid();
	const OutputUniforms params = {
		{ env.grading_temperature, env.grading_tint, env.grading_contrast, env.grading_saturation,
				env.grading_shadows, env.grading_midtones, env.grading_highlights, uint32_t(env.tone_mapping), float(strip_size), env.grading_lut_intensity, grade },
		p_targets.output_linear, p_exposure.is_valid(), use_lut, env.debanding_enabled,
		env.exposure, p_bloom.is_valid() ? env.bloom_intensity : 0.0f, p_full_post ? env.vignette_intensity : 0.0f, env.vignette_smoothness,
		{ float(region.position.x), float(region.position.y) }, { 1.0f / region.size.x, 1.0f / region.size.y },
		uint32_t(use_alpha_source), uint32_t(p_transparent_bg), { float(p_alpha_uv_offset.x), float(p_alpha_uv_offset.y) },
		{ float(p_hdr_region.position.x), float(p_hdr_region.position.y) }, { float(p_hdr_region.size.x), float(p_hdr_region.size.y) },
		p_lens_flare.is_valid() ? env.lens_effects.flare_intensity : 0.0f, p_full_post ? env.lens_effects.chromatic_aberration : 0.0f,
		p_full_post ? env.lens_effects.film_grain_intensity : 0.0f, env.lens_effects.film_grain_size,
		p_frame_index, subject_lut_mode, uint32_t(env.subject_grading_shaper), subject_lut_size,
		env.subject_grading_lut_intensity, subject_log_bias, subject_log_scale, subject_log_offset
	};
	const ScopedGpuLabel pass_label("Yutrel OutputPass", Color(0.7, 0.9, 0.2));
	uniform_buffer.prepare_for_upload();
	uniform_buffer.upload(0, &params, sizeof(params));
	const RID active_ubo = uniform_buffer._get(0);
	ERR_FAIL_COND(active_ubo.is_null());
	const Uniform ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, active_ubo);
	const Uniform external(RD::UNIFORM_TYPE_TEXTURE, 1, strip_size ? strip : black_fallback);
	const Uniform sampler(RD::UNIFORM_TYPE_SAMPLER, 2, RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED));
	RID lut = default_3d_black;
	if (use_lut) {
		ERR_FAIL_COND(!bake.prepare("post/color_grading_lut.slang", nullptr, 0));
		uint64_t hash = hash_murmur3_buffer(&params.grade, sizeof(GradingData));
		hash = hash_djb2_one_64(strip.get_id(), hash);
		hash = hash_djb2_one_64(env.grading_lut_revision, hash);
		hash = hash_djb2_one_64(bake.shader.get_version(), hash);
		hash = hash_djb2_one_64(output_shader.get_version(), hash);
		if (p_full_post->texture.is_null() || p_full_post->hash != hash) {
			if (p_full_post->texture.is_null()) {
				RD::TextureFormat format;
				format.texture_type = RD::TEXTURE_TYPE_3D;
				format.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
				format.width = format.height = format.depth = LUT_SIZE;
				format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
				p_full_post->texture = rd->texture_create(format, {});
				ERR_FAIL_COND(p_full_post->texture.is_null());
				rd->set_resource_name(p_full_post->texture, "Yutrel Color Grading LUT");
			}
			const Uniform bake_uniforms[] = { ubo, external, sampler, Uniform(RD::UNIFORM_TYPE_IMAGE, 3, p_full_post->texture) };
			RENDER_TIMESTAMP("Yutrel Color Grading LUT");
			const ScopedGpuLabel bake_label("Yutrel Color Grading LUT", Color(0.75, 0.55, 0.9));
			const RD::ComputeListID list = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(list, bake.pipeline);
			rd->compute_list_push_descriptors(list, bake_uniforms, 0);
			rd->compute_list_dispatch_threads(list, LUT_SIZE, LUT_SIZE, LUT_SIZE);
			rd->compute_list_end();
			p_full_post->hash = hash;
			print_verbose("Yutrel: baked color grading LUT.");
		}
		lut = p_full_post->texture;
	}
	RENDER_TIMESTAMP("Yutrel Output");
	const Uniform output_uniforms[] = {
		ubo, external, sampler,
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, lut),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_hdr),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_bloom.is_valid() ? p_bloom : black_fallback),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, p_exposure.is_valid() ? p_exposure : black_fallback),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, use_alpha_source ? p_alpha_source : black_fallback),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 8, p_lens_flare.is_valid() ? p_lens_flare : black_fallback),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 9, subject_strip),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 10, subject_lut_3d),
	};
	draw_fullscreen_push({}, Color(0.7, 0.9, 0.2), region, p_targets.output_framebuffer, output_pipeline, output_uniforms);
}

} // namespace yutrel
