#pragma once

#include "lumen_constants.h"
#include "lumen_scene_lighting.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"

namespace RendererSceneRenderImplementation {

// The shader uses translated world space. Both sets of corners use this frame's camera origin.
struct alignas(16) LumenRadianceCacheUniformsGPU {
	float clipmap_corner_and_cell_size[LumenConstants::RC_NUM_CLIPMAPS][4];
	float last_frame_clipmap_corner_and_cell_size[LumenConstants::RC_NUM_CLIPMAPS][4];
	float probe_tmin[4];
	float camera_position[3];
	float reprojection_radius_scale;
	float inv_clipmap_fade_size, downsample_distance_sq, supersample_distance_sq;
	uint32_t frame_number;
	uint32_t num_frames_to_keep, num_probes_to_trace_budget, max_probes_to_trace;
	float max_trace_distance;
	float spatial_filter_max_angle, sky_light_leaking;
	uint32_t frame_index_mod8, temp_atlas_modulo_mask;
	float sky_params[3];
	uint32_t temp_atlas_divide_shift;
	float quantization_error[3], padding2;
};
static_assert(alignof(LumenRadianceCacheUniformsGPU) == 16);
static_assert(sizeof(LumenRadianceCacheUniformsGPU) == 240);
static_assert(offsetof(LumenRadianceCacheUniformsGPU, last_frame_clipmap_corner_and_cell_size) == 64);
static_assert(offsetof(LumenRadianceCacheUniformsGPU, probe_tmin) == 128);
static_assert(offsetof(LumenRadianceCacheUniformsGPU, camera_position) == 144);
static_assert(offsetof(LumenRadianceCacheUniformsGPU, inv_clipmap_fade_size) == 160);
static_assert(offsetof(LumenRadianceCacheUniformsGPU, num_frames_to_keep) == 176);
static_assert(offsetof(LumenRadianceCacheUniformsGPU, spatial_filter_max_angle) == 192);
static_assert(offsetof(LumenRadianceCacheUniformsGPU, temp_atlas_modulo_mask) == 204);
static_assert(offsetof(LumenRadianceCacheUniformsGPU, sky_params) == 208);
static_assert(offsetof(LumenRadianceCacheUniformsGPU, temp_atlas_divide_shift) == 220);
static_assert(offsetof(LumenRadianceCacheUniformsGPU, quantization_error) == 224);

class LumenRadianceCache {
	enum Pass {
		CLEAR_FREE_LIST, CLEAR_INDIRECTION, MARK_PROBES, UPDATE_CACHE, CLEAR_UPDATE,
		ALLOCATE_PROBES, SELECT_BUCKET, ALLOCATE_TRACES, SETUP_ARGS, GENERATE_TILES,
		TRACE_ARGS, HWRT, FILTER, FIXUP_BORDERS, VISUALIZE_BUILD, PASS_COUNT
	};
	struct Pool;
	Pool *pool = nullptr;
	ComputePipeline shaders[PASS_COUNT];
	YutrelShaderProgram visualize_shader;
	PipelineCacheRD visualize_pipeline;
	mutable RID inactive_uniforms, inactive_indirection, inactive_offsets, inactive_depth;
	bool history_valid = false;
	bool mark_open = false;
	bool reuse_history = false;

	bool ensure_inactive() const;
	bool prepare(const LumenSurfaceCache &p_cache);
	bool dispatch(Pass p_pass, const LocalVector<RD::Uniform> &p_uniforms, uint32_t p_x = 1, uint32_t p_y = 1, uint32_t p_z = 1,
			RID p_args = RID(), RID p_rt_set = RID(), RID p_cache_set = RID(), const Rect2i *p_viewport = nullptr);
	bool trace_and_filter(const IndirectLightingInputs &p_inputs, const LumenScene &p_scene, const LumenSurfaceCache &p_cache);

public:
	LumenRadianceCache() = default;
	LumenRadianceCache(const LumenRadianceCache &) = delete;
	LumenRadianceCache &operator=(const LumenRadianceCache &) = delete;
	bool update(const IndirectLightingInputs &p_inputs, const LumenScene &p_scene, const LumenSurfaceCache &p_cache);
	// Other producers can mark current_indirection after begin_mark and before update_after_mark.
	bool begin_mark(const IndirectLightingInputs &p_inputs, const LumenScene &p_scene, const LumenSurfaceCache &p_cache);
	bool mark_from_depth(const IndirectLightingInputs &p_inputs);
	bool update_after_mark(const IndirectLightingInputs &p_inputs, const LumenScene &p_scene, const LumenSurfaceCache &p_cache);
	RID get_uniform_buffer() const;
	RID get_current_indirection() const;
	RID get_world_offset() const;
	RID get_final_radiance_atlas() const;
	RID get_depth_probe_atlas() const;
	RID get_inactive_uniform_buffer() const;
	RID get_inactive_indirection() const;
	RID get_read_uniform_set(RID p_shader, bool p_enabled, uint32_t p_set = 3) const;
	bool is_history_valid() const { return history_valid; }
	bool render_debug_view(const IndirectLightingInputs &p_inputs);
	void disable();
	~LumenRadianceCache();
};

} // namespace RendererSceneRenderImplementation
