#include "lumen_short_range_ao.h"

#include "lumen_constants.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"

namespace RendererSceneRenderImplementation {

namespace {

struct alignas(16) SraoUniformsGPU {
	uint32_t viewport_origin[2], viewport_size[2];
	float inv_viewport_size[2], max_screen_fraction[2];
	float cam_right[3], foreground_reject_dist_fraction;
	float cam_screen_up[3], foreground_reject_power;
	float cam_into[3], slice_count;
	uint32_t steps_per_slice, state_frame_index, use_hzb, padding;
	float hzb_uv_factor[2], padding2[2];
};
static_assert(alignof(SraoUniformsGPU) == 16 && sizeof(SraoUniformsGPU) == 112);
static_assert(offsetof(SraoUniformsGPU, viewport_size) == 8);
static_assert(offsetof(SraoUniformsGPU, inv_viewport_size) == 16);
static_assert(offsetof(SraoUniformsGPU, max_screen_fraction) == 24);
static_assert(offsetof(SraoUniformsGPU, cam_right) == 32 && offsetof(SraoUniformsGPU, foreground_reject_dist_fraction) == 44);
static_assert(offsetof(SraoUniformsGPU, cam_screen_up) == 48 && offsetof(SraoUniformsGPU, foreground_reject_power) == 60);
static_assert(offsetof(SraoUniformsGPU, cam_into) == 64 && offsetof(SraoUniformsGPU, slice_count) == 76);
static_assert(offsetof(SraoUniformsGPU, steps_per_slice) == 80 && offsetof(SraoUniformsGPU, state_frame_index) == 84);
static_assert(offsetof(SraoUniformsGPU, use_hzb) == 88 && offsetof(SraoUniformsGPU, padding) == 92);
static_assert(offsetof(SraoUniformsGPU, hzb_uv_factor) == 96 && offsetof(SraoUniformsGPU, padding2) == 104);

struct DebugParams {
	Rect2i viewport_region, output_region;
	uint32_t linear_output, srao_active;
};
static_assert(sizeof(DebugParams) == 40 && offsetof(DebugParams, linear_output) == 32);

} // namespace

bool LumenShortRangeAO::compute(const IndirectLightingInputs &p_inputs, uint32_t p_probe_downsample_factor) {
	ready = false;
	const auto &targets = p_inputs.targets;
	const Size2i size = targets.region.size;
	ERR_FAIL_COND_V(size.x <= 0 || size.y <= 0 || !p_inputs.render_data.scene_data, false);
	if (!horizon_search.prepare("lumen/lumen_srao_horizon_search.slang")) {
		return false;
	}
	RD *rd = RD::get_singleton();
	if (size != viewport_size) {
		disable();
		RD::TextureFormat format;
		format.format = RD::DATA_FORMAT_R32_UINT;
		format.width = size.x;
		format.height = size.y;
		format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
		raw_bent_normal = rd->texture_create(format, {});
		uniform_buffer = rd->uniform_buffer_create(sizeof(SraoUniformsGPU));
		if (raw_bent_normal.is_null() || uniform_buffer.is_null()) {
			disable();
			return false;
		}
		rd->set_resource_name(raw_bent_normal, "Lumen Short Range AO Raw");
		rd->set_resource_name(uniform_buffer, "Lumen Short Range AO Uniforms");
		viewport_size = size;
	}

	const RenderSceneDataRD &scene = *p_inputs.render_data.scene_data;
	const Basis &basis = scene.cam_transform.basis;
	const Vector3 right = basis.get_column(0).normalized();
	const Vector3 up = basis.get_column(1).normalized();
	const Vector3 into = -basis.get_column(2).normalized();
	// Vulkan's increasing framebuffer Y follows increasing UV.y. With a flipped
	// projection camera +Y points towards decreasing UV.y, our slice basis +Y.
	const Vector3 screen_up = scene.flip_y ? up : -up;
	SraoUniformsGPU params = {};
	for (int i = 0; i < 2; ++i) {
		params.viewport_origin[i] = targets.region.position[i];
		params.viewport_size[i] = size[i];
		params.inv_viewport_size[i] = 1.0f / float(size[i]);
		params.max_screen_fraction[i] = (p_probe_downsample_factor * 2.0f) / float(size[i]);
	}
	for (int i = 0; i < 3; ++i) {
		params.cam_right[i] = right[i];
		params.cam_screen_up[i] = screen_up[i];
		params.cam_into[i] = into[i];
	}
	params.foreground_reject_dist_fraction = LumenConstants::SRAO_FOREGROUND_REJECT_DIST_FRACTION;
	params.foreground_reject_power = LumenConstants::SRAO_FOREGROUND_REJECT_POWER;
	params.slice_count = float(LumenConstants::SRAO_NUM_SLICES);
	params.steps_per_slice = LumenConstants::SRAO_STEPS_PER_SLICE;
	params.state_frame_index = p_inputs.frame.frame_index;
	params.use_hzb = p_inputs.hzb.is_valid() ? 1u : 0u;
	params.hzb_uv_factor[0] = p_inputs.hzb.uv_factor.x;
	params.hzb_uv_factor[1] = p_inputs.hzb.uv_factor.y;
	ERR_FAIL_COND_V(rd->buffer_update(uniform_buffer, 0, sizeof(params), &params) != OK, false);

	const RID point_clamp = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RID set = UniformSetCacheRD::get_singleton()->get_cache(horizon_search.shader.get_shader(), 0,
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, uniform_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, p_inputs.frame_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, targets.gbuffer_c),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, targets.gbuffer_b),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, targets.scene_depth),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 5, raw_bent_normal),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, p_inputs.hzb.is_valid() ? p_inputs.hzb.furthest_hzb : targets.scene_depth),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 7, point_clamp));
	ERR_FAIL_COND_V(set.is_null(), false);
	const YutrelScopedLabel label("Lumen Short Range AO Horizon Search");
	const RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, horizon_search.pipeline);
	rd->compute_list_bind_uniform_set(list, set, 0);
	rd->compute_list_dispatch(list, (size.x + 7) / 8, (size.y + 7) / 8, 1);
	rd->compute_list_end();
	ready = true;
	return true;
}

bool LumenShortRangeAO::render_debug_view(const IndirectLightingInputs &p_inputs, RID p_filtered_bent_normal, bool p_enabled) {
	if (refresh_shader(debug_shader, "lumen/lumen_srao_visualize.slang")) {
		debug_pipeline.setup(debug_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, RD::PipelineColorBlendState::create_disabled());
	}
	ERR_FAIL_COND_V(debug_shader.get_shader().is_null() || p_filtered_bent_normal.is_null(), false);
	const auto &targets = p_inputs.targets;
	const RID set = UniformSetCacheRD::get_singleton()->get_cache(debug_shader.get_shader(), 0,
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, targets.scene_depth),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_filtered_bent_normal));
	ERR_FAIL_COND_V(set.is_null(), false);
	const DebugParams params = { targets.region, targets.output_region, targets.output_linear, p_enabled };
	draw_fullscreen("Lumen Short Range AO", Color(0.55, 0.7, 0.9), targets.output_region, targets.output_framebuffer, debug_pipeline, set, &params, sizeof(params));
	return true;
}

void LumenShortRangeAO::disable() {
	if (raw_bent_normal.is_valid()) {
		RD::get_singleton()->free_rid(raw_bent_normal);
		raw_bent_normal = RID();
	}
	if (uniform_buffer.is_valid()) {
		RD::get_singleton()->free_rid(uniform_buffer);
		uniform_buffer = RID();
	}
	ready = false;
	viewport_size = Size2i();
}

} // namespace RendererSceneRenderImplementation
