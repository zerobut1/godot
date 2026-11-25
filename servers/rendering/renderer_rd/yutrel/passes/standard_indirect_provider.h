/**************************************************************************/
/*  standard_indirect_provider.h                                          */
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

#include "ddgi_pass.h"
#include "indirect_lighting_provider.h"
#include "rt_reflection_pass.h"
#include "rtao_pass.h"

namespace RendererSceneRenderImplementation {

class StandardIndirectProvider {
	DDGIPass ddgi_pass;
	RTAOPass rtao_pass;
	RTReflectionPass rt_reflection_pass;

public:
	class History {
		friend class StandardIndirectProvider;

		DDGIPass::History ddgi_history;
		RTAOPass::History rtao_history;
		RTReflectionPass::History rt_reflection_history;

	public:
		void begin_frame(const IndirectLightingInputs &p_inputs);
		void clear();
	};

	class Requirements {
		friend class StandardIndirectProvider;

		YutrelDDGISettings volume;
		bool has_volume = false;
		bool ddgi = false;
		bool rtao = false;
		bool reflection = false;
		bool ao_half_resolution = false;

	public:
		bool needs_rt_scene() const { return ddgi || rtao || reflection; }
		bool needs_sky() const { return ddgi || reflection; }
		bool needs_half_geo() const { return rtao && ao_half_resolution; }
		bool needs_full_geo() const { return rtao && !ao_half_resolution; }
		bool needs_frame_history() const { return false; }
		bool needs_hzb() const { return false; }
	};

	Requirements get_requirements(const IndirectLightingInputs &p_inputs) const;

	// Let the host dispatch shared geometry once, between world GI and screen-space lighting.
	template <typename PrepareGeometry>
	IndirectLightingOutputs prepare_indirect(History &r_history, const IndirectLightingInputs &p_inputs, const Requirements &p_requirements, PrepareGeometry p_prepare_geometry) {
		IndirectLightingOutputs outputs;
		outputs.volume_config_version = p_requirements.volume.config_version;
		outputs.world_gi = _prepare_world_gi(r_history, p_inputs, p_requirements);
		const IndirectLightingGeometry geometry = p_prepare_geometry();
		_prepare_screen_space(r_history, p_inputs, p_requirements, geometry, outputs);
		return outputs;
	}

	void composite_opaque(const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs);
	void draw_debug_overlay(const History &p_history, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs);

private:
	WorldGIBindings _prepare_world_gi(History &r_history, const IndirectLightingInputs &p_inputs, const Requirements &p_requirements);
	void _prepare_screen_space(History &r_history, const IndirectLightingInputs &p_inputs, const Requirements &p_requirements, const IndirectLightingGeometry &p_geometry, IndirectLightingOutputs &r_outputs);
};

} // namespace RendererSceneRenderImplementation
