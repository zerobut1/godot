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
#include "rt_geometry_pass.h"

#include "core/object/ref_counted.h"
#include "servers/rendering/renderer_rd/yutrel/world_gi.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_environment_settings.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_viewport_settings.h"

class RenderDataRD;

namespace RendererSceneRenderImplementation {

class IBLPass;
class YutrelMaterialBridge;
struct YutrelLightSnapshot;
class YutrelRayTracingScene;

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
	const YutrelPipelineTargets &targets;
	RID frame_buffer;
	const YutrelFrameData &frame;
	const YutrelEnvironmentSettings &environment;
	DebugViewMode debug_view;
	const YutrelLightSnapshot &light_snapshot;
	IBLPass &ibl_pass;
	const YutrelSkyParams &sky_params;
	YutrelRayTracingScene &rt_scene;
	bool reset;
	YutrelMaterialBridge *material_bridge = nullptr;

	YutrelFrameHistoryView frame_history = {};
	HZBPass::View hzb = {};
	RID dfg_lut = RID();
	bool has_opaque_draws = false;
	bool has_transparent_draws = false;
	bool ibl_ready = false;
	bool rt_ready = false;

	bool is_lighting_view() const {
		return debug_view == DebugViewMode::FINAL || debug_view == DebugViewMode::DDGI_PROBES || debug_view == DebugViewMode::LIGHTING;
	}
};

// Both views borrow the host's shared RT geometry for this frame.
struct IndirectLightingGeometry {
	const RTGeometryPass::View &ao_geo;
	const RTGeometryPass::View &half_geo;
};

struct LumenTranslucencyBindings {
	RID volume_uniforms, volume_sh0, volume_sh1;
	RID rc_uniforms, rc_indirection, rc_offsets, rc_radiance;
	static constexpr uint32_t TEXTURE_COUNT = 4;

	bool is_valid() const {
		return volume_uniforms.is_valid() && volume_sh0.is_valid() && volume_sh1.is_valid() && rc_uniforms.is_valid() &&
				rc_indirection.is_valid() && rc_offsets.is_valid() && rc_radiance.is_valid();
	}
};

struct IndirectLightingOutputs {
	LumenTranslucencyBindings lumen_translucency;
	WorldGIBindings world_gi;
	RID ao_texture;
	RID rt_reflection_texture;
	uint64_t volume_config_version = 0;
};

} // namespace RendererSceneRenderImplementation
