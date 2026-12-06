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

class LumenBlueNoise;
class LumenMeshCardsCache;

class LumenIndirectProvider : public IndirectLightingProvider {
	struct SharedWorldKey {
		uint64_t scenario_id = 0;
		uint32_t layer_mask = 0;
		int atlas_size = 0;
		bool compress = false;

		bool operator==(const SharedWorldKey &p_other) const {
			return scenario_id == p_other.scenario_id && layer_mask == p_other.layer_mask &&
					atlas_size == p_other.atlas_size && compress == p_other.compress;
		}
		bool operator!=(const SharedWorldKey &p_other) const { return !(*this == p_other); }
		uint32_t hash() const {
			uint32_t h = hash_murmur3_one_64(scenario_id);
			h = hash_murmur3_one_32(layer_mask, h);
			h = hash_murmur3_one_32((uint32_t(atlas_size) << 1) | uint32_t(compress), h);
			return hash_fmix32(h);
		}
	};

	struct SharedResources;
	struct Resources;
	// Scene caches are shared per scenario + visibility layer mask + compatible surface-cache atlas config.
	// Screen probes and their history belong to the viewport.
	HashMap<SharedWorldKey, ObjectID> scenario_worlds;
	std::unique_ptr<LumenMeshCardsCache> mesh_cards_cache;
	std::unique_ptr<LumenBlueNoise> blue_noise;

	Ref<SharedResources> _acquire_scenario_world(const SharedWorldKey &p_world_key);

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
