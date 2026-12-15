/**************************************************************************/
/*  debug_view_pass.cpp                                                   */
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

#include "debug_view_pass.h"

#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/yutrel/ray_tracing_scene.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"

namespace yutrel {

namespace {

struct DebugViewPushConstant {
	Point2i viewport_origin;
	Size2i render_size;
	Point2i output_origin;
	Size2i output_size;
	uint32_t output_linear;
	uint32_t mode;
	uint32_t has_primary_shadow;
};

static_assert(sizeof(DebugViewPushConstant) == 44);

} // namespace

bool DebugViewPass::prepare() {
	if (refresh_shader(debug_shader, "debug/debug_view.slang", false, {}, 0)) {
		debug_pipeline.setup(debug_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, RD::PipelineColorBlendState::create_disabled());
	}
	return debug_shader.get_shader().is_valid();
}

void DebugViewPass::render(const SceneTextures &p_targets, DebugViewMode p_mode, bool p_has_primary_shadow) {
	using TextureStorage = RendererRD::TextureStorage;
	TextureStorage *textures = TextureStorage::get_singleton();
	const RID white = textures->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	const RID transparent = textures->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_TRANSPARENT);
	RID lighting = p_targets.scene_color;
	if (p_mode == DebugViewMode::SUBSURFACE_DIFFUSE) {
		lighting = p_targets.sss_diffuse.is_valid() ? p_targets.sss_diffuse : textures->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	}
	const RID shadow_mask = p_targets.shadow_mask.is_valid() ? p_targets.shadow_mask : white;
	const RID ao_texture = p_targets.ao_texture.is_valid() ? p_targets.ao_texture : white;
	const RID rt_reflection = p_targets.rt_reflection_texture.is_valid() ? p_targets.rt_reflection_texture : transparent;
	const RD::Uniform debug_uniforms[] = {
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, p_targets.gbuffer_a),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.gbuffer_b),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_targets.gbuffer_c),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_targets.scene_depth),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, lighting),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, shadow_mask),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, ao_texture),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, rt_reflection),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 8, p_targets.velocity),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 9, p_targets.gbuffer_d),
	};
	const DebugViewPushConstant debug = { p_targets.region.position, p_targets.region.size, p_targets.output_region.position, p_targets.output_region.size, p_targets.output_linear, uint32_t(p_mode), p_has_primary_shadow };
	draw_fullscreen_push("Yutrel DebugViewPass", Color(0.6, 0.5, 0.9), p_targets.output_region, p_targets.output_framebuffer, debug_pipeline, debug_uniforms, &debug, sizeof(debug));
}

bool DebugViewPass::render_rt_surface(const SceneTextures &p_targets, RID p_frame_buffer, RayTracingScene &p_scene, DebugViewMode p_mode) {
	if (refresh_shader(rt_debug_shader, "debug/rt_debug_view.slang", false, {}, 0)) {
		rt_debug_pipeline.setup(rt_debug_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, RD::PipelineColorBlendState::create_disabled());
	}
	const RID shader = rt_debug_shader.get_shader();
	ERR_FAIL_COND_V(shader.is_null(), false);
	const RD::Uniform frame_uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer);
	const RID scene_set = p_scene.get_uniform_set(shader);
	ERR_FAIL_COND_V(scene_set.is_null(), false);
	struct RTDebugData {
		uint32_t output_linear, mode, has_tlas, padding;
	} push = { p_targets.output_linear, uint32_t(p_mode), p_scene.has_tlas(), 0 };
	static_assert(sizeof(push) == 16);
	draw_fullscreen_push("Yutrel RTDebugViewPass", Color(0.5, 0.75, 0.9), p_targets.output_region, p_targets.output_framebuffer, rt_debug_pipeline, VectorView<RD::Uniform>(&frame_uniform, 1), &push, sizeof(push), false, scene_set);
	return true;
}

} // namespace yutrel
