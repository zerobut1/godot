/**************************************************************************/
/*  ddgi_indirect_provider.cpp                                            */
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

#include "ddgi_indirect_provider.h"

#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_rd/yutrel/passes/tonemap_pass.h"
#include "servers/rendering/rendering_server_globals.h"

namespace yutrel {

void DDGIIndirectProvider::History::clear() {
	ddgi_history.clear();
	rtao_history.clear();
	rt_reflection_history.clear();
	world_gi_active = false;
}

void DDGIIndirectProvider::History::begin_frame(const IndirectLightingInputs &p_inputs) {
	if (!p_inputs.environment.rtao_enabled && rtao_history.ao_texture.is_valid()) {
		rtao_history.clear();
	}
	if (!p_inputs.environment.rt_reflection_enabled && rt_reflection_history.get_output().is_valid()) {
		rt_reflection_history.clear();
	}
	if (p_inputs.reset) {
		rtao_history.has_history = false;
		rt_reflection_history.has_history = false;
	}
	world_gi_active = false;
}

DDGIIndirectProvider::Plan DDGIIndirectProvider::_plan(const IndirectLightingInputs &p_inputs) const {
	Plan plan;
	const bool lighting = p_inputs.is_lighting_view();
	const bool indirect_only = p_inputs.debug_view == DebugViewMode::DDGI_INDIRECT;
	plan.reflection = p_inputs.environment.rt_reflection_enabled && p_inputs.has_opaque_draws &&
			(lighting || p_inputs.debug_view == DebugViewMode::RT_REFLECTION) && RayTracingScene::is_supported(RTReflectionPass::RT_SAMPLED_IMAGES);
	plan.rtao = p_inputs.environment.rtao_enabled && p_inputs.has_opaque_draws &&
			(lighting || indirect_only || p_inputs.debug_view == DebugViewMode::RTAO) && RayTracingScene::is_supported(2);
	plan.ao_half_resolution = p_inputs.environment.rtao_half_resolution;
	plan.has_volume = DDGISettings::get(RayTracingScene::get_scenario(p_inputs.render_data), plan.volume);
	const Vector3 &size = plan.volume.size;
	plan.ddgi = plan.has_volume && size[size.min_axis_index()] > 0 &&
			(lighting || indirect_only || plan.reflection) && RayTracingScene::is_supported(5);
	return plan;
}

IndirectLightingRequirements DDGIIndirectProvider::get_requirements(const IndirectLightingInputs &p_inputs) const {
	const Plan plan = _plan(p_inputs);
	IndirectLightingRequirements requirements;
	requirements.rt_scene = plan.ddgi || plan.rtao || plan.reflection;
	requirements.sky = plan.ddgi || plan.reflection;
	requirements.half_geo = plan.rtao && plan.ao_half_resolution;
	requirements.full_geo = plan.rtao && !plan.ao_half_resolution;
	return requirements;
}

IndirectLightingOutputs DDGIIndirectProvider::prepare_indirect(IndirectLightingProvider::History &r_history, const IndirectLightingInputs &p_inputs,
		const IndirectLightingRequirements &, IndirectGeometryPreparer p_prepare_geometry) {
	History &history = static_cast<History &>(r_history);
	const Plan plan = _plan(p_inputs);
	IndirectLightingOutputs outputs;
	outputs.indirect_state_hash = plan.volume.config_version;
	outputs.world_gi = _prepare_world_gi(history, p_inputs, plan);
	history.world_gi_active = outputs.world_gi.is_active();
	const IndirectLightingGeometry geometry = p_prepare_geometry();
	standard_provider.prepare_screen_space(history.rtao_history, history.rt_reflection_history, p_inputs, plan.rtao, plan.reflection, geometry, outputs);
	return outputs;
}

WorldGIBindings DDGIIndirectProvider::_prepare_world_gi(History &r_history, const IndirectLightingInputs &p_inputs, const Plan &p_plan) {
	if (p_plan.ddgi && p_inputs.ibl_ready && p_inputs.rt_ready) {
		RENDER_TIMESTAMP("> Yutrel DDGI");
		const bool ddgi_ready = ddgi_pass.update(r_history.ddgi_history, p_plan.volume, p_inputs.light_snapshot,
				p_inputs.ibl_pass, p_inputs.sky_params, p_inputs.rt_scene, p_inputs.render_data.scene_data->time_step);
		RENDER_TIMESTAMP("< Yutrel DDGI");
		if (ddgi_ready) {
			return r_history.ddgi_history.get_world_bindings();
		}
	}
	if (!p_plan.has_volume) {
		r_history.ddgi_history.clear();
	}
	return p_inputs.inactive_world_gi;
}

void DDGIIndirectProvider::composite_opaque(const IndirectLightingProvider::History &, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs) {
	if (p_inputs.ibl_ready && p_inputs.has_opaque_draws && p_inputs.is_lighting_view()) {
		RENDER_TIMESTAMP("Yutrel IBL / Indirect");
		p_inputs.ibl_pass.render(p_inputs.targets, p_inputs.frame_buffer, p_inputs.dfg_lut, p_inputs.sky_params, p_outputs.world_gi,
				p_inputs.environment.rt_reflection_max_roughness, false);
	}
}

bool DDGIIndirectProvider::render_debug_view(const IndirectLightingProvider::History &p_history, const IndirectLightingInputs &p_inputs) {
	const History &history = static_cast<const History &>(p_history);
	if (p_inputs.debug_view != DebugViewMode::DDGI_INDIRECT || !history.world_gi_active || !p_inputs.tonemap_pass) {
		return false;
	}
	RD *rd = RD::get_singleton();
	const SceneTextures &targets = p_inputs.targets;
	{
		const ScopedGpuLabel clear_label("Yutrel Clear DDGI Indirect Debug", Color(0.3, 0.3, 0.4));
		rd->draw_list_begin(targets.lighting_framebuffer, RD::DRAW_CLEAR_COLOR_0, { Color(0, 0, 0, 1) }, 0.0f, 0, targets.region);
		rd->draw_list_end();
	}
	if (p_inputs.ibl_ready && p_inputs.has_opaque_draws) {
		RENDER_TIMESTAMP("Yutrel DDGI Indirect Debug");
		p_inputs.ibl_pass.render(targets, p_inputs.frame_buffer, p_inputs.dfg_lut, p_inputs.sky_params,
				history.ddgi_history.get_world_bindings(), p_inputs.environment.rt_reflection_max_roughness, true);
	}
	p_inputs.tonemap_pass->render(targets, p_inputs.environment, targets.scene_color, targets.output_region, p_inputs.frame.frame_index);
	return true;
}

void DDGIIndirectProvider::render_post_tonemap_overlay(const IndirectLightingProvider::History &p_history, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs) {
	if (p_inputs.debug_view == DebugViewMode::DDGI_PROBES && p_outputs.world_gi.is_active()) {
		RENDER_TIMESTAMP("Yutrel DDGI Probes");
		ddgi_pass.draw_probes(p_inputs.targets, p_inputs.frame_buffer, static_cast<const History &>(p_history).ddgi_history, p_inputs.environment);
	}
}

} // namespace yutrel
