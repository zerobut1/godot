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
#include "servers/rendering/renderer_rd/yutrel/custom_material_compiler.h"

#include "core/string/regex.h"

void YutrelShader::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_code", "code"), &YutrelShader::set_code);
	ClassDB::bind_method(D_METHOD("get_code"), &YutrelShader::get_code);
	ClassDB::bind_method(D_METHOD("get_last_error"), &YutrelShader::get_last_error);
	ClassDB::bind_method(D_METHOD("reload_from_file"), &YutrelShader::reload_from_file);
	ClassDB::bind_method(D_METHOD("_reload_material", "source_changed"), &YutrelShader::_reload_material);
	ClassDB::bind_static_method("YutrelShader", D_METHOD("get_builtin_shader", "filename"), &YutrelShader::get_builtin_shader);
	ClassDB::bind_static_method("YutrelShader", D_METHOD("get_standard_shader"), &YutrelShader::get_standard_shader);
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

bool parse_bool_val(const String &p_v, bool p_default) {
	const String v = p_v.strip_edges().to_lower();
	if (v == "true" || v == "1" || v == "on" || v == "yes") {
		return true;
	}
	if (v == "false" || v == "0" || v == "off" || v == "no") {
		return false;
	}
	return p_default;
}

yutrel::CullMode parse_cull(const String &p_v, yutrel::CullMode p_default) {
	const String v = p_v.strip_edges().to_lower();
	if (v == "back") {
		return yutrel::CullMode::BACK;
	}
	if (v == "front") {
		return yutrel::CullMode::FRONT;
	}
	if (v == "off" || v == "disabled" || v == "none") {
		return yutrel::CullMode::DISABLED;
	}
	return p_default;
}

yutrel::DepthCompare parse_depth_compare(const String &p_v, yutrel::DepthCompare p_default) {
	const String v = p_v.strip_edges().to_lower();
	if (v == "less_equal" || v == "lequal") {
		return yutrel::DepthCompare::LESS_EQUAL;
	}
	if (v == "equal") {
		return yutrel::DepthCompare::EQUAL;
	}
	if (v == "less") {
		return yutrel::DepthCompare::LESS;
	}
	if (v == "always") {
		return yutrel::DepthCompare::ALWAYS;
	}
	if (v == "greater_equal" || v == "gequal") {
		return yutrel::DepthCompare::GREATER_EQUAL;
	}
	if (v == "greater") {
		return yutrel::DepthCompare::GREATER;
	}
	return p_default;
}

yutrel::ForwardBlendMode parse_blend(const String &p_v, yutrel::ForwardBlendMode p_default) {
	const String v = p_v.strip_edges().to_lower();
	if (v == "opaque" || v == "off") {
		return yutrel::ForwardBlendMode::OPAQUE;
	}
	if (v == "alpha" || v == "mix") {
		return yutrel::ForwardBlendMode::ALPHA;
	}
	if (v == "premultiplied" || v == "premul") {
		return yutrel::ForwardBlendMode::PREMULTIPLIED;
	}
	if (v == "multiply" || v == "mul") {
		return yutrel::ForwardBlendMode::MULTIPLY;
	}
	if (v == "add") {
		return yutrel::ForwardBlendMode::ADD;
	}
	if (v == "sub") {
		return yutrel::ForwardBlendMode::SUB;
	}
	if (v == "none" || v == "keep") {
		return yutrel::ForwardBlendMode::NONE;
	}
	return p_default;
}

yutrel::CompareOp parse_compare_op(const String &p_v, yutrel::CompareOp p_default) {
	const String v = p_v.strip_edges().to_lower();
	if (v == "always") {
		return yutrel::CompareOp::ALWAYS;
	}
	if (v == "never") {
		return yutrel::CompareOp::NEVER;
	}
	if (v == "equal") {
		return yutrel::CompareOp::EQUAL;
	}
	if (v == "not_equal" || v == "notequal") {
		return yutrel::CompareOp::NOT_EQUAL;
	}
	if (v == "less") {
		return yutrel::CompareOp::LESS;
	}
	if (v == "less_equal" || v == "lequal") {
		return yutrel::CompareOp::LESS_EQUAL;
	}
	if (v == "greater") {
		return yutrel::CompareOp::GREATER;
	}
	if (v == "greater_equal" || v == "gequal") {
		return yutrel::CompareOp::GREATER_EQUAL;
	}
	return p_default;
}

yutrel::StencilOp parse_stencil_op(const String &p_v, yutrel::StencilOp p_default) {
	const String v = p_v.strip_edges().to_lower();
	if (v == "keep") {
		return yutrel::StencilOp::KEEP;
	}
	if (v == "zero") {
		return yutrel::StencilOp::ZERO;
	}
	if (v == "replace") {
		return yutrel::StencilOp::REPLACE;
	}
	if (v == "inc_clamp" || v == "increment_clamp") {
		return yutrel::StencilOp::INCREMENT_CLAMP;
	}
	if (v == "dec_clamp" || v == "decrement_clamp") {
		return yutrel::StencilOp::DECREMENT_CLAMP;
	}
	if (v == "invert") {
		return yutrel::StencilOp::INVERT;
	}
	if (v == "inc_wrap" || v == "increment_wrap") {
		return yutrel::StencilOp::INCREMENT_WRAP;
	}
	if (v == "dec_wrap" || v == "decrement_wrap") {
		return yutrel::StencilOp::DECREMENT_WRAP;
	}
	return p_default;
}

uint8_t parse_color_write_mask(const String &p_v, uint8_t p_default) {
	const String v = p_v.strip_edges().to_lower();
	if (v == "true" || v == "1" || v == "on" || v == "yes" || v == "all" || v == "rgba") {
		return yutrel::PassRenderState::COLOR_WRITE_ALL;
	}
	if (v == "false" || v == "0" || v == "off" || v == "no" || v == "none") {
		return 0u;
	}
	uint8_t mask = 0u;
	bool valid = !v.is_empty();
	for (int i = 0; i < v.length(); ++i) {
		switch (v[i]) {
			case 'r':
				mask |= yutrel::PassRenderState::COLOR_WRITE_R;
				break;
			case 'g':
				mask |= yutrel::PassRenderState::COLOR_WRITE_G;
				break;
			case 'b':
				mask |= yutrel::PassRenderState::COLOR_WRITE_B;
				break;
			case 'a':
				mask |= yutrel::PassRenderState::COLOR_WRITE_A;
				break;
			default:
				valid = false;
				break;
		}
	}
	return valid ? mask : p_default;
}

void parse_pass_state_args(const String &p_args, yutrel::PassRenderState &r_state) {
	r_state.enabled = true;
	const Vector<String> parts = p_args.split(",", false);
	for (const String &raw : parts) {
		const int eq = raw.find("=");
		if (eq < 0) {
			continue;
		}
		const String key = raw.substr(0, eq).strip_edges().to_lower();
		const String val = raw.substr(eq + 1).strip_edges();
		if (key == "enabled") {
			r_state.enabled = parse_bool_val(val, r_state.enabled);
		} else if (key == "cull") {
			r_state.cull = parse_cull(val, r_state.cull);
		} else if (key == "depth_test" || key == "ztest") {
			r_state.depth_test = parse_depth_compare(val, r_state.depth_test);
		} else if (key == "depth_write" || key == "zwrite") {
			r_state.depth_write = parse_bool_val(val, r_state.depth_write);
		} else if (key == "depth_offset" || key == "conservative_depth") {
			r_state.depth_offset = parse_bool_val(val, r_state.depth_offset);
		} else if (key == "color_write" || key == "color_mask") {
			r_state.color_write_mask = parse_color_write_mask(val, r_state.color_write_mask);
		} else if (key == "blend") {
			r_state.blend = parse_blend(val, r_state.blend);
		} else if (key == "stencil") {
			r_state.stencil.enabled = parse_bool_val(val, r_state.stencil.enabled);
		} else if (key == "stencil_ref") {
			r_state.stencil.enabled = true;
			r_state.stencil.reference = uint8_t(CLAMP(val.to_int(), 0, 255));
		} else if (key == "stencil_read_mask") {
			r_state.stencil.enabled = true;
			r_state.stencil.read_mask = uint8_t(CLAMP(val.to_int(), 0, 255));
		} else if (key == "stencil_write_mask") {
			r_state.stencil.enabled = true;
			r_state.stencil.write_mask = uint8_t(CLAMP(val.to_int(), 0, 255));
		} else if (key == "stencil_comp" || key == "stencil_compare") {
			r_state.stencil.enabled = true;
			r_state.stencil.compare_op = parse_compare_op(val, r_state.stencil.compare_op);
		} else if (key == "stencil_pass") {
			r_state.stencil.enabled = true;
			r_state.stencil.pass_op = parse_stencil_op(val, r_state.stencil.pass_op);
		} else if (key == "stencil_fail") {
			r_state.stencil.enabled = true;
			r_state.stencil.fail_op = parse_stencil_op(val, r_state.stencil.fail_op);
		} else if (key == "stencil_zfail" || key == "stencil_depth_fail") {
			r_state.stencil.enabled = true;
			r_state.stencil.depth_fail_op = parse_stencil_op(val, r_state.stencil.depth_fail_op);
		}
	}
}
void parse_decal_state_args(const String &p_args, yutrel::DecalRenderState &r_state, bool &r_emissive_explicit) {
	const Vector<String> parts = p_args.split(",", false);
	for (const String &raw : parts) {
		const int eq = raw.find("=");
		if (eq < 0) {
			continue;
		}
		const String key = raw.substr(0, eq).strip_edges().to_lower();
		const String val = raw.substr(eq + 1).strip_edges();
		if (key == "write_color" || key == "color" || key == "albedo") {
			r_state.write_color = parse_bool_val(val, r_state.write_color);
		} else if (key == "write_normal" || key == "normal") {
			r_state.write_normal = parse_bool_val(val, r_state.write_normal);
		} else if (key == "write_rma" || key == "rma") {
			const bool b = parse_bool_val(val, true);
			r_state.write_roughness = b;
			r_state.write_metallic = b;
			r_state.write_specular = b;
		} else if (key == "write_roughness" || key == "roughness") {
			r_state.write_roughness = parse_bool_val(val, r_state.write_roughness);
		} else if (key == "write_metallic" || key == "metallic") {
			r_state.write_metallic = parse_bool_val(val, r_state.write_metallic);
		} else if (key == "write_specular" || key == "specular") {
			r_state.write_specular = parse_bool_val(val, r_state.write_specular);
		} else if (key == "write_emissive" || key == "emissive") {
			r_state.write_emissive = parse_bool_val(val, r_state.write_emissive);
			r_emissive_explicit = true;
		} else if (key == "blend" || key == "color_blend") {
			const String bv = val.to_lower();
			if (bv == "stain" || bv == "multiply" || bv == "mul") {
				r_state.color_blend = yutrel::DecalBlendMode::STAIN;
			} else {
				r_state.color_blend = yutrel::DecalBlendMode::ALPHA;
			}
		} else if (key == "cull") {
			r_state.cull = parse_cull(val, r_state.cull);
		} else if (key == "depth_test" || key == "ztest") {
			r_state.depth_test = parse_depth_compare(val, r_state.depth_test);
		} else if (key == "depth_bias" || key == "bias") {
			r_state.depth_bias = val.to_float();
		} else if (key == "slope_bias" || key == "depth_slope_bias") {
			r_state.slope_bias = val.to_float();
		} else if (key == "stencil") {
			r_state.stencil.enabled = parse_bool_val(val, r_state.stencil.enabled);
		} else if (key == "stencil_ref") {
			r_state.stencil.enabled = true;
			r_state.stencil.reference = uint8_t(CLAMP(val.to_int(), 0, 255));
		} else if (key == "stencil_read_mask") {
			r_state.stencil.enabled = true;
			r_state.stencil.read_mask = uint8_t(CLAMP(val.to_int(), 0, 255));
		} else if (key == "stencil_write_mask") {
			r_state.stencil.enabled = true;
			r_state.stencil.write_mask = uint8_t(CLAMP(val.to_int(), 0, 255));
		} else if (key == "stencil_comp" || key == "stencil_compare") {
			r_state.stencil.enabled = true;
			r_state.stencil.compare_op = parse_compare_op(val, r_state.stencil.compare_op);
		} else if (key == "stencil_pass") {
			r_state.stencil.enabled = true;
			r_state.stencil.pass_op = parse_stencil_op(val, r_state.stencil.pass_op);
		} else if (key == "stencil_fail") {
			r_state.stencil.enabled = true;
			r_state.stencil.fail_op = parse_stencil_op(val, r_state.stencil.fail_op);
		} else if (key == "stencil_zfail" || key == "stencil_depth_fail") {
			r_state.stencil.enabled = true;
			r_state.stencil.depth_fail_op = parse_stencil_op(val, r_state.stencil.depth_fail_op);
		}
	}
}

String strip_function_body(const String &p_code, const String &p_func_name) {
	Ref<RegEx> re = RegEx::create_from_string(vformat(R"(\b%s\s*\()", p_func_name));
	String result = p_code;
	int search_from = 0;
	while (search_from < result.length()) {
		Ref<RegExMatch> m = re->search(result, search_from);
		if (m.is_null()) {
			break;
		}
		const int start = m->get_start(0);
		int pos = m->get_end(0);
		int paren_depth = 1;
		while (pos < result.length() && paren_depth > 0) {
			const char32_t c = result[pos++];
			if (c == '(') {
				++paren_depth;
			} else if (c == ')') {
				--paren_depth;
			}
		}
		while (pos < result.length() && (result[pos] == ' ' || result[pos] == '\t' || result[pos] == '\r' || result[pos] == '\n')) {
			++pos;
		}
		if (pos < result.length() && result[pos] == '{') {
			int brace_depth = 1;
			++pos;
			while (pos < result.length() && brace_depth > 0) {
				const char32_t c = result[pos++];
				if (c == '{') {
					++brace_depth;
				} else if (c == '}') {
					--brace_depth;
				}
			}
			result = result.substr(0, start) + result.substr(pos);
			search_from = start;
		} else {
			search_from = pos;
		}
	}
	return result;
}
} // namespace

YutrelShader::RenderConfig YutrelShader::_parse_render_config(const String &p_code) {
	RenderConfig cfg;
	cfg.forward.enabled = true;
	bool cast_shadow_explicit = false;
	bool decal_emissive_explicit = false;
	bool prepass_explicit = false;

	const Vector<String> lines = p_code.split("\n");
	auto tag_re = RegEx::create_from_string(R"(^\s*//\s*@(\w+)\s*\(([^)]*)\))");
	for (const String &line : lines) {
		Ref<RegExMatch> m = tag_re->search(line);
		if (m.is_null()) {
			continue;
		}
		const String tag = m->get_string(1).to_lower();
		const String arg = m->get_string(2).strip_edges();
		if (tag == "domain") {
			if (arg.to_lower() == "forward") {
				cfg.domain = yutrel::ShaderDomain::FORWARD;
			} else if (arg.to_lower() == "deferred") {
				cfg.domain = yutrel::ShaderDomain::DEFERRED;
			} else if (arg.to_lower() == "light_function") {
				cfg.domain = yutrel::ShaderDomain::LIGHT_FUNCTION;
			} else if (arg.to_lower() == "sky") {
				cfg.domain = yutrel::ShaderDomain::SKY;
			} else if (arg.to_lower() == "volumetric_fog") {
				cfg.domain = yutrel::ShaderDomain::VOLUMETRIC_FOG;
			} else if (arg.to_lower() == "decal") {
				cfg.domain = yutrel::ShaderDomain::DECAL;
			}
		} else if (tag == "decal") {
			parse_decal_state_args(arg, cfg.decal, decal_emissive_explicit);
		} else if (tag == "queue") {
			const String q = arg.to_lower();
			if (q == "transparent") {
				cfg.queue = yutrel::ForwardQueue::TRANSPARENT;
			} else if (q == "pre_transparent") {
				cfg.queue = yutrel::ForwardQueue::PRE_TRANSPARENT;
			} else {
				cfg.queue = yutrel::ForwardQueue::OPAQUE;
			}
		} else if (tag == "prepass") {
			parse_pass_state_args(arg, cfg.prepass);
			prepass_explicit = true;
		} else if (tag == "forward") {
			parse_pass_state_args(arg, cfg.forward);
		} else if (tag == "cast_shadow") {
			cfg.cast_shadow = parse_bool_val(arg, cfg.cast_shadow);
			cast_shadow_explicit = true;
		} else if (tag == "vertex") {
			cfg.has_custom_vertex = parse_bool_val(arg, true);
		} else if (tag == "emissive") {
			cfg.has_emissive_output = parse_bool_val(arg, true);
		}
	}

	// Strip line comments before checking for user entry-point definitions.
	String stripped;
	for (const String &line : lines) {
		const int comment = line.find("//");
		stripped += (comment >= 0 ? line.substr(0, comment) : line) + "\n";
	}
	if (RegEx::create_from_string(R"(\bevaluate_forward\s*\()")->search(stripped).is_valid()) {
		cfg.domain = yutrel::ShaderDomain::FORWARD;
	}
	if (RegEx::create_from_string(R"(\bevaluate_light_function\s*\()")->search(stripped).is_valid()) {
		cfg.domain = yutrel::ShaderDomain::LIGHT_FUNCTION;
	}
	if (RegEx::create_from_string(R"(\bevaluate_sky\s*\()")->search(stripped).is_valid()) {
		cfg.domain = yutrel::ShaderDomain::SKY;
	}
	if (RegEx::create_from_string(R"(\bevaluate_volumetric_fog\s*\()")->search(stripped).is_valid()) {
		cfg.domain = yutrel::ShaderDomain::VOLUMETRIC_FOG;
	}
	if (RegEx::create_from_string(R"(\bevaluate_decal\s*\()")->search(stripped).is_valid()) {
		cfg.domain = yutrel::ShaderDomain::DECAL;
	}
	if (RegEx::create_from_string(R"(\bevaluate_prepass\s*\()")->search(stripped).is_valid()) {
		cfg.has_custom_prepass = true;
		if (!prepass_explicit && !cfg.prepass.enabled) {
			cfg.prepass.enabled = true;
		}
	}
	if (RegEx::create_from_string(R"(\bevaluate_vertex\s*\()")->search(stripped).is_valid()) {
		cfg.has_custom_vertex = true;
	}
	if (!cfg.has_emissive_output && RegEx::create_from_string(R"(\.emissive\s*[+\-*/]?=)")->search(stripped).is_valid()) {
		cfg.has_emissive_output = true;
	}
	const String surface_code = cfg.has_custom_vertex ? strip_function_body(stripped, "evaluate_vertex") : stripped;
	if (RegEx::create_from_string(R"(\b(?:world_pos|view_dir_ws|camera_position)\b)")->search(surface_code).is_valid()) {
		cfg.uses_world_position = true;
	}
	if (RegEx::create_from_string(R"(\byutrel_(?:scene_color_copy|load_scene_color|sample_scene_color|pixel_to_scene_uv)\b)")->search(stripped).is_valid()) {
		cfg.uses_scene_color = true;
	}
	if (RegEx::create_from_string(R"(\byutrel_(?:forward_rt|rt_has_scene|rt_trace_)\w*\b)")->search(stripped).is_valid()) {
		cfg.uses_rt_scene = true;
		// Hybrid RT reflection reuses scene_color_copy for on-screen hits.
		cfg.uses_scene_color = true;
	}
	if (cfg.domain == yutrel::ShaderDomain::DECAL) {
		cfg.cast_shadow = false;
		if (!decal_emissive_explicit && cfg.has_emissive_output) {
			cfg.decal.write_emissive = true;
		}
	} else if (!cast_shadow_explicit) {
		cfg.cast_shadow = (cfg.queue == yutrel::ForwardQueue::OPAQUE);
	}
	return cfg;
}

void YutrelShader::_reflect(const Reflection &p_reflection) {
	ubo_size = p_reflection.ubo_size;
	shading_model_mask = yutrel::shading_model_mask_from_return_type(p_reflection.reflected_return_type);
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
		ParamDef &def = fields[t.name];
		const char *hint_str = "Texture2D";
		if (t.kind == Reflection::TEX_2D_ARRAY) {
			hint_str = "Texture2DArray,CompressedTexture2DArray,Texture2DArrayRD,PlaceholderTexture2DArray";
		} else if (t.kind == Reflection::TEX_3D) {
			hint_str = "Texture3D";
		}
		def.property = PropertyInfo(Variant::OBJECT, t.name, PROPERTY_HINT_RESOURCE_TYPE, hint_str);
		def.offset = t.offset;
		def.size = sizeof(uint32_t);
		def.is_normal = t.name.containsn("normal");
		def.texture_kind = t.kind;
	}
	// Reflection owns types and offsets. Read annotations and literal defaults in declaration order.
	auto body = RegEx::create_from_string(R"(\bstruct\s+MaterialParams\s*\{([^}]*)\})")->search(code);
	String group;
	if (body.is_valid()) {
		auto declarations = RegEx::create_from_string(R"((?:(?://[^\n]*\n)[ \t]*)*(?:public\s+)?\w+(?:\s*<[^>;]+>)?\s+(\w+)\s*(?:=\s*([^;]+))?;[ \t]*(?://[^\n]*)?)");
		auto group_tag = RegEx::create_from_string(R"TAG(@group\s*\(\s*"([^"]*)"\s*\))TAG");
		auto range_tag = RegEx::create_from_string(R"(@range\s*\(([^)]*)\))");
		auto enum_tag = RegEx::create_from_string(R"TAG(@enum\s*\(\s*"([^"]*)"\s*\))TAG");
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
				if (declaration.contains("@normal")) {
					def->is_normal = true;
				}
			} else {
				if (declaration.contains("@color") && (def->property.type == Variant::VECTOR3 || def->property.type == Variant::VECTOR4)) {
					def->property.type = Variant::COLOR;
					def->property.hint = def->size == 12 ? PROPERTY_HINT_COLOR_NO_ALPHA : PROPERTY_HINT_NONE;
				} else if (def->property.type == Variant::INT) {
					if (Ref<RegExMatch> tag = enum_tag->search(declaration); tag.is_valid()) {
						def->property.hint = PROPERTY_HINT_ENUM;
						def->property.hint_string = tag->get_string(1);
					} else if (Ref<RegExMatch> rtag = range_tag->search(declaration); rtag.is_valid()) {
						def->property.hint = PROPERTY_HINT_RANGE;
						def->property.hint_string = rtag->get_string(1).replace(" ", "");
					}
				} else if (def->property.type == Variant::FLOAT) {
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
	const RenderConfig parsed = _parse_render_config(code);
	yutrel::ShaderSource source = { code, path, version + 1, parsed };
	yutrel::CustomPass initial_pass = yutrel::CustomPass::BASE;
	if (parsed.domain == yutrel::ShaderDomain::LIGHT_FUNCTION) {
		initial_pass = yutrel::CustomPass::LIGHT_FUNCTION_SCREEN;
	} else if (parsed.domain == yutrel::ShaderDomain::SKY) {
		initial_pass = yutrel::CustomPass::SKY_IBL_CUBE;
	} else if (parsed.domain == yutrel::ShaderDomain::VOLUMETRIC_FOG) {
		initial_pass = yutrel::CustomPass::VOLUMETRIC_FOG_SETUP;
	} else if (parsed.domain == yutrel::ShaderDomain::DECAL) {
		initial_pass = yutrel::CustomPass::DECAL;
	} else if (parsed.domain == yutrel::ShaderDomain::FORWARD) {
		initial_pass = (!parsed.forward.enabled && parsed.prepass.enabled)
				? yutrel::CustomPass::FORWARD_PREPASS
				: (parsed.queue != yutrel::ForwardQueue::OPAQUE ? yutrel::CustomPass::FORWARD_TRANSPARENT : yutrel::CustomPass::FORWARD);
	}
	SlangCompilerService::SlangCompileResult result;
	Error error = compile_custom_material(source, initial_pass, result);
	if (error == OK) {
		render_config = parsed;
		_reflect(result.reflection);
		if (render_config.domain == yutrel::ShaderDomain::FORWARD) {
			shading_model_mask = yutrel::shading_model_bit(yutrel::SHADING_UNLIT);
		} else if (render_config.domain == yutrel::ShaderDomain::LIGHT_FUNCTION || render_config.domain == yutrel::ShaderDomain::SKY ||
				render_config.domain == yutrel::ShaderDomain::VOLUMETRIC_FOG || render_config.domain == yutrel::ShaderDomain::DECAL) {
			shading_model_mask = 0;
		}
		version = source.version;
		yutrel::ShaderRegistry::publish(get_rid(), source, result, initial_pass);
		last_error.clear();
	} else {
		last_error = result.diagnostics;
		ERR_PRINT(vformat("Yutrel material %s: %s", path, last_error));
	}
	result.dependency_paths.push_back(path);
	yutrel::ShaderRegistry::watch(get_rid(), result.dependency_paths);
	emit_changed();
}

void YutrelShader::_reload_material(bool p_source_changed) {
	if (p_source_changed && !source_path.is_empty() && FileAccess::exists(source_path)) {
		Error error;
		String source = FileAccess::get_file_as_string(source_path, &error);
		if (error == OK) {
			_compile(source, source_path);
			return;
		}
	}
	if (p_source_changed && get_path().get_extension().to_lower() == "slang") {
		reload_from_file();
	} else {
		_compile(code, source_path);
	}
}

void YutrelShader::reload_from_file() {
	Error error;
	const String load_path = get_path().is_empty() ? source_path : get_path();
	String source = FileAccess::get_file_as_string(load_path, &error);
	if (error == OK) {
		_compile(source, load_path);
	} else {
		last_error = "Could not read " + load_path;
		emit_changed();
	}
}

static Mutex g_builtin_shaders_mutex;
static HashMap<String, Ref<YutrelShader>> g_builtin_shaders;
static bool g_builtin_shaders_shutdown = false;

Ref<YutrelShader> YutrelShader::get_builtin_shader(const String &p_filename) {
	ERR_FAIL_COND_V(p_filename.is_empty(), Ref<YutrelShader>());
	MutexLock lock(g_builtin_shaders_mutex);
	if (g_builtin_shaders_shutdown) {
		return Ref<YutrelShader>();
	}
	if (Ref<YutrelShader> *cached = g_builtin_shaders.getptr(p_filename); cached && cached->is_valid()) {
		return *cached;
	}
	String builtin_code;
	String builtin_path;
	if (!yutrel::ShaderRegistry::load_builtin_material_source(p_filename.utf8().get_data(), builtin_code, builtin_path)) {
		ERR_PRINT(vformat("Yutrel: Failed to load built-in materials/%s shader.", p_filename));
		return Ref<YutrelShader>();
	}
	Ref<YutrelShader> created;
	created.instantiate();
	String display_name = p_filename.get_basename().to_pascal_case();
	if (p_filename == "standard_pbr.slang") {
		display_name = "StandardPBR";
	}
	created->set_name(display_name);
	created->_compile(builtin_code, builtin_path);
	ERR_FAIL_COND_V_MSG(created->get_version() == 0, Ref<YutrelShader>(), vformat("Yutrel: Failed to compile built-in %s shader.", p_filename));
	g_builtin_shaders.insert(p_filename, created);
	if (p_filename == "standard_pbr.slang") {
		yutrel::ShaderRegistry::set_standard_shader_rid(created->get_rid());
	}
	return created;
}

Ref<YutrelShader> YutrelShader::get_standard_shader() {
	return get_builtin_shader("standard_pbr.slang");
}

RID YutrelShader::get_standard_shader_rid() {
	Ref<YutrelShader> std_shader = get_standard_shader();
	return std_shader.is_valid() ? std_shader->get_rid() : RID();
}

void YutrelShader::clear_builtin_shaders() {
	MutexLock lock(g_builtin_shaders_mutex);
	g_builtin_shaders_shutdown = true;
	yutrel::ShaderRegistry::set_standard_shader_rid(RID());
	g_builtin_shaders.clear();
}

YutrelShader::~YutrelShader() {
	yutrel::ShaderRegistry::erase(get_rid());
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
