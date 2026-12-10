/**************************************************************************/
/*  yutrel_fog_volume_settings.h                                          */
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

#include "core/math/color.h"
#include "core/math/transform_3d.h"
#include "core/math/vector3.h"
#include "core/object/object_id.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"

namespace RendererSceneRenderImplementation {

struct YutrelFogVolumeSettings {
	enum Shape : uint32_t {
		SHAPE_BOX = 0,
		SHAPE_SPHERE = 1,
		SHAPE_CYLINDER = 2,
	};

	enum BlendMode : uint32_t {
		BLEND_ADD = 0,
		BLEND_MIX = 1,
		BLEND_MULTIPLY = 2,
	};

	static constexpr uint32_t MAX_ACTIVE_VOLUMES = 64;

	// Maps world-space coordinates to local unit volume space ([-0.5, 0.5]^3).
	Transform3D world_to_local;
	Vector3 world_origin = Vector3();
	Vector3 size = Vector3(10.0f, 10.0f, 10.0f);

	Shape shape = SHAPE_BOX;
	BlendMode blend_mode = BLEND_ADD;
	float edge_fade = 0.25f;
	int priority = 0;

	float density = 0.05f;
	float height_falloff = 0.0f;
	float height_offset = 0.0f;
	Color linear_albedo = Color(1.0f, 1.0f, 1.0f);
	Color linear_absorption_color = Color(0.0f, 0.0f, 0.0f);
	float extinction_scale = 1.0f;
	Color linear_emissive = Color(0.0f, 0.0f, 0.0f);
	float scattering_distribution = 0.2f;
	float main_light_scale = 1.0f;
	float light_function_weight = 1.0f;
	float noise_strength = 0.0f;

	ObjectID owner;

	static void get_all(RID p_scenario, LocalVector<YutrelFogVolumeSettings> &r_volumes, uint64_t &r_revision);
	static void publish(RID p_scenario, const YutrelFogVolumeSettings &p_settings);
	static void erase(RID p_scenario, ObjectID p_owner);
};

} // namespace RendererSceneRenderImplementation
