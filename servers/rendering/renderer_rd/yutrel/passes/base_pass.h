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

#include "servers/rendering/renderer_rd/yutrel/yutrel_geometry_batch.h"

namespace RendererSceneRenderImplementation {

class BasePass : public YutrelGeometryBatch {
	struct DepthSortKey {
		uint64_t shader_id = 0;
		uint64_t pipeline_id = 0;
		uint64_t material_id = 0;
		uint64_t vertex_array_id = 0;
		uint32_t bucket = 0; // Bit 31: alpha_scissor, bits 0..30: coarse front-to-back distance bucket.
		uint32_t instance_id = 0;
		uint32_t draw_index = 0;
		uint8_t cull_key = 0;
	};

	struct ByDepthSortKey {
		bool operator()(const DepthSortKey &a, const DepthSortKey &b) const {
			if (a.bucket != b.bucket) {
				return a.bucket < b.bucket;
			}
			if (a.shader_id != b.shader_id) {
				return a.shader_id < b.shader_id;
			}
			if (a.pipeline_id != b.pipeline_id) {
				return a.pipeline_id < b.pipeline_id;
			}
			if (a.material_id != b.material_id) {
				return a.material_id < b.material_id;
			}
			if (a.cull_key != b.cull_key) {
				return a.cull_key < b.cull_key;
			}
			if (a.vertex_array_id != b.vertex_array_id) {
				return a.vertex_array_id < b.vertex_array_id;
			}
			return a.instance_id < b.instance_id;
		}
	};

	YutrelShaderProgram depth_shader;
	PipelineTable depth_pipelines;
	LocalVector<RID> depth_material_sets;
	LocalVector<DepthSortKey> depth_sort_keys;

	RID _get_frame_set(RID p_shader, RID p_frame_buffer) const;
	bool _render_depth(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, RID p_material_sampler);

public:
	BasePass() : YutrelGeometryBatch(BASE) {}
	bool has_sss_candidates() const { return (get_visible_shading_models() & YutrelMaterialBridge::SHADING_SSS_MODELS) != 0; }
	bool prepare();
	void add(const RenderGeometryInstanceBase &p_instance, bool p_camera_mirrored, YutrelMaterialBridge &p_material_bridge,
			YutrelGeometryBatch &p_transparent, const Vector3 &p_camera_position, const Vector3 &p_camera_forward, const Transform3D &p_prev_transform,
			const Basis *p_normal_basis = nullptr, const real_t *p_determinant = nullptr) {
		add_geometry(p_instance, p_camera_mirrored, p_material_bridge, &p_transparent, p_camera_position, p_camera_forward, &p_prev_transform, 0, p_normal_basis, p_determinant);
	}
	bool render(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, RID p_material_sampler, const Color &p_clear_color, RenderingServerTypes::RenderInfo *p_render_info = nullptr);
};

} // namespace RendererSceneRenderImplementation
