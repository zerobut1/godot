/**************************************************************************/
/*  debug_view_pass.h                                                     */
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

#include "servers/rendering/renderer_rd/pipeline_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_shader_program.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_viewport_settings.h"

namespace RendererSceneRenderImplementation {

struct YutrelPipelineTargets;
class YutrelRayTracingScene;

class DebugViewPass {
	YutrelShaderProgram debug_shader;
	PipelineCacheRD debug_pipeline;
	YutrelShaderProgram rt_debug_shader;
	PipelineCacheRD rt_debug_pipeline;

public:
	bool prepare();
	void render(const YutrelPipelineTargets &p_targets, DebugViewMode p_mode, bool p_has_primary_shadow);
	bool render_rt_surface(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, YutrelRayTracingScene &p_scene, DebugViewMode p_mode);
};

} // namespace RendererSceneRenderImplementation
