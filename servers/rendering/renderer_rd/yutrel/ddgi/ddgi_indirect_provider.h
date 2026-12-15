/**************************************************************************/
/*  ddgi_indirect_provider.h                                              */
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

#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"
#include "servers/rendering/renderer_rd/yutrel/passes/standard_indirect_provider.h"

namespace yutrel {

// Handles GIMode::DDGI (world-space DDGI probe volume + optional RTAO & RT Reflections).
class DDGIIndirectProvider final : public IndirectLightingProvider {
	StandardIndirectProvider &standard_provider;
	DDGIPass ddgi_pass;

public:
	class History final : public IndirectLightingProvider::History {
		friend class DDGIIndirectProvider;

		DDGIPass::History ddgi_history;
		RTAOPass::History rtao_history;
		RTReflectionPass::History rt_reflection_history;
		bool world_gi_active = false;

	public:
		void begin_frame(const IndirectLightingInputs &p_inputs) override;
		void clear() override;
	};

	explicit DDGIIndirectProvider(StandardIndirectProvider &p_standard_provider) :
			standard_provider(p_standard_provider) {}

	std::unique_ptr<IndirectLightingProvider::History> create_history() const override { return std::make_unique<History>(); }
	bool handles_debug_view(DebugViewMode p_mode) const override { return p_mode == DebugViewMode::DDGI_INDIRECT; }
	IndirectLightingRequirements get_requirements(const IndirectLightingInputs &p_inputs) const override;
	IndirectLightingOutputs prepare_indirect(IndirectLightingProvider::History &r_history, const IndirectLightingInputs &p_inputs,
			const IndirectLightingRequirements &p_requirements, IndirectGeometryPreparer p_prepare_geometry) override;
	void composite_opaque(const IndirectLightingProvider::History &p_history, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs) override;
	bool render_debug_view(const IndirectLightingProvider::History &p_history, const IndirectLightingInputs &p_inputs) override;
	void render_post_tonemap_overlay(const IndirectLightingProvider::History &p_history, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs) override;

private:
	struct Plan {
		DDGISettings volume;
		bool has_volume = false;
		bool ddgi = false;
		bool rtao = false;
		bool reflection = false;
		bool ao_half_resolution = false;
	};

	Plan _plan(const IndirectLightingInputs &p_inputs) const;
	WorldGIBindings _prepare_world_gi(History &r_history, const IndirectLightingInputs &p_inputs, const Plan &p_plan);
};

} // namespace yutrel
