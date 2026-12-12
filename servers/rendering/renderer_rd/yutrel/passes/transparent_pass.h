/**************************************************************************/
/*  transparent_pass.h                                                    */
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
#include "fog_pass.h"
#include "ibl_pass.h"
#include "indirect_lighting_provider.h"
#include "local_light_pass.h"

#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"
#include "servers/rendering/renderer_rd/yutrel/world_gi.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_custom_material.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_gpu_scene.h"

namespace RendererSceneRenderImplementation {

class YutrelRayTracingScene;

// GPU-Driven Forward Transparent pass using Mega-Buffer Vertex Pulling, Opaque HZB culling,
// software backface culling, Premultiplied Alpha (MIX+ADD) coalescing, and MultiDrawIndirect.
class TransparentPass {
	static constexpr uint32_t BLEND_BUCKET_COUNT = 3; // 0 = MIX/ADD (premultiplied), 1 = SUB, 2 = MUL

	RD::PipelineDepthStencilState depth_state;
	RD::PipelineColorBlendState blends[BLEND_BUCKET_COUNT];
	bool templates_ready = false;

	YutrelCustomProgramCache programs;
	DynamicStorageBuffer light_buffer;
	DynamicStorageBuffer shadow_buffer;
	RID fallback_depth;

	YutrelCustomProgram *_get_program(RID p_shader_rid, uint64_t p_version, CustomPass p_pass);
	bool _upload_lights(const LocalVector<DirectionalLightItem> &p_lights, const YutrelRayTracingScene *p_rt_scene);
	void _build_csm_bindings(RID p_shadow_array, RID p_comparison_sampler, LocalVector<RD::Uniform> &r_bindings);

public:
	// Bindless material table, DFG, prefiltered sky, the CSM atlas, inline fog 3D LUTs, and the active indirect textures.
	static constexpr uint32_t get_rt_sampled_images(uint32_t p_indirect_textures = WorldGIBindings::TEXTURE_COUNT,
			uint32_t p_material_textures = YutrelMaterialBridge::MAX_BINDLESS_TEXTURES) {
		return p_material_textures + 3 + FogPass::INLINE_SAMPLED_IMAGES + p_indirect_textures;
	}

	TransparentPass() = default;
	~TransparentPass();

	bool prepare();
	void render(const SceneTextures &p_targets, RID p_frame_buffer, YutrelGpuScene &p_gpu_scene, YutrelMaterialBridge &p_material_bridge,
			const YutrelGpuScene::CullHZBParams &p_opaque_hzb, const LocalVector<DirectionalLightItem> &p_lights, const LocalLightPass &p_local,
			YutrelRayTracingScene *p_rt_scene, RID p_shadow_array, RID p_comparison_sampler, RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl,
			const YutrelSkyParams &p_sky, const WorldGIBindings &p_world_gi, const TransparentIndirectExtension &p_indirect_extension,
			const FogPass *p_fog = nullptr, RenderingServerTypes::RenderInfo *p_render_info = nullptr, bool p_clear_reactive = true);
};

} // namespace RendererSceneRenderImplementation
