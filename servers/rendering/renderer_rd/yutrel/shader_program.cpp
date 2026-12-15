/**************************************************************************/
/*  shader_program.cpp                                                    */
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

#include "shader_program.h"

#include "core/config/engine.h"
#include "core/io/file_access.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "servers/rendering/renderer_rd/yutrel/shader_paths.h"
#include "servers/rendering/rendering_device.h"

#include "modules/modules_enabled.gen.h"

#include <filesystem>

#ifdef MODULE_SLANG_ENABLED
#include "servers/rendering/renderer_rd/shaders/yutrel/yutrel_embedded_shaders.gen.h"

#include "modules/slang/slang_compiler.h"
#endif

namespace yutrel {

#ifdef MODULE_SLANG_ENABLED
namespace {
uint64_t shader_file_mtime(const String &p_path) {
	std::error_code error;
	const auto stamp = std::filesystem::last_write_time(std::filesystem::path(p_path.utf16().get_data()), error);
	return error ? FileAccess::get_modified_time(p_path) : uint64_t(stamp.time_since_epoch().count());
}

struct CachedSpirv {
	Vector<RD::ShaderStageSPIRVData> stages;
	HashMap<String, uint64_t> dependency_mtimes;
};

struct SpirvCache {
	Mutex mutex;
	HashMap<String, CachedSpirv> entries;
};

SpirvCache &get_spirv_cache() {
	static SpirvCache cache;
	return cache;
}
} // namespace

static RD::ShaderStage to_rd_stage(SlangCompilerService::ShaderStage p_stage) {
	using Stage = SlangCompilerService::ShaderStage;
	switch (p_stage) {
		case Stage::VERTEX:
			return RD::SHADER_STAGE_VERTEX;
		case Stage::FRAGMENT:
			return RD::SHADER_STAGE_FRAGMENT;
		case Stage::TESSELLATION_CONTROL:
			return RD::SHADER_STAGE_TESSELATION_CONTROL;
		case Stage::TESSELLATION_EVALUATION:
			return RD::SHADER_STAGE_TESSELATION_EVALUATION;
		case Stage::COMPUTE:
			return RD::SHADER_STAGE_COMPUTE;
		case Stage::RAY_GENERATION:
			return RD::SHADER_STAGE_RAYGEN;
		case Stage::INTERSECTION:
			return RD::SHADER_STAGE_INTERSECTION;
		case Stage::ANY_HIT:
			return RD::SHADER_STAGE_ANY_HIT;
		case Stage::CLOSEST_HIT:
			return RD::SHADER_STAGE_CLOSEST_HIT;
		case Stage::MISS:
			return RD::SHADER_STAGE_MISS;
		default:
			return RD::SHADER_STAGE_MAX;
	}
}
#endif

bool ShaderProgram::_compile(bool p_from_disk) {
#ifdef MODULE_SLANG_ENABLED
	const bool debug_info = Engine::get_singleton()->is_generate_spirv_debug_info_enabled();
	const String entry_names = String(",").join(entry_points);
	const String cache_key = vformat("%d:%d:%s:%s", int(p_from_disk), int(debug_info), p_from_disk ? disk_path : module_path, entry_names);

	Vector<RD::ShaderStageSPIRVData> stages;
	HashMap<String, uint64_t> next_mtimes;
	bool cache_hit = false;
	{
		SpirvCache &cache = get_spirv_cache();
		MutexLock lock(cache.mutex);
		if (const CachedSpirv *cached = cache.entries.getptr(cache_key)) {
			cache_hit = true;
			if (p_from_disk) {
				for (const KeyValue<String, uint64_t> &dep : cached->dependency_mtimes) {
					if (shader_file_mtime(dep.key) != dep.value) {
						cache_hit = false;
						break;
					}
				}
			}
			if (cache_hit) {
				stages = cached->stages;
				if (p_from_disk) {
					for (const KeyValue<String, uint64_t> &dep : cached->dependency_mtimes) {
						next_mtimes.insert(dep.key, dep.value);
					}
				}
			}
		}
	}

	if (!cache_hit) {
		SlangCompilerService::SlangCompileRequest request;
		// The Vulkan shader container preserves SPIR-V debug info when this engine option is enabled.
		request.debug_info = debug_info;
		request.entry_points = entry_points;
		HashMap<String, String> embedded_files;
		if (p_from_disk) {
			request.module_path = disk_path;
#ifdef YUTREL_SHADER_SOURCE_DIR
			const String root = String::utf8(YUTREL_SHADER_SOURCE_DIR);
			request.search_paths.push_back(root);
			for (const char *subdir : YUTREL_SHADER_SUBDIRS) {
				request.search_paths.push_back(root.path_join(String::utf8(subdir)));
			}
			const String directory = disk_path.get_base_dir();
			if (!directory.is_empty() && !request.search_paths.has(directory)) {
				request.search_paths.push_back(directory);
			}
#endif
		} else {
			for (const YutrelEmbeddedShaders::File &file : YutrelEmbeddedShaders::files) {
				embedded_files.insert(String::utf8(file.path), String::utf8(reinterpret_cast<const char *>(file.source), file.size));
			}
			request.module_path = module_path;
			request.search_paths.push_back(".");
			for (const char *subdir : YUTREL_SHADER_SUBDIRS) {
				request.search_paths.push_back(String::utf8(subdir));
			}
			const String directory = module_path.get_base_dir();
			if (!directory.is_empty() && !request.search_paths.has(directory)) {
				request.search_paths.push_back(directory);
			}
			request.virtual_files = &embedded_files;
		}

		SlangCompilerService::SlangCompileResult result;
		const Error error = SlangCompilerService::compile_slang_to_spirv(request, result);
		if (error != OK) {
			if (p_from_disk) {
				for (const String &path : result.dependency_paths) {
					if (!observed_mtimes.has(path)) {
						observed_mtimes.insert(path, shader_file_mtime(path));
					}
				}
			}
			ERR_FAIL_V_MSG(false, vformat("Yutrel: failed to compile %s (error %d).\n%s", request.module_path, error, result.diagnostics));
		}

		for (const SlangCompilerService::SlangEntryPoint &entry_point : result.entry_points) {
			const RD::ShaderStage stage = to_rd_stage(entry_point.stage);
			ERR_FAIL_COND_V_MSG(stage == RD::SHADER_STAGE_MAX, false, vformat("Yutrel: %s has an unsupported shader stage for '%s'.", module_path, entry_point.name));
			stages.push_back({ stage, entry_point.spirv });
		}

		if (p_from_disk) {
			next_mtimes.insert(disk_path, shader_file_mtime(disk_path));
			for (const String &path : result.dependency_paths) {
				if (!next_mtimes.has(path)) {
					next_mtimes.insert(path, shader_file_mtime(path));
				}
			}
		}

		SpirvCache &cache = get_spirv_cache();
		MutexLock lock(cache.mutex);
		CachedSpirv &stored = cache.entries[cache_key];
		stored.stages = stages;
		stored.dependency_mtimes.clear();
		if (p_from_disk) {
			for (const KeyValue<String, uint64_t> &dep : next_mtimes) {
				stored.dependency_mtimes.insert(dep.key, dep.value);
			}
		}
	}

	RD *rd = RD::get_singleton();
	const String label = entry_points.is_empty() ? module_path : vformat("%s [%s]", module_path, entry_names);
	const RID new_shader = rd->shader_create_from_spirv(stages, label, push_descriptor_set);
	ERR_FAIL_COND_V_MSG(new_shader.is_null(), false, vformat("Yutrel: failed to create the shader for %s.", p_from_disk ? disk_path : module_path));
	rd->set_resource_name(new_shader, label);

	if (p_from_disk) {
		observed_mtimes = std::move(next_mtimes);
	}
	if (shader.is_valid()) {
		// RenderingDevice also frees pipelines that depend on the old shader.
		rd->free_rid(shader);
	}
	shader = new_shader;
	++version;
	return true;
#else
	ERR_FAIL_V_MSG(false, "Yutrel requires the Slang module to compile shaders.");
#endif
}

void ShaderProgram::load(const String &p_module_path, const Vector<String> &p_entry_points, int32_t p_push_descriptor_set) {
	ERR_FAIL_COND(p_module_path.is_empty());
	if (module_path == p_module_path && entry_points == p_entry_points && push_descriptor_set == p_push_descriptor_set) {
		return;
	}
	if (shader.is_valid()) {
		RD::get_singleton()->free_rid(shader);
		shader = RID();
	}
	observed_mtimes.clear();
	last_poll_msec = 0;
	module_path = p_module_path;
	entry_points = p_entry_points;
	push_descriptor_set = p_push_descriptor_set;
	bool from_disk = false;
#ifdef YUTREL_SHADER_SOURCE_DIR
	static const bool force_embedded = OS::get_singleton()->get_environment("YUTREL_FORCE_EMBEDDED_SHADERS") == "1";
	if (!force_embedded) {
		disk_path = String::utf8(YUTREL_SHADER_SOURCE_DIR).path_join(module_path).simplify_path();
		observed_mtimes.insert(disk_path, shader_file_mtime(disk_path));
		from_disk = FileAccess::exists(disk_path);
	}
#endif
	if (_compile(from_disk)) {
		print_verbose(vformat("Yutrel: loaded %s from %s.", module_path, from_disk ? disk_path : String("embedded sources")));
	}
}

void ShaderProgram::poll_hot_reload() {
	if (observed_mtimes.is_empty()) {
		return;
	}
	static const bool disabled = OS::get_singleton()->get_environment("YUTREL_DISABLE_HOT_RELOAD") == "1";
	if (disabled) {
		return;
	}
	static const uint64_t poll_interval_ms = []() -> uint64_t {
		const String env = OS::get_singleton()->get_environment("YUTREL_HOT_RELOAD_POLL_MS");
		return env.is_valid_int() ? uint64_t(MAX(int64_t(1), env.to_int())) : uint64_t(300);
	}();
	const uint64_t now = OS::get_singleton()->get_ticks_msec();
	if (now - last_poll_msec < poll_interval_ms) {
		return;
	}
	last_poll_msec = now;

	bool changed = false;
	for (KeyValue<String, uint64_t> &file : observed_mtimes) {
		const uint64_t mtime = shader_file_mtime(file.key);
		if (file.value != mtime) {
			file.value = mtime;
			changed = true;
		}
	}
	if (changed && _compile(true)) {
		print_line(vformat("Yutrel: hot-reloaded %s.", module_path));
	}
}

ShaderProgram::~ShaderProgram() {
	if (shader.is_valid()) {
		RD::get_singleton()->free_rid(shader);
	}
}

} // namespace yutrel
