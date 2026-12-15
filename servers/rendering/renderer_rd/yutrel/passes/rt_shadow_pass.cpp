/**************************************************************************/
/*  rt_shadow_pass.cpp                                                    */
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

#include "rt_shadow_pass.h"

#include "directional_light_pass.h"
#include "screen_space_compute.h"

#include "servers/rendering/rendering_server_globals.h"

#ifdef TOOLS_ENABLED
#include "core/config/engine.h"
#include "servers/display/display_server.h"
#include "servers/rendering/rendering_server_default.h"
#endif

namespace yutrel {

using namespace ScreenSpaceCompute;

namespace {

void free_resource(RID &r_rid) {
	if (r_rid.is_valid()) {
		RD::get_singleton()->free_rid(r_rid);
		r_rid = RID();
	}
}

struct ShadowGrid {
	Size2i full_size;
	uint32_t pixel_scale, padding;
};

struct TraceParams {
	float direction[4];
	ShadowGrid grid;
	uint32_t samples, frame_index, has_tlas;
	float fade_start, max_distance;
};
struct TemporalParams {
	ShadowGrid grid;
	uint32_t has_history, samples;
	float max_history;
};
struct FilterParams {
	ShadowGrid grid;
	int32_t step_size;
	float opacity;
};
struct UpsampleParams {
	ShadowGrid grid;
	float opacity;
	uint32_t use_tile_visibility;
};
static_assert(sizeof(TraceParams) == 52 && sizeof(TemporalParams) == 28 && sizeof(FilterParams) == 24 && sizeof(UpsampleParams) == 24);

} // namespace

void RTShadowPass::LightHistory::clear() {
	free_resource(visibility[0]);
	free_resource(visibility[1]);
}

void RTShadowPass::History::invalidate() {
	has_history = false;
	for (KeyValue<RID, LightHistory> &entry : lights) {
		entry.value.clear();
	}
	lights.clear();
}

void RTShadowPass::History::clear() {
	invalidate();
	for (RID *rid : { &raw_shadow, &tile_minmax, &tile_visibility, &filtered_shadow }) {
		free_resource(*rid);
	}
	full_size = Size2i();
	slot = 0;
}

bool RTShadowPass::History::ensure_size(Size2i p_full_size, const RTGeometryHistoryPass::View &p_geo, bool p_soft) {
	const Size2i size = p_geo.work_size;
	const bool half_res = p_geo.pixel_scale == 2;
	if (full_size != p_full_size || half_resolution != half_res) {
		clear();
		raw_shadow = create_image(size, RD::DATA_FORMAT_R16G16_SFLOAT, "Yutrel RT Shadow Raw");
		ERR_FAIL_COND_V(raw_shadow.is_null(), false);
		full_size = p_full_size;
		half_resolution = half_res;
	}
	if (p_soft && tile_minmax.is_null()) {
		const Size2i tile_size = (size + Size2i(7, 7)) / 8;
		tile_minmax = create_image(tile_size, RD::DATA_FORMAT_R16G16_SFLOAT, "Yutrel RT Shadow Tile Min/Max");
		tile_visibility = create_image(tile_size, RD::DATA_FORMAT_R16_SFLOAT, "Yutrel RT Shadow Tile Visibility");
		if (half_res) {
			filtered_shadow = create_image(size, RD::DATA_FORMAT_R16_SFLOAT, "Yutrel RT Shadow Filtered");
		}
		const bool valid = tile_minmax.is_valid() && tile_visibility.is_valid() && (!half_res || filtered_shadow.is_valid());
		if (!valid) {
			clear();
			return false;
		}
	}
	return true;
}

void RTShadowPass::History::finish_frame() {
	// A debug view can stop after the first light. Only histories paired with
	// this frame's depth and normal images can be reprojected next frame.
	for (auto it = lights.begin(); it;) {
		auto current = it;
		++it;
		if (current->value.rendered) {
			current->value.rendered = false;
		} else {
			current->value.clear();
			lights.remove(current);
		}
	}
	has_history = true;
	slot = 1 - slot;
}

bool RTShadowPass::render(History &h, const RTGeometryHistoryPass::View &p_geo, const DirectionalLightItem &p_light, const SceneTextures &p_targets,
		RID p_frame_buffer, const FrameData &p_frame, const EnvironmentSettings &p_environment,
		RID p_blue_noise, RayTracingScene &p_scene, double p_time_step) {
	const bool half_res = p_geo.pixel_scale == 2;
	const bool is_soft = p_light.params.direction[3] > 0;
	const bool resolve = half_res || !is_soft;
	const Size2i full_size = p_targets.region.size;
	const Size2i size = p_geo.work_size;
	const ShadowGrid grid = { full_size, p_geo.pixel_scale, 0 };
	ERR_FAIL_COND_V(p_blue_noise.is_null() || !trace.prepare("shadows/rt_shadow_trace.slang", nullptr, 0), false);
	ERR_FAIL_COND_V(resolve && !upsample.prepare("shadows/rt_shadow_upsample.slang", nullptr, 0), false);
	ERR_FAIL_COND_V(is_soft && (!temporal.prepare("shadows/rt_shadow_temporal.slang", nullptr, 0) || !denoise.prepare("shadows/rt_shadow_denoise.slang", nullptr, 0)), false);
	ERR_FAIL_COND_V(!h.ensure_size(full_size, p_geo, is_soft), false);

	using Uniform = RD::Uniform;
	const Uniform frame(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer);
	const Uniform normal(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.gbuffer_b);
	const Uniform depth(RD::UNIFORM_TYPE_TEXTURE, 2, p_targets.scene_depth);
	const RID scene_set = p_scene.get_uniform_set(trace.shader.get_shader());
	ERR_FAIL_COND_V(scene_set.is_null(), false);
	const Uniform trace_uniforms[] = {
		frame,
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_geo.curr_surface),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_blue_noise),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 3, h.raw_shadow),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_targets.gbuffer_c),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_targets.gbuffer_b),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, p_targets.gbuffer_d),
	};

	const float max_distance = p_light.shadow_max_distance > 0.0f ? p_light.shadow_max_distance : 0.0f;
	const float fade_start = max_distance * CLAMP(p_light.shadow_fade_start, 0.0f, 1.0f);
	TraceParams trace_params = { {}, grid, uint32_t(p_environment.shadow_rt_samples), 0, p_scene.has_tlas(), fade_start, max_distance };
	memcpy(trace_params.direction, p_light.params.direction, sizeof(trace_params.direction));
	const Color label_color(0.4, 0.5, 0.8);
	const ScopedGpuLabel pass_label("Yutrel RT Shadow", label_color);
	if (is_soft) {
		const uint32_t prev = h.slot, curr = 1 - prev;
		LightHistory &light = h.lights[p_light.instance];
		if (light.visibility[0].is_null()) {
			for (RID &image : light.visibility) {
				image = create_image(size, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, "Yutrel RT Shadow Light History");
			}
			if (light.visibility[0].is_null() || light.visibility[1].is_null()) {
				light.clear();
				return false;
			}
		}
		const uint64_t version = p_geo.shader_version + trace.shader.get_version() + temporal.shader.get_version() + denoise.shader.get_version() + (resolve ? upsample.shader.get_version() : 0);
		const Vector3 previous(light.direction[0], light.direction[1], light.direction[2]);
		const Vector3 current(trace_params.direction[0], trace_params.direction[1], trace_params.direction[2]);
		// A moving caster may leave receiver velocity unchanged. Use the
		// longer window only while scene, view (excluding jitter) and sun agree.
		constexpr uint32_t STATIC_HISTORY_FRAMES = 48;
		const bool stationary = previous == current && light.last_scene_hash == p_scene.get_scene_hash() &&
				memcmp(p_frame.unjittered_view_projection, p_geo.prev_frame->unjittered_view_projection, sizeof(p_frame.unjittered_view_projection)) == 0;
		const float dt_scale = CLAMP(float(p_time_step * 60.0), 1.0f, 4.0f);
		const float max_history = stationary ? float(STATIC_HISTORY_FRAMES) : 1.0f / (1.0f - Math::pow(15.0f / 16.0f, dt_scale));
		// Bound lag to a quarter of the sun radius for small rotations.
		const float motion = previous.distance_to(current);
		const float history_limit = motion > 0.0f ? MIN(max_history, 0.25f * trace_params.direction[3] / motion) : max_history;
		const bool reuse = h.has_history && p_geo.has_history && light.shader_version == version && light.samples == p_environment.shadow_rt_samples &&
				light.fade_start == fade_start && light.max_distance == max_distance && light.direction[3] == trace_params.direction[3] &&
				history_limit > 1.0f;
		trace_params.frame_index = reuse ? light.frame_index : 0;
		const Uniform temporal_uniforms[] = {
			frame,
			Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, p_geo.prev_frame_buffer),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_geo.curr_surface),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_geo.prev_surface),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, h.raw_shadow),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, light.visibility[prev]),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, p_geo.velocity),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 7, light.visibility[curr]),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 8, h.tile_minmax),
		};

		RENDER_TIMESTAMP("Yutrel RT Shadow Trace");
		dispatch_push("RT Shadow Trace", trace.pipeline, trace_uniforms, trace_params, size, scene_set, label_color);
		RENDER_TIMESTAMP("Yutrel RT Shadow Temporal");
		dispatch_push("RT Shadow Temporal", temporal.pipeline, temporal_uniforms, TemporalParams{ grid, reuse, trace_params.samples, history_limit }, size, RID(), label_color);
		RENDER_TIMESTAMP("Yutrel RT Shadow Denoise");
		// Alternate between the scalar output and the spent raw sample image.
		// Keep spatially filtered visibility out of the next frame's history.
		const Uniform filter_uniforms[] = {
			frame,
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_geo.curr_surface),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, h.tile_minmax),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, light.visibility[curr]),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 4, h.raw_shadow),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 5, half_res ? h.filtered_shadow : p_targets.shadow_mask),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 6, h.tile_visibility),
		};
		dispatch_push("RT Shadow Denoise 0", denoise.pipeline, filter_uniforms, FilterParams{ grid, 1, p_light.shadow_opacity }, size, RID(), label_color);
		dispatch_push("RT Shadow Denoise 1", denoise.pipeline, filter_uniforms, FilterParams{ grid, 2, p_light.shadow_opacity }, size, RID(), label_color);
		dispatch_push("RT Shadow Denoise 2", denoise.pipeline, filter_uniforms, FilterParams{ grid, 4, p_light.shadow_opacity }, size, RID(), label_color);
#ifdef TOOLS_ENABLED
		if (Engine::get_singleton()->is_editor_hint() && DisplayServer::get_singleton() && DisplayServer::get_singleton()->window_is_focused()) {
			light.converged_frames = reuse && stationary ? MIN(light.converged_frames + 1, STATIC_HISTORY_FRAMES) : 0;
			if (light.converged_frames < STATIC_HISTORY_FRAMES) {
				RenderingServerDefault::redraw_request();
			}
		}
#endif
		light.last_scene_hash = p_scene.get_scene_hash();
		memcpy(light.direction, trace_params.direction, sizeof(light.direction));
		light.fade_start = fade_start;
		light.max_distance = max_distance;
		light.samples = p_environment.shadow_rt_samples;
		light.frame_index = trace_params.frame_index + 1;
		light.shader_version = version;
		light.rendered = true;
	} else {
		RENDER_TIMESTAMP("Yutrel RT Shadow Trace");
		dispatch_push("RT Shadow Trace", trace.pipeline, trace_uniforms, trace_params, size, scene_set, label_color);
	}
	if (resolve) {
		const Uniform upsample_uniforms[] = {
			frame,
			normal,
			depth,
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, is_soft ? h.filtered_shadow : h.raw_shadow),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 4, p_targets.shadow_mask),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_geo.curr_surface),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, is_soft ? h.tile_visibility : h.raw_shadow),
		};
		RENDER_TIMESTAMP("Yutrel RT Shadow Upsample");
		dispatch_push("RT Shadow Upsample", upsample.pipeline, upsample_uniforms, UpsampleParams{ grid, p_light.shadow_opacity, is_soft }, full_size, RID(), label_color);
	}
	return true;
}

} // namespace yutrel
