/**************************************************************************/
/*  yutrel_shader_material.cpp                                            */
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

#include "yutrel_shader_material.h"

#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_custom_material.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_material_settings.h"
#include "servers/rendering/rendering_server_default.h"

using RendererSceneRenderImplementation::YutrelMaterialBridge;
using RendererSceneRenderImplementation::YutrelMaterialData;
using RendererSceneRenderImplementation::YutrelMaterialSettings;

void YutrelShaderMaterial::_bind_methods() {
	BIND_ENUM_CONSTANT(ALPHA_MODE_OPAQUE);
	BIND_ENUM_CONSTANT(ALPHA_MODE_MASK);
	BIND_ENUM_CONSTANT(ALPHA_MODE_BLEND);
	BIND_ENUM_CONSTANT(BLEND_MODE_MIX);
	BIND_ENUM_CONSTANT(BLEND_MODE_ADD);
	BIND_ENUM_CONSTANT(BLEND_MODE_SUB);
	BIND_ENUM_CONSTANT(BLEND_MODE_MUL);
	BIND_ENUM_CONSTANT(CULL_MODE_BACK);
	BIND_ENUM_CONSTANT(CULL_MODE_FRONT);
	BIND_ENUM_CONSTANT(CULL_MODE_DISABLED);
	BIND_ENUM_CONSTANT(CULL_OVERRIDE_INHERIT);
	BIND_ENUM_CONSTANT(CULL_OVERRIDE_BACK);
	BIND_ENUM_CONSTANT(CULL_OVERRIDE_FRONT);
	BIND_ENUM_CONSTANT(CULL_OVERRIDE_DISABLED);

	ClassDB::bind_method(D_METHOD("set_alpha_mode", "value"), &YutrelShaderMaterial::set_alpha_mode);
	ClassDB::bind_method(D_METHOD("get_alpha_mode"), &YutrelShaderMaterial::get_alpha_mode);
	ClassDB::bind_method(D_METHOD("set_alpha_cutoff", "value"), &YutrelShaderMaterial::set_alpha_cutoff);
	ClassDB::bind_method(D_METHOD("get_alpha_cutoff"), &YutrelShaderMaterial::get_alpha_cutoff);
	ClassDB::bind_method(D_METHOD("set_blend_mode", "value"), &YutrelShaderMaterial::set_blend_mode);
	ClassDB::bind_method(D_METHOD("get_blend_mode"), &YutrelShaderMaterial::get_blend_mode);
	ClassDB::bind_method(D_METHOD("set_cull_mode", "value"), &YutrelShaderMaterial::set_cull_mode);
	ClassDB::bind_method(D_METHOD("get_cull_mode"), &YutrelShaderMaterial::get_cull_mode);
	ClassDB::bind_method(D_METHOD("set_cull_mode_override", "value"), &YutrelShaderMaterial::set_cull_mode_override);
	ClassDB::bind_method(D_METHOD("get_cull_mode_override"), &YutrelShaderMaterial::get_cull_mode_override);
	ClassDB::bind_method(D_METHOD("set_stencil_ref_override", "value"), &YutrelShaderMaterial::set_stencil_ref_override);
	ClassDB::bind_method(D_METHOD("get_stencil_ref_override"), &YutrelShaderMaterial::get_stencil_ref_override);
	ClassDB::bind_method(D_METHOD("set_shader", "shader"), &YutrelShaderMaterial::set_shader);
	ClassDB::bind_method(D_METHOD("get_shader"), &YutrelShaderMaterial::get_shader);
	ClassDB::bind_method(D_METHOD("set_subsurface_profile", "profile"), &YutrelShaderMaterial::set_subsurface_profile);
	ClassDB::bind_method(D_METHOD("get_subsurface_profile"), &YutrelShaderMaterial::get_subsurface_profile);
	ClassDB::bind_method(D_METHOD("set_shader_parameter", "name", "value"), &YutrelShaderMaterial::set_shader_parameter);
	ClassDB::bind_method(D_METHOD("get_shader_parameter", "name"), &YutrelShaderMaterial::get_shader_parameter);
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "shader", PROPERTY_HINT_RESOURCE_TYPE, "YutrelShader"), "set_shader", "get_shader");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "subsurface_profile", PROPERTY_HINT_RESOURCE_TYPE, "YutrelSubsurfaceProfile"), "set_subsurface_profile", "get_subsurface_profile");
	ADD_GROUP("Rendering", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "alpha_mode", PROPERTY_HINT_ENUM, "Opaque,Mask,Blend"), "set_alpha_mode", "get_alpha_mode");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "alpha_cutoff", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_alpha_cutoff", "get_alpha_cutoff");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "blend_mode", PROPERTY_HINT_ENUM, "Mix,Add,Subtract,Multiply"), "set_blend_mode", "get_blend_mode");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "cull_mode", PROPERTY_HINT_ENUM, "Back,Front,Disabled"), "set_cull_mode", "get_cull_mode");
	ADD_GROUP("Forward Overrides", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "cull_mode_override", PROPERTY_HINT_ENUM, "Inherit,Back,Front,Disabled"), "set_cull_mode_override", "get_cull_mode_override");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "stencil_ref_override", PROPERTY_HINT_RANGE, "-1,255,1"), "set_stencil_ref_override", "get_stencil_ref_override");

	ADD_GROUP("RT Fallback", "rt_");
	ClassDB::bind_method(D_METHOD("set_rt_base_color", "value"), &YutrelShaderMaterial::set_rt_base_color);
	ClassDB::bind_method(D_METHOD("get_rt_base_color"), &YutrelShaderMaterial::get_rt_base_color);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "rt_base_color"), "set_rt_base_color", "get_rt_base_color");
	ClassDB::bind_method(D_METHOD("set_rt_roughness", "value"), &YutrelShaderMaterial::set_rt_roughness);
	ClassDB::bind_method(D_METHOD("get_rt_roughness"), &YutrelShaderMaterial::get_rt_roughness);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rt_roughness", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_rt_roughness", "get_rt_roughness");
	ClassDB::bind_method(D_METHOD("set_rt_metallic", "value"), &YutrelShaderMaterial::set_rt_metallic);
	ClassDB::bind_method(D_METHOD("get_rt_metallic"), &YutrelShaderMaterial::get_rt_metallic);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rt_metallic", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_rt_metallic", "get_rt_metallic");
}

void YutrelShaderMaterial::set_render_priority(int p_priority) {
	Material::set_render_priority(p_priority);
	_publish();
}

void YutrelShaderMaterial::set_alpha_mode(AlphaMode p_value) {
	ERR_FAIL_COND(p_value < ALPHA_MODE_OPAQUE || p_value > ALPHA_MODE_BLEND);
	alpha_mode = p_value;
	_publish();
}

void YutrelShaderMaterial::set_alpha_cutoff(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	alpha_cutoff = CLAMP(p_value, 0.0f, 1.0f);
	_publish();
}

void YutrelShaderMaterial::set_blend_mode(BlendMode p_value) {
	ERR_FAIL_COND(p_value < BLEND_MODE_MIX || p_value > BLEND_MODE_MUL);
	blend_mode = p_value;
	_publish();
}

void YutrelShaderMaterial::set_cull_mode(CullMode p_value) {
	ERR_FAIL_COND(p_value < CULL_MODE_BACK || p_value > CULL_MODE_DISABLED);
	cull_mode = p_value;
	_publish();
}

void YutrelShaderMaterial::set_cull_mode_override(CullOverride p_value) {
	ERR_FAIL_COND(p_value < CULL_OVERRIDE_INHERIT || p_value > CULL_OVERRIDE_DISABLED);
	cull_mode_override = p_value;
	_publish();
}

void YutrelShaderMaterial::set_stencil_ref_override(int p_value) {
	stencil_ref_override = p_value < 0 ? -1 : CLAMP(p_value, 0, 255);
	_publish();
}

void YutrelShaderMaterial::set_rt_base_color(Color p_color) {
	rt_base_color = p_color;
	_publish();
}

void YutrelShaderMaterial::set_rt_roughness(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	rt_roughness = CLAMP(p_value, 0.0f, 1.0f);
	_publish();
}

void YutrelShaderMaterial::set_rt_metallic(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	rt_metallic = CLAMP(p_value, 0.0f, 1.0f);
	_publish();
}

void YutrelShaderMaterial::set_shader(const Ref<YutrelShader> &p_shader) {
	if (shader == p_shader) {
		return;
	}
	const Callable changed = callable_mp(this, &YutrelShaderMaterial::_shader_changed);
	if (shader.is_valid()) {
		shader->disconnect_changed(changed);
	}
	shader = p_shader;
	if (shader.is_valid()) {
		shader->connect_changed(changed);
	}
	_shader_changed();
}

void YutrelShaderMaterial::set_subsurface_profile(const Ref<YutrelSubsurfaceProfile> &p_profile) {
	if (subsurface_profile == p_profile) {
		return;
	}
	const Callable changed = callable_mp(this, &YutrelShaderMaterial::_subsurface_profile_changed);
	if (subsurface_profile.is_valid()) {
		subsurface_profile->disconnect_changed(changed);
	}
	subsurface_profile = p_profile;
	if (subsurface_profile.is_valid()) {
		subsurface_profile->connect_changed(changed);
	}
	_publish();
}

void YutrelShaderMaterial::_subsurface_profile_changed() {
	// Profile parameters live in the shared registry. The material keeps the same ID.
	emit_changed();
	RenderingServerDefault::redraw_request();
}

const YutrelShader::ParamDef *YutrelShaderMaterial::_find(const StringName &p_name) const {
	if (shader.is_valid()) {
		for (const auto &field : shader->get_parameters()) {
			if (field.property.name == p_name) {
				return &field;
			}
		}
	}
	return nullptr;
}

void YutrelShaderMaterial::_shader_changed() {
	for (auto it = overrides.begin(); it;) {
		auto current = it;
		++it;
		const auto *field = _find(current->key);
		if (!field || field->property.type != current->value.get_type()) {
			overrides.remove(current);
		}
	}
	notify_property_list_changed();
	_publish();
}

Variant YutrelShaderMaterial::get_shader_parameter(const StringName &p_name) const {
	if (const Variant *value = overrides.getptr(p_name)) {
		return *value;
	}
	const auto *field = _find(p_name);
	return field ? field->default_value : Variant();
}

void YutrelShaderMaterial::set_shader_parameter(const StringName &p_name, const Variant &p_value) {
	const auto *field = _find(p_name);
	ERR_FAIL_NULL(field);
	Variant value = p_value;
	if (p_value.get_type() == Variant::NIL || (field->property.type == Variant::OBJECT && p_value.get_type() == Variant::OBJECT && !p_value.operator Object *())) {
		overrides.erase(p_name);
	} else {
		if (field->property.type == Variant::FLOAT && value.get_type() == Variant::INT) {
			value = double(value);
		}
		ERR_FAIL_COND(value.get_type() != field->property.type);
		ERR_FAIL_COND(field->property.type == Variant::OBJECT && !Object::cast_to<Texture2D>(value));
		if (value == field->default_value) {
			overrides.erase(p_name);
		} else {
			overrides.insert(p_name, value);
		}
	}
	_publish();
}

static const char *parameter_prefix = "shader_parameters/";

bool YutrelShaderMaterial::_set(const StringName &p_name, const Variant &p_value) {
	const String param_name = p_name;
	if (!param_name.begins_with(parameter_prefix) || !_find(param_name.trim_prefix(parameter_prefix))) {
		return false;
	}
	set_shader_parameter(param_name.trim_prefix(parameter_prefix), p_value);
	return true;
}

bool YutrelShaderMaterial::_get(const StringName &p_name, Variant &r_value) const {
	const String param_name = p_name;
	if (!param_name.begins_with(parameter_prefix) || !_find(param_name.trim_prefix(parameter_prefix))) {
		return false;
	}
	r_value = get_shader_parameter(param_name.trim_prefix(parameter_prefix));
	return true;
}

void YutrelShaderMaterial::_get_property_list(List<PropertyInfo> *p_list) const {
	if (shader.is_null()) {
		return;
	}
	String group;
	bool first = true;
	for (const auto &field : shader->get_parameters()) {
		if (first || group != field.group) {
			first = false;
			group = field.group;
			p_list->push_back(PropertyInfo(Variant::NIL, group.is_empty() ? String("Shader Parameters") : group, PROPERTY_HINT_NONE, parameter_prefix, PROPERTY_USAGE_GROUP));
		}
		PropertyInfo prop = field.property;
		prop.name = String(parameter_prefix) + prop.name;
		if (!overrides.has(field.property.name)) {
			prop.usage &= ~PROPERTY_USAGE_STORAGE;
		}
		p_list->push_back(prop);
	}
}

bool YutrelShaderMaterial::_property_get_revert(const StringName &p_name, Variant &r_value) const {
	const String param_name = p_name;
	const auto *field = param_name.begins_with(parameter_prefix) ? _find(param_name.trim_prefix(parameter_prefix)) : nullptr;
	if (field) {
		r_value = field->default_value;
	}
	return field != nullptr;
}

bool YutrelShaderMaterial::_property_can_revert(const StringName &p_name) const {
	Variant value;
	return _property_get_revert(p_name, value);
}

static void pack_field(uint8_t *p_dst, const Variant &p_value, uint32_t p_size) {
	float v[4] = {};
	switch (p_value.get_type()) {
		case Variant::FLOAT:
			v[0] = float(p_value);
			break;
		case Variant::BOOL:
		case Variant::INT: {
			uint32_t i = uint32_t(int64_t(p_value));
			memcpy(p_dst, &i, sizeof(i));
			return;
		}
		case Variant::VECTOR2: {
			Vector2 xy = p_value;
			v[0] = xy.x;
			v[1] = xy.y;
		} break;
		case Variant::VECTOR3: {
			Vector3 xyz = p_value;
			for (int i = 0; i < 3; i++) {
				v[i] = xyz[i];
			}
		} break;
		case Variant::VECTOR4: {
			Vector4 xyzw = p_value;
			for (int i = 0; i < 4; i++) {
				v[i] = xyzw[i];
			}
		} break;
		case Variant::COLOR: {
			Color linear = Color(p_value).srgb_to_linear();
			for (int i = 0; i < 4; i++) {
				v[i] = linear[i];
			}
		} break;
		default:
			return;
	}
	memcpy(p_dst, v, p_size);
}

void YutrelShaderMaterial::_publish() {
	YutrelMaterialSettings settings;
	auto &data = settings.data;
	Color linear = rt_base_color.srgb_to_linear();
	for (int i = 0; i < 4; i++) {
		data.albedo[i] = linear[i];
	}
	data.roughness = rt_roughness;
	data.metallic = rt_metallic;
	data.alpha_scissor_threshold = alpha_cutoff;
	data.blend_mode = blend_mode;
	if (subsurface_profile.is_valid()) {
		data.flags |= (uint32_t(subsurface_profile->get_profile_id()) << YutrelMaterialData::SUBSURFACE_PROFILE_SHIFT) & YutrelMaterialData::SUBSURFACE_PROFILE_MASK;
	}
	if (alpha_mode == ALPHA_MODE_BLEND || blend_mode != BLEND_MODE_MIX) {
		data.flags |= YutrelMaterialData::TRANSPARENT;
	}
	if (alpha_mode == ALPHA_MODE_MASK && blend_mode == BLEND_MODE_MIX) {
		data.flags |= YutrelMaterialData::ALPHA_SCISSOR;
	}
	if (cull_mode == CULL_MODE_DISABLED) {
		data.flags |= YutrelMaterialData::DOUBLE_SIDED;
	}
	if (cull_mode == CULL_MODE_FRONT) {
		data.flags |= YutrelMaterialData::CULL_FRONT;
	}

	if (shader.is_valid() && shader->get_version()) {
		settings.custom_shader_rid = shader->get_rid();
		settings.custom_shader_version = shader->get_version();
		settings.revision = ++revision;
		settings.possible_shading_models = shader->get_shading_model_mask();
		settings.render_config = shader->get_render_config();
		if (cull_mode_override != CULL_OVERRIDE_INHERIT) {
			using Cull = RendererSceneRenderImplementation::YutrelCullMode;
			const Cull cull = cull_mode_override == CULL_OVERRIDE_FRONT ? Cull::FRONT : (cull_mode_override == CULL_OVERRIDE_DISABLED ? Cull::DISABLED : Cull::BACK);
			settings.render_config.prepass.cull = cull;
			settings.render_config.forward.cull = cull;
		}
		if (stencil_ref_override >= 0) {
			const uint8_t ref = uint8_t(CLAMP(stencil_ref_override, 0, 255));
			if (settings.render_config.prepass.stencil.enabled) {
				settings.render_config.prepass.stencil.reference = ref;
			}
			if (settings.render_config.forward.stencil.enabled) {
				settings.render_config.forward.stencil.reference = ref;
			}
		}
		settings.custom_ubo_bytes.resize_initialized(shader->get_ubo_size());
		bool srgb_albedo = false;
		for (const auto &field : shader->get_parameters()) {
			const String param_name = field.property.name;
			const Variant *override_value = overrides.getptr(field.property.name);
			const Variant &value = override_value ? *override_value : field.default_value;
			if (field.property.type != Variant::OBJECT) {
				pack_field(settings.custom_ubo_bytes.ptrw() + field.offset, value, field.size);
				continue;
			}
			Ref<Texture2D> texture = value;
			const RID rid = texture.is_valid() ? texture->get_rid() : RID();
			const bool normal = param_name.containsn("normal");
			settings.custom_textures.push_back({ param_name, rid, field.srgb, normal });
			if (rid.is_null()) {
				continue;
			}
			RID &albedo = settings.textures[YutrelMaterialBridge::ALBEDO];
			if ((!srgb_albedo && field.srgb) || (albedo.is_null() && (param_name.containsn("albedo") || param_name.containsn("base_color")))) {
				albedo = rid;
				srgb_albedo = field.srgb;
				settings.albedo_srgb = field.srgb;
			}
			if (normal && settings.textures[YutrelMaterialBridge::NORMAL].is_null()) {
				settings.textures[YutrelMaterialBridge::NORMAL] = rid;
				data.flags |= YutrelMaterialData::HAS_NORMAL_MAP;
			}
		}
	}
	settings.render_priority = get_render_priority();
	YutrelMaterialSettings::set(get_rid(), settings);
	emit_changed();
	RenderingServerDefault::redraw_request();
}

YutrelShaderMaterial::YutrelShaderMaterial() {
	_set_material(RS::get_singleton()->material_create());
	_mark_ready();
	_publish();
}

YutrelShaderMaterial::~YutrelShaderMaterial() {
	const RID rid = get_rid();
	YutrelMaterialSettings::erase(rid);
	if (RS::get_singleton()) {
		RS::get_singleton()->call_on_render_thread(callable_mp_static(&RendererSceneRenderImplementation::free_custom_material_buffer).bind(rid));
		RS::get_singleton()->free_rid(rid);
	}
	_set_material(RID());
}
