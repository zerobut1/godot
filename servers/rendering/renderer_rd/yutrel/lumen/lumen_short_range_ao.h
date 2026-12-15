#pragma once

#include "servers/rendering/multi_uma_buffer.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"

namespace yutrel {

struct IndirectLightingInputs;

class LumenShortRangeAO {
public:
	struct Pipelines {
		ComputePipeline horizon_search;
		ShaderProgram debug_shader;
		PipelineCacheRD debug_pipeline;
	};

private:
	Pipelines &pipelines;
	Size2i viewport_size, raw_size;
	uint32_t downsample_factor = 1;
	MultiUmaBuffer<1, 4> uniform_buffer{ "Lumen Short Range AO Uniforms" };
	RID raw_bent_normal;
	bool ready = false;

public:
	explicit LumenShortRangeAO(Pipelines &p_pipelines) :
			pipelines(p_pipelines) {}
	LumenShortRangeAO(const LumenShortRangeAO &) = delete;
	LumenShortRangeAO &operator=(const LumenShortRangeAO &) = delete;

	bool compute(const IndirectLightingInputs &p_inputs, uint32_t p_probe_downsample_factor, uint32_t p_downsample_factor = 2);
	bool render_debug_view(const IndirectLightingInputs &p_inputs, RID p_filtered_bent_normal, bool p_enabled);
	bool is_ready() const { return ready; }
	RID get_raw_bent_normal() const { return ready ? raw_bent_normal : RID(); }
	Size2i get_raw_size() const { return ready ? raw_size : Size2i(); }
	uint32_t get_downsample_factor() const { return ready ? downsample_factor : 1; }
	void disable();
	~LumenShortRangeAO() { disable(); }
};

} // namespace yutrel
