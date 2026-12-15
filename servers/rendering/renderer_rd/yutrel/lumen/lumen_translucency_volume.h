#pragma once

#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"

namespace yutrel {

class LumenWorldCache;
class LumenRadianceCache;

struct alignas(16) LumenTranslucencySampleUniformsGPU {
	uint32_t grid_size[3], rc_enabled;
	float grid_z_params[3];
	uint32_t rc_clipmap_bias;
	float indirect_intensity;
	uint32_t padding[3];
};
static_assert(sizeof(LumenTranslucencySampleUniformsGPU) == 48 && alignof(LumenTranslucencySampleUniformsGPU) == 16);
static_assert(offsetof(LumenTranslucencySampleUniformsGPU, rc_enabled) == 12);
static_assert(offsetof(LumenTranslucencySampleUniformsGPU, grid_z_params) == 16);
static_assert(offsetof(LumenTranslucencySampleUniformsGPU, rc_clipmap_bias) == 28);
static_assert(offsetof(LumenTranslucencySampleUniformsGPU, indirect_intensity) == 32);

class LumenTranslucencyVolume {
public:
	struct Pipelines {
		ComputePipeline mark, build_visible, indirect_args, hwrt, filter, integrate;
	};

private:
	Pipelines &pipelines;
	struct Pool;
	Pool *pool = nullptr;
	bool ready = false;

public:
	static constexpr uint32_t RT_SAMPLED_IMAGES = 4;

	explicit LumenTranslucencyVolume(Pipelines &p_pipelines) :
			pipelines(p_pipelines) {}
	LumenTranslucencyVolume(const LumenTranslucencyVolume &) = delete;
	LumenTranslucencyVolume &operator=(const LumenTranslucencyVolume &) = delete;
	~LumenTranslucencyVolume() { disable(); }

	bool prepare_frame(const IndirectLightingInputs &p_inputs, const LumenWorldCache &p_cache);
	bool mark_radiance_probes(const IndirectLightingInputs &p_inputs, LumenRadianceCache &r_radiance_cache);
	bool render(const IndirectLightingInputs &p_inputs, const LumenWorldCache &p_cache,
			const LumenRadianceCache &p_radiance_cache, bool p_radiance_cache_enabled);
	TransparentIndirectExtension get_transparent_indirect(const LumenRadianceCache &p_radiance_cache, bool p_radiance_cache_enabled) const;
	bool is_ready() const { return ready; }
	void disable();
};

} // namespace yutrel
