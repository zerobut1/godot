#pragma once

#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"

namespace yutrel {

class LumenWorldCache;
struct IndirectLightingInputs;
class LumenRadianceCache;

class LumenReflections {
	enum ReflectionPass { CLASSIFY,
		SETUP_ARGS,
		CLEAR_TILES,
		GENERATE_RAYS,
		TRACE_SCREEN,
		COMPACT,
		HWRT,
		HWRT_HIT_LIGHTING,
		HWRT_HIT_LIGHTING_LF,
		HWRT_HIT_LIGHTING_LF_RESOLVE,
		RESOLVE,
		TEMPORAL,
		SPATIAL,
		PASS_COUNT };
	enum DispatchSlot { DIRECT = -1,
		ACTIVE_TILES,
		CLEAR_LIST,
		COMPACTED_RAYS,
		LF_SAMPLES };

public:
	struct Pipelines {
		ComputePipeline shaders[PASS_COUNT];
		ShaderProgram debug_shader;
		PipelineCacheRD debug_pipeline;

		bool prepare(bool p_hit_lighting, bool p_hit_lighting_lf = false);
	};

private:
	Pipelines &pipelines;
	struct Pool;
	Pool *pool = nullptr;
	bool ready = false;

	bool dispatch(ReflectionPass p_pass, const LocalVector<RD::Uniform> &p_uniforms, DispatchSlot p_slot,
			const void *p_push = nullptr, uint32_t p_push_size = 0, RID p_rt_set = RID(), RID p_cache_set = RID(), RID p_rc_set = RID());

public:
	explicit LumenReflections(Pipelines &p_pipelines) :
			pipelines(p_pipelines) {}
	LumenReflections(const LumenReflections &) = delete;
	LumenReflections &operator=(const LumenReflections &) = delete;
	~LumenReflections() { disable(); }

	bool render(const IndirectLightingInputs &p_inputs, const LumenWorldCache &p_cache,
			const LumenRadianceCache &p_radiance_cache, bool p_radiance_cache_enabled,
			bool p_bypass_denoiser = false);
	bool is_ready() const { return ready; }
	RID get_specular_indirect() const;
	RID get_specular_hit_distance() const;
	bool render_debug_view(const IndirectLightingInputs &p_inputs);
	void disable();
};

} // namespace yutrel
