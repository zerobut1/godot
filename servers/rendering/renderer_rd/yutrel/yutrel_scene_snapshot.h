/**************************************************************************/
/*  yutrel_scene_snapshot.h                                               */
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

#include "core/math/aabb.h"
#include "core/math/color.h"
#include "core/math/transform_3d.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"

class RenderGeometryInstanceBase;

namespace RendererSceneRenderImplementation {

struct YutrelSceneInstanceSnapshot {
	// (slot_id, generation) identifies one lifetime in the GPU instance table.
	uint32_t slot_id = UINT32_MAX;
	uint32_t generation = 0;
	const RenderGeometryInstanceBase *geometry = nullptr;
	uint32_t sub_index = 0;
	uint32_t build_index = 0; // Dense TLAS order, independent of the persistent slot.
	uint64_t pose_revision = 0;
	RID mesh_rid;
	uint64_t mesh_version = 0;
	Transform3D transform;
	AABB local_aabb;
	Color instance_color = Color(1, 1, 1, 1);
	Color instance_custom = Color(0, 0, 0, 0);
	uint32_t first_surface = 0;
	uint32_t surface_count = 0;
	uint32_t ray_mask = 0;
	uint64_t transform_hash = 0;
	uint64_t material_hash = 0;
	bool shadows_only = false;
	bool casts_shadow = true;
	bool is_dynamic_skinned = false;
	bool active = false;
};

struct YutrelSceneDelta {
	LocalVector<uint32_t> added_slots;
	LocalVector<uint32_t> removed_slots;
	LocalVector<uint32_t> transform_changed_slots;
	LocalVector<uint32_t> mesh_changed_slots;
	LocalVector<uint32_t> material_changed_slots;
	uint64_t revision = 0;
	bool full_reset = false;

	bool has_changes() const {
		return full_reset || !added_slots.is_empty() || !removed_slots.is_empty() || !transform_changed_slots.is_empty() ||
				!mesh_changed_slots.is_empty() || !material_changed_slots.is_empty();
	}

	void clear_events() {
		added_slots.clear();
		removed_slots.clear();
		transform_changed_slots.clear();
		mesh_changed_slots.clear();
		material_changed_slots.clear();
		full_reset = false;
	}
};

struct YutrelSceneSnapshot {
	// Indexed by the TLAS custom index. Inactive slots retain their generation until reuse.
	LocalVector<YutrelSceneInstanceSnapshot> instances;
	YutrelSceneDelta delta;
	RID tlas;
	uint64_t scene_hash = 0;
	uint32_t active_instance_count = 0;

	bool has_tlas() const { return active_instance_count > 0 && tlas.is_valid(); }
};

} // namespace RendererSceneRenderImplementation
