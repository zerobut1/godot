/**************************************************************************/
/*  csm_shadow_pass.h                                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "directional_light_pass.h"

#include "servers/rendering/renderer_rd/yutrel/yutrel_custom_material.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_geometry_batch.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_gpu_scene.h"

namespace RendererSceneRenderImplementation {

// GPU-Driven Cascaded Shadow Map pass using Mega-Buffer Vertex Pulling, 5-plane
// ortho GPU frustum culling, and vkCmdDrawIndexedIndirectCount per cascade layer.
// Retains a lazy fallback batch exclusively for CustomPass::FORWARD_SHADOW casters.
class CSMShadowPass {
	class ForwardShadowBatch : private YutrelGeometryBatch {
	public:
		ForwardShadowBatch() : YutrelGeometryBatch(SHADOW) {}
		using YutrelGeometryBatch::clear;
		using YutrelGeometryBatch::has_draws;
		using YutrelGeometryBatch::prepare;

		uint32_t get_draw_count() const { return draws.size(); }
		void add(const RenderGeometryInstanceBase &p_instance, bool p_mirrored, YutrelMaterialBridge &p_bridge) {
			add_geometry(p_instance, p_mirrored, p_bridge);
		}
		bool prepare_draw(RD::FramebufferFormatID p_fb_format, RID p_frame_buffer) {
			if (!upload_geometry()) {
				return false;
			}
			const PassBindings bindings = geometry_bindings(p_frame_buffer);
			resolve_pass(p_fb_format, CustomPass::SHADOW, pipeline_template, bindings);
			return true;
		}
		void draw_slice(RD::DrawListID p_list, uint32_t p_begin, uint32_t p_end, const float p_vp[4][4], uint32_t p_frame_index, RenderingServerTypes::RenderInfo *p_render_info) {
			if (p_begin >= p_end) {
				return;
			}
			sort_pipeline_range(p_begin, p_end, pipeline_sort_keys);
			struct {
				float vp[4][4];
				uint32_t draw_id;
				uint32_t frame_index;
			} draw;
			draw.frame_index = p_frame_index;
			memcpy(draw.vp, p_vp, sizeof(draw.vp));
			draw_ordered(p_list, pipeline_sort_keys, draw, p_render_info);
		}
	};

	YutrelShaderProgram shadow_shader;
	PipelineCacheRD shadow_opaque_pipeline;
	RD::PipelineDepthStencilState depth_state;
	RD::PipelineColorBlendState depth_blend;
	bool templates_ready = false;

	HashMap<Pair<RID, int>, YutrelCustomProgram *> programs;
	ForwardShadowBatch forward_shadow_batch;

	RID depth_array;
	LocalVector<RID> framebuffers;
	uint32_t resolution = 0;

	static void _setup_pipeline(PipelineCacheRD &r_pipeline, RID p_shader, const RD::PipelineDepthStencilState &p_depth, const RD::PipelineColorBlendState &p_blend);
	void _evict_stale_programs();
	YutrelCustomProgram *_get_program(RID p_shader_rid, uint64_t p_version);
	bool _ensure_array(uint32_t p_resolution, uint32_t p_layers);

public:
	using ShadowInstanceSyncFn = bool (*)(const RenderGeometryInstanceBase &p_instance, uint64_t p_frame, YutrelGpuScene &r_gpu_scene, YutrelMaterialBridge &r_bridge);

	CSMShadowPass() = default;
	~CSMShadowPass();

	bool prepare();
	bool render(const RenderDataRD &p_data, LocalVector<DirectionalLightItem> &r_lights, uint32_t p_resolution, uint32_t p_frame_index,
			YutrelGpuScene &p_gpu_scene, YutrelMaterialBridge &p_bridge, RID p_frame_buffer, ShadowInstanceSyncFn p_sync_fn);
	RID get_depth_array() const { return depth_array; }
};

} // namespace RendererSceneRenderImplementation
