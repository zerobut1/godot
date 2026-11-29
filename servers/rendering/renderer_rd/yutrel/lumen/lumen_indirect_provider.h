/**************************************************************************/
/*  lumen_indirect_provider.h                                             */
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

#include "core/templates/pair.h"
#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"

#include <memory>

namespace RendererSceneRenderImplementation {

class LumenMeshCardsCache;

class LumenIndirectProvider : public IndirectLightingProvider {
	struct SharedResources;
	struct Resources;
	// Scene caches are shared per scenario + visibility layer mask. Screen probes and their history belong to the viewport.
	HashMap<Pair<uint64_t, uint32_t>, ObjectID> scenario_worlds;
	std::unique_ptr<LumenMeshCardsCache> mesh_cards_cache;

	Ref<SharedResources> _acquire_scenario_world(const Pair<uint64_t, uint32_t> &p_world_key);

public:
	LumenIndirectProvider();
	~LumenIndirectProvider() override;

	class History : public IndirectLightingProvider::History {
		friend class LumenIndirectProvider;
		Ref<Resources> resources;

	public:
		void begin_frame(const IndirectLightingInputs &p_inputs) override;
		void clear() override;
		~History() override;
	};

	std::unique_ptr<IndirectLightingProvider::History> create_history() const override;
	bool handles_debug_view(DebugViewMode p_mode) const override;
	IndirectLightingRequirements get_requirements(const IndirectLightingInputs &p_inputs) const override;
	IndirectLightingOutputs prepare_indirect(IndirectLightingProvider::History &r_history, const IndirectLightingInputs &p_inputs,
			const IndirectLightingRequirements &p_requirements, IndirectGeometryPreparer p_prepare_geometry) override;
	void composite_opaque(const IndirectLightingProvider::History &p_history, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs) override;
	bool render_debug_view(const IndirectLightingProvider::History &p_history, const IndirectLightingInputs &p_inputs) override;
	void draw_debug_overlay(const IndirectLightingProvider::History &p_history, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs) override;
};

} // namespace RendererSceneRenderImplementation
