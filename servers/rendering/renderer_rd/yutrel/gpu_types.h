/**************************************************************************/
/*  gpu_types.h                                                           */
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

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"

namespace RendererSceneRenderImplementation {

struct FrameData {
	// Matrices (384 bytes = 6 x 64-byte cachelines)
	float view_projection[4][4] = {};
	float inv_view_projection[4][4] = {};
	float projection[4][4] = {};
	float unjittered_view_projection[4][4] = {};
	float prev_unjittered_view_projection[4][4] = {};
	float prev_inv_view_projection[4][4] = {};
	// Camera vectors (48 bytes)
	float camera_position[4] = {};
	float prev_camera_position[4] = {};
	float camera_forward[4] = {};
	// Viewport & TAA jitter pairs (32 bytes)
	float viewport_origin[2] = {};
	float inv_viewport_size[2] = {};
	float jitter_uv[2] = {};
	float prev_jitter_uv[2] = {};
	// Scalars packed in 16-byte groups (48 bytes)
	uint32_t frame_index = 0;
	uint32_t history_valid = 0;
	float z_near = 0.0f;
	float z_far = 0.0f;
	float pre_exposure = 1.0f;
	float prev_pre_exposure = 1.0f;
	float exposure = 1.0f;
	float prev_exposure = 1.0f;
	float time = 0.0f;
	float delta_time = 0.0f;
	float prev_time = 0.0f;
	float _frame_pad1 = 0.0f;
};

static_assert(sizeof(FrameData) == 512);
static_assert(offsetof(FrameData, view_projection) == 0);
static_assert(offsetof(FrameData, inv_view_projection) == 64);
static_assert(offsetof(FrameData, projection) == 128);
static_assert(offsetof(FrameData, unjittered_view_projection) == 192);
static_assert(offsetof(FrameData, prev_unjittered_view_projection) == 256);
static_assert(offsetof(FrameData, prev_inv_view_projection) == 320);
static_assert(offsetof(FrameData, camera_position) == 384);
static_assert(offsetof(FrameData, prev_camera_position) == 400);
static_assert(offsetof(FrameData, camera_forward) == 416);
static_assert(offsetof(FrameData, viewport_origin) == 432);
static_assert(offsetof(FrameData, inv_viewport_size) == 440);
static_assert(offsetof(FrameData, jitter_uv) == 448);
static_assert(offsetof(FrameData, prev_jitter_uv) == 456);
static_assert(offsetof(FrameData, frame_index) == 464);
static_assert(offsetof(FrameData, history_valid) == 468);
static_assert(offsetof(FrameData, z_near) == 472);
static_assert(offsetof(FrameData, z_far) == 476);
static_assert(offsetof(FrameData, pre_exposure) == 480);
static_assert(offsetof(FrameData, prev_pre_exposure) == 484);
static_assert(offsetof(FrameData, exposure) == 488);
static_assert(offsetof(FrameData, prev_exposure) == 492);
static_assert(offsetof(FrameData, time) == 496);
static_assert(offsetof(FrameData, delta_time) == 500);
static_assert(offsetof(FrameData, prev_time) == 504);

struct alignas(16) InstanceData {
	enum Flags : uint32_t {
		COMPRESSED = 1,
		HAS_TANGENT = 2,
		HAS_COLOR = 4,
		HAS_UV2 = 8,
		NO_NORMAL = 16,
		MIRRORED = 32,
		STATIC_TRANSFORM = 64,
	};

	float model[3][4] = {};
	float normal[3][4] = {};
	float prev_model[3][4] = {};
	float aabb_position[3] = {};
	uint32_t flags = 0;
	float aabb_size[3] = {};
	uint32_t material_id = 0;
	float uv_scale[4] = {};
	float instance_color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
	float instance_custom[4] = {};

	void set_transform(const Transform3D &p_transform, const Basis &p_normal) {
		RendererRD::MaterialStorage::store_transform_transposed_3x4(p_transform, &model[0][0]);
		for (int row = 0; row < 3; row++) {
			for (int column = 0; column < 3; column++) {
				normal[row][column] = p_normal.rows[row][column];
			}
		}
	}

	void set_instance_data(const Color &p_color, const Color &p_custom) {
		instance_color[0] = p_color.r;
		instance_color[1] = p_color.g;
		instance_color[2] = p_color.b;
		instance_color[3] = p_color.a;
		instance_custom[0] = p_custom.r;
		instance_custom[1] = p_custom.g;
		instance_custom[2] = p_custom.b;
		instance_custom[3] = p_custom.a;
	}

	void set_compressed_aabb(const AABB &p_aabb) {
		flags |= COMPRESSED;
		for (int axis = 0; axis < 3; axis++) {
			aabb_position[axis] = p_aabb.position[axis];
			aabb_size[axis] = p_aabb.size[axis];
		}
	}
};

static_assert(sizeof(InstanceData) == 224);
static_assert(alignof(InstanceData) == 16);
static_assert(offsetof(InstanceData, model) == 0);
static_assert(offsetof(InstanceData, normal) == 48);
static_assert(offsetof(InstanceData, prev_model) == 96);
static_assert(offsetof(InstanceData, aabb_position) == 144);
static_assert(offsetof(InstanceData, flags) == 156);
static_assert(offsetof(InstanceData, aabb_size) == 160);
static_assert(offsetof(InstanceData, material_id) == 172);
static_assert(offsetof(InstanceData, uv_scale) == 176);
static_assert(offsetof(InstanceData, instance_color) == 192);
static_assert(offsetof(InstanceData, instance_custom) == 208);

struct DrawIndexedIndirectCommand {
	uint32_t index_count = 0;
	uint32_t instance_count = 1;
	uint32_t first_index = 0;
	int32_t vertex_offset = 0;
	uint32_t first_instance = 0;
};

static_assert(sizeof(DrawIndexedIndirectCommand) == 20);

} // namespace RendererSceneRenderImplementation
