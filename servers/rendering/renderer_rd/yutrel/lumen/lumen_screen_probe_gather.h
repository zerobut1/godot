#pragma once

#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"

namespace yutrel {

struct IndirectLightingInputs;
class LumenWorldCache;
class LumenRadianceCache;
class LumenTranslucencyVolume;

struct alignas(16) ScreenProbeUniformsGPU {
	Point2i viewport_origin;
	Size2i viewport_size, view_size, atlas_size;
	uint32_t downsample_factor, tracing_oct_res, gather_oct_res, gather_oct_res_with_border;
	uint32_t num_uniform, max_adaptive, frame_index_mod8, ray_dir_frame_index;
	float max_trace_distance, sky_light_leaking;
	uint32_t rc_enabled, probe_history_valid;
	float hzb_uv_factor[2], hzb_inv_uv_factor[2];
	float hzb_base_texel_size[2], depth_thickness_scale, padding;
	float sky_params[3], sky_prefilter_max_mip;
	float quantization_error[3], padding2;
	uint32_t state_frame_index, temporal_history_valid;
	float full_res_jitter_width, spatial_filter_max_angle;
	float sample_radiance_atlas_uv_mul[2], sample_radiance_probe_uv_mul[2];
	float sample_radiance_probe_uv_add[2], max_frames_accumulated, inv_fraction_moving;
	float prev_camera_forward[3], max_fast_update_amount;
	uint32_t srao_enabled, srao_history_valid, srao_apply_during_integration;
	float srao_neighborhood_clamp_scale;
	uint32_t srao_size[2], srao_downsample_factor, padding3;
};
static_assert(alignof(ScreenProbeUniformsGPU) == 16);
static_assert(sizeof(ScreenProbeUniformsGPU) == 240);
static_assert(offsetof(ScreenProbeUniformsGPU, downsample_factor) == 32);
static_assert(offsetof(ScreenProbeUniformsGPU, num_uniform) == 48);
static_assert(offsetof(ScreenProbeUniformsGPU, max_trace_distance) == 64);
static_assert(offsetof(ScreenProbeUniformsGPU, hzb_uv_factor) == 80);
static_assert(offsetof(ScreenProbeUniformsGPU, hzb_base_texel_size) == 96);
static_assert(offsetof(ScreenProbeUniformsGPU, sky_params) == 112);
static_assert(offsetof(ScreenProbeUniformsGPU, quantization_error) == 128);
static_assert(offsetof(ScreenProbeUniformsGPU, state_frame_index) == 144);
static_assert(offsetof(ScreenProbeUniformsGPU, sample_radiance_atlas_uv_mul) == 160);
static_assert(offsetof(ScreenProbeUniformsGPU, sample_radiance_probe_uv_add) == 176);
static_assert(offsetof(ScreenProbeUniformsGPU, max_frames_accumulated) == 184);
static_assert(offsetof(ScreenProbeUniformsGPU, prev_camera_forward) == 192);
static_assert(offsetof(ScreenProbeUniformsGPU, max_fast_update_amount) == 204);
static_assert(offsetof(ScreenProbeUniformsGPU, srao_enabled) == 208);
static_assert(offsetof(ScreenProbeUniformsGPU, srao_history_valid) == 212);
static_assert(offsetof(ScreenProbeUniformsGPU, srao_apply_during_integration) == 216);
static_assert(offsetof(ScreenProbeUniformsGPU, srao_neighborhood_clamp_scale) == 220);
static_assert(offsetof(ScreenProbeUniformsGPU, srao_size) == 224);
static_assert(offsetof(ScreenProbeUniformsGPU, srao_downsample_factor) == 232);

class LumenScreenProbeGather {
public:
	// Indices are in VkDispatchIndirectCommand units.
	enum IndirectArgs { GROUP_PER_PROBE,
		THREAD_PER_PROBE,
		TRACE_COMPACTION,
		THREAD_PER_TRACE,
		THREAD_PER_GATHER,
		THREAD_PER_GATHER_WITH_BORDER,
		ARG_COUNT };

	struct Outputs {
		Size2i viewport_size, view_size, atlas_size;
		uint32_t downsample_factor = 0, tracing_oct_res = 0, gather_oct_res = 0, max_num_adaptive_probes = 0;
		RID uniform_buffer, probe_indirect_args;
		RID screen_probe_scene_depth, screen_probe_world_normal, screen_probe_world_speed, screen_probe_world_position;
		RID num_adaptive_probes, adaptive_probe_data, adaptive_probe_placement_mask;
		RID screen_tile_adaptive_probe_header, screen_tile_adaptive_probe_indices;
		RID brdf_pdf_sh, lighting_pdf, structured_is_ray_infos;
		RID trace_radiance, trace_hit, compacted_trace_allocator, compacted_trace_data, compacted_trace_indirect_args;
	};
	const Outputs *get_outputs() const { return ready ? &outputs : nullptr; }
	bool has_updated_radiance_cache() const { return updated_radiance_cache; }
	bool trace(const IndirectLightingInputs &p_inputs, const LumenWorldCache &p_cache,
			LumenRadianceCache &p_radiance_cache, bool p_radiance_cache_enabled, LumenTranslucencyVolume *p_translucency_volume);
	bool filter(const IndirectLightingInputs &p_inputs);
	bool integrate_and_temporal(const IndirectLightingInputs &p_inputs, RID p_raw_short_range_ao = RID(), bool p_apply_during_integration = false, Size2i p_raw_srao_size = Size2i(), uint32_t p_raw_srao_downsample = 1);
	bool has_indirect_lighting() const { return diffuse_indirect.is_valid(); }
	RID get_diffuse_indirect() const { return diffuse_indirect; }
	RID get_backface_diffuse_indirect() const { return backface_diffuse_indirect; }
	RID get_rough_specular_indirect() const { return rough_specular_indirect; }
	bool has_short_range_ao() const { return short_range_ao.is_valid(); }
	bool should_apply_short_range_ao_in_composite() const { return has_short_range_ao() && !short_range_ao_applied_in_integrate; }
	RID get_short_range_ao() const { return short_range_ao; }
	RID get_inactive_short_range_ao();
	bool render_debug_view(const IndirectLightingInputs &p_inputs);
	void disable();

private:
	enum Pass { DOWNSAMPLE,
		MARK,
		SPAWN,
		SETUP_ARGS,
		SCREEN_DATA,
		MARK_RC,
		LIGHTING_PDF,
		GENERATE_RAYS,
		COMPACT,
		COMPACT_ARGS,
		CLEAR_TRACES,
		TRACE_SCREEN,
		HWRT,
		APPLY_SKY,
		COMPOSITE_TRACES,
		CALCULATE_MOVING,
		FILTER_TRACES,
		CONVERT_IRRADIANCE,
		FIXUP_BORDERS,
		INTEGRATE,
		TEMPORAL,
		PASS_COUNT };

public:
	struct Pipelines {
		ComputePipeline shaders[PASS_COUNT];
		// The standard array holds the 8x8 entry points. Different gather
		// qualities can be active simultaneously in separate viewports.
		ComputePipeline lighting_pdf_4, lighting_pdf_16;
		ComputePipeline generate_rays_4, generate_rays_16;
		ShaderProgram debug_shader;
		PipelineCacheRD debug_pipeline;
	};

	explicit LumenScreenProbeGather(Pipelines &p_pipelines) :
			pipelines(p_pipelines) {}
	LumenScreenProbeGather(const LumenScreenProbeGather &) = delete;
	LumenScreenProbeGather &operator=(const LumenScreenProbeGather &) = delete;
	~LumenScreenProbeGather();

private:
	Pipelines &pipelines;
	struct Pool;
	Pool *pool = nullptr;
	Outputs outputs;
	RID diffuse_indirect, backface_diffuse_indirect, rough_specular_indirect;
	RID short_range_ao;
	bool short_range_ao_applied_in_integrate = false;
	// Composite and SPG need an R32_UINT descriptor even when Short-Range AO is disabled.
	RID inactive_short_range_ao;
	bool ready = false, filter_ready = false, updated_radiance_cache = false;

	ComputePipeline &get_pipeline(Pass p_pass);
	bool prepare(const IndirectLightingInputs &p_inputs, const LumenWorldCache &p_cache);
	bool dispatch(Pass p_pass, const LocalVector<RD::Uniform> &p_uniforms, Size2i p_groups = Size2i(1, 1),
			RID p_args = RID(), uint32_t p_index = 0, RID p_rt_set = RID(), const void *p_push = nullptr, uint32_t p_push_size = 0,
			RID p_cache_set = RID(), RID p_rc_set = RID());
	bool compact(bool p_for_sky);
};
} // namespace yutrel
