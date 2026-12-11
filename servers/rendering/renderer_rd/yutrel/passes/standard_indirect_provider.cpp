/**************************************************************************/
/*  standard_indirect_provider.cpp                                        */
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

#include "standard_indirect_provider.h"

#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/rendering_server_globals.h"

namespace RendererSceneRenderImplementation {

void StandardIndirectProvider::History::clear() {
	ddgi_history.clear();
	rtao_history.clear();
	rt_reflection_history.clear();
}

void StandardIndirectProvider::History::begin_frame(const IndirectLightingInputs &p_inputs) {
	if (p_inputs.environment.gi_mode == GIMode::OFF) {
		ddgi_history.clear();
	}
	if (!p_inputs.environment.rtao_enabled && rtao_history.ao_texture.is_valid()) {
		rtao_history.clear();
	}
	if (!p_inputs.environment.rt_reflection_enabled && rt_reflection_history.get_output().is_valid()) {
		rt_reflection_history.clear();
	}
	if (p_inputs.reset || p_inputs.debug_view == DebugViewMode::PATH_TRACER) {
		rtao_history.has_history = false;
		rt_reflection_history.has_history = false;
	}
}

StandardIndirectProvider::Plan StandardIndirectProvider::_plan(const IndirectLightingInputs &p_inputs) const {
	Plan plan;
	const bool lighting = p_inputs.is_lighting_view();
	const bool indirect_only = p_inputs.debug_view == DebugViewMode::DDGI_INDIRECT;
	plan.reflection = p_inputs.environment.rt_reflection_enabled && p_inputs.has_opaque_draws &&
			(lighting || p_inputs.debug_view == DebugViewMode::RT_REFLECTION) && YutrelRayTracingScene::is_supported(RTReflectionPass::RT_SAMPLED_IMAGES);
	plan.rtao = p_inputs.environment.rtao_enabled && p_inputs.has_opaque_draws &&
			(lighting || indirect_only || p_inputs.debug_view == DebugViewMode::RTAO) && YutrelRayTracingScene::is_supported(2);
	plan.ao_half_resolution = p_inputs.environment.rtao_half_resolution;
	if (p_inputs.environment.gi_mode == GIMode::DDGI) {
		plan.has_volume = YutrelDDGISettings::get(YutrelRayTracingScene::get_scenario(p_inputs.render_data), plan.volume);
		const Vector3 &size = plan.volume.size;
		plan.ddgi = plan.has_volume && size[size.min_axis_index()] > 0 &&
				(lighting || indirect_only || plan.reflection) && YutrelRayTracingScene::is_supported(4);
	}
	return plan;
}

IndirectLightingRequirements StandardIndirectProvider::get_requirements(const IndirectLightingInputs &p_inputs) const {
	const Plan plan = _plan(p_inputs);
	IndirectLightingRequirements requirements;
	requirements.rt_scene = plan.ddgi || plan.rtao || plan.reflection;
	requirements.sky = plan.ddgi || plan.reflection;
	requirements.half_geo = plan.rtao && plan.ao_half_resolution;
	requirements.full_geo = plan.rtao && !plan.ao_half_resolution;
	return requirements;
}

IndirectLightingOutputs StandardIndirectProvider::prepare_indirect(IndirectLightingProvider::History &r_history, const IndirectLightingInputs &p_inputs,
		const IndirectLightingRequirements &, IndirectGeometryPreparer p_prepare_geometry) {
	History &history = static_cast<History &>(r_history);
	const Plan plan = _plan(p_inputs);
	IndirectLightingOutputs outputs;
	outputs.volume_config_version = plan.volume.config_version;
	outputs.world_gi = _prepare_world_gi(history, p_inputs, plan);
	const IndirectLightingGeometry geometry = p_prepare_geometry();
	_prepare_screen_space(history, p_inputs, plan, geometry, outputs);
	return outputs;
}

WorldGIBindings StandardIndirectProvider::_prepare_world_gi(History &r_history, const IndirectLightingInputs &p_inputs, const Plan &p_plan) {
	if (p_plan.ddgi && p_inputs.ibl_ready && p_inputs.rt_ready) {
		RENDER_TIMESTAMP("> Yutrel DDGI");
		const bool ddgi_ready = ddgi_pass.update(r_history.ddgi_history, p_plan.volume, p_inputs.light_snapshot,
				p_inputs.ibl_pass, p_inputs.sky_params, p_inputs.rt_scene, p_inputs.render_data.scene_data->time_step);
		RENDER_TIMESTAMP("< Yutrel DDGI");
		if (ddgi_ready) {
			return r_history.ddgi_history.get_world_bindings();
		}
	}
	if (p_inputs.environment.gi_mode == GIMode::DDGI && !p_plan.has_volume) {
		r_history.ddgi_history.clear();
	}
	if ((p_inputs.is_lighting_view() && (p_inputs.has_opaque_draws || p_inputs.has_transparent_draws || p_inputs.wants_volumetric_indirect)) || p_plan.reflection) {
		return ddgi_pass.get_inactive_ddgi();
	}
	return {};
}

void StandardIndirectProvider::_prepare_screen_space(History &r_history, const IndirectLightingInputs &p_inputs, const Plan &p_plan, const IndirectLightingGeometry &p_geometry, IndirectLightingOutputs &r_outputs) {
	const double time_step = p_inputs.render_data.scene_data->time_step;
	bool rtao_ready = false;
	if (p_plan.rtao && p_geometry.ao_geo.curr_surface.is_valid()) {
		RENDER_TIMESTAMP("> Yutrel RTAO");
		rtao_ready = rtao_pass.render(r_history.rtao_history, p_geometry.ao_geo, p_inputs.targets, p_inputs.frame_buffer,
				p_inputs.frame, p_inputs.environment, p_inputs.rt_scene, time_step);
		RENDER_TIMESTAMP("< Yutrel RTAO");
	}
	if (!rtao_ready) {
		r_history.rtao_history.has_history = false;
	}
	r_outputs.ao_texture = rtao_ready ? r_history.rtao_history.ao_texture : rtao_pass.get_fallback_ao();

	bool reflection_ready = false;
	if (p_plan.reflection && p_inputs.rt_ready && p_inputs.ibl_ready) {
		RENDER_TIMESTAMP("> Yutrel RT Reflection");
		reflection_ready = rt_reflection_pass.render(r_history.rt_reflection_history, p_geometry.half_geo.curr_surface.is_valid() ? &p_geometry.half_geo : nullptr,
				p_inputs.targets, p_inputs.frame_buffer, p_inputs.frame, p_inputs.environment, p_inputs.light_snapshot,
				p_inputs.ibl_pass, p_inputs.sky_params, r_outputs.world_gi, p_inputs.rt_scene, time_step,
				p_inputs.bypass_reflection_denoiser);
		RENDER_TIMESTAMP("< Yutrel RT Reflection");
	}
	if (!reflection_ready) {
		r_history.rt_reflection_history.has_history = false;
	}
	r_outputs.rt_reflection_texture = reflection_ready ? r_history.rt_reflection_history.get_output() : rt_reflection_pass.get_fallback_reflection();
	r_outputs.forward_indirect.ao_texture = r_outputs.ao_texture;
	r_outputs.forward_indirect.use_rtao = rtao_ready;
	if (reflection_ready) {
		r_outputs.forward_indirect.specular_indirect = r_outputs.rt_reflection_texture;
		r_outputs.forward_indirect.use_rt_reflection = true;
		r_outputs.forward_indirect.rt_reflection_max_roughness = p_inputs.environment.rt_reflection_max_roughness;
		r_outputs.forward_indirect.rt_reflection_fade_start = 0.75f * p_inputs.environment.rt_reflection_max_roughness;
	}
	if (reflection_ready && p_inputs.bypass_reflection_denoiser) {
		r_outputs.specular_hit_distance = r_history.rt_reflection_history.raw_reflection;
		r_outputs.specular_hit_in_alpha = true;
	}
}

void StandardIndirectProvider::composite_opaque(const IndirectLightingProvider::History &, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs) {
	const bool indirect_only = p_inputs.debug_view == DebugViewMode::DDGI_INDIRECT;
	if (p_inputs.ibl_ready && p_inputs.has_opaque_draws && (p_inputs.is_lighting_view() || (indirect_only && p_outputs.world_gi.is_active()))) {
		RENDER_TIMESTAMP("Yutrel IBL / Indirect");
		p_inputs.ibl_pass.render(p_inputs.targets, p_inputs.frame_buffer, p_inputs.dfg_lut, p_inputs.sky_params, p_outputs.world_gi,
				p_inputs.environment.rt_reflection_max_roughness, indirect_only);
	}
}

void StandardIndirectProvider::draw_debug_overlay(const IndirectLightingProvider::History &p_history, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs) {
	if (p_inputs.debug_view == DebugViewMode::DDGI_PROBES && p_outputs.world_gi.is_active()) {
		RENDER_TIMESTAMP("Yutrel DDGI Probes");
		ddgi_pass.draw_probes(p_inputs.targets, p_inputs.frame_buffer, static_cast<const History &>(p_history).ddgi_history, p_inputs.environment);
	}
}

} // namespace RendererSceneRenderImplementation
