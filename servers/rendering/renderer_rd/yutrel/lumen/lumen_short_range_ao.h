#pragma once

#include "servers/rendering/renderer_rd/yutrel/yutrel_render_data.h"

namespace RendererSceneRenderImplementation {

struct IndirectLightingInputs;

class LumenShortRangeAO {
	Size2i viewport_size;
	RID uniform_buffer, raw_bent_normal;
	bool ready = false;
	YutrelComputeShader horizon_search;
	YutrelShaderProgram debug_shader;
	PipelineCacheRD debug_pipeline;

public:
	bool compute(const IndirectLightingInputs &p_inputs, uint32_t p_probe_downsample_factor);
	bool render_debug_view(const IndirectLightingInputs &p_inputs, RID p_filtered_bent_normal, bool p_enabled);
	bool is_ready() const { return ready; }
	RID get_raw_bent_normal() const { return ready ? raw_bent_normal : RID(); }
	void disable();
	~LumenShortRangeAO() { disable(); }
};

} // namespace RendererSceneRenderImplementation
