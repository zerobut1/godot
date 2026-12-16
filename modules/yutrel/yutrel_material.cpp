/**************************************************************************/
/*  yutrel_material.cpp                                                   */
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

#include "yutrel_material.h"

#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "servers/rendering/renderer_rd/yutrel/custom_material_compiler.h"
#include "servers/rendering/renderer_rd/yutrel/material_settings.h"
#include "servers/rendering/rendering_server_default.h"

void YutrelMaterial::_bind_methods() {
	BIND_ENUM_CONSTANT(SHADER_STANDARD_PBR);
	BIND_ENUM_CONSTANT(SHADER_FOLIAGE);
	BIND_ENUM_CONSTANT(SHADER_SUBSURFACE);
	BIND_ENUM_CONSTANT(SHADER_CLEAR_COAT);
	BIND_ENUM_CONSTANT(SHADER_CLOTH);
	BIND_ENUM_CONSTANT(SHADER_DECAL);
	BIND_ENUM_CONSTANT(SHADER_PARTICLE);
	BIND_ENUM_CONSTANT(SHADER_CUSTOM);
	BIND_ENUM_CONSTANT(ALPHA_MODE_OPAQUE);
	BIND_ENUM_CONSTANT(ALPHA_MODE_MASK);
	BIND_ENUM_CONSTANT(ALPHA_MODE_BLEND);
	BIND_ENUM_CONSTANT(BLEND_MODE_MIX);
	BIND_ENUM_CONSTANT(BLEND_MODE_ADD);
	BIND_ENUM_CONSTANT(BLEND_MODE_SUB);
	BIND_ENUM_CONSTANT(BLEND_MODE_MUL);
	BIND_ENUM_CONSTANT(BLEND_MODE_PREMUL);
	BIND_ENUM_CONSTANT(CULL_MODE_AUTO);
	BIND_ENUM_CONSTANT(CULL_MODE_BACK);
	BIND_ENUM_CONSTANT(CULL_MODE_FRONT);
	BIND_ENUM_CONSTANT(CULL_MODE_DISABLED);

	ClassDB::bind_method(D_METHOD("set_alpha_mode", "value"), &YutrelMaterial::set_alpha_mode);
	ClassDB::bind_method(D_METHOD("get_alpha_mode"), &YutrelMaterial::get_alpha_mode);
	ClassDB::bind_method(D_METHOD("set_alpha_cutoff", "value"), &YutrelMaterial::set_alpha_cutoff);
	ClassDB::bind_method(D_METHOD("get_alpha_cutoff"), &YutrelMaterial::get_alpha_cutoff);
	ClassDB::bind_method(D_METHOD("set_blend_mode", "value"), &YutrelMaterial::set_blend_mode);
	ClassDB::bind_method(D_METHOD("get_blend_mode"), &YutrelMaterial::get_blend_mode);
	ClassDB::bind_method(D_METHOD("set_cull_mode", "value"), &YutrelMaterial::set_cull_mode);
	ClassDB::bind_method(D_METHOD("get_cull_mode"), &YutrelMaterial::get_cull_mode);
	ClassDB::bind_method(D_METHOD("set_stencil_ref_override", "value"), &YutrelMaterial::set_stencil_ref_override);
	ClassDB::bind_method(D_METHOD("get_stencil_ref_override"), &YutrelMaterial::get_stencil_ref_override);
	ClassDB::bind_method(D_METHOD("set_shader_type", "type"), &YutrelMaterial::set_shader_type);
	ClassDB::bind_method(D_METHOD("get_shader_type"), &YutrelMaterial::get_shader_type);
	ClassDB::bind_method(D_METHOD("set_shader", "shader"), &YutrelMaterial::set_shader);
	ClassDB::bind_method(D_METHOD("get_shader"), &YutrelMaterial::get_shader);
	ClassDB::bind_method(D_METHOD("set_subsurface_profile", "profile"), &YutrelMaterial::set_subsurface_profile);
	ClassDB::bind_method(D_METHOD("get_subsurface_profile"), &YutrelMaterial::get_subsurface_profile);
	ClassDB::bind_method(D_METHOD("set_shader_parameter", "name", "value"), &YutrelMaterial::set_shader_parameter);
	ClassDB::bind_method(D_METHOD("get_shader_parameter", "name"), &YutrelMaterial::get_shader_parameter);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shader_type", PROPERTY_HINT_ENUM, "Standard PBR,Foliage,Subsurface,Clear Coat,Cloth,Decal,Particle,Custom"), "set_shader_type", "get_shader_type");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "shader", PROPERTY_HINT_RESOURCE_TYPE, "YutrelShader"), "set_shader", "get_shader");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "subsurface_profile", PROPERTY_HINT_RESOURCE_TYPE, "YutrelSubsurfaceProfile"), "set_subsurface_profile", "get_subsurface_profile");
	ADD_GROUP("Rendering", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "alpha_mode", PROPERTY_HINT_ENUM, "Opaque,Mask,Blend"), "set_alpha_mode", "get_alpha_mode");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "alpha_cutoff", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_alpha_cutoff", "get_alpha_cutoff");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "blend_mode", PROPERTY_HINT_ENUM, "Mix,Add,Subtract,Multiply,Premultiplied"), "set_blend_mode", "get_blend_mode");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "cull_mode", PROPERTY_HINT_ENUM, "Auto,Back,Front,Disabled"), "set_cull_mode", "get_cull_mode");
	ADD_GROUP("Pass Overrides", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "stencil_ref_override", PROPERTY_HINT_RANGE, "-1,255,1"), "set_stencil_ref_override", "get_stencil_ref_override");

	ADD_GROUP("RT Fallback", "rt_");
	ClassDB::bind_method(D_METHOD("set_rt_base_color", "value"), &YutrelMaterial::set_rt_base_color);
	ClassDB::bind_method(D_METHOD("get_rt_base_color"), &YutrelMaterial::get_rt_base_color);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "rt_base_color"), "set_rt_base_color", "get_rt_base_color");
	ClassDB::bind_method(D_METHOD("set_rt_roughness", "value"), &YutrelMaterial::set_rt_roughness);
	ClassDB::bind_method(D_METHOD("get_rt_roughness"), &YutrelMaterial::get_rt_roughness);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rt_roughness", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_rt_roughness", "get_rt_roughness");
	ClassDB::bind_method(D_METHOD("set_rt_metallic", "value"), &YutrelMaterial::set_rt_metallic);
	ClassDB::bind_method(D_METHOD("get_rt_metallic"), &YutrelMaterial::get_rt_metallic);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rt_metallic", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_rt_metallic", "get_rt_metallic");
}

void YutrelMaterial::set_render_priority(int p_priority) {
	Material::set_render_priority(p_priority);
	_publish();
}

void YutrelMaterial::set_alpha_mode(AlphaMode p_value) {
	ERR_FAIL_COND(p_value < ALPHA_MODE_OPAQUE || p_value > ALPHA_MODE_BLEND);
	if (alpha_mode == p_value) {
		return;
	}
	alpha_mode = p_value;
	notify_property_list_changed();
	_publish();
}

void YutrelMaterial::set_alpha_cutoff(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	alpha_cutoff = CLAMP(p_value, 0.0f, 1.0f);
	_publish();
}

void YutrelMaterial::set_blend_mode(BlendMode p_value) {
	ERR_FAIL_COND(p_value < BLEND_MODE_MIX || p_value > BLEND_MODE_PREMUL);
	blend_mode = p_value;
	_publish();
}

void YutrelMaterial::set_cull_mode(CullMode p_value) {
	ERR_FAIL_COND(p_value < CULL_MODE_AUTO || p_value > CULL_MODE_DISABLED);
	cull_mode = p_value;
	_publish();
}

void YutrelMaterial::set_stencil_ref_override(int p_value) {
	stencil_ref_override = p_value < 0 ? -1 : CLAMP(p_value, 0, 255);
	_publish();
}

void YutrelMaterial::set_rt_base_color(Color p_color) {
	rt_base_color = p_color;
	_publish();
}

void YutrelMaterial::set_rt_roughness(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	rt_roughness = CLAMP(p_value, 0.0f, 1.0f);
	_publish();
}

void YutrelMaterial::set_rt_metallic(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	rt_metallic = CLAMP(p_value, 0.0f, 1.0f);
	_publish();
}

static const char *_builtin_shader_filename(YutrelMaterial::ShaderType p_type) {
	switch (p_type) {
		case YutrelMaterial::SHADER_STANDARD_PBR:
			return "standard_pbr.slang";
		case YutrelMaterial::SHADER_FOLIAGE:
			return "foliage.slang";
		case YutrelMaterial::SHADER_SUBSURFACE:
			return "subsurface.slang";
		case YutrelMaterial::SHADER_CLEAR_COAT:
			return "clear_coat.slang";
		case YutrelMaterial::SHADER_CLOTH:
			return "cloth.slang";
		case YutrelMaterial::SHADER_DECAL:
			return "decal.slang";
		case YutrelMaterial::SHADER_PARTICLE:
			return "particle.slang";
		case YutrelMaterial::SHADER_CUSTOM:
			return nullptr;
	}
	return nullptr;
}

Ref<YutrelShader> YutrelMaterial::_get_effective_shader() const {
	if (shader_type == SHADER_CUSTOM) {
		return shader.is_valid() ? shader : YutrelShader::get_standard_shader();
	}
	const char *filename = _builtin_shader_filename(shader_type);
	return filename ? YutrelShader::get_builtin_shader(filename) : YutrelShader::get_standard_shader();
}

bool YutrelMaterial::is_standard_shader() const {
	if (shader_type == SHADER_STANDARD_PBR) {
		return true;
	}
	if (shader_type != SHADER_CUSTOM) {
		return false;
	}
	if (shader.is_null()) {
		return true;
	}
	Ref<YutrelShader> std_shader = YutrelShader::get_standard_shader();
	return std_shader.is_valid() && shader == std_shader;
}

bool YutrelMaterial::is_builtin_surface_shader() const {
	if (shader_type >= SHADER_STANDARD_PBR && shader_type <= SHADER_CLOTH) {
		return true;
	}
	return is_standard_shader();
}

bool YutrelMaterial::is_light_function() const {
	Ref<YutrelShader> active = _get_effective_shader();
	return active.is_valid() && active->get_render_config().domain == yutrel::ShaderDomain::LIGHT_FUNCTION;
}

bool YutrelMaterial::is_sky() const {
	Ref<YutrelShader> active = _get_effective_shader();
	return active.is_valid() && active->get_render_config().domain == yutrel::ShaderDomain::SKY;
}

bool YutrelMaterial::is_volumetric_fog() const {
	Ref<YutrelShader> active = _get_effective_shader();
	return active.is_valid() && active->get_render_config().domain == yutrel::ShaderDomain::VOLUMETRIC_FOG;
}

bool YutrelMaterial::is_decal() const {
	Ref<YutrelShader> active = _get_effective_shader();
	return active.is_valid() && active->get_render_config().domain == yutrel::ShaderDomain::DECAL;
}

void YutrelMaterial::set_shader_type(ShaderType p_type) {
	ERR_FAIL_COND(p_type != SHADER_CUSTOM && _builtin_shader_filename(p_type) == nullptr);
	if (shader_type == p_type) {
		return;
	}
	shader_type = p_type;
	_sync_shader_connection();
	_shader_changed();
}

void YutrelMaterial::_sync_shader_connection() {
	Ref<YutrelShader> effective = _get_effective_shader();
	if (connected_shader == effective) {
		return;
	}
	const Callable changed = callable_mp(this, &YutrelMaterial::_shader_changed);
	if (connected_shader.is_valid()) {
		connected_shader->disconnect_changed(changed);
	}
	connected_shader = effective;
	if (connected_shader.is_valid()) {
		connected_shader->connect_changed(changed);
	}
}

void YutrelMaterial::set_shader(const Ref<YutrelShader> &p_shader) {
	const bool switch_to_custom = p_shader.is_valid() && shader_type != SHADER_CUSTOM;
	if (shader == p_shader && !switch_to_custom) {
		return;
	}
	shader = p_shader;
	if (switch_to_custom) {
		shader_type = SHADER_CUSTOM;
	}
	_sync_shader_connection();
	_shader_changed();
}

void YutrelMaterial::set_subsurface_profile(const Ref<YutrelSubsurfaceProfile> &p_profile) {
	if (subsurface_profile == p_profile) {
		return;
	}
	const Callable changed = callable_mp(this, &YutrelMaterial::_subsurface_profile_changed);
	if (subsurface_profile.is_valid()) {
		subsurface_profile->disconnect_changed(changed);
	}
	subsurface_profile = p_profile;
	if (subsurface_profile.is_valid()) {
		subsurface_profile->connect_changed(changed);
	}
	_publish();
}

void YutrelMaterial::_subsurface_profile_changed() {
	// Profile parameters live in the shared registry. The material keeps the same ID.
	emit_changed();
	RenderingServerDefault::redraw_request();
}

const YutrelShader::ParamDef *YutrelMaterial::_find(const StringName &p_name) const {
	Ref<YutrelShader> active = _get_effective_shader();
	if (active.is_valid()) {
		for (const auto &field : active->get_parameters()) {
			if (field.property.name == p_name) {
				return &field;
			}
		}
	}
	return nullptr;
}

void YutrelMaterial::_shader_changed() {
	for (auto it = overrides.begin(); it;) {
		auto current = it;
		++it;
		const auto *field = _find(current->key);
		bool type_ok = field && field->property.type == current->value.get_type();
		if (type_ok && field->property.type == Variant::OBJECT) {
			if (field->texture_kind == YutrelShader::Reflection::TEX_2D_ARRAY) {
				const TextureLayered *layered = Object::cast_to<TextureLayered>(current->value);
				type_ok = layered && layered->get_layered_type() == TextureLayered::LAYERED_TYPE_2D_ARRAY;
			} else if (field->texture_kind == YutrelShader::Reflection::TEX_3D) {
				type_ok = Object::cast_to<Texture3D>(current->value) != nullptr;
			} else {
				type_ok = Object::cast_to<Texture2D>(current->value) != nullptr;
			}
		}
		if (!type_ok) {
			overrides.remove(current);
		}
	}
	notify_property_list_changed();
	_publish();
}

Variant YutrelMaterial::get_shader_parameter(const StringName &p_name) const {
	if (const Variant *value = overrides.getptr(p_name)) {
		return *value;
	}
	const auto *field = _find(p_name);
	return field ? field->default_value : Variant();
}

void YutrelMaterial::set_shader_parameter(const StringName &p_name, const Variant &p_value) {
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
		if (field->property.type == Variant::OBJECT) {
			if (field->texture_kind == YutrelShader::Reflection::TEX_2D_ARRAY) {
				const TextureLayered *layered = Object::cast_to<TextureLayered>(value);
				ERR_FAIL_COND(!layered || layered->get_layered_type() != TextureLayered::LAYERED_TYPE_2D_ARRAY);
			} else if (field->texture_kind == YutrelShader::Reflection::TEX_3D) {
				ERR_FAIL_COND(!Object::cast_to<Texture3D>(value));
			} else {
				ERR_FAIL_COND(!Object::cast_to<Texture2D>(value));
			}
		}
		if (value == field->default_value) {
			overrides.erase(p_name);
		} else {
			overrides.insert(p_name, value);
		}
	}
	_publish();
}

static const char *parameter_prefix = "shader_parameters/";

bool YutrelMaterial::_set(const StringName &p_name, const Variant &p_value) {
	const String param_name = p_name;
	if (!param_name.begins_with(parameter_prefix) || !_find(param_name.trim_prefix(parameter_prefix))) {
		return false;
	}
	set_shader_parameter(param_name.trim_prefix(parameter_prefix), p_value);
	return true;
}

bool YutrelMaterial::_get(const StringName &p_name, Variant &r_value) const {
	const String param_name = p_name;
	if (!param_name.begins_with(parameter_prefix) || !_find(param_name.trim_prefix(parameter_prefix))) {
		return false;
	}
	r_value = get_shader_parameter(param_name.trim_prefix(parameter_prefix));
	return true;
}

void YutrelMaterial::_get_property_list(List<PropertyInfo> *p_list) const {
	Ref<YutrelShader> active = _get_effective_shader();
	if (active.is_null()) {
		return;
	}
	String group;
	bool first = true;
	for (const auto &field : active->get_parameters()) {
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

void YutrelMaterial::_validate_property(PropertyInfo &p_property) const {
	if (p_property.name == "shader") {
		if (shader_type != SHADER_CUSTOM) {
			p_property.usage = PROPERTY_USAGE_NONE;
		}
		return;
	}

	Ref<YutrelShader> active = _get_effective_shader();
	const yutrel::ShaderRenderConfig cfg = active.is_valid() ? active->get_render_config() : yutrel::ShaderRenderConfig();
	const yutrel::ShaderDomain domain = cfg.domain;
	const bool deferred = (domain == yutrel::ShaderDomain::DEFERRED);
	const bool forward = (domain == yutrel::ShaderDomain::FORWARD);
	const bool decal = (domain == yutrel::ShaderDomain::DECAL);
	const bool non_geometry = (domain == yutrel::ShaderDomain::SKY || domain == yutrel::ShaderDomain::LIGHT_FUNCTION || domain == yutrel::ShaderDomain::VOLUMETRIC_FOG);

	uint32_t effective_mask = active.is_valid() ? active->get_shading_model_mask() : 0;
	if (is_standard_shader()) {
		const bool unlit = int(get_shader_parameter("shading_model")) == 1;
		effective_mask = yutrel::shading_model_bit(unlit ? yutrel::SHADING_UNLIT : yutrel::SHADING_STANDARD);
	}

	if (p_property.name == "subsurface_profile") {
		if (!deferred || (effective_mask & yutrel::SHADING_SSS_MODELS) == 0) {
			p_property.usage = PROPERTY_USAGE_NO_EDITOR;
		}
		return;
	}
	if (p_property.name == "alpha_mode") {
		if (!deferred) {
			p_property.usage = PROPERTY_USAGE_NO_EDITOR;
		}
		return;
	}
	if (p_property.name == "alpha_cutoff") {
		if (!deferred || alpha_mode != ALPHA_MODE_MASK) {
			p_property.usage = PROPERTY_USAGE_NO_EDITOR;
		}
		return;
	}
	if (p_property.name == "blend_mode") {
		const bool show_blend = (deferred && alpha_mode == ALPHA_MODE_BLEND) || shader_type == SHADER_PARTICLE || shader_type == SHADER_DECAL;
		if (!show_blend) {
			p_property.usage = PROPERTY_USAGE_NO_EDITOR;
		}
		return;
	}
	if (p_property.name == "cull_mode") {
		if (non_geometry) {
			p_property.usage = PROPERTY_USAGE_NO_EDITOR;
		}
		return;
	}
	if (p_property.name == "rt_base_color" || p_property.name == "rt_roughness" || p_property.name == "rt_metallic") {
		const bool show_rt = shader_type == SHADER_CUSTOM && !is_builtin_surface_shader() && (deferred || (forward && cfg.cast_shadow));
		if (!show_rt) {
			p_property.usage = PROPERTY_USAGE_NO_EDITOR;
		}
		return;
	}
	if (p_property.name == "stencil_ref_override") {
		const bool uses_stencil = cfg.prepass.stencil.enabled || cfg.forward.stencil.enabled || cfg.decal.stencil.enabled;
		if (shader_type != SHADER_CUSTOM || (!forward && !decal) || !uses_stencil) {
			p_property.usage = PROPERTY_USAGE_NO_EDITOR;
		}
		return;
	}
	if ((p_property.name == "render_priority" || p_property.name == "next_pass") && non_geometry) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}
}

bool YutrelMaterial::_property_get_revert(const StringName &p_name, Variant &r_value) const {
	const String param_name = p_name;
	const auto *field = param_name.begins_with(parameter_prefix) ? _find(param_name.trim_prefix(parameter_prefix)) : nullptr;
	if (field) {
		r_value = field->default_value;
	}
	return field != nullptr;
}

bool YutrelMaterial::_property_can_revert(const StringName &p_name) const {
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

static void fill_channel_mask(float (&r_mask)[4], int p_channel) {
	for (int i = 0; i < 4; ++i) {
		r_mask[i] = 0.0f;
	}
	if (p_channel >= 0 && p_channel < 4) {
		r_mask[p_channel] = 1.0f;
	} else {
		r_mask[0] = r_mask[1] = r_mask[2] = 1.0f / 3.0f;
	}
}

void YutrelMaterial::_publish() {
	yutrel::MaterialSettings settings;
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
		data.flags |= (uint32_t(subsurface_profile->get_profile_id()) << yutrel::MaterialData::SUBSURFACE_PROFILE_SHIFT) & yutrel::MaterialData::SUBSURFACE_PROFILE_MASK;
	}
	if (alpha_mode == ALPHA_MODE_BLEND) {
		data.flags |= yutrel::MaterialData::TRANSPARENT;
	} else if (alpha_mode == ALPHA_MODE_MASK) {
		data.flags |= yutrel::MaterialData::ALPHA_SCISSOR;
	}

	Ref<YutrelShader> active = _get_effective_shader();
	const bool standard = is_standard_shader();
	const bool builtin_surface = is_builtin_surface_shader();
	yutrel::CullMode effective_cull = yutrel::CullMode::BACK;
	if (cull_mode == CULL_MODE_FRONT) {
		effective_cull = yutrel::CullMode::FRONT;
	} else if (cull_mode == CULL_MODE_DISABLED) {
		effective_cull = yutrel::CullMode::DISABLED;
	} else if (cull_mode == CULL_MODE_AUTO && (shader_type == SHADER_FOLIAGE || shader_type == SHADER_PARTICLE)) {
		effective_cull = yutrel::CullMode::DISABLED;
	}

	if (active.is_valid() && active->get_version()) {
		settings.custom_shader_rid = active->get_rid();
		settings.custom_shader_version = active->get_version();
		settings.revision = ++revision;
		settings.possible_shading_models = active->get_shading_model_mask();
		settings.render_config = active->get_render_config();

		if (cull_mode != CULL_MODE_AUTO) {
			settings.render_config.prepass.cull = effective_cull;
			settings.render_config.forward.cull = effective_cull;
			settings.render_config.decal.cull = effective_cull;
		} else if (shader_type == SHADER_FOLIAGE || shader_type == SHADER_PARTICLE) {
			effective_cull = yutrel::CullMode::DISABLED;
			settings.render_config.prepass.cull = effective_cull;
			settings.render_config.forward.cull = effective_cull;
		} else if (shader_type == SHADER_CUSTOM && settings.render_config.domain == yutrel::ShaderDomain::FORWARD) {
			effective_cull = settings.render_config.forward.enabled ? settings.render_config.forward.cull : settings.render_config.prepass.cull;
		} else if (shader_type == SHADER_CUSTOM && settings.render_config.domain == yutrel::ShaderDomain::DECAL) {
			effective_cull = settings.render_config.decal.cull;
		}

		if (shader_type == SHADER_DECAL) {
			settings.render_config.decal.color_blend = (blend_mode == BLEND_MODE_MUL) ? yutrel::DecalBlendMode::STAIN : yutrel::DecalBlendMode::ALPHA;
		} else if (settings.render_config.domain == yutrel::ShaderDomain::DECAL && blend_mode == BLEND_MODE_MUL) {
			// decal_pass_source() emits the stain color for blend_mode == MUL on any decal program, so the
			// pipeline must multiply as well (e.g. blend_mode kept from a Decal preset after switching to Custom).
			settings.render_config.decal.color_blend = yutrel::DecalBlendMode::STAIN;
		} else if (shader_type == SHADER_PARTICLE) {
			switch (blend_mode) {
				case BLEND_MODE_ADD:
					settings.render_config.forward.blend = yutrel::ForwardBlendMode::ADD;
					break;
				case BLEND_MODE_SUB:
					settings.render_config.forward.blend = yutrel::ForwardBlendMode::SUB;
					break;
				case BLEND_MODE_MUL:
					settings.render_config.forward.blend = yutrel::ForwardBlendMode::MULTIPLY;
					break;
				case BLEND_MODE_PREMUL:
					settings.render_config.forward.blend = yutrel::ForwardBlendMode::PREMULTIPLIED;
					break;
				case BLEND_MODE_MIX:
				default:
					settings.render_config.forward.blend = yutrel::ForwardBlendMode::ALPHA;
					break;
			}
		}

		if (stencil_ref_override >= 0) {
			const uint8_t ref = uint8_t(CLAMP(stencil_ref_override, 0, 255));
			if (settings.render_config.prepass.stencil.enabled) {
				settings.render_config.prepass.stencil.reference = ref;
			}
			if (settings.render_config.forward.stencil.enabled) {
				settings.render_config.forward.stencil.reference = ref;
			}
			if (settings.render_config.decal.stencil.enabled) {
				settings.render_config.decal.stencil.reference = ref;
			}
		}
		settings.custom_ubo_bytes.resize_initialized(active->get_ubo_size());
		bool srgb_albedo = false;
		if (builtin_surface) {
			data.flags |= yutrel::MaterialData::EMISSION_OP_MULTIPLY;
			if (standard) {
				settings.possible_shading_models = yutrel::shading_model_bit(yutrel::SHADING_STANDARD);
			}
			settings.render_config.has_emissive_output = false;
			settings.render_config.uses_world_position = false;
		}
		for (const auto &field : active->get_parameters()) {
			const String param_name = field.property.name;
			const Variant *override_value = overrides.getptr(field.property.name);
			const Variant &value = override_value ? *override_value : field.default_value;
			if (field.property.type != Variant::OBJECT) {
				pack_field(settings.custom_ubo_bytes.ptrw() + field.offset, value, field.size);
				if (builtin_surface) {
					if (standard && param_name == "shading_model") {
						const bool unlit = int(value) == 1;
						if (unlit) {
							data.flags |= yutrel::MaterialData::UNLIT;
							settings.possible_shading_models = yutrel::shading_model_bit(yutrel::SHADING_UNLIT);
						} else {
							data.flags &= ~yutrel::MaterialData::UNLIT;
							settings.possible_shading_models = yutrel::shading_model_bit(yutrel::SHADING_STANDARD);
						}
					} else if (shader_type == SHADER_FOLIAGE && param_name == "dither_alpha_mask_enabled") {
						if (bool(value) && alpha_mode == ALPHA_MODE_OPAQUE) {
							data.flags |= yutrel::MaterialData::ALPHA_SCISSOR;
						}
					} else if (param_name == "vertex_color_use_as_albedo") {
						if (bool(value)) {
							data.flags |= yutrel::MaterialData::VERTEX_COLOR;
						}
					} else if (param_name == "vertex_color_is_srgb") {
						if (bool(value)) {
							data.flags |= yutrel::MaterialData::SRGB_VERTEX_COLOR;
						}
					} else if (param_name == "base_color") {
						const Color c = Color(value).srgb_to_linear();
						for (int i = 0; i < 4; ++i) {
							data.albedo[i] = c[i];
						}
					} else if (param_name == "metallic") {
						data.metallic = CLAMP(float(value), 0.0f, 1.0f);
					} else if (param_name == "metallic_channel") {
						fill_channel_mask(data.metallic_channel, int(value));
					} else if (param_name == "roughness") {
						data.roughness = CLAMP(float(value), 0.0f, 1.0f);
					} else if (param_name == "roughness_channel") {
						fill_channel_mask(data.roughness_channel, int(value));
					} else if (param_name == "specular") {
						data.specular = CLAMP(float(value), 0.0f, 1.0f);
					} else if (param_name == "normal_scale") {
						data.normal_scale = float(value);
					} else if (param_name == "occlusion_strength") {
						data.ao_strength = CLAMP(float(value), 0.0f, 1.0f);
					} else if (param_name == "occlusion_channel") {
						fill_channel_mask(data.ao_channel, int(value));
					} else if (param_name == "emissive_color") {
						const Color e = Color(value).srgb_to_linear();
						for (int i = 0; i < 3; ++i) {
							data.emission[i] = e[i];
						}
					} else if (param_name == "emissive_strength") {
						data.emission_energy = MAX(0.0f, float(value));
					} else if (param_name == "emission_operator") {
						if (int(value) == 0) {
							data.flags |= yutrel::MaterialData::EMISSION_OP_MULTIPLY;
						} else {
							data.flags &= ~yutrel::MaterialData::EMISSION_OP_MULTIPLY;
						}
					} else if (param_name == "uv_scale") {
						const Vector2 s = value;
						data.uv_transform[0] = s.x;
						data.uv_transform[1] = s.y;
					} else if (param_name == "uv_offset") {
						const Vector2 o = value;
						data.uv_transform[2] = o.x;
						data.uv_transform[3] = o.y;
					}
				} else if (shader_type == SHADER_DECAL) {
					if (param_name == "affect_normal") {
						settings.render_config.decal.write_normal = bool(value);
					} else if (param_name == "affect_surface") {
						const bool b = bool(value);
						settings.render_config.decal.write_roughness = b;
						settings.render_config.decal.write_metallic = b;
						settings.render_config.decal.write_specular = b;
					} else if (param_name == "emissive_strength") {
						settings.render_config.decal.write_emissive = float(value) > 0.0f;
					}
				}
				continue;
			}
			if (field.texture_kind == YutrelShader::Reflection::TEX_2D_ARRAY) {
				Ref<TextureLayered> texture = value;
				const RID rid = (texture.is_valid() && texture->get_layered_type() == TextureLayered::LAYERED_TYPE_2D_ARRAY) ? texture->get_rid() : RID();
				const bool normal = field.is_normal || param_name.containsn("normal");
				settings.custom_textures.push_back({ param_name, rid, field.offset, field.srgb, normal, false, yutrel::TextureKind::TEX_2D_ARRAY });
				continue;
			}
			if (field.texture_kind == YutrelShader::Reflection::TEX_3D) {
				Ref<Texture3D> texture = value;
				const RID rid = texture.is_valid() ? texture->get_rid() : RID();
				const bool normal = field.is_normal || param_name.containsn("normal");
				settings.custom_textures.push_back({ param_name, rid, field.offset, field.srgb, normal, false, yutrel::TextureKind::TEX_3D });
				continue;
			}
			Ref<Texture2D> texture = value;
			const RID rid = texture.is_valid() ? texture->get_rid() : RID();
			const bool normal = field.is_normal || param_name.containsn("normal");
			settings.custom_textures.push_back({ param_name, rid, field.offset, field.srgb, normal, false, yutrel::TextureKind::TEX_2D });
			if (rid.is_null()) {
				continue;
			}
			if (builtin_surface) {
				if (param_name == "base_color_texture") {
					settings.textures[yutrel::MATERIAL_TEX_ALBEDO] = rid;
					settings.albedo_srgb = field.srgb;
				} else if (param_name == "normal_texture") {
					settings.textures[yutrel::MATERIAL_TEX_NORMAL] = rid;
					data.flags |= yutrel::MaterialData::HAS_NORMAL_MAP;
				} else if (param_name == "roughness_texture") {
					settings.textures[yutrel::MATERIAL_TEX_ROUGHNESS] = rid;
				} else if (param_name == "metallic_texture") {
					settings.textures[yutrel::MATERIAL_TEX_METALLIC] = rid;
				} else if (param_name == "occlusion_texture") {
					settings.textures[yutrel::MATERIAL_TEX_AO] = rid;
				} else if (param_name == "emissive_texture") {
					settings.textures[yutrel::MATERIAL_TEX_EMISSION] = rid;
					data.flags |= yutrel::MaterialData::HAS_EMISSION_TEXTURE;
				}
			} else {
				RID &albedo = settings.textures[yutrel::MATERIAL_TEX_ALBEDO];
				if ((!srgb_albedo && field.srgb) || (albedo.is_null() && (param_name.containsn("albedo") || param_name.containsn("base_color")))) {
					albedo = rid;
					srgb_albedo = field.srgb;
					settings.albedo_srgb = field.srgb;
				}
				if (normal && settings.textures[yutrel::MATERIAL_TEX_NORMAL].is_null()) {
					settings.textures[yutrel::MATERIAL_TEX_NORMAL] = rid;
					data.flags |= yutrel::MaterialData::HAS_NORMAL_MAP;
				}
			}
		}
	}

	if (effective_cull == yutrel::CullMode::DISABLED) {
		data.flags |= yutrel::MaterialData::DOUBLE_SIDED;
	} else if (effective_cull == yutrel::CullMode::FRONT) {
		data.flags |= yutrel::MaterialData::CULL_FRONT;
	}
	settings.render_priority = get_render_priority();
	yutrel::MaterialSettings::set(get_rid(), settings);
	emit_changed();
	RenderingServerDefault::redraw_request();
}

YutrelMaterial::YutrelMaterial() {
	_set_material(RS::get_singleton()->material_create());
	_mark_ready();
	_sync_shader_connection();
	_publish();
}

YutrelMaterial::~YutrelMaterial() {
	if (connected_shader.is_valid()) {
		connected_shader->disconnect_changed(callable_mp(this, &YutrelMaterial::_shader_changed));
		connected_shader.unref();
	}
	const RID rid = get_rid();
	yutrel::MaterialSettings::erase(rid);
	if (RS::get_singleton()) {
		RS::get_singleton()->free_rid(rid);
	}
	_set_material(RID());
}
