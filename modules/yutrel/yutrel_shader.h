/**************************************************************************/
/*  yutrel_shader.h                                                       */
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

#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"

#include "modules/slang/slang_compiler.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_material_bridge.h"

class YutrelShader : public Resource {
	GDCLASS(YutrelShader, Resource);

public:
	using Reflection = SlangCompilerService::SlangMaterialReflection;
	using RenderConfig = RendererSceneRenderImplementation::YutrelShaderRenderConfig;
	struct ParamDef {
		PropertyInfo property;
		String group;
		Variant default_value;
		uint32_t offset = 0;
		uint32_t size = 0;
		bool srgb = false;
		bool is_normal = false;
		Reflection::TextureKind texture_kind = Reflection::TEX_2D;
	};

private:
	friend class ResourceFormatLoaderYutrelShader;
	String code;
	String source_path;
	void _compile(const String &p_code, const String &p_path);
	String last_error;
	uint64_t version = 0;
	uint32_t ubo_size = 0;
	uint32_t shading_model_mask = 0;
	RenderConfig render_config;
	Vector<ParamDef> parameters;

	static RenderConfig _parse_render_config(const String &p_code);
	void _reload_material(bool p_source_changed);
	void _reflect(const Reflection &p_reflection);

protected:
	static void _bind_methods();
	void _resource_path_changed() override;

public:
	void set_code(const String &p_code);
	String get_code() const { return code; }
	String get_last_error() const { return last_error; }
	RID get_rid() const override { return RID::from_uint64(get_instance_id()); }
	void reload_from_file() override;
	uint64_t get_version() const { return version; }
	uint32_t get_ubo_size() const { return ubo_size; }
	uint32_t get_shading_model_mask() const { return shading_model_mask; }
	const RenderConfig &get_render_config() const { return render_config; }
	const Vector<ParamDef> &get_parameters() const { return parameters; }
	static Ref<YutrelShader> get_builtin_shader(const String &p_filename);
	static Ref<YutrelShader> get_standard_shader();
	static RID get_standard_shader_rid();
	static void clear_standard_shader();
	~YutrelShader();
};

class ResourceFormatLoaderYutrelShader : public ResourceFormatLoader {
public:
	Ref<Resource> load(const String &p_path, const String &p_original_path, Error *r_error, bool p_use_sub_threads, float *r_progress, CacheMode p_cache_mode) override;
	void get_recognized_extensions(List<String> *p_extensions) const override { p_extensions->push_back("slang"); }
	bool handles_type(const String &p_type) const override { return p_type == "YutrelShader"; }
	String get_resource_type(const String &p_path) const override;
};

class ResourceFormatSaverYutrelShader : public ResourceFormatSaver {
public:
	bool recognize(const Ref<Resource> &p_resource) const override;
	void get_recognized_extensions(const Ref<Resource> &p_resource, List<String> *p_extensions) const override;
	Error save(const Ref<Resource> &p_resource, const String &p_path, uint32_t p_flags) override;
};
