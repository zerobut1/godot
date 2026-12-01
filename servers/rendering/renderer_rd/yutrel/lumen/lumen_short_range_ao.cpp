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
	uint32_t srao_size[2], downsample_factor, is_ortho;
	float inv_viewport_size[2], max_screen_fraction[2];
	float uv_to_view_scale[2], uv_to_view_bias[2];
	float device_z_to_view_z[2], hzb_uv_factor[2];
	float cam_right[3], foreground_reject_dist_fraction;
	float cam_screen_up[3], foreground_reject_power;
	float cam_into[3], slice_count;
	uint32_t steps_per_slice, state_frame_index, use_hzb, padding;
};
static_assert(alignof(SraoUniformsGPU) == 16 && sizeof(SraoUniformsGPU) == 144);
static_assert(offsetof(SraoUniformsGPU, viewport_size) == 8);
static_assert(offsetof(SraoUniformsGPU, srao_size) == 16);
static_assert(offsetof(SraoUniformsGPU, downsample_factor) == 24 && offsetof(SraoUniformsGPU, is_ortho) == 28);
static_assert(offsetof(SraoUniformsGPU, inv_viewport_size) == 32 && offsetof(SraoUniformsGPU, max_screen_fraction) == 40);
static_assert(offsetof(SraoUniformsGPU, uv_to_view_scale) == 48 && offsetof(SraoUniformsGPU, uv_to_view_bias) == 56);
static_assert(offsetof(SraoUniformsGPU, device_z_to_view_z) == 64 && offsetof(SraoUniformsGPU, hzb_uv_factor) == 72);
static_assert(offsetof(SraoUniformsGPU, cam_right) == 80 && offsetof(SraoUniformsGPU, foreground_reject_dist_fraction) == 92);
static_assert(offsetof(SraoUniformsGPU, cam_screen_up) == 96 && offsetof(SraoUniformsGPU, foreground_reject_power) == 108);
static_assert(offsetof(SraoUniformsGPU, cam_into) == 112 && offsetof(SraoUniformsGPU, slice_count) == 124);
static_assert(offsetof(SraoUniformsGPU, steps_per_slice) == 128 && offsetof(SraoUniformsGPU, state_frame_index) == 132);
static_assert(offsetof(SraoUniformsGPU, use_hzb) == 136 && offsetof(SraoUniformsGPU, padding) == 140);

struct DebugParams {
	Rect2i viewport_region, output_region;
	uint32_t linear_output, srao_active;
};
static_assert(sizeof(DebugParams) == 40 && offsetof(DebugParams, linear_output) == 32);

} // namespace

bool LumenShortRangeAO::compute(const IndirectLightingInputs &p_inputs, uint32_t p_probe_downsample_factor, uint32_t p_downsample_factor) {
	ready = false;
	const auto &targets = p_inputs.targets;
	const Size2i size = targets.region.size;
	ERR_FAIL_COND_V(size.x <= 0 || size.y <= 0 || !p_inputs.render_data.scene_data, false);
	const uint32_t ds = (p_downsample_factor >= 2 && size.x >= 2 && size.y >= 2) ? 2u : 1u;
	const Size2i target_raw_size((size.x + int(ds) - 1) / int(ds), (size.y + int(ds) - 1) / int(ds));
	if (!horizon_search.prepare("lumen/lumen_srao_horizon_search.slang")) {
		return false;
	}
	RD *rd = RD::get_singleton();
	if (size != viewport_size || target_raw_size != raw_size) {
		disable();
		RD::TextureFormat format;
		format.format = RD::DATA_FORMAT_R32_UINT;
		format.width = target_raw_size.x;
		format.height = target_raw_size.y;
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
		raw_size = target_raw_size;
	}
	downsample_factor = ds;

	const RenderSceneDataRD &scene = *p_inputs.render_data.scene_data;
	const Basis &basis = scene.cam_transform.basis;
	const Vector3 right = basis.get_column(0).normalized();
	const Vector3 up = basis.get_column(1).normalized();
	const Vector3 into = -basis.get_column(2).normalized();
	// Vulkan's increasing framebuffer Y follows increasing UV.y. With a flipped
	// projection camera +Y points towards decreasing UV.y, our slice basis +Y.
	const Vector3 screen_up = scene.flip_y ? up : -up;

	// Collapse inv_view_projection + view basis into 2-FMA UV/device_z -> view-space constants (UE5 DepthUVToViewPos).
	const auto &inv_vp = p_inputs.frame.inv_view_projection;
	const float *cam_pos = p_inputs.frame.camera_position;
	float v_mat[4][4];
	for (int c = 0; c < 4; ++c) {
		const float w3 = inv_vp[3][c];
		const Vector3 rel(inv_vp[0][c] - cam_pos[0] * w3, inv_vp[1][c] - cam_pos[1] * w3, inv_vp[2][c] - cam_pos[2] * w3);
		v_mat[0][c] = rel.dot(right);
		v_mat[1][c] = rel.dot(screen_up);
		v_mat[2][c] = rel.dot(into);
		v_mat[3][c] = w3;
	}
	float u_mat[4][4];
	for (int r = 0; r < 4; ++r) {
		u_mat[r][0] = 2.0f * v_mat[r][0];
		u_mat[r][1] = 2.0f * v_mat[r][1];
		u_mat[r][2] = v_mat[r][2];
		u_mat[r][3] = v_mat[r][3] - v_mat[r][0] - v_mat[r][1];
	}

	SraoUniformsGPU params = {};
	for (int i = 0; i < 2; ++i) {
		params.viewport_origin[i] = targets.region.position[i];
		params.viewport_size[i] = size[i];
		params.srao_size[i] = target_raw_size[i];
		params.inv_viewport_size[i] = 1.0f / float(size[i]);
		params.max_screen_fraction[i] = (p_probe_downsample_factor * 2.0f) / float(size[i]);
	}
	params.downsample_factor = ds;
	params.is_ortho = scene.cam_orthogonal ? 1u : 0u;
	if (scene.cam_orthogonal) {
		const float inv_w = (Math::abs(u_mat[3][3]) > 1e-8f) ? (1.0f / u_mat[3][3]) : 1.0f;
		params.uv_to_view_scale[0] = u_mat[0][0] * inv_w;
		params.uv_to_view_scale[1] = u_mat[1][1] * inv_w;
		params.uv_to_view_bias[0] = u_mat[0][3] * inv_w;
		params.uv_to_view_bias[1] = u_mat[1][3] * inv_w;
		params.device_z_to_view_z[0] = u_mat[2][2] * inv_w;
		params.device_z_to_view_z[1] = u_mat[2][3] * inv_w;
	} else {
		const float inv_z3 = (Math::abs(u_mat[2][3]) > 1e-8f) ? (1.0f / u_mat[2][3]) : 1.0f;
		params.uv_to_view_scale[0] = u_mat[0][0] * inv_z3;
		params.uv_to_view_scale[1] = u_mat[1][1] * inv_z3;
		params.uv_to_view_bias[0] = u_mat[0][3] * inv_z3;
		params.uv_to_view_bias[1] = u_mat[1][3] * inv_z3;
		params.device_z_to_view_z[0] = u_mat[3][2] * inv_z3;
		params.device_z_to_view_z[1] = u_mat[3][3] * inv_z3;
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
	rd->compute_list_dispatch(list, (target_raw_size.x + 7) / 8, (target_raw_size.y + 7) / 8, 1);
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
	raw_size = Size2i();
	downsample_factor = 1;
}

} // namespace RendererSceneRenderImplementation
