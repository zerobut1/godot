/**************************************************************************/
/*  indirect_lighting_provider.h                                          */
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

#include "frame_history_pass.h"
#include "hzb_pass.h"
#include "rt_geometry_history_pass.h"

#include "core/object/ref_counted.h"
#include "servers/rendering/renderer_rd/yutrel/environment_settings.h"
#include "servers/rendering/renderer_rd/yutrel/gpu_types.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"
#include "servers/rendering/renderer_rd/yutrel/viewport_settings.h"
#include "servers/rendering/renderer_rd/yutrel/world_gi.h"

#include <memory>

class RenderDataRD;

namespace yutrel {

class IBLPass;
class LightFunctionPass;
class MaterialSystem;
struct LightSnapshot;
class RayTracingScene;

// Viewports share renderer resources while at least one history holds a strong reference.
// The render thread owns the weak ID and only assigns instances of T to it.
template <typename T>
Ref<T> acquire_indirect_resources(ObjectID &r_id) {
	if (r_id.is_valid()) {
		if (T *existing = static_cast<T *>(ObjectDB::get_instance(r_id))) {
			return Ref<T>(existing);
		}
	}
	Ref<T> resources;
	resources.instantiate();
	r_id = resources->get_instance_id();
	return resources;
}

// Host-owned frame resources. The host prepares the sky and updates the shared RT scene.
struct IndirectLightingInputs {
	const RenderDataRD &render_data;
	const SceneTextures &targets;
	RID frame_buffer;
	const FrameData &frame;
	const EnvironmentSettings &environment;
	DebugViewMode debug_view;
	const LightSnapshot &light_snapshot;
	IBLPass &ibl_pass;
	const SkyParams &sky_params;
	RayTracingScene &rt_scene;
	bool reset;
	MaterialSystem *material_system = nullptr;
	LightFunctionPass *light_function_pass = nullptr;

	FrameHistoryView frame_history = {};
	HZBPass::View hzb = {};
	RID dfg_lut = RID();
	RID blue_noise = RID();
	bool has_opaque_draws = false;
	bool has_transparent_draws = false;
	bool wants_volumetric_indirect = false;
	bool ibl_ready = false;
	bool rt_ready = false;
	bool bypass_reflection_denoiser = false;

	bool is_lighting_view() const {
		return debug_view == DebugViewMode::FINAL || debug_view == DebugViewMode::AUTO_EXPOSURE || debug_view == DebugViewMode::DDGI_PROBES || debug_view == DebugViewMode::LIGHTING || debug_view == DebugViewMode::SUBSURFACE_DIFFUSE;
	}
};

// All views borrow the host's shared RT geometry for this frame.
struct IndirectLightingGeometry {
	const RTGeometryHistoryPass::View &ao_geo;
	const RTGeometryHistoryPass::View &half_geo;
	const RTGeometryHistoryPass::View &full_geo;
};

struct IndirectGeometryPreparer {
	IndirectLightingGeometry (*callback)(void *) = nullptr;
	void *userdata = nullptr;

	IndirectLightingGeometry operator()() const { return callback(userdata); }
};

struct IndirectLightingRequirements {
	bool rt_scene = false;
	bool sky = false;
	bool hzb = false;
	bool frame_history = false;
	bool half_geo = false;
	bool full_geo = false;
	bool replaces_direct_lighting = false;
	bool replaces_transparent = false;
	bool needs_storage_scene_color = false;
	// A replacement for direct lighting can supply the split diffuse input to
	// Burley. Alpha carries visible primary coverage after camera transparency.
	bool uses_screen_space_subsurface = false;
	uint32_t transparent_rt_textures = WorldGIBindings::TEXTURE_COUNT;

	bool needs_rt_scene() const { return rt_scene; }
	bool needs_sky() const { return sky; }
	bool needs_hzb() const { return hzb; }
	bool needs_frame_history() const { return frame_history; }
	bool needs_half_geo() const { return half_geo; }
	bool needs_full_geo() const { return full_geo; }
};

struct TransparentIndirectExtension {
	LocalVector<RD::Uniform> uniforms;

	bool is_valid() const { return !uniforms.is_empty(); }
};

struct ForwardIndirectOutputs {
	RID diffuse_indirect;
	RID rough_specular_indirect;
	RID specular_indirect;
	RID short_range_ao;
	RID ao_texture;
	bool use_lumen_diffuse = false;
	bool use_lumen_specular = false;
	bool use_lumen_srao = false;
	bool use_rt_reflection = false;
	bool use_rtao = false;
	float indirect_intensity = 1.0f;
	float reflection_max_roughness = 0.4f;
	float reflection_fade_length = 0.1f;
	float rt_reflection_fade_start = 0.0f;
	float rt_reflection_max_roughness = 0.0f;
};

struct IndirectLightingOutputs {
	TransparentIndirectExtension transparent_indirect;
	ForwardIndirectOutputs forward_indirect;
	WorldGIBindings world_gi;
	RID ao_texture;
	RID rt_reflection_texture;
	RID specular_hit_distance;
	bool specular_hit_in_alpha = false;
	uint64_t volume_config_version = 0;
};

class IndirectLightingProvider {
public:
	struct History {
		virtual ~History() = default;
		virtual void begin_frame(const IndirectLightingInputs &p_inputs) = 0;
		virtual void clear() = 0;
	};

	virtual ~IndirectLightingProvider() = default;
	virtual std::unique_ptr<History> create_history() const = 0;
	virtual bool handles_debug_view(DebugViewMode p_mode) const { return false; }
	virtual IndirectLightingRequirements get_requirements(const IndirectLightingInputs &p_inputs) const = 0;
	virtual IndirectLightingOutputs prepare_indirect(History &r_history, const IndirectLightingInputs &p_inputs,
			const IndirectLightingRequirements &p_requirements, IndirectGeometryPreparer p_prepare_geometry) = 0;
	virtual void composite_opaque(const History &p_history, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs) = 0;
	virtual bool render_debug_view(const History &p_history, const IndirectLightingInputs &p_inputs) { return false; }
	virtual void draw_debug_overlay(const History &p_history, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs) {}
};

// Optional external renderer providers (e.g. LuisaCompute path tracer) register
// here without introducing any reverse module dependency into servers/rendering/.
class ExternalIndirectProviderRegistry {
	static inline Mutex mutex;
	static inline IndirectLightingProvider *path_tracer_provider = nullptr;

public:
	static void set_path_tracer_provider(IndirectLightingProvider *p_provider) {
		MutexLock lock(mutex);
		path_tracer_provider = p_provider;
	}

	static IndirectLightingProvider *get_path_tracer_provider() {
		MutexLock lock(mutex);
		return path_tracer_provider;
	}
};

} // namespace yutrel
