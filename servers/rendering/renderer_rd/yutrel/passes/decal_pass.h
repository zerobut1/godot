/**************************************************************************/
/*  decal_pass.h                                                          */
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

#include "servers/rendering/renderer_rd/yutrel/gpu_types.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_custom_material.h"

namespace RendererSceneRenderImplementation {

class SkinningPass;
class YutrelGpuScene;

// Deferred Mesh Decal pass.
// Renders @domain(decal) surfaces after BasePass + ForwardPrepass and before Lighting / Lumen.
// Uses read-only scene_depth with hardware Reverse-Z Depth Bias (depth_write = false) and blends
// selectively into scene_color (emissive), gbuffer_a (base_color), gbuffer_b (normal_ws), and
// gbuffer_c (roughness/metallic/specular) while strictly protecting shading_model_id (gbuffer_c.a),
// material_ao (gbuffer_a.a), gbuffer_b_aux (gbuffer_b.a), gbuffer_d, and velocity (unbound).
class DecalPass {
	struct DrawItem {
		RID material_rid;
		RID custom_shader;
		uint64_t revision = 0;
		int32_t priority = 0;
		uint32_t instance_id = 0;
		uint32_t primitive_count = 0;
		uint32_t first_index = 0;
		int32_t vertex_offset = 0;
		uint64_t pose_revision = 0;
		bool mirrored = false;
		RID shader;
		RID pipeline;
		RID frame_set;
		RID material_set;
		YutrelDecalRenderState render_state;
	};

	struct DecalOrder {
		bool operator()(const DrawItem &a, const DrawItem &b) const {
			if (a.priority != b.priority) {
				return a.priority < b.priority;
			}
			if (a.shader != b.shader) {
				return a.shader < b.shader;
			}
			if (a.pipeline != b.pipeline) {
				return a.pipeline.get_id() < b.pipeline.get_id();
			}
			if (a.material_set != b.material_set) {
				return a.material_set < b.material_set;
			}
			return a.instance_id < b.instance_id;
		}
	};

	struct CachedDecalMaterial {
		RID next_pass;
		RID custom_shader;
		uint64_t revision = 0;
		int32_t priority = 0;
		int mat_id = -1;
		bool valid = false;
		bool has_any_write = false;
	};

	struct ShaderParamPool {
		LocalVector<uint8_t> bytes;
		DynamicStorageBuffer buffer;
		uint32_t count = 0;
	};

	LocalVector<DrawItem> draws;
	LocalVector<InstanceData> instances;
	LocalVector<DrawIndexedIndirectCommand> indirect_cmds;
	LocalVector<YutrelRasterMaterialData> materials;
	HashMap<RID, ShaderParamPool> shader_param_pools;
	HashMap<RID, CachedDecalMaterial> resolved_materials;
	RID last_resolved_rid;
	CachedDecalMaterial last_resolved_entry;
	bool has_last_resolved = false;
	HashMap<RID, YutrelCustomMaterialData> custom_materials;
	YutrelCustomProgramCache custom_programs;
	DynamicStorageBuffer instance_buffer;
	DynamicStorageBuffer indirect_cmd_buffer;
	DynamicStorageBuffer material_buffer;
	bool geometry_uploaded = false;

	YutrelCustomProgram *_get_program(RID p_shader_rid, RID p_material_rid);
	bool _ensure_geometry_uploaded();
	CachedDecalMaterial _resolve_material(RID p_mat_rid, YutrelMaterialBridge &p_material_bridge);
	bool _mesh_has_decal_material(const RenderGeometryInstanceBase &p_instance, RID p_mesh_rid, YutrelMaterialBridge &p_material_bridge);
	void _add_mesh(const RenderGeometryInstanceBase &p_instance, RID p_mesh_rid, const Transform3D &p_transform,
			bool p_camera_mirrored, YutrelGpuScene &p_gpu_scene, SkinningPass *p_skinning_pass,
			bool p_teleported, YutrelMaterialBridge &p_material_bridge,
			const Basis *p_normal_basis, const real_t *p_determinant,
			const Color &p_instance_color, const Color &p_instance_custom);

public:
	void clear();
	void add(const RenderGeometryInstanceBase &p_instance, bool p_camera_mirrored, YutrelGpuScene &p_gpu_scene, SkinningPass *p_skinning_pass,
			YutrelMaterialBridge &p_material_bridge, const Basis *p_normal_basis = nullptr, const real_t *p_determinant = nullptr, bool p_teleported = false);

	bool has_draws() const { return !draws.is_empty(); }

	bool render(const SceneTextures &p_targets, RID p_frame_buffer, const YutrelGpuScene &p_gpu_scene, YutrelMaterialBridge &p_bridge,
			RenderingServerTypes::RenderInfo *p_render_info = nullptr);

#ifdef TOOLS_ENABLED
	uint64_t get_render_hash(uint64_t p_hash) const;
#endif
};

} // namespace RendererSceneRenderImplementation
