/**************************************************************************/
/*  yutrel_subsurface_profile.cpp                                         */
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

#include "yutrel_subsurface_profile.h"

#include "core/object/class_db.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_subsurface_profile_settings.h"

using RendererSceneRenderImplementation::YutrelSubsurfaceProfileGPU;
using RendererSceneRenderImplementation::YutrelSubsurfaceProfileRegistry;

void YutrelSubsurfaceProfile::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_profile_id"), &YutrelSubsurfaceProfile::get_profile_id);

	ClassDB::bind_method(D_METHOD("set_mean_free_path_color", "value"), &YutrelSubsurfaceProfile::set_mean_free_path_color);
	ClassDB::bind_method(D_METHOD("get_mean_free_path_color"), &YutrelSubsurfaceProfile::get_mean_free_path_color);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "mean_free_path_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_mean_free_path_color", "get_mean_free_path_color");

	ClassDB::bind_method(D_METHOD("set_mean_free_path_distance", "value"), &YutrelSubsurfaceProfile::set_mean_free_path_distance);
	ClassDB::bind_method(D_METHOD("get_mean_free_path_distance"), &YutrelSubsurfaceProfile::get_mean_free_path_distance);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "mean_free_path_distance", PROPERTY_HINT_RANGE, "0,10,0.05,suffix:cm"), "set_mean_free_path_distance", "get_mean_free_path_distance");

	ClassDB::bind_method(D_METHOD("set_world_unit_scale", "value"), &YutrelSubsurfaceProfile::set_world_unit_scale);
	ClassDB::bind_method(D_METHOD("get_world_unit_scale"), &YutrelSubsurfaceProfile::get_world_unit_scale);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "world_unit_scale", PROPERTY_HINT_RANGE, "0.01,10,0.01"), "set_world_unit_scale", "get_world_unit_scale");

	ClassDB::bind_method(D_METHOD("set_scatter_tint", "value"), &YutrelSubsurfaceProfile::set_scatter_tint);
	ClassDB::bind_method(D_METHOD("get_scatter_tint"), &YutrelSubsurfaceProfile::get_scatter_tint);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "scatter_tint", PROPERTY_HINT_COLOR_NO_ALPHA), "set_scatter_tint", "get_scatter_tint");

	ClassDB::bind_method(D_METHOD("set_transmission_tint", "value"), &YutrelSubsurfaceProfile::set_transmission_tint);
	ClassDB::bind_method(D_METHOD("get_transmission_tint"), &YutrelSubsurfaceProfile::get_transmission_tint);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "transmission_tint", PROPERTY_HINT_COLOR_NO_ALPHA), "set_transmission_tint", "get_transmission_tint");

	ClassDB::bind_method(D_METHOD("set_transmission_strength", "value"), &YutrelSubsurfaceProfile::set_transmission_strength);
	ClassDB::bind_method(D_METHOD("get_transmission_strength"), &YutrelSubsurfaceProfile::get_transmission_strength);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "transmission_strength", PROPERTY_HINT_RANGE, "0,2,0.01"), "set_transmission_strength", "get_transmission_strength");
}

void YutrelSubsurfaceProfile::set_mean_free_path_color(Color p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	p_value.a = 1.0f;
	if (mean_free_path_color == p_value) {
		return;
	}
	mean_free_path_color = p_value;
	_publish();
}

void YutrelSubsurfaceProfile::set_mean_free_path_distance(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	p_value = CLAMP(p_value, 0.0f, 10.0f);
	if (mean_free_path_distance == p_value) {
		return;
	}
	mean_free_path_distance = p_value;
	_publish();
}

void YutrelSubsurfaceProfile::set_world_unit_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	p_value = CLAMP(p_value, 0.01f, 10.0f);
	if (world_unit_scale == p_value) {
		return;
	}
	world_unit_scale = p_value;
	_publish();
}

void YutrelSubsurfaceProfile::set_scatter_tint(Color p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	p_value.a = 1.0f;
	if (scatter_tint == p_value) {
		return;
	}
	scatter_tint = p_value;
	_publish();
}

void YutrelSubsurfaceProfile::set_transmission_tint(Color p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	p_value.a = 1.0f;
	if (transmission_tint == p_value) {
		return;
	}
	transmission_tint = p_value;
	_publish();
}

void YutrelSubsurfaceProfile::set_transmission_strength(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	p_value = CLAMP(p_value, 0.0f, 2.0f);
	if (transmission_strength == p_value) {
		return;
	}
	transmission_strength = p_value;
	_publish();
}

void YutrelSubsurfaceProfile::_publish() {
	const Color mfp = mean_free_path_color.srgb_to_linear();
	const Color scatter = scatter_tint.srgb_to_linear();
	const Color transmission = transmission_tint.srgb_to_linear();
	YutrelSubsurfaceProfileGPU data;
	for (int i = 0; i < 3; i++) {
		data.mean_free_path_color[i] = mfp[i];
		data.scatter_tint[i] = scatter[i];
		data.transmission_tint[i] = transmission[i];
	}
	data.mean_free_path_distance = mean_free_path_distance;
	data.world_unit_scale = world_unit_scale;
	data.transmission_strength = transmission_strength;
	YutrelSubsurfaceProfileRegistry::update(profile_id, data);
	emit_changed();
}

YutrelSubsurfaceProfile::YutrelSubsurfaceProfile() :
		profile_id(YutrelSubsurfaceProfileRegistry::allocate()) {
}

YutrelSubsurfaceProfile::~YutrelSubsurfaceProfile() {
	YutrelSubsurfaceProfileRegistry::free_slot(profile_id);
}
