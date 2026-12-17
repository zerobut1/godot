/**************************************************************************/
/*  fog_pass.cpp                                                          */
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

#include "fog_pass.h"

#include "servers/rendering/renderer_rd/framebuffer_cache_rd.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

namespace yutrel {

namespace {

using Uniform = RD::Uniform;

Vector<uint8_t> make_rgba16f_pixel(uint16_t p_r, uint16_t p_g, uint16_t p_b, uint16_t p_a) {
	Vector<uint8_t> data;
	data.resize(8);
	uint16_t vals[4] = { p_r, p_g, p_b, p_a };
	memcpy(data.ptrw(), vals, sizeof(vals));
	return data;
}

} // namespace

FogPass::~FogPass() {
	if (RD *rd = RD::get_singleton()) {
		for (const RID rid : { uniforms_buffer, dummy_inscatter_3d, dummy_transmittance_3d, dummy_ap_3d, dummy_cloud_color_2d, dummy_cloud_depth_2d, linear_clamp_sampler }) {
			if (rid.is_valid()) {
				rd->free_rid(rid);
			}
		}
	}
}

bool FogPass::_initialize_resources() {
	if (uniforms_buffer.is_valid() && dummy_inscatter_3d.is_valid() && dummy_transmittance_3d.is_valid() && dummy_ap_3d.is_valid() &&
			dummy_cloud_color_2d.is_valid() && dummy_cloud_depth_2d.is_valid() && linear_clamp_sampler.is_valid()) {
		return true;
	}
	const ScopedGpuLabel init_label("Yutrel Fog Init");
	RD *rd = RD::get_singleton();
	if (uniforms_buffer.is_null()) {
		Vector<uint8_t> zero;
		zero.resize(sizeof(FogUniformsGPU));
		zero.fill(0);
		uniforms_buffer = rd->uniform_buffer_create(sizeof(FogUniformsGPU), zero);
		ERR_FAIL_COND_V(uniforms_buffer.is_null(), false);
		rd->set_resource_name(uniforms_buffer, "Yutrel Fog Uniforms UBO");
	}

	if (dummy_inscatter_3d.is_null()) {
		RD::TextureFormat fmt;
		fmt.texture_type = RD::TEXTURE_TYPE_3D;
		fmt.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		fmt.width = 1;
		fmt.height = 1;
		fmt.depth = 1;
		fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		// (0, 0, 0, 1.0 in fp16 = 0x3C00)
		dummy_inscatter_3d = rd->texture_create(fmt, {}, { make_rgba16f_pixel(0x0000, 0x0000, 0x0000, 0x3C00) });
		ERR_FAIL_COND_V(dummy_inscatter_3d.is_null(), false);
		rd->set_resource_name(dummy_inscatter_3d, "Yutrel Fog Dummy Inscatter 3D");
	}

	if (dummy_transmittance_3d.is_null()) {
		RD::TextureFormat fmt;
		fmt.texture_type = RD::TEXTURE_TYPE_3D;
		fmt.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
		fmt.width = 1;
		fmt.height = 1;
		fmt.depth = 1;
		fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		dummy_transmittance_3d = rd->texture_create(fmt, {}, { Vector<uint8_t>{ 255, 255, 255, 255 } });
		ERR_FAIL_COND_V(dummy_transmittance_3d.is_null(), false);
		rd->set_resource_name(dummy_transmittance_3d, "Yutrel Fog Dummy Transmittance 3D");
	}

	if (dummy_ap_3d.is_null()) {
		RD::TextureFormat fmt;
		fmt.texture_type = RD::TEXTURE_TYPE_3D;
		fmt.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		fmt.width = 1;
		fmt.height = 1;
		fmt.depth = 1;
		fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		dummy_ap_3d = rd->texture_create(fmt, {}, { make_rgba16f_pixel(0x0000, 0x0000, 0x0000, 0x3C00) });
		ERR_FAIL_COND_V(dummy_ap_3d.is_null(), false);
		rd->set_resource_name(dummy_ap_3d, "Yutrel Fog Dummy AP 3D");
	}

	if (dummy_cloud_color_2d.is_null()) {
		RD::TextureFormat fmt;
		fmt.texture_type = RD::TEXTURE_TYPE_2D;
		fmt.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		fmt.width = 1;
		fmt.height = 1;
		fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		dummy_cloud_color_2d = rd->texture_create(fmt, {}, { make_rgba16f_pixel(0x0000, 0x0000, 0x0000, 0x3C00) });
		ERR_FAIL_COND_V(dummy_cloud_color_2d.is_null(), false);
		rd->set_resource_name(dummy_cloud_color_2d, "Yutrel Fog Dummy Cloud Color 2D");
	}

	if (dummy_cloud_depth_2d.is_null()) {
		RD::TextureFormat fmt;
		fmt.texture_type = RD::TEXTURE_TYPE_2D;
		fmt.format = RD::DATA_FORMAT_R32_SFLOAT;
		fmt.width = 1;
		fmt.height = 1;
		fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		Vector<uint8_t> zero_f32;
		zero_f32.resize(4);
		zero_f32.fill(0);
		dummy_cloud_depth_2d = rd->texture_create(fmt, {}, { zero_f32 });
		ERR_FAIL_COND_V(dummy_cloud_depth_2d.is_null(), false);
		rd->set_resource_name(dummy_cloud_depth_2d, "Yutrel Fog Dummy Cloud Depth 2D");
	}

	if (linear_clamp_sampler.is_null()) {
		RD::SamplerState s;
		s.mag_filter = RD::SAMPLER_FILTER_LINEAR;
		s.min_filter = RD::SAMPLER_FILTER_LINEAR;
		s.mip_filter = RD::SAMPLER_FILTER_NEAREST;
		s.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		s.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		s.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		linear_clamp_sampler = rd->sampler_create(s);
		ERR_FAIL_COND_V(linear_clamp_sampler.is_null(), false);
	}

	if (active_inscatter_3d.is_null()) {
		active_inscatter_3d = dummy_inscatter_3d;
	}
	if (active_transmittance_3d.is_null()) {
		active_transmittance_3d = dummy_transmittance_3d;
	}
	if (active_ap_3d.is_null()) {
		active_ap_3d = dummy_ap_3d;
	}
	return true;
}

bool FogPass::_prepare_shaders() {
	if (refresh_shader(composite_shader, "fog/fog_composite.slang", false, {}, -1)) {
		RD::PipelineDepthStencilState depth;
		depth.enable_depth_test = false;
		depth.enable_depth_write = false;

		RD::PipelineColorBlendState blend;
		blend.attachments.resize(1);
		auto &a = blend.attachments.write[0];
		a.enable_blend = true;
		a.src_color_blend_factor = RD::BLEND_FACTOR_ONE;
		a.dst_color_blend_factor = RD::BLEND_FACTOR_SRC_ALPHA;
		a.color_blend_op = RD::BLEND_OP_ADD;
		a.src_alpha_blend_factor = RD::BLEND_FACTOR_ZERO;
		a.dst_alpha_blend_factor = RD::BLEND_FACTOR_SRC_ALPHA;
		a.alpha_blend_op = RD::BLEND_OP_ADD;
		a.write_r = a.write_g = a.write_b = a.write_a = true;
		composite_pipeline.setup(composite_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, depth, blend, 0);
	}
	if (refresh_shader(dual_src_shader, "fog/fog_composite_dual_src.slang", false, {}, -1)) {
		RD::PipelineDepthStencilState depth;
		depth.enable_depth_test = false;
		depth.enable_depth_write = false;

		RD::PipelineColorBlendState blend;
		blend.attachments.resize(1);
		auto &a = blend.attachments.write[0];
		a.enable_blend = true;
		a.src_color_blend_factor = RD::BLEND_FACTOR_ONE;
		a.dst_color_blend_factor = RD::BLEND_FACTOR_SRC1_COLOR;
		a.color_blend_op = RD::BLEND_OP_ADD;
		a.src_alpha_blend_factor = RD::BLEND_FACTOR_ZERO;
		a.dst_alpha_blend_factor = RD::BLEND_FACTOR_SRC1_ALPHA;
		a.alpha_blend_op = RD::BLEND_OP_ADD;
		a.write_r = a.write_g = a.write_b = a.write_a = true;
		dual_src_pipeline.setup(dual_src_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, depth, blend, 0);
	}
	return composite_shader.get_shader().is_valid();
}

bool FogPass::ensure_resources() {
	return _initialize_resources();
}

void FogPass::update_disabled() {
	if (!_initialize_resources()) {
		return;
	}
	if (!is_disabled_state) {
		FogUniformsGPU zero = {};
		const ScopedGpuLabel upload_label("Yutrel Fog Reset Uniforms");
		RD::get_singleton()->buffer_update(uniforms_buffer, 0, sizeof(zero), &zero);
		is_disabled_state = true;
	}
	active_inscatter_3d = dummy_inscatter_3d;
	active_transmittance_3d = dummy_transmittance_3d;
	active_ap_3d = dummy_ap_3d;
	active_colored_transmittance = false;
}

void FogPass::update_uniforms(const FogUniformsGPU &p_uniforms, RID p_inscatter_3d, RID p_transmittance_3d, RID p_ap_3d, bool p_colored_transmittance) {
	if (!_initialize_resources()) {
		return;
	}
	const ScopedGpuLabel upload_label("Yutrel Fog Uniforms");
	RD::get_singleton()->buffer_update(uniforms_buffer, 0, sizeof(p_uniforms), &p_uniforms);
	active_inscatter_3d = p_inscatter_3d.is_valid() ? p_inscatter_3d : dummy_inscatter_3d;
	active_transmittance_3d = p_transmittance_3d.is_valid() ? p_transmittance_3d : dummy_transmittance_3d;
	active_ap_3d = p_ap_3d.is_valid() ? p_ap_3d : dummy_ap_3d;
	active_colored_transmittance = p_colored_transmittance;
	is_disabled_state = false;
}

void FogPass::clear_transient_volumes() {
	if (dummy_inscatter_3d.is_valid()) {
		active_inscatter_3d = dummy_inscatter_3d;
	}
	if (dummy_transmittance_3d.is_valid()) {
		active_transmittance_3d = dummy_transmittance_3d;
	}
	if (dummy_ap_3d.is_valid()) {
		active_ap_3d = dummy_ap_3d;
	}
}

void FogPass::render(const SceneTextures &p_targets, RID p_frame_buffer, bool p_aerial_perspective_applied, RID p_cloud_color, RID p_cloud_depth) {
	if (!_initialize_resources() || !_prepare_shaders()) {
		return;
	}
	RD *rd = RD::get_singleton();
	const bool use_dual_src = active_colored_transmittance && dual_src_shader.get_shader().is_valid();
	const RID shader = use_dual_src ? dual_src_shader.get_shader() : composite_shader.get_shader();
	PipelineCacheRD &pipeline_cache = use_dual_src ? dual_src_pipeline : composite_pipeline;

	const RID fb = FramebufferCacheRD::get_singleton()->get_cache(p_targets.scene_color);
	ERR_FAIL_COND(fb.is_null());
	const RID pipeline = pipeline_cache.get_render_pipeline(RD::INVALID_ID, rd->framebuffer_get_format(fb));
	ERR_FAIL_COND(pipeline.is_null());

	const RID inscatter = (active_inscatter_3d.is_valid() && rd->texture_is_valid(active_inscatter_3d)) ? active_inscatter_3d : dummy_inscatter_3d;
	const RID transmittance = (active_transmittance_3d.is_valid() && rd->texture_is_valid(active_transmittance_3d)) ? active_transmittance_3d : dummy_transmittance_3d;
	const RID ap = (!p_aerial_perspective_applied && active_ap_3d.is_valid() && rd->texture_is_valid(active_ap_3d)) ? active_ap_3d : dummy_ap_3d;
	const bool has_clouds = p_cloud_color.is_valid() && p_cloud_depth.is_valid() && rd->texture_is_valid(p_cloud_color) && rd->texture_is_valid(p_cloud_depth);

	const LocalVector<Uniform> uniforms = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, uniforms_buffer),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_targets.scene_depth),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, inscatter),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, transmittance),
		// Use the identity volume only for the fullscreen pass. Transparent
		// materials still sample aerial perspective at their own depth.
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, ap),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 6, linear_clamp_sampler),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, has_clouds ? p_cloud_color : dummy_cloud_color_2d),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 8, has_clouds ? p_cloud_depth : dummy_cloud_depth_2d),
	};
	const RID set = UniformSetCacheRD::get_singleton()->get_cache_vec(shader, 0, uniforms);
	ERR_FAIL_COND(set.is_null());

	struct FogCompositePush {
		uint32_t has_clouds;
		uint32_t pad[3];
	};
	const FogCompositePush push = { has_clouds ? 1u : 0u, { 0u, 0u, 0u } };

	const ScopedGpuLabel pass_label(use_dual_src ? Span<char>("Yutrel FogPass (DualSrc RGB)") : Span<char>("Yutrel FogPass"), Color(0.55, 0.78, 0.92));
	const RD::DrawListID list = rd->draw_list_begin(fb, RD::DRAW_DEFAULT_ALL, {}, 0.0f, 0, p_targets.region);
	rd->draw_list_bind_render_pipeline(list, pipeline);
	rd->draw_list_bind_uniform_set(list, set, 0);
	rd->draw_list_set_push_constant(list, &push, sizeof(push));
	rd->draw_list_draw(list, false, 1, 3);
	rd->draw_list_end();
}

void FogPass::append_inline_uniforms(LocalVector<RD::Uniform> &r_uniforms) const {
	if (uniforms_buffer.is_null()) {
		return;
	}
	RD *rd = RD::get_singleton();
	const RID inscatter = (active_inscatter_3d.is_valid() && rd && rd->texture_is_valid(active_inscatter_3d)) ? active_inscatter_3d : dummy_inscatter_3d;
	const RID transmittance = (active_transmittance_3d.is_valid() && rd && rd->texture_is_valid(active_transmittance_3d)) ? active_transmittance_3d : dummy_transmittance_3d;
	const RID ap = (active_ap_3d.is_valid() && rd && rd->texture_is_valid(active_ap_3d)) ? active_ap_3d : dummy_ap_3d;
	r_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 27, uniforms_buffer));
	r_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 28, inscatter));
	r_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 29, transmittance));
	r_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 30, ap));
}

} // namespace yutrel
