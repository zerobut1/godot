/**************************************************************************/
/*  scene_textures.h                                                      */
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

#include "core/math/rect2i.h"
#include "core/templates/rid.h"

namespace RendererSceneRenderImplementation {

struct SceneTextures {
	RID render_target;
	RID scene_color;
	RID sss_diffuse;
	RID scene_depth;
	RID scene_depth_copy;
	RID scene_color_copy;
	RID path_tracer_accum;
	RID gbuffer_a;
	RID gbuffer_b;
	RID gbuffer_c;
	RID gbuffer_d;
	RID shadow_mask;
	RID primary_shadow_mask;
	RID ao_texture;
	RID rt_reflection_texture;
	RID velocity;
	RID reactive_mask;
	RID upscaled_color;
	RID output_depth;
	RID output_color;
	RID depth_framebuffer;
	RID base_framebuffer;
	RID decal_framebuffer;
	RID forward_framebuffer;
	RID lighting_framebuffer;
	RID sss_lighting_framebuffer;
	RID output_framebuffer;
	Rect2i region;
	Rect2i output_region;
	bool output_linear = false;

	RID get_lighting_framebuffer() const { return sss_lighting_framebuffer.is_valid() ? sss_lighting_framebuffer : lighting_framebuffer; }
};

} // namespace RendererSceneRenderImplementation
