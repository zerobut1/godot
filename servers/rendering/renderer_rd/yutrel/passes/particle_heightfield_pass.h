/**************************************************************************/
/*  particle_heightfield_pass.h                                           */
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

#include "../geometry_batch.h"

#include "core/templates/paged_array.h"

class RenderGeometryInstance;

namespace yutrel {

// Captures the visible surfaces selected by SceneCull into the collider's D32 texture.
class ParticleHeightfieldPass : private GeometryBatch {
	RID frame_buffer;
	DynamicStorageBuffer visible_slots;
	DynamicStorageBuffer draw_records;

	bool _prepare_draws(RID p_fb, const FrameData &p_frame);

public:
	ParticleHeightfieldPass() : GeometryBatch(HEIGHTFIELD) {}
	~ParticleHeightfieldPass();

	void render(RID p_fb, const Transform3D &p_camera, const Projection &p_projection,
			const PagedArray<RenderGeometryInstance *> &p_instances, GPUScene &p_gpu_scene,
			MaterialSystem &p_material_system, float p_time, float p_time_step);
};

} // namespace yutrel
