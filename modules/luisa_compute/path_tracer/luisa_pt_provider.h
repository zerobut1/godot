/**************************************************************************/
/*  luisa_pt_provider.h                                                   */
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

#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"

#include <atomic>
#include <memory>

class LuisaCompute;
class LuisaRDBridge;
class GodotVulkanConfigExt;
class RenderingDevice;

namespace luisa::compute {
class Device;
class Stream;
} // namespace luisa::compute

namespace luisa_pt {

// Owns all LuisaCompute GPU resources (compiled shader, scene bridge, per-viewport
// accumulation images, target wrappers). Lives inside LuisaCompute::State so it is
// deterministically destroyed during LuisaCompute::shutdown() before RD teardown.
class LuisaPathTracerState {
	struct Impl;
	std::unique_ptr<Impl> impl;

public:
	LuisaPathTracerState(RenderingDevice *p_rd, GodotVulkanConfigExt *p_config,
			luisa::compute::Device *p_device, luisa::compute::Stream *p_stream, LuisaRDBridge *p_bridge);
	~LuisaPathTracerState();

	LuisaPathTracerState(const LuisaPathTracerState &) = delete;
	LuisaPathTracerState &operator=(const LuisaPathTracerState &) = delete;

	void erase_viewport(uint64_t p_viewport_id);
	void reset_viewport(uint64_t p_viewport_id);
	bool dispatch(uint64_t p_viewport_id, RID p_curr_surface, RID p_specular_hit_distance,
			const yutrel::IndirectLightingInputs &p_inputs);
};

// Yutrel IndirectLightingProvider adapter registered via ExternalIndirectProviderRegistry.
// Holds ZERO LuisaCompute GPU objects; History owns only Godot RIDs and a viewport_id
// key, guaranteeing safe destruction even after uninitialize_luisa_compute_module().
class LuisaPathTracerProvider final : public yutrel::IndirectLightingProvider {
	LuisaCompute *owner = nullptr;
	mutable std::atomic<uint64_t> next_viewport_id{ 1 };

public:
	struct History final : public yutrel::IndirectLightingProvider::History {
		uint64_t viewport_id = 0;
		RID curr_surface; // Borrowed for the current frame only.
		RID specular_hit_distance;
		Size2i spec_hit_size;

		explicit History(uint64_t p_id) :
				viewport_id(p_id) {}
		~History() override;

		void begin_frame(const yutrel::IndirectLightingInputs &p_inputs) override;
		void clear() override;
	};

	explicit LuisaPathTracerProvider(LuisaCompute *p_owner) :
			owner(p_owner) {}

	std::unique_ptr<yutrel::IndirectLightingProvider::History> create_history() const override {
		return std::make_unique<History>(next_viewport_id.fetch_add(1, std::memory_order_relaxed));
	}

	yutrel::IndirectLightingRequirements get_requirements(const yutrel::IndirectLightingInputs &p_inputs) const override;
	yutrel::IndirectLightingOutputs prepare_indirect(yutrel::IndirectLightingProvider::History &r_history,
			const yutrel::IndirectLightingInputs &p_inputs,
			const yutrel::IndirectLightingRequirements &p_requirements,
			yutrel::IndirectGeometryPreparer p_prepare_geometry) override;
	void composite_opaque(const yutrel::IndirectLightingProvider::History &p_history,
			const yutrel::IndirectLightingInputs &p_inputs,
			const yutrel::IndirectLightingOutputs &p_outputs) override;
};

} // namespace luisa_pt
