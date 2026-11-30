/**************************************************************************/
/*  yutrel_shader.cpp                                                     */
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

#include "yutrel_shader.h"

#include "core/io/file_access.h"
#include "core/object/class_db.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_custom_material.h"

#include "modules/regex/regex.h"

using RendererSceneRenderImplementation::CustomPass;
using RendererSceneRenderImplementation::YutrelShaderRegistry;
using RendererSceneRenderImplementation::YutrelShaderSource;

void YutrelShader::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_code", "code"), &YutrelShader::set_code);
	ClassDB::bind_method(D_METHOD("get_code"), &YutrelShader::get_code);
	ClassDB::bind_method(D_METHOD("get_last_error"), &YutrelShader::get_last_error);
	ClassDB::bind_method(D_METHOD("reload_from_file"), &YutrelShader::reload_from_file);
	ClassDB::bind_method(D_METHOD("_reload_material", "source_changed"), &YutrelShader::_reload_material);
	ADD_PROPERTY(PropertyInfo(Variant::STRING, "code", PROPERTY_HINT_MULTILINE_TEXT), "set_code", "get_code");
}

namespace {
Variant field_default(Variant::Type p_type, String p_value, uint32_t p_components) {
	p_value = p_value.strip_edges();
	if (p_type == Variant::FLOAT) {
		return p_value.to_float();
	}
	if (p_type == Variant::INT) {
		return p_value.to_int();
	}
	if (p_type == Variant::BOOL) {
		return p_value == "true";
	}
	float v[4] = {};
	int start = p_value.find("(");
	if (start >= 0) {
		p_value = p_value.substr(start + 1).get_slice(")", 0);
	}
	const Vector<String> args = p_value.split(",");
	for (uint32_t i = 0; i < p_components; i++) {
		v[i] = args.size() == 1 ? args[0].to_float() : (i < uint32_t(args.size()) ? args[i].to_float() : 0);
	}
	switch (p_type) {
		case Variant::VECTOR2:
			return Vector2(v[0], v[1]);
		case Variant::VECTOR3:
			return Vector3(v[0], v[1], v[2]);
		case Variant::VECTOR4:
			return Vector4(v[0], v[1], v[2], v[3]);
		case Variant::COLOR:
			return Color(v[0], v[1], v[2], p_components == 3 ? 1 : v[3]);
		default:
			return Variant();
	}
}
} // namespace

void YutrelShader::_reflect(const Reflection &p_reflection) {
	ubo_size = p_reflection.ubo_size;
	shading_model_mask = RendererSceneRenderImplementation::YutrelMaterialBridge::shading_model_mask_from_return_type(p_reflection.reflected_return_type);
	parameters.clear();
	HashMap<String, ParamDef> fields;
	static constexpr Variant::Type types[] = { Variant::FLOAT, Variant::VECTOR2, Variant::VECTOR3, Variant::VECTOR4, Variant::INT, Variant::INT, Variant::BOOL };
	for (const auto &f : p_reflection.fields) {
		ParamDef &def = fields[f.name];
		def.property = PropertyInfo(types[f.kind], f.name);
		def.size = f.size;
		def.offset = f.offset;
		def.default_value = field_default(def.property.type, String(), f.size / 4);
	}
	for (const auto &t : p_reflection.textures) {
		fields[t.name].property = PropertyInfo(Variant::OBJECT, t.name, PROPERTY_HINT_RESOURCE_TYPE, "Texture2D");
	}
	// Reflection owns types and offsets. Read annotations and literal defaults in declaration order.
	auto body = RegEx::create_from_string(R"(\bstruct\s+MaterialParams\s*\{([^}]*)\})")->search(code);
	String group;
	if (body.is_valid()) {
		auto declarations = RegEx::create_from_string(R"((?:(?://[^\n]*\n)[ \t]*)*(?:public\s+)?\w+(?:\s*<[^>;]+>)?\s+(\w+)\s*(?:=\s*([^;]+))?;[ \t]*(?://[^\n]*)?)");
		auto group_tag = RegEx::create_from_string(R"TAG(@group\s*\(\s*"([^"]*)"\s*\))TAG");
		auto range_tag = RegEx::create_from_string(R"(@range\s*\(([^)]*)\))");
		for (Ref<RegExMatch> match : declarations->search_all(body->get_string(1))) {
			const String param_name = match->get_string(1);
			ParamDef *def = fields.getptr(param_name);
			if (!def) {
				continue;
			}
			const String declaration = match->get_string(0);
			if (Ref<RegExMatch> tag = group_tag->search(declaration); tag.is_valid()) {
				group = tag->get_string(1);
			}
			def->group = group;
			if (def->property.type == Variant::OBJECT) {
				def->srgb = declaration.contains("@srgb");
			} else {
				if (declaration.contains("@color") && (def->property.type == Variant::VECTOR3 || def->property.type == Variant::VECTOR4)) {
					def->property.type = Variant::COLOR;
					def->property.hint = def->size == 12 ? PROPERTY_HINT_COLOR_NO_ALPHA : PROPERTY_HINT_NONE;
				} else if (def->property.type == Variant::FLOAT || def->property.type == Variant::INT) {
					if (Ref<RegExMatch> tag = range_tag->search(declaration); tag.is_valid()) {
						def->property.hint = PROPERTY_HINT_RANGE;
						def->property.hint_string = tag->get_string(1).replace(" ", "");
					}
				}
				def->default_value = field_default(def->property.type, match->get_string(2), def->size / 4);
			}
			parameters.push_back(*def);
			fields.erase(param_name);
		}
	}
	for (const auto &field : fields) {
		parameters.push_back(field.value);
	}
}

void YutrelShader::set_code(const String &p_code) {
	_compile(p_code, get_path().get_extension().to_lower() == "slang" ? get_path() : String());
}

void YutrelShader::_resource_path_changed() {
	Resource::_resource_path_changed();
	if (!code.is_empty() && get_path() != source_path && get_path().get_extension().to_lower() == "slang") {
		_compile(code, get_path());
	}
}

void YutrelShader::_compile(const String &p_code, const String &p_path) {
	code = p_code;
	source_path = p_path;
	const String &path = source_path;
	YutrelShaderSource source = { code, path, version + 1 };
	SlangCompilerService::SlangCompileResult result;
	Error error = compile_custom_material(source, CustomPass::BASE, result);
	if (error == OK) {
		_reflect(result.reflection);
		version = source.version;
		YutrelShaderRegistry::publish(get_rid(), source, result);
		last_error.clear();
	} else {
		last_error = result.diagnostics;
		ERR_PRINT(vformat("Yutrel material %s: %s", path, last_error));
	}
	result.dependency_paths.push_back(path);
	YutrelShaderRegistry::watch(get_rid(), result.dependency_paths);
	emit_changed();
}

void YutrelShader::_reload_material(bool p_source_changed) {
	if (p_source_changed && get_path().get_extension().to_lower() == "slang") {
		reload_from_file();
	} else {
		set_code(code);
	}
}

void YutrelShader::reload_from_file() {
	Error error;
	String source = FileAccess::get_file_as_string(get_path(), &error);
	if (error == OK) {
		set_code(source);
	} else {
		last_error = "Could not read " + get_path();
		emit_changed();
	}
}

YutrelShader::~YutrelShader() {
	YutrelShaderRegistry::erase(get_rid());
}

String ResourceFormatLoaderYutrelShader::get_resource_type(const String &p_path) const {
	return p_path.get_extension().to_lower() == "slang" ? "YutrelShader" : "";
}

Ref<Resource> ResourceFormatLoaderYutrelShader::load(const String &p_path, const String &p_original_path, Error *r_error, bool p_use_sub_threads, float *r_progress, CacheMode p_cache_mode) {
	Error error;
	const String code = FileAccess::get_file_as_string(p_path, &error);
	if (r_error) {
		*r_error = error;
	}
	ERR_FAIL_COND_V(error != OK, Ref<Resource>());
	Ref<YutrelShader> shader;
	shader.instantiate();
	shader->_compile(code, p_original_path.is_empty() ? p_path : p_original_path);
	return shader;
}

bool ResourceFormatSaverYutrelShader::recognize(const Ref<Resource> &p_resource) const {
	return Object::cast_to<YutrelShader>(p_resource.ptr()) != nullptr;
}

void ResourceFormatSaverYutrelShader::get_recognized_extensions(const Ref<Resource> &p_resource, List<String> *p_extensions) const {
	if (recognize(p_resource)) {
		p_extensions->push_back("slang");
	}
}

Error ResourceFormatSaverYutrelShader::save(const Ref<Resource> &p_resource, const String &p_path, uint32_t p_flags) {
	Ref<YutrelShader> shader = p_resource;
	ERR_FAIL_COND_V(shader.is_null(), ERR_INVALID_PARAMETER);
	Error error;
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::WRITE, &error);
	ERR_FAIL_COND_V(error != OK, error);
	return file->store_string(shader->get_code()) ? OK : ERR_FILE_CANT_WRITE;
}
