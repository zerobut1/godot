#include "lumen_translucency_volume.h"

#include "lumen_constants.h"
#include "lumen_radiance_cache.h"
#include "lumen_scene.h"
#include "lumen_surface_cache.h"

#include "servers/rendering/multi_uma_buffer.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/yutrel/passes/ibl_pass.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_rt_scene.h"

namespace RendererSceneRenderImplementation {

using namespace LumenConstants;

namespace {

struct alignas(16) LumenTranslucencyVolumeUniformsGPU {
	uint32_t grid_size[3], rc_clipmap_bias;
	float grid_z_params[3], history_weight;
	float frame_jitter_offset[3];
	uint32_t history_valid;
	float unjittered_inv_view_projection[4][4];
	float depth_params[4];
	float froxel_to_hzb_uv[2], hzb_mip_level, hzb_max_mip;
	float prev_camera_forward[3];
	uint32_t hzb_enabled;
	float sky_params[3], sky_prefilter_max_mip;
	float quantization_error[3], sky_light_leaking;
	float max_trace_distance;
	uint32_t direction_frame, frame_index_mod8, padding;
};
static_assert(sizeof(LumenTranslucencyVolumeUniformsGPU) == 208 && alignof(LumenTranslucencyVolumeUniformsGPU) == 16);
static_assert(offsetof(LumenTranslucencyVolumeUniformsGPU, grid_z_params) == 16);
static_assert(offsetof(LumenTranslucencyVolumeUniformsGPU, frame_jitter_offset) == 32);
static_assert(offsetof(LumenTranslucencyVolumeUniformsGPU, unjittered_inv_view_projection) == 48);
static_assert(offsetof(LumenTranslucencyVolumeUniformsGPU, depth_params) == 112);
static_assert(offsetof(LumenTranslucencyVolumeUniformsGPU, froxel_to_hzb_uv) == 128);
static_assert(offsetof(LumenTranslucencyVolumeUniformsGPU, prev_camera_forward) == 144);
static_assert(offsetof(LumenTranslucencyVolumeUniformsGPU, sky_params) == 160);
static_assert(offsetof(LumenTranslucencyVolumeUniformsGPU, quantization_error) == 176);
static_assert(offsetof(LumenTranslucencyVolumeUniformsGPU, max_trace_distance) == 192);

constexpr float GRID_Z_PARAMS[] = { TV_GRID_LOG_Z_SCALE_M, TV_GRID_LOG_Z_OFFSET, TV_GRID_Z_SCALE };

float halton(uint32_t p_index, uint32_t p_base) {
	float value = 0.0f, fraction = 1.0f;
	while (p_index) {
		fraction /= p_base;
		value += fraction * (p_index % p_base);
		p_index /= p_base;
	}
	return value;
}

RD::Uniform ubo(int p_binding, RID p_rid) {
	return RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, p_binding, p_rid);
}
RD::Uniform texture(int p_binding, RID p_rid) {
	return RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, p_binding, p_rid);
}
RD::Uniform image(int p_binding, RID p_rid) {
	return RD::Uniform(RD::UNIFORM_TYPE_IMAGE, p_binding, p_rid);
}
RD::Uniform buffer(int p_binding, RID p_rid) {
	return RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, p_binding, p_rid);
}
RD::Uniform sampler(int p_binding, RID p_rid) {
	return RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, p_binding, p_rid);
}

RID furthest_hzb(const IndirectLightingInputs &p_inputs) {
	return p_inputs.hzb.is_valid() ? p_inputs.hzb.furthest_hzb : p_inputs.targets.scene_depth;
}

bool dispatch(const ComputePipeline &p_shader, const LocalVector<RD::Uniform> &p_uniforms, Vector3i p_groups,
		const void *p_push = nullptr, uint32_t p_push_size = 0, RID p_rt_set = RID(), RID p_cache_set = RID(), RID p_rc_set = RID()) {
	RD *rd = RD::get_singleton();
	const ScopedGpuLabel dispatch_label(p_shader.dispatch_label.span());
	const auto list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, p_shader.pipeline);
	rd->compute_list_push_descriptors(list, p_uniforms, 0);
	if (p_rt_set.is_valid()) {
		rd->compute_list_bind_uniform_set(list, p_rt_set, 1);
	}
	if (p_cache_set.is_valid()) {
		rd->compute_list_bind_uniform_set(list, p_cache_set, 2);
	}
	if (p_rc_set.is_valid()) {
		rd->compute_list_bind_uniform_set(list, p_rc_set, 3);
	}
	if (p_push_size) {
		rd->compute_list_set_push_constant(list, p_push, p_push_size);
	}
	rd->compute_list_dispatch(list, p_groups.x, p_groups.y, p_groups.z);
	rd->compute_list_end();
	return true;
}

bool dispatch_indirect(const ComputePipeline &p_shader, const LocalVector<RD::Uniform> &p_uniforms, RID p_indirect_args,
		const void *p_push = nullptr, uint32_t p_push_size = 0, RID p_rt_set = RID(), RID p_cache_set = RID(), RID p_rc_set = RID()) {
	RD *rd = RD::get_singleton();
	const ScopedGpuLabel dispatch_label(p_shader.dispatch_label.span());
	const auto list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, p_shader.pipeline);
	rd->compute_list_push_descriptors(list, p_uniforms, 0);
	if (p_rt_set.is_valid()) {
		rd->compute_list_bind_uniform_set(list, p_rt_set, 1);
	}
	if (p_cache_set.is_valid()) {
		rd->compute_list_bind_uniform_set(list, p_cache_set, 2);
	}
	if (p_rc_set.is_valid()) {
		rd->compute_list_bind_uniform_set(list, p_rc_set, 3);
	}
	if (p_push_size) {
		rd->compute_list_set_push_constant(list, p_push, p_push_size);
	}
	rd->compute_list_dispatch_indirect(list, p_indirect_args, 0);
	rd->compute_list_end();
	return true;
}

} // namespace

struct LumenTranslucencyVolume::Pool {
	Vector3i grid_size, prev_grid_size, froxel_groups, trace_groups;
	bool packed = false;
	MultiUmaBuffer<1, 4> uniform_buffer{ "Lumen Translucency Volume Uniforms" };
	RID active_uniform_buffer, sample_uniform_buffer, trace_radiance[2], sh_history0[2], sh_history1[2];
	RID visible_count, visible_froxels, trace_indirect_args;
	RID hzb_sampler;
	ComputePipeline mark, build_visible, indirect_args, hwrt, filter, integrate;
	uint32_t temporal_slot = 0, last_temporal_frame = 0;
	bool temporal_history_valid = false;
	float prev_camera_forward[3] = {};
	LocalVector<RID> owned;
	bool allocation_failed = false;

	RID own(RID p_rid, const char *p_name) {
		if (p_rid.is_valid()) {
			owned.push_back(p_rid);
			RD::get_singleton()->set_resource_name(p_rid, p_name);
		} else {
			allocation_failed = true;
		}
		return p_rid;
	}

	bool create(Vector3i p_grid, bool p_packed) {
		grid_size = p_grid;
		packed = p_packed;
		const Vector3i trace_size(grid_size.x * TV_OCT_RESOLUTION, grid_size.y * TV_OCT_RESOLUTION, grid_size.z);
		froxel_groups = (grid_size + Vector3i(3, 3, 3)) / 4;
		trace_groups = Vector3i(Math::division_round_up(trace_size.x, 8), Math::division_round_up(trace_size.y, 8), trace_size.z);
		RD *rd = RD::get_singleton();
		uniform_buffer.set_uniform_size(0, sizeof(LumenTranslucencyVolumeUniformsGPU));
		sample_uniform_buffer = own(rd->uniform_buffer_create(sizeof(LumenTranslucencySampleUniformsGPU)), "Lumen Translucency Sampling Uniforms");
		const RD::DataFormat lighting = packed ? RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32 : RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		RD::TextureFormat format;
		format.texture_type = RD::TEXTURE_TYPE_3D;
		format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
		format.depth = grid_size.z;
		for (int i = 0; i < 2; ++i) {
			format.width = trace_size.x;
			format.height = trace_size.y;
			format.format = lighting;
			trace_radiance[i] = own(rd->texture_create(format, {}), "Lumen Translucency Trace Radiance");
			format.width = grid_size.x;
			format.height = grid_size.y;
			sh_history0[i] = own(rd->texture_create(format, {}), "Lumen Translucency Ambient SH");
			format.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
			sh_history1[i] = own(rd->texture_create(format, {}), "Lumen Translucency Directional SH");
		}
		const uint32_t max_froxels = MAX(1u, uint32_t(grid_size.x) * uint32_t(grid_size.y) * uint32_t(grid_size.z));
		visible_count = own(rd->storage_buffer_create(sizeof(uint32_t)), "Lumen Translucency Visible Count");
		visible_froxels = own(rd->storage_buffer_create(max_froxels * 4 * sizeof(uint32_t)), "Lumen Translucency Visible Froxels");
		BitField<RD::StorageBufferUsage> indirect_usage = 0;
		indirect_usage.set_flag(RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
		trace_indirect_args = own(rd->storage_buffer_create(sizeof(LumenDispatchIndirectArgs), {}, indirect_usage), "Lumen Translucency Trace Indirect Args");
		hzb_sampler = own(rd->sampler_create(RD::SamplerState()), "Lumen Translucency Point Clamp");
		return !allocation_failed;
	}

	~Pool() {
		uniform_buffer.uninit();
		for (RID rid : owned) {
			RD::get_singleton()->free_rid(rid);
		}
	}
};

void LumenTranslucencyVolume::disable() {
	ready = false;
	if (pool) {
		memdelete(pool);
		pool = nullptr;
	}
}

bool LumenTranslucencyVolume::prepare_frame(const IndirectLightingInputs &p_inputs, const LumenSurfaceCache &p_cache) {
	ready = false;
	const auto &frame = p_inputs.frame;
	const auto &settings = p_inputs.environment.lumen;
	const Size2i size = p_inputs.targets.region.size;
	const float end_distance = CLAMP(TV_END_DISTANCE_M * (settings.max_trace_distance / 200.0f), 1.0f, 1000.0f);
	const float slices = Math::log2(MAX(end_distance - frame.z_near, 1e-3f) * TV_GRID_LOG_Z_SCALE_M) * TV_GRID_Z_SCALE;
	const Vector3i grid(MAX(1, Math::division_round_up(size.x, int(TV_GRID_PIXEL_SIZE))), MAX(1, Math::division_round_up(size.y, int(TV_GRID_PIXEL_SIZE))),
			MAX(1, int(Math::floor(slices)) + 1));
	if (!pool || pool->grid_size != grid || pool->packed != p_cache.uses_packed_lighting()) {
		disable();
		pool = memnew(Pool);
		if (!pool->create(grid, p_cache.uses_packed_lighting())) {
			disable();
			return false;
		}
	}
	if (!pool->mark.prepare("lumen/lumen_tv_mark_rc.slang", nullptr, 0) || !pool->build_visible.prepare("lumen/lumen_tv_build_visible.slang", nullptr, 0) ||
			!pool->indirect_args.prepare("lumen/lumen_tv_indirect_args.slang", nullptr, 0) || !pool->hwrt.prepare("lumen/lumen_tv_hwrt.slang", nullptr, 0) ||
			!pool->filter.prepare("lumen/lumen_tv_spatial_filter.slang", nullptr, 0) || !pool->integrate.prepare("lumen/lumen_tv_integrate.slang", nullptr, 0)) {
		return false;
	}

	LumenTranslucencyVolumeUniformsGPU data = {};
	const RenderSceneDataRD &scene = *p_inputs.render_data.scene_data;
	Projection correction;
	correction.set_depth_correction(scene.flip_y);
	const Projection proj = correction * scene.cam_projection;
	const Projection inv_vp = (proj * Projection(scene.cam_transform.affine_inverse())).inverse();
	for (int row = 0; row < 4; ++row) {
		for (int col = 0; col < 4; ++col) {
			data.unjittered_inv_view_projection[row][col] = inv_vp.columns[col][row];
		}
	}
	data.depth_params[0] = proj.columns[2][2];
	data.depth_params[1] = proj.columns[3][2];
	data.depth_params[2] = proj.columns[2][3];
	data.depth_params[3] = proj.columns[3][3];
	constexpr uint32_t bases[] = { 2, 3, 5 };
	for (int i = 0; i < 3; ++i) {
		data.grid_size[i] = grid[i];
		data.frame_jitter_offset[i] = halton(frame.frame_index & 1023, bases[i]);
	}
	memcpy(data.grid_z_params, GRID_Z_PARAMS, sizeof(GRID_Z_PARAMS));
	data.rc_clipmap_bias = TV_RC_CLIPMAP_BIAS;
	data.history_weight = TV_TEMPORAL_HISTORY_WEIGHT;
	data.history_valid = pool->temporal_history_valid && frame.history_valid && !p_inputs.reset && pool->prev_grid_size == grid && pool->last_temporal_frame + 1 == frame.frame_index;
	pool->temporal_history_valid = false;
	memcpy(data.prev_camera_forward, pool->prev_camera_forward, sizeof(data.prev_camera_forward));
	data.hzb_enabled = p_inputs.hzb.is_valid();
	data.froxel_to_hzb_uv[0] = p_inputs.hzb.uv_factor.x * TV_GRID_PIXEL_SIZE / size.x;
	data.froxel_to_hzb_uv[1] = p_inputs.hzb.uv_factor.y * TV_GRID_PIXEL_SIZE / size.y;
	data.hzb_mip_level = MAX(0.0f, float(TV_GRID_PIXEL_SIZE_SHIFT) - 1.0f);
	data.hzb_max_mip = float(MAX(1u, p_inputs.hzb.mip_count) - 1);
	memcpy(data.sky_params, &p_inputs.sky_params, sizeof(data.sky_params));
	data.sky_prefilter_max_mip = IBLPass::get_prefilter_max_mip();
	data.sky_light_leaking = settings.sky_light_leaking;
	data.max_trace_distance = CLAMP(settings.max_trace_distance, 0.002f, 65504.0f);
	data.quantization_error[0] = data.quantization_error[1] = pool->packed ? 1.0f / 64 : 1.0f / 1024;
	data.quantization_error[2] = pool->packed ? 1.0f / 32 : 1.0f / 1024;
	data.direction_frame = frame.frame_index % TV_TEMPORAL_MAX_RAY_DIRECTIONS;
	data.frame_index_mod8 = frame.frame_index & 7;
	pool->uniform_buffer.prepare_for_upload();
	pool->uniform_buffer.upload(0, &data, sizeof(data));
	pool->active_uniform_buffer = pool->uniform_buffer._get(0);
	return pool->active_uniform_buffer.is_valid();
}

bool LumenTranslucencyVolume::mark_radiance_probes(const IndirectLightingInputs &p_inputs, LumenRadianceCache &r_radiance_cache) {
	return dispatch(pool->mark, { ubo(0, pool->active_uniform_buffer), texture(2, furthest_hzb(p_inputs)), sampler(3, pool->hzb_sampler), ubo(30, r_radiance_cache.get_uniform_buffer()), image(31, r_radiance_cache.get_current_indirection()) }, pool->froxel_groups);
}

TransparentIndirectExtension LumenTranslucencyVolume::get_transparent_indirect(const LumenRadianceCache &p_radiance_cache, bool p_radiance_cache_enabled, const LumenScene &p_scene) const {
	if (!is_ready()) {
		return {};
	}
	const RID rc_ubo = p_radiance_cache_enabled ? p_radiance_cache.get_uniform_buffer() : p_radiance_cache.get_inactive_uniform_buffer();
	const RID rc_indirection = p_radiance_cache_enabled ? p_radiance_cache.get_current_indirection() : p_radiance_cache.get_inactive_indirection();
	ERR_FAIL_COND_V(rc_ubo.is_null() || rc_indirection.is_null(), {});
	const uint32_t last_dst = pool->temporal_slot ^ 1u;
	using TextureStorage = RendererRD::TextureStorage;
	return { {
			ubo(20, pool->sample_uniform_buffer),
			texture(21, pool->sh_history0[last_dst]),
			texture(22, pool->sh_history1[last_dst]),
			ubo(23, rc_ubo),
			texture(24, rc_indirection),
			buffer(25, p_radiance_cache_enabled ? p_radiance_cache.get_world_offset() : p_scene.get_mesh_buffer()),
			texture(26, p_radiance_cache_enabled ? p_radiance_cache.get_final_radiance_atlas() : TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK)),
	} };
}

bool LumenTranslucencyVolume::render(const IndirectLightingInputs &p_inputs, const LumenScene &p_scene, const LumenSurfaceCache &p_cache,
		const LumenRadianceCache &p_radiance_cache, bool p_radiance_cache_enabled) {
	const ScopedGpuLabel label("Lumen Translucency GI Volume");
	const RID hwrt_shader = pool->hwrt.shader.get_shader();
	const RID rt_set = p_inputs.rt_scene.get_uniform_set(hwrt_shader);
	const RID cache_set = p_cache.get_lookup_uniform_set(hwrt_shader, p_scene, p_cache.get_final_lighting());
	const RID rc_set = p_radiance_cache.get_read_uniform_set(hwrt_shader, p_radiance_cache_enabled);
	ERR_FAIL_COND_V(rt_set.is_null() || cache_set.is_null() || rc_set.is_null(), false);
	using TextureStorage = RendererRD::TextureStorage;
	auto *textures = TextureStorage::get_singleton();
	const RID sky = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_prefilter_cubemap() : textures->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_CUBEMAP_BLACK);
	const RID linear = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RD::Uniform tv = ubo(0, pool->active_uniform_buffer), frame = ubo(1, p_inputs.frame_buffer);
	const RD::Uniform hzb = texture(2, furthest_hzb(p_inputs)), point = sampler(3, pool->hzb_sampler);
	const uint32_t rc_enabled = p_radiance_cache_enabled;
	ERR_FAIL_COND_V(RD::get_singleton()->buffer_clear(pool->visible_count, 0, sizeof(uint32_t)) != OK, false);
	const RID rc_ubo = p_radiance_cache_enabled ? p_radiance_cache.get_uniform_buffer() : p_radiance_cache.get_inactive_uniform_buffer();
	const RID indirection = p_radiance_cache_enabled ? p_radiance_cache.get_current_indirection() : p_radiance_cache.get_inactive_indirection();
	if (!dispatch(pool->build_visible, { tv, frame, hzb, point, buffer(4, pool->visible_count), buffer(5, pool->visible_froxels), texture(6, p_inputs.targets.scene_depth), ubo(30, rc_ubo), texture(31, indirection) }, pool->froxel_groups, &rc_enabled, sizeof(rc_enabled))) {
		return false;
	}
	if (!dispatch(pool->indirect_args, { buffer(0, pool->visible_count), buffer(1, pool->trace_indirect_args) }, Vector3i(1, 1, 1))) {
		return false;
	}
	if (!dispatch_indirect(pool->hwrt, { tv, frame, image(5, pool->trace_radiance[0]), buffer(6, pool->visible_count), buffer(7, pool->visible_froxels), texture(26, sky), sampler(27, p_inputs.ibl_ready ? p_inputs.ibl_pass.get_cube_sampler() : linear), texture(48, p_inputs.blue_noise) }, pool->trace_indirect_args, nullptr, 0, rt_set, cache_set, rc_set)) {
		return false;
	}
	for (uint32_t pass = 0; pass < 3; ++pass) {
		struct FilterParams {
			int32_t direction[3];
			uint32_t pass_index;
		} params = {};
		static_assert(sizeof(FilterParams) == 16);
		params.direction[pass] = 1;
		params.pass_index = pass;
		if (!dispatch(pool->filter, { tv, hzb, point, texture(4, pool->trace_radiance[pass & 1]), image(5, pool->trace_radiance[(pass + 1) & 1]) },
					pool->trace_groups, &params, sizeof(params))) {
			return false;
		}
	}
	const uint32_t dst = pool->temporal_slot, src = dst ^ 1u;
	if (!dispatch(pool->integrate, { tv, frame, hzb, point, texture(4, pool->trace_radiance[1]), texture(5, pool->sh_history0[src]), texture(6, pool->sh_history1[src]), sampler(7, linear), image(8, pool->sh_history0[dst]), image(9, pool->sh_history1[dst]) }, pool->froxel_groups)) {
		return false;
	}
	LumenTranslucencySampleUniformsGPU sample = {};
	for (int i = 0; i < 3; ++i) {
		sample.grid_size[i] = pool->grid_size[i];
	}
	memcpy(sample.grid_z_params, GRID_Z_PARAMS, sizeof(GRID_Z_PARAMS));
	sample.rc_enabled = rc_enabled;
	sample.rc_clipmap_bias = TV_RC_CLIPMAP_BIAS;
	sample.indirect_intensity = p_inputs.environment.lumen.indirect_intensity;
	ERR_FAIL_COND_V(RD::get_singleton()->buffer_update(pool->sample_uniform_buffer, 0, sizeof(sample), &sample) != OK, false);
	pool->temporal_slot ^= 1u;
	pool->temporal_history_valid = true;
	pool->last_temporal_frame = p_inputs.frame.frame_index;
	pool->prev_grid_size = pool->grid_size;
	memcpy(pool->prev_camera_forward, p_inputs.frame.camera_forward, sizeof(pool->prev_camera_forward));
	ready = true;
	return true;
}

} // namespace RendererSceneRenderImplementation
