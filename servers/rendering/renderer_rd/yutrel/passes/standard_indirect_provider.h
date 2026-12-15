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

#include "indirect_lighting_provider.h"
#include "rt_reflection_pass.h"
#include "rtao_pass.h"

namespace yutrel {

// Handles GIMode::OFF (Sky/IBL + optional standalone RTAO & RT Reflections).
class StandardIndirectProvider : public IndirectLightingProvider {
	RTAOPass rtao_pass;
	RTReflectionPass rt_reflection_pass;

public:
	class History : public IndirectLightingProvider::History {
		friend class StandardIndirectProvider;

		RTAOPass::History rtao_history;
		RTReflectionPass::History rt_reflection_history;

	public:
		void begin_frame(const IndirectLightingInputs &p_inputs) override;
		void clear() override;
	};

	std::unique_ptr<IndirectLightingProvider::History> create_history() const override { return std::make_unique<History>(); }
	IndirectLightingRequirements get_requirements(const IndirectLightingInputs &p_inputs) const override;
	IndirectLightingOutputs prepare_indirect(IndirectLightingProvider::History &r_history, const IndirectLightingInputs &p_inputs,
			const IndirectLightingRequirements &p_requirements, IndirectGeometryPreparer p_prepare_geometry) override;
	void composite_opaque(const IndirectLightingProvider::History &p_history, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs) override;

	void prepare_screen_space(RTAOPass::History &r_rtao_history, RTReflectionPass::History &r_reflection_history,
			const IndirectLightingInputs &p_inputs, bool p_want_rtao, bool p_want_reflection,
			const IndirectLightingGeometry &p_geometry, IndirectLightingOutputs &r_outputs);

private:
	struct Plan {
		bool rtao = false;
		bool reflection = false;
		bool ao_half_resolution = false;
	};

	Plan _plan(const IndirectLightingInputs &p_inputs) const;
};

} // namespace yutrel
