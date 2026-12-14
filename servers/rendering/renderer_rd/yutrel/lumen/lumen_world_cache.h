#pragma once

#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"

namespace yutrel {

struct IndirectLightingInputs;
class LumenScene;
class LumenSurfaceCache;

// Cache grids follow one camera. Sharing them across viewports would change
// the clipmap and eviction decisions underneath the other view.
class LumenWorldCache {
	ComputePipeline trace_paths, resolve;
	ShaderProgram visualize_shader;
	PipelineCacheRD visualize_pipeline;
	RID uniforms, keys, history[2], sums, indirect_sums;
	uint32_t entry_count = 0;
	uint32_t current = 0;
	uint32_t last_frame = 0;
	float last_density = 0.0f;
	int last_bounces = 0;
	float last_boost = 0.0f;
	bool valid = false;
	bool packed_lighting = false;
	bool r8_frames = false;

	void release();
	bool allocate(uint32_t p_entries);
	bool trace(const IndirectLightingInputs &p_inputs);
	void update_entries(uint32_t p_groups_x, uint32_t p_groups_y);

public:
	LumenWorldCache() = default;
	LumenWorldCache(const LumenWorldCache &) = delete;
	LumenWorldCache &operator=(const LumenWorldCache &) = delete;
	~LumenWorldCache();

	bool update(IndirectLightingInputs &r_inputs);
	bool render_debug_view(const IndirectLightingInputs &p_inputs);
	bool uses_packed_lighting() const { return packed_lighting; }
	bool uses_r8_frames() const { return r8_frames; }
	RID get_read_uniform_set(RID p_shader, uint32_t p_set = 2) const;
};

// Exactly one backend is present. The HWRT entry points have different set 2
// layouts, so neither backend requires descriptors for the inactive cache.
struct LumenCacheLookup {
	LumenScene *scene = nullptr;
	const LumenSurfaceCache *surface = nullptr;
	const LumenWorldCache *world = nullptr;

	bool uses_packed_lighting() const;
	bool uses_r8_frames() const;
	uint64_t get_lighting_generation() const;
	RID get_lookup_uniform_set(RID p_shader, bool p_hit_lighting = false, bool p_radiosity_enabled = false) const;
};

} // namespace yutrel
