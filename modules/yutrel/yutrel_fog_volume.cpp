/**************************************************************************/
/*  yutrel_fog_volume.cpp                                                 */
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

#include "yutrel_fog_volume.h"

#include "core/object/class_db.h"
#include "scene/resources/3d/world_3d.h"
#include "servers/rendering/rendering_server_default.h"

using RendererSceneRenderImplementation::YutrelFogVolumeSettings;

static_assert(int(YutrelFogVolume::SHAPE_BOX) == int(YutrelFogVolumeSettings::SHAPE_BOX));
static_assert(int(YutrelFogVolume::SHAPE_SPHERE) == int(YutrelFogVolumeSettings::SHAPE_SPHERE));
static_assert(int(YutrelFogVolume::SHAPE_CYLINDER) == int(YutrelFogVolumeSettings::SHAPE_CYLINDER));
static_assert(int(YutrelFogVolume::BLEND_ADD) == int(YutrelFogVolumeSettings::BLEND_ADD));
static_assert(int(YutrelFogVolume::BLEND_MIX) == int(YutrelFogVolumeSettings::BLEND_MIX));
static_assert(int(YutrelFogVolume::BLEND_MULTIPLY) == int(YutrelFogVolumeSettings::BLEND_MULTIPLY));

YutrelFogVolume::YutrelFogVolume() {
	set_notify_transform(true);
}

void YutrelFogVolume::_publish() {
	if (scenario.is_null()) {
		return;
	}
	if (is_visible_in_tree()) {
		Transform3D xf = get_global_transform();
		xf.basis.scale_local(size.maxf(0.01f));
		const real_t det = xf.basis.determinant();
		if (!Math::is_finite(det) || Math::abs(det) < 1e-8f) {
			YutrelFogVolumeSettings::erase(scenario, get_instance_id());
		} else {
			YutrelFogVolumeSettings snapshot;
			snapshot.world_to_local = xf.affine_inverse();
			snapshot.world_origin = xf.origin;
			snapshot.size = size.maxf(0.01f);
			snapshot.shape = YutrelFogVolumeSettings::Shape(shape);
			snapshot.blend_mode = YutrelFogVolumeSettings::BlendMode(blend_mode);
			snapshot.edge_fade = edge_fade;
			snapshot.priority = priority;
			snapshot.density = density;
			snapshot.height_falloff = height_falloff;
			snapshot.height_offset = height_offset;
			snapshot.linear_albedo = albedo.srgb_to_linear();
			snapshot.linear_absorption_color = absorption_color.srgb_to_linear();
			snapshot.extinction_scale = extinction_scale;
			snapshot.linear_emissive = emissive.srgb_to_linear();
			snapshot.scattering_distribution = scattering_distribution;
			snapshot.main_light_scale = main_light_scale;
			snapshot.light_function_weight = light_function_weight;
			snapshot.noise_strength = noise_strength;
			snapshot.owner = get_instance_id();
			YutrelFogVolumeSettings::publish(scenario, snapshot);
		}
	} else {
		YutrelFogVolumeSettings::erase(scenario, get_instance_id());
	}
	RenderingServerDefault::redraw_request();
}

void YutrelFogVolume::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_WORLD: {
			scenario = get_world_3d()->get_scenario();
			_publish();
		} break;
		case NOTIFICATION_TRANSFORM_CHANGED:
		case NOTIFICATION_VISIBILITY_CHANGED: {
			_publish();
		} break;
		case NOTIFICATION_EXIT_WORLD: {
			YutrelFogVolumeSettings::erase(scenario, get_instance_id());
			scenario = RID();
			RenderingServerDefault::redraw_request();
		} break;
	}
}

void YutrelFogVolume::set_shape(Shape p_value) {
	shape = p_value;
	_publish();
}

void YutrelFogVolume::set_blend_mode(BlendMode p_value) {
	blend_mode = p_value;
	_publish();
}

void YutrelFogVolume::set_size(const Vector3 &p_value) {
	ERR_FAIL_COND(!p_value.is_finite());
	size = p_value.maxf(0.01f);
	_publish();
}

void YutrelFogVolume::set_edge_fade(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	edge_fade = CLAMP(p_value, 0.0f, 1.0f);
	_publish();
}

void YutrelFogVolume::set_priority(int p_value) {
	priority = p_value;
	_publish();
}

void YutrelFogVolume::set_density(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	density = MAX(p_value, 0.0f);
	_publish();
}

void YutrelFogVolume::set_height_falloff(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	height_falloff = MAX(p_value, 0.0f);
	_publish();
}

void YutrelFogVolume::set_height_offset(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	height_offset = p_value;
	_publish();
}

void YutrelFogVolume::set_albedo(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	albedo = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	_publish();
}

void YutrelFogVolume::set_absorption_color(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	absorption_color = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	_publish();
}

void YutrelFogVolume::set_extinction_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	extinction_scale = MAX(p_value, 0.0f);
	_publish();
}

void YutrelFogVolume::set_emissive(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	emissive = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	_publish();
}

void YutrelFogVolume::set_scattering_distribution(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	scattering_distribution = CLAMP(p_value, -0.95f, 0.95f);
	_publish();
}

void YutrelFogVolume::set_main_light_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	main_light_scale = MAX(p_value, 0.0f);
	_publish();
}

void YutrelFogVolume::set_light_function_weight(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	light_function_weight = CLAMP(p_value, 0.0f, 1.0f);
	_publish();
}

void YutrelFogVolume::set_noise_strength(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	noise_strength = CLAMP(p_value, 0.0f, 1.0f);
	_publish();
}

void YutrelFogVolume::_bind_methods() {
	BIND_ENUM_CONSTANT(SHAPE_BOX);
	BIND_ENUM_CONSTANT(SHAPE_SPHERE);
	BIND_ENUM_CONSTANT(SHAPE_CYLINDER);
	BIND_ENUM_CONSTANT(BLEND_ADD);
	BIND_ENUM_CONSTANT(BLEND_MIX);
	BIND_ENUM_CONSTANT(BLEND_MULTIPLY);

	ClassDB::bind_method(D_METHOD("set_shape", "value"), &YutrelFogVolume::set_shape);
	ClassDB::bind_method(D_METHOD("get_shape"), &YutrelFogVolume::get_shape);
	ClassDB::bind_method(D_METHOD("set_blend_mode", "value"), &YutrelFogVolume::set_blend_mode);
	ClassDB::bind_method(D_METHOD("get_blend_mode"), &YutrelFogVolume::get_blend_mode);
	ClassDB::bind_method(D_METHOD("set_size", "value"), &YutrelFogVolume::set_size);
	ClassDB::bind_method(D_METHOD("get_size"), &YutrelFogVolume::get_size);
	ClassDB::bind_method(D_METHOD("set_edge_fade", "value"), &YutrelFogVolume::set_edge_fade);
	ClassDB::bind_method(D_METHOD("get_edge_fade"), &YutrelFogVolume::get_edge_fade);
	ClassDB::bind_method(D_METHOD("set_priority", "value"), &YutrelFogVolume::set_priority);
	ClassDB::bind_method(D_METHOD("get_priority"), &YutrelFogVolume::get_priority);

	ClassDB::bind_method(D_METHOD("set_density", "value"), &YutrelFogVolume::set_density);
	ClassDB::bind_method(D_METHOD("get_density"), &YutrelFogVolume::get_density);
	ClassDB::bind_method(D_METHOD("set_height_falloff", "value"), &YutrelFogVolume::set_height_falloff);
	ClassDB::bind_method(D_METHOD("get_height_falloff"), &YutrelFogVolume::get_height_falloff);
	ClassDB::bind_method(D_METHOD("set_height_offset", "value"), &YutrelFogVolume::set_height_offset);
	ClassDB::bind_method(D_METHOD("get_height_offset"), &YutrelFogVolume::get_height_offset);
	ClassDB::bind_method(D_METHOD("set_albedo", "value"), &YutrelFogVolume::set_albedo);
	ClassDB::bind_method(D_METHOD("get_albedo"), &YutrelFogVolume::get_albedo);
	ClassDB::bind_method(D_METHOD("set_absorption_color", "value"), &YutrelFogVolume::set_absorption_color);
	ClassDB::bind_method(D_METHOD("get_absorption_color"), &YutrelFogVolume::get_absorption_color);
	ClassDB::bind_method(D_METHOD("set_extinction_scale", "value"), &YutrelFogVolume::set_extinction_scale);
	ClassDB::bind_method(D_METHOD("get_extinction_scale"), &YutrelFogVolume::get_extinction_scale);
	ClassDB::bind_method(D_METHOD("set_emissive", "value"), &YutrelFogVolume::set_emissive);
	ClassDB::bind_method(D_METHOD("get_emissive"), &YutrelFogVolume::get_emissive);
	ClassDB::bind_method(D_METHOD("set_scattering_distribution", "value"), &YutrelFogVolume::set_scattering_distribution);
	ClassDB::bind_method(D_METHOD("get_scattering_distribution"), &YutrelFogVolume::get_scattering_distribution);
	ClassDB::bind_method(D_METHOD("set_main_light_scale", "value"), &YutrelFogVolume::set_main_light_scale);
	ClassDB::bind_method(D_METHOD("get_main_light_scale"), &YutrelFogVolume::get_main_light_scale);
	ClassDB::bind_method(D_METHOD("set_light_function_weight", "value"), &YutrelFogVolume::set_light_function_weight);
	ClassDB::bind_method(D_METHOD("get_light_function_weight"), &YutrelFogVolume::get_light_function_weight);
	ClassDB::bind_method(D_METHOD("set_noise_strength", "value"), &YutrelFogVolume::set_noise_strength);
	ClassDB::bind_method(D_METHOD("get_noise_strength"), &YutrelFogVolume::get_noise_strength);

	ADD_GROUP("Shape", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shape", PROPERTY_HINT_ENUM, "Box,Sphere,Cylinder"), "set_shape", "get_shape");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "blend_mode", PROPERTY_HINT_ENUM, "Add,Mix,Multiply"), "set_blend_mode", "get_blend_mode");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "size", PROPERTY_HINT_RANGE, "0.01,500.0,0.1,or_greater,suffix:m"), "set_size", "get_size");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "edge_fade", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_edge_fade", "get_edge_fade");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "priority", PROPERTY_HINT_RANGE, "-100,100,1"), "set_priority", "get_priority");

	ADD_GROUP("Medium", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "density", PROPERTY_HINT_RANGE, "0.0,10.0,0.005,or_greater"), "set_density", "get_density");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "height_falloff", PROPERTY_HINT_RANGE, "0.0,2.0,0.005,or_greater"), "set_height_falloff", "get_height_falloff");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "height_offset", PROPERTY_HINT_RANGE, "-500.0,500.0,0.5,or_less,or_greater,suffix:m"), "set_height_offset", "get_height_offset");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "albedo", PROPERTY_HINT_COLOR_NO_ALPHA), "set_albedo", "get_albedo");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "absorption_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_absorption_color", "get_absorption_color");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "extinction_scale", PROPERTY_HINT_RANGE, "0.0,10.0,0.05,or_greater"), "set_extinction_scale", "get_extinction_scale");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "emissive", PROPERTY_HINT_COLOR_NO_ALPHA), "set_emissive", "get_emissive");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "scattering_distribution", PROPERTY_HINT_RANGE, "-0.95,0.95,0.01"), "set_scattering_distribution", "get_scattering_distribution");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "main_light_scale", PROPERTY_HINT_RANGE, "0.0,10.0,0.05,or_greater"), "set_main_light_scale", "get_main_light_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "light_function_weight", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_light_function_weight", "get_light_function_weight");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "noise_strength", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_noise_strength", "get_noise_strength");
}
