/**************************************************************************/
/*  yutrel_light_function.cpp                                             */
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

#include "yutrel_light_function.h"

#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "scene/3d/light_3d.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_light_settings.h"
#include "servers/rendering/rendering_server_default.h"

using RendererSceneRenderImplementation::YutrelLightSettings;
using RendererSceneRenderImplementation::YutrelShaderDomain;

void YutrelLightFunction::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_material", "material"), &YutrelLightFunction::set_material);
	ClassDB::bind_method(D_METHOD("get_material"), &YutrelLightFunction::get_material);
	ClassDB::bind_method(D_METHOD("set_enabled", "enabled"), &YutrelLightFunction::set_enabled);
	ClassDB::bind_method(D_METHOD("is_enabled"), &YutrelLightFunction::is_enabled);

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enabled"), "set_enabled", "is_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "material", PROPERTY_HINT_RESOURCE_TYPE, "YutrelMaterial"), "set_material", "get_material");
}

void YutrelLightFunction::_bind_parent_light() {
	_unbind_parent_light();
	if (!is_inside_tree()) {
		return;
	}
	if (DirectionalLight3D *light = Object::cast_to<DirectionalLight3D>(get_parent())) {
		bound_light_rid = light->get_base();
		_publish_settings();
	}
}

void YutrelLightFunction::_unbind_parent_light() {
	if (bound_light_rid.is_valid()) {
		YutrelLightSettings::erase(bound_light_rid);
		bound_light_rid = RID();
		RenderingServerDefault::redraw_request();
	}
}

void YutrelLightFunction::_publish_settings() {
	if (bound_light_rid.is_null()) {
		return;
	}
	YutrelLightSettings settings;
	settings.light_function_material_rid = material.is_valid() ? material->get_rid() : RID();
	settings.light_function_enabled = enabled;
	settings.revision = ++revision;
	YutrelLightSettings::set(bound_light_rid, settings);
	RenderingServerDefault::redraw_request();
}

void YutrelLightFunction::_material_changed() {
	_publish_settings();
	update_configuration_warnings();
}

void YutrelLightFunction::set_material(const Ref<YutrelMaterial> &p_material) {
	if (material == p_material) {
		return;
	}
	if (material.is_valid()) {
		material->disconnect_changed(callable_mp(this, &YutrelLightFunction::_material_changed));
	}
	material = p_material;
	if (material.is_valid()) {
		material->connect_changed(callable_mp(this, &YutrelLightFunction::_material_changed));
	}
	_publish_settings();
	update_configuration_warnings();
}

void YutrelLightFunction::set_enabled(bool p_enabled) {
	if (enabled == p_enabled) {
		return;
	}
	enabled = p_enabled;
	_publish_settings();
}

void YutrelLightFunction::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE:
		case NOTIFICATION_PARENTED: {
			_bind_parent_light();
			update_configuration_warnings();
		} break;
		case NOTIFICATION_EXIT_TREE:
		case NOTIFICATION_UNPARENTED: {
			_unbind_parent_light();
		} break;
	}
}

PackedStringArray YutrelLightFunction::get_configuration_warnings() const {
	PackedStringArray warnings = Node::get_configuration_warnings();
	if (!Object::cast_to<DirectionalLight3D>(get_parent())) {
		warnings.push_back(RTR("YutrelLightFunction must be a direct child of a DirectionalLight3D to affect lighting."));
	}
	if (material.is_valid()) {
		Ref<YutrelShader> sh = material->get_shader();
		if (sh.is_null() || sh->get_render_config().domain != YutrelShaderDomain::LIGHT_FUNCTION) {
			warnings.push_back(RTR("Assigned YutrelMaterial must use a Light Function YutrelShader defining evaluate_light_function()."));
		}
	}
	return warnings;
}

YutrelLightFunction::~YutrelLightFunction() {
	if (material.is_valid()) {
		material->disconnect_changed(callable_mp(this, &YutrelLightFunction::_material_changed));
	}
	_unbind_parent_light();
}
