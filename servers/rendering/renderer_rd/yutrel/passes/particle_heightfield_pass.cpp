/**************************************************************************/
/*  particle_heightfield_pass.cpp                                         */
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

#include "particle_heightfield_pass.h"

#include "../gpu_scene.h"
#include "../material_system.h"
#include "skinning_pass.h"

#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/rendering_server_globals.h"

namespace yutrel {

ParticleHeightfieldPass::~ParticleHeightfieldPass() {
	if (frame_buffer.is_valid()) {
		RD::get_singleton()->free_rid(frame_buffer);
	}
}

bool ParticleHeightfieldPass::_prepare_draws(RID p_fb, const FrameData &p_frame) {
	ERR_FAIL_COND_V(!prepare(), false);
	GeometryPool &pool = shadow_gpu_scene->get_geometry_pool();
	ERR_FAIL_COND_V(!pool.flush_packs(), false);
	if (SkinningPass *skinning = shadow_gpu_scene->get_skinning_pass()) {
		ERR_FAIL_COND_V(!skinning->dispatch_pending(pool), false);
	}

	RD *rd = RD::get_singleton();
	if (frame_buffer.is_null()) {
		frame_buffer = rd->uniform_buffer_create(sizeof(FrameData));
		ERR_FAIL_COND_V(frame_buffer.is_null(), false);
		rd->set_resource_name(frame_buffer, "Yutrel Particle Heightfield Frame");
	}
	ERR_FAIL_COND_V(rd->buffer_update(frame_buffer, 0, sizeof(p_frame), &p_frame) != OK, false);

	// The regular camera depth program already evaluates @vertex and alpha scissor.
	// Its visible-instance remap is the identity here, with no temporal history.
	LocalVector<uint32_t> slots;
	LocalVector<GPUDrawRecord> records;
	slots.resize_uninitialized(instances.size());
	records.resize_initialized(instances.size());
	for (uint32_t i = 0; i < instances.size(); ++i) {
		slots[i] = i;
		records[i].vertex_offset = records[i].prev_vertex_offset = shadow_indirect_cmds[i].vertex_offset;
		InstanceData &instance = instances[i];
		instance.flags |= InstanceData::STATIC_TRANSFORM;
		memcpy(instance.prev_model, instance.model, sizeof(instance.model));
	}
	ERR_FAIL_COND_V(!visible_slots.upload(slots, "Yutrel Particle Heightfield Slots"), false);
	ERR_FAIL_COND_V(!draw_records.upload(records, "Yutrel Particle Heightfield Draws"), false);
	ERR_FAIL_COND_V(!upload_geometry(), false);

	PassBindings bindings = geometry_bindings(frame_buffer);
	bindings.frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, pool.get_position_buffer()));
	bindings.frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, pool.get_attribute_buffer()));
	bindings.frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, draw_records.get_buffer()));
	bindings.frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, visible_slots.get_buffer()));
	resolve_pass(rd->framebuffer_get_format(p_fb), CustomPass::DEPTH, pipeline_template, bindings);
	sort_pipeline_range(0, draws.size(), pipeline_sort_keys);
	return true;
}

void ParticleHeightfieldPass::render(RID p_fb, const Transform3D &p_camera, const Projection &p_projection,
		const PagedArray<RenderGeometryInstance *> &p_instances, GPUScene &p_gpu_scene,
		MaterialSystem &p_material_system, float p_time, float p_time_step) {
	ERR_FAIL_COND(p_fb.is_null());
	const ScopedGpuLabel label("Yutrel Particle Heightfield", Color(0.4, 0.65, 0.8));
	RD *rd = RD::get_singleton();
	const uint64_t frame_number = RSG::rasterizer->get_frame_number();
	clear();
	shadow_gpu_scene = &p_gpu_scene;
	if (p_instances.size() != 0) {
		// Collider updates run before the first viewport, and may include off-camera skins.
		p_material_system.begin_frame();
		p_gpu_scene.get_geometry_pool().begin_frame(frame_number);
		if (SkinningPass *skinning = p_gpu_scene.get_skinning_pass()) {
			skinning->begin_frame(frame_number);
		}
		const bool mirrored = p_camera.basis.determinant() < 0;
		for (uint32_t i = 0; i < p_instances.size(); ++i) {
			const auto &instance = *static_cast<const RenderGeometryInstanceBase *>(p_instances[i]);
			if (instance.data->base_type == RSE::INSTANCE_MESH || instance.data->base_type == RSE::INSTANCE_MULTIMESH) {
				add_geometry(instance, mirrored, p_material_system);
			}
		}
	}

	FrameData frame;
	if (has_draws()) {
		// Godot supplies a GL ortho projection looking down the local Y axis.
		// Convert the volume bottom to zero and its top to one, clipping both ends.
		Projection correction;
		correction.set_depth_correction(true, true);
		const Projection projection = correction * p_projection;
		const Projection vp = projection * Projection(p_camera.affine_inverse());
		const Projection inv_vp = vp.inverse();
		for (int row = 0; row < 4; ++row) {
			for (int col = 0; col < 4; ++col) {
				frame.projection[row][col] = projection.columns[col][row];
				frame.view_projection[row][col] = vp.columns[col][row];
				frame.unjittered_view_projection[row][col] = vp.columns[col][row];
				frame.prev_unjittered_view_projection[row][col] = vp.columns[col][row];
				frame.inv_view_projection[row][col] = inv_vp.columns[col][row];
				frame.prev_inv_view_projection[row][col] = inv_vp.columns[col][row];
			}
		}
		for (int axis = 0; axis < 3; ++axis) {
			frame.camera_position[axis] = frame.prev_camera_position[axis] = p_camera.origin[axis];
			frame.camera_forward[axis] = p_camera.basis.get_column(2)[axis];
		}
		frame.camera_forward[3] = 1.0f;
		const Size2i size = rd->framebuffer_get_size(p_fb);
		frame.inv_viewport_size[0] = 1.0f / size.x;
		frame.inv_viewport_size[1] = 1.0f / size.y;
		frame.frame_index = uint32_t(frame_number);
		frame.z_far = p_projection.get_z_far();
		frame.time = frame.prev_time = p_time;
		frame.delta_time = p_time_step;
	}
	const bool ready = has_draws() && _prepare_draws(p_fb, frame);
	// Removing or hiding the last collider must also erase last frame's heights.
	const RD::DrawListID list = rd->draw_list_begin(p_fb, RD::DRAW_CLEAR_DEPTH, {}, 0.0f);
	if (ready) {
		struct {
			float vp[4][4];
			uint32_t draw_id;
			uint32_t frame_index;
		} draw;
		memcpy(draw.vp, frame.view_projection, sizeof(draw.vp));
		draw.frame_index = frame.frame_index;
		draw_ordered(list, pipeline_sort_keys, draw);
	}
	rd->draw_list_end();
}

} // namespace yutrel
