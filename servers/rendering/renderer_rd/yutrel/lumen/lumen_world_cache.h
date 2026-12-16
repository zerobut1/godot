#pragma once

#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"

#include <memory>

namespace yutrel {

struct IndirectLightingInputs;

// Cache grids follow one camera. Sharing them across viewports would change
// the clipmap and eviction decisions underneath the other view.
class LumenWorldCache {
public:
	struct Pipelines {
		ComputePipeline trace_paths, trace_light_functions, resolve;
		ShaderProgram visualize_shader;
		PipelineCacheRD visualize_pipeline;
	};

private:
	struct LightFunctionResources {
		DynamicStorageBuffer queue;
		DynamicStorageBuffer samples;
	};

	Pipelines &pipelines;
	std::unique_ptr<LightFunctionResources> light_functions;
	DynamicStorageBuffer light_grids;
	RID uniforms, keys, history[2], sums, indirect_sums;
	uint32_t entry_count = 0;
	uint32_t current = 0;
	uint32_t last_frame = 0;
	float last_density = 0.0f;
	int last_bounces = 0;
	float last_boost = 0.0f;
	uint32_t last_snapped_cell[3] = {};
	double last_camera[3] = {};
	bool valid = false;
	bool packed_lighting = false;
	bool r8_frames = false;

	void release();
	bool allocate(uint32_t p_entries);
	bool trace(const IndirectLightingInputs &p_inputs);
	void update_entries(uint32_t p_groups_x, uint32_t p_groups_y);

public:
	explicit LumenWorldCache(Pipelines &p_pipelines) :
			pipelines(p_pipelines) {}
	LumenWorldCache(const LumenWorldCache &) = delete;
	LumenWorldCache &operator=(const LumenWorldCache &) = delete;
	~LumenWorldCache();

	bool update(IndirectLightingInputs &r_inputs);
	bool render_debug_view(const IndirectLightingInputs &p_inputs);
	bool uses_packed_lighting() const { return packed_lighting; }
	bool uses_r8_frames() const { return r8_frames; }
	RID get_light_grid_buffer() const { return light_grids.get_buffer(); }
	RID get_read_uniform_set(RID p_shader, uint32_t p_set = 2) const;
};

} // namespace yutrel
