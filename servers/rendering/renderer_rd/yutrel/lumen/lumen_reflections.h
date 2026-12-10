#pragma once

#include "servers/rendering/renderer_rd/yutrel/yutrel_render_data.h"

namespace RendererSceneRenderImplementation {

struct IndirectLightingInputs;
class LumenScene;
class LumenSurfaceCache;
class LumenRadianceCache;

class LumenReflections {
	struct Pool;
	Pool *pool = nullptr;
	bool ready = false;
	YutrelShaderProgram debug_shader;
	PipelineCacheRD debug_pipeline;

public:
	LumenReflections() = default;
	LumenReflections(const LumenReflections &) = delete;
	LumenReflections &operator=(const LumenReflections &) = delete;
	~LumenReflections() { disable(); }

	bool render(const IndirectLightingInputs &p_inputs, LumenScene &r_scene, const LumenSurfaceCache &p_cache,
			const LumenRadianceCache &p_radiance_cache, bool p_radiance_cache_enabled, bool p_allow_feedback_submit,
			bool p_bypass_denoiser = false);
	bool is_ready() const { return ready; }
	RID get_specular_indirect() const;
	RID get_specular_hit_distance() const;
	bool render_debug_view(const IndirectLightingInputs &p_inputs);
	void disable();
};

} // namespace RendererSceneRenderImplementation
