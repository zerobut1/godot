/**************************************************************************/
/*  custom_material_compiler.h                                            */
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

#include "material_types.h"

#include "core/os/mutex.h"
#include "core/templates/hash_map.h"

#include "modules/slang/slang_compiler.h"

namespace yutrel {

struct ShaderSource {
	String code;
	String path;
	uint64_t version = 0;
	ShaderRenderConfig render_config;
};

class ShaderRegistry {
	static inline Mutex mutex;
	using CompileResult = SlangCompilerService::SlangCompileResult;
	struct Entry {
		ShaderSource source;
		HashMap<CustomPass, CompileResult> passes;
	};
	static inline HashMap<RID, Entry> sources;
	static inline HashMap<RID, HashMap<String, uint64_t>> watched;
	static inline RID standard_shader_rid;
	static inline RID (*standard_shader_provider)() = nullptr;

public:
	static void publish(RID p_id, const ShaderSource &p_source, const CompileResult &p_initial, CustomPass p_initial_pass = CustomPass::BASE);
	static Error compile_pass(RID p_id, const ShaderSource &p_source, CustomPass p_pass, CompileResult &r_result);
	static bool get(RID p_id, ShaderSource &r_source);
	static uint64_t get_version(RID p_id);
	static bool get_reflection(RID p_id, SlangCompilerService::SlangMaterialReflection &r_reflection, uint64_t &r_version);
	static void set_standard_shader_rid(RID p_id);
	static void set_standard_shader_provider(RID (*p_provider)());
	static RID get_standard_shader_rid();
	static bool load_builtin_material_source(const char *p_filename, String &r_code, String &r_path);
	static void erase(RID p_id);
	static void watch(RID p_id, const Vector<String> &p_paths, uint64_t p_version = 0);
	static void poll();
};

Error compile_custom_material(const ShaderSource &p_source, CustomPass p_pass, SlangCompilerService::SlangCompileResult &r_result);

} // namespace yutrel
