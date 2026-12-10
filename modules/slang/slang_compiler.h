/**************************************************************************/
/*  slang_compiler.h                                                      */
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
/* "Software"), to deal in the Software without restriction, including  */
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

#include "core/error/error_list.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/variant/variant.h"

namespace slang {
struct IGlobalSession;
}

class SlangCompilerService {
	static slang::IGlobalSession *global_session;

public:
	enum class ShaderStage {
		VERTEX,
		TESSELLATION_CONTROL,
		TESSELLATION_EVALUATION,
		GEOMETRY,
		FRAGMENT,
		COMPUTE,
		RAY_GENERATION,
		INTERSECTION,
		ANY_HIT,
		CLOSEST_HIT,
		MISS,
		CALLABLE,
		MESH,
		AMPLIFICATION,
	};

	struct SlangCompileRequest {
		String module_path;
		Vector<String> search_paths;
		Vector<String> entry_points;
		// Virtual-only by default. Overlay requests can also import files through FileAccess.
		const HashMap<String, String> *virtual_files = nullptr;
#if defined(DEV_ENABLED) || defined(DEBUG_ENABLED)
		bool debug_info = true;
#else
		bool debug_info = false;
#endif
		bool optimize = true;
		bool virtual_files_overlay = false;
		String reflect_parameter_block;
		String reflect_function;
	};

	struct SlangEntryPoint {
		String name;
		ShaderStage stage;
		PackedByteArray spirv;
	};

	struct SlangMaterialReflection {
		enum FieldKind { FLOAT,
			VEC2,
			VEC3,
			VEC4,
			INT,
			UINT,
			BOOL };
		struct ReflectedField {
			String name;
			FieldKind kind;
			uint32_t offset;
			uint32_t size;
		};
		enum TextureKind : uint8_t {
			TEX_2D = 0,
			TEX_2D_ARRAY = 1,
			TEX_3D = 2,
		};
		struct ReflectedTexture {
			String name;
			uint32_t set;
			uint32_t offset;
			TextureKind kind = TEX_2D;
		};
		using ReflectedSampler = ReflectedTexture;
		bool has_ubo = false;
		uint32_t ubo_set = 1;
		uint32_t ubo_binding = 0;
		uint32_t ubo_size = 0;
		String reflected_return_type;
		Vector<ReflectedField> fields;
		Vector<ReflectedTexture> textures;
		Vector<ReflectedSampler> samplers;
		HashMap<uint32_t, Vector<uint32_t>> active_bindings;
		bool uses(uint32_t p_set, uint32_t p_binding) const {
			const Vector<uint32_t> *bindings = active_bindings.getptr(p_set);
			return bindings && bindings->has(p_binding);
		}
	};

	struct SlangCompileResult {
		SlangMaterialReflection reflection;
		Vector<SlangEntryPoint> entry_points;
		Vector<String> dependency_paths;
		String diagnostics;
	};

	static Error initialize();
	static void finalize();
	static void set_disk_cache_dir(const String &p_dir);
	static String get_disk_cache_dir();
	static uint64_t get_disk_cache_hit_count();
	static Error compile_slang_to_spirv(const SlangCompileRequest &p_request, SlangCompileResult &r_result);

	static slang::IGlobalSession *get_global_session() { return global_session; }
};
