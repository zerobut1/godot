/**************************************************************************/
/*  forward_pass.h                                                        */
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
#include "particle_pass.h"
#include "servers/rendering/renderer_rd/yutrel/custom_shader_program.h"
#include "servers/rendering/renderer_rd/yutrel/gpu_types.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"

class RenderGeometryInstanceBase;

namespace yutrel {

class LocalLightPass;
class SkinningPass;
class GPUScene;
class RayTracingScene;
struct ForwardIndirectOutputs;

class ForwardPass {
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
		float distance = 0.0f;
		bool mirrored = false;
		RID shader;
		RID pipeline;
		RID frame_set;
		RID material_set;
		RID rt_set;
		RID local_light_set;
		PassRenderState render_state;
	};

	struct PrepassOrder {
		bool operator()(const DrawItem &a, const DrawItem &b) const {
			if (a.priority != b.priority) {
				return a.priority < b.priority;
			}
			if (a.distance != b.distance) {
				return a.distance < b.distance;
			}
			return a.instance_id < b.instance_id;
		}
	};

	struct OpaqueOrder {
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

	struct TransparentOrder {
		bool operator()(const DrawItem &a, const DrawItem &b) const {
			if (a.priority != b.priority) {
				return a.priority < b.priority;
			}
			if (a.distance != b.distance) {
				return a.distance > b.distance;
			}
			return a.instance_id < b.instance_id;
		}
	};

	struct CachedForwardMaterial {
		RID next_pass;
		RID custom_shader;
		uint64_t revision = 0;
		int32_t priority = 0;
		int mat_id = -1;
		bool valid = false;
		bool prepass_enabled = false;
		bool forward_enabled = false;
		ForwardQueue forward_queue = ForwardQueue::OPAQUE;
		bool uses_scene_color = false;
		bool uses_rt_scene = false;
	};

	struct ShaderParamPool {
		LocalVector<uint8_t> bytes;
		DynamicStorageBuffer buffer;
		uint32_t count = 0;
	};

	LocalVector<DrawItem> prepass_draws;
	LocalVector<DrawItem> opaque_draws;
	LocalVector<DrawItem> pre_transparent_draws;
	LocalVector<DrawItem> transparent_draws;
	bool opaque_needs_scene_color = false;
	bool pre_transparent_needs_scene_color = false;
	bool transparent_needs_scene_color = false;
	bool any_needs_rt_scene = false;
	bool needs_full_depth_fog = false;
	LocalVector<InstanceData> instances;
	LocalVector<int32_t> prev_vertex_deltas;
	LocalVector<DrawIndexedIndirectCommand> indirect_cmds;
	LocalVector<RasterMaterialData> materials;
	HashMap<RID, ShaderParamPool> shader_param_pools;
	HashMap<RID, CachedForwardMaterial> resolved_materials;
	RID last_resolved_rid;
	CachedForwardMaterial last_resolved_entry;
	bool has_last_resolved = false;
	HashMap<RID, CustomMaterialData> custom_materials;
	CustomPipelineCache custom_programs;
	DynamicStorageBuffer instance_buffer;
	DynamicStorageBuffer prev_vertex_delta_buffer;
	DynamicStorageBuffer indirect_cmd_buffer;
	DynamicStorageBuffer material_buffer;
	DynamicStorageBuffer light_buffer;
	ParticlePass *particle_pass = nullptr;
	LocalVector<ParticlePass::DispatchItem> pending_particle_jobs;
	uint32_t pending_particle_instance_slots = 0;
	RID indirect_params_buffer;
	RID inactive_indirect_params_buffer;
	uint32_t forward_rt_reflection_rate = 0;
	uint32_t inactive_buffer_rate = 0;
	RID fallback_uint_texture;
	bool geometry_uploaded = false;
	bool lights_uploaded = false;

	CustomShaderProgram *_get_program(RID p_shader_rid, RID p_material_rid, CustomPass p_pass);
	bool _ensure_geometry_uploaded();
	bool _ensure_lights_uploaded(const LocalVector<DirectionalLightItem> &p_lights);
	bool _ensure_indirect_resources();
	void _resolve_draws(LocalVector<DrawItem> &r_draws, RD::FramebufferFormatID p_fb_format, CustomPass p_pass, CustomPass p_rt_pass,
			const LocalVector<RD::Uniform> &p_frame_uniforms, MaterialSystem &p_bridge, RayTracingScene *p_rt_scene,
			const LocalLightPass *p_local_lights, bool p_is_prepass, uint32_t p_color_attachments, bool p_transparent_reactive);
	template <typename PushConstT>
	static void _submit_draws(RD *p_rd, RD::DrawListID p_list, const LocalVector<DrawItem> &p_draws, RID p_index_array, RID p_indirect_buffer, PushConstT &r_pc, RenderingServerTypes::RenderInfo *p_render_info);
	bool _render_forward(ForwardQueue p_queue, const SceneTextures &p_targets, RID p_frame_buffer, const GPUScene &p_gpu_scene,
			const LocalVector<DirectionalLightItem> &p_lights, RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl, const SkyParams &p_sky,
			MaterialSystem &p_bridge, RayTracingScene *p_rt_scene, const LocalLightPass *p_local_lights,
			const ForwardIndirectOutputs *p_indirect, bool p_clear_reactive, const FogPass *p_fog, RenderingServerTypes::RenderInfo *p_render_info);

	CachedForwardMaterial _resolve_material(RID p_mat_rid, MaterialSystem &p_material_system);
	bool _mesh_has_forward_material(const RenderGeometryInstanceBase &p_instance, RID p_mesh_rid, MaterialSystem &p_material_system);
	void _add_mesh(const RenderGeometryInstanceBase &p_instance, RID p_mesh_rid, const Transform3D &p_transform,
			const Transform3D &p_prev_transform, bool p_camera_mirrored, GPUScene &p_gpu_scene, SkinningPass *p_skinning_pass,
			bool p_teleported, MaterialSystem &p_material_system,
			const Vector3 &p_camera_position, const Vector3 &p_camera_forward,
			const Basis *p_normal_basis, const real_t *p_determinant,
			const Color &p_instance_color, const Color &p_instance_custom);
	void _add_particles(const RenderGeometryInstanceBase &p_instance, bool p_camera_mirrored, GPUScene &p_gpu_scene,
			MaterialSystem &p_material_system, const Vector3 &p_camera_position, const Vector3 &p_camera_forward,
			const Vector3 &p_camera_up, const Transform3D &p_prev_transform, const real_t *p_determinant);

public:
	static constexpr uint32_t RT_SAMPLED_IMAGES = MAX_BINDLESS_TEXTURES + 15 + FogPass::INLINE_SAMPLED_IMAGES;

	~ForwardPass();

	void set_particle_pass(ParticlePass *p_particle_pass) { particle_pass = p_particle_pass; }
	void clear();
	void set_forward_rt_reflection_rate(ForwardRTReflectionRate p_rate, int p_render_width);
	void add(const RenderGeometryInstanceBase &p_instance, bool p_camera_mirrored, GPUScene &p_gpu_scene, SkinningPass *p_skinning_pass,
			MaterialSystem &p_material_system, const Vector3 &p_camera_position, const Vector3 &p_camera_forward,
			const Transform3D &p_prev_transform, const Basis *p_normal_basis = nullptr, const real_t *p_determinant = nullptr,
			bool p_teleported = false, const Vector3 &p_camera_up = Vector3(0, 1, 0));

	bool has_prepass_draws() const { return !prepass_draws.is_empty(); }
	bool has_opaque_draws() const { return !opaque_draws.is_empty(); }
	bool has_pre_transparent_draws() const { return !pre_transparent_draws.is_empty(); }
	bool has_transparent_draws() const { return !transparent_draws.is_empty(); }
	bool needs_scene_color_opaque() const { return opaque_needs_scene_color; }
	bool needs_scene_color_pre_transparent() const { return pre_transparent_needs_scene_color; }
	bool needs_scene_color_transparent() const { return transparent_needs_scene_color; }
	bool needs_rt_scene() const { return any_needs_rt_scene; }
	bool requires_full_depth_fog() const { return needs_full_depth_fog; }

	bool render_prepass(const SceneTextures &p_targets, RID p_frame_buffer, const GPUScene &p_gpu_scene, MaterialSystem &p_bridge,
			RenderingServerTypes::RenderInfo *p_render_info = nullptr);
	bool render_opaque(const SceneTextures &p_targets, RID p_frame_buffer, const GPUScene &p_gpu_scene, const LocalVector<DirectionalLightItem> &p_lights,
			RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl, const SkyParams &p_sky, MaterialSystem &p_bridge,
			RayTracingScene *p_rt_scene = nullptr, const LocalLightPass *p_local_lights = nullptr,
			const ForwardIndirectOutputs *p_indirect = nullptr, const FogPass *p_fog = nullptr, RenderingServerTypes::RenderInfo *p_render_info = nullptr);
	bool render_pre_transparent(const SceneTextures &p_targets, RID p_frame_buffer, const GPUScene &p_gpu_scene, const LocalVector<DirectionalLightItem> &p_lights,
			RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl, const SkyParams &p_sky, MaterialSystem &p_bridge,
			RayTracingScene *p_rt_scene, const LocalLightPass *p_local_lights, bool p_clear_reactive,
			const FogPass *p_fog = nullptr, RenderingServerTypes::RenderInfo *p_render_info = nullptr);
	bool render_transparent(const SceneTextures &p_targets, RID p_frame_buffer, const GPUScene &p_gpu_scene, const LocalVector<DirectionalLightItem> &p_lights,
			RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl, const SkyParams &p_sky, MaterialSystem &p_bridge,
			RayTracingScene *p_rt_scene, const LocalLightPass *p_local_lights, bool p_clear_reactive,
			const FogPass *p_fog = nullptr, RenderingServerTypes::RenderInfo *p_render_info = nullptr);

#ifdef TOOLS_ENABLED
	uint64_t get_render_hash(uint64_t p_hash) const;
#endif
};

} // namespace yutrel
