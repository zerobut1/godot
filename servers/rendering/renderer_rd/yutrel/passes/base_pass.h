/**************************************************************************/
/*  base_pass.h                                                           */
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

#include "hzb_pass.h"

#include "servers/rendering/renderer_rd/yutrel/yutrel_custom_material.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_gpu_scene.h"

namespace RendererSceneRenderImplementation {

// GPU-Driven Deferred Depth Prepass + BasePass using Vertex Pulling & vkCmdDrawIndexedIndirectCount.
class BasePass {
	YutrelShaderProgram depth_shader;
	PipelineCacheRD depth_opaque_pipeline;
	RD::PipelineDepthStencilState depth_state;
	RD::PipelineColorBlendState depth_blend;
	RD::PipelineDepthStencilState base_depth_state;
	RD::PipelineColorBlendState base_blend;
	bool templates_ready = false;

	HashMap<Pair<RID, int>, YutrelCustomProgram *> programs;

	static void _setup_pipeline(PipelineCacheRD &r_pipeline, RID p_shader, const RD::PipelineDepthStencilState &p_depth, const RD::PipelineColorBlendState &p_blend);
	void _evict_stale_programs();
	YutrelCustomProgram *_get_program(RID p_shader_rid, uint64_t p_version, CustomPass p_pass);
	bool _render_depth(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, const YutrelGpuScene &p_gpu_scene, YutrelMaterialBridge &p_material_bridge, bool p_clear);

public:
	struct TwoPhaseHZB {
		HZBPass *hzb_pass = nullptr;
		HZBPass::History *hzb_history = nullptr;
		Projection prev_vp;
		Projection curr_vp;
		bool prev_hzb_valid = false;
	};

	BasePass() = default;
	~BasePass();

	bool prepare();
	bool render(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, YutrelGpuScene &p_gpu_scene,
			YutrelMaterialBridge &p_material_bridge, const Color &p_clear_color, RenderingServerTypes::RenderInfo *p_render_info = nullptr,
			const TwoPhaseHZB *p_hzb = nullptr);
};

} // namespace RendererSceneRenderImplementation
