/**************************************************************************/
/*  auto_exposure_pass.cpp                                                */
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

#include "auto_exposure_pass.h"

#include "screen_space_compute.h"

#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_globals.h"

namespace RendererSceneRenderImplementation {

void AutoExposurePass::History::clear() {
	for (RID resource : { histogram_buffer, exposure_texture }) {
		if (resource.is_valid()) {
			RD::get_singleton()->free_rid(resource);
		}
	}
	histogram_buffer = RID();
	exposure_texture = RID();
	initialized = false;
}

bool AutoExposurePass::render(History &h, RID p_color, Rect2i p_region, const YutrelEnvironmentSettings &p_environment, float p_time_step) {
	ERR_FAIL_COND_V(!histogram.prepare("auto_exposure_histogram.slang") || !adapt.prepare("auto_exposure_adapt.slang"), false);
	RENDER_TIMESTAMP("Yutrel Auto Exposure");
	RD *rd = RD::get_singleton();
	constexpr uint32_t histogram_bytes = 256 * sizeof(uint32_t);
	if (h.histogram_buffer.is_null()) {
		h.histogram_buffer = rd->storage_buffer_create(histogram_bytes);
		ERR_FAIL_COND_V(h.histogram_buffer.is_null(), false);
		rd->set_resource_name(h.histogram_buffer, "Yutrel AutoExposure Histogram");
	}
	if (h.exposure_texture.is_null()) {
		RD::TextureFormat format;
		format.format = RD::DATA_FORMAT_R32G32_SFLOAT;
		format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_UPDATE_BIT;
		h.exposure_texture = rd->texture_create(format, {});
		ERR_FAIL_COND_V(h.exposure_texture.is_null(), false);
		rd->set_resource_name(h.exposure_texture, "Yutrel AutoExposure");
	}
	auto *cache = UniformSetCacheRD::get_singleton();
	const RID histogram_set = cache->get_cache(histogram.shader.get_shader(), 0,
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, p_color), RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, h.histogram_buffer));
	const RID adapt_set = cache->get_cache(adapt.shader.get_shader(), 0,
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, h.histogram_buffer), RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 1, h.exposure_texture));
	ERR_FAIL_COND_V(histogram_set.is_null() || adapt_set.is_null(), false);
	const YutrelScopedLabel pass_label("Yutrel Auto Exposure", Color(0.9, 0.75, 0.35));
	ERR_FAIL_COND_V(rd->buffer_clear(h.histogram_buffer, 0, histogram_bytes) != OK, false);
	ScreenSpaceCompute::dispatch("Auto Exposure Histogram", histogram.pipeline, histogram_set, p_region, p_region.size, RID(), Color(0.9, 0.75, 0.35));
	struct AdaptParams {
		float min_ev, max_ev, compensation, speed_up, speed_down, dt;
		float low_percent, high_percent;
		uint32_t reset;
	};
	const AdaptParams params = { p_environment.auto_exposure_min_ev, p_environment.auto_exposure_max_ev, p_environment.auto_exposure_compensation,
		p_environment.auto_exposure_speed_up, p_environment.auto_exposure_speed_down, p_time_step,
		p_environment.auto_exposure_low_percent, p_environment.auto_exposure_high_percent, !h.initialized };
	static_assert(sizeof(AdaptParams) == 36 && sizeof(Rect2i) == 16);
	ScreenSpaceCompute::dispatch("Auto Exposure Adapt", adapt.pipeline, adapt_set, params, Size2i(256, 1), RID(), Color(0.9, 0.75, 0.35));
	h.initialized = true;
	return true;
}

void AutoExposurePass::draw_debug_overlay(const History &h, const YutrelPipelineTargets &p_targets, const YutrelEnvironmentSettings &p_environment) {
	if (!h.initialized || h.histogram_buffer.is_null() || h.exposure_texture.is_null()) {
		return;
	}
	if (refresh_shader(debug_shader, "auto_exposure_debug.slang")) {
		RD::PipelineColorBlendState blend = RD::PipelineColorBlendState::create_blend();
		blend.attachments.write[0].src_alpha_blend_factor = RD::BLEND_FACTOR_ZERO;
		blend.attachments.write[0].dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
		debug_pipeline.setup(debug_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, blend);
	}
	const RID shader = debug_shader.get_shader();
	ERR_FAIL_COND(shader.is_null());

	const Rect2i region = p_targets.output_region;
	if (region.size.x < 32 || region.size.y < 32) {
		return;
	}
	const int margin = MAX(8, MIN(region.size.x, region.size.y) / 48);
	const int panel_w = CLAMP(region.size.x / 4, 320, 720);
	const int panel_h = CLAMP(panel_w * 3 / 8, 130, 270);
	const int clamped_w = MIN(panel_w, MAX(region.size.x - margin * 2, 16));
	const int clamped_h = MIN(panel_h, MAX(region.size.y - margin * 2, 16));
	const Rect2i panel_rect(
			region.position.x + region.size.x - clamped_w - margin,
			region.position.y + region.size.y - clamped_h - margin,
			clamped_w,
			clamped_h);

	const RID set = UniformSetCacheRD::get_singleton()->get_cache(shader, 0,
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, h.histogram_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, h.exposure_texture));
	ERR_FAIL_COND(set.is_null());

	struct DebugParams {
		float origin[2];
		float size[2];
		float min_ev;
		float max_ev;
		float compensation;
		float low_percent;
		float high_percent;
		uint32_t auto_enabled;
		uint32_t output_linear;
	} push = {
		{ float(panel_rect.position.x), float(panel_rect.position.y) },
		{ float(panel_rect.size.x), float(panel_rect.size.y) },
		p_environment.auto_exposure_min_ev,
		p_environment.auto_exposure_max_ev,
		p_environment.auto_exposure_compensation,
		p_environment.auto_exposure_low_percent,
		p_environment.auto_exposure_high_percent,
		p_environment.auto_exposure_enabled ? 1u : 0u,
		p_targets.output_linear ? 1u : 0u,
	};
	static_assert(sizeof(DebugParams) == 44);
	draw_fullscreen("Yutrel AutoExposure Debug", Color(0.95, 0.8, 0.35), panel_rect, p_targets.output_framebuffer, debug_pipeline, set, &push, sizeof(push));
}

} // namespace RendererSceneRenderImplementation
