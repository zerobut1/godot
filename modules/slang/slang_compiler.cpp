/**************************************************************************/
/*  slang_compiler.cpp                                                    */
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

#include "slang_compiler.h"

#include "thirdparty/spirv-reflect/spirv_reflect.h"

#include "core/crypto/crypto_core.h"
#include "core/error/error_macros.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/memory.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "core/string/ustring.h"
#include "core/templates/local_vector.h"
#include "core/templates/safe_refcount.h"
#include "core/variant/variant.h"

#include <slang-com-ptr.h>
#include <slang.h>
#include <spirv-tools/optimizer.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <vector>

#ifndef SLANG_SOURCE_REVISION
#define SLANG_SOURCE_REVISION "unknown"
#endif

namespace {

constexpr char DISK_CACHE_MAGIC[8] = { 'Y', 'S', 'P', 'V', 'C', 'A', 'C', 'H' };
constexpr uint32_t DISK_CACHE_FORMAT_VERSION = 6;
constexpr uint32_t SPIRV_MAGIC_WORD = 0x07230203u;

struct TrackedDependency {
	String path;
	bool is_virtual = false;
	uint8_t sha256[32] = {};
};

bool sha256_bytes(const void *p_data, size_t p_size, uint8_t r_hash[32]) {
	CryptoCore::SHA256Context ctx;
	if (ctx.start() != OK) {
		return false;
	}
	if (p_size > 0 && ctx.update(static_cast<const uint8_t *>(p_data), p_size) != OK) {
		return false;
	}
	return ctx.finish(r_hash) == OK;
}

bool sha256_string(const String &p_text, uint8_t r_hash[32]) {
	const CharString utf8 = p_text.utf8();
	return sha256_bytes(utf8.get_data(), size_t(utf8.length()), r_hash);
}

bool sha256_disk_file(const String &p_path, uint8_t r_hash[32]) {
	Error err = OK;
	const Vector<uint8_t> bytes = FileAccess::get_file_as_bytes(p_path, &err);
	if (err != OK) {
		return false;
	}
	return sha256_bytes(bytes.ptr(), size_t(bytes.size()), r_hash);
}

void hash_u8(CryptoCore::SHA256Context &p_ctx, uint8_t p_val) {
	p_ctx.update(&p_val, 1);
}

void hash_u32(CryptoCore::SHA256Context &p_ctx, uint32_t p_val) {
	uint8_t le[4] = {
		uint8_t(p_val & 0xFFu),
		uint8_t((p_val >> 8) & 0xFFu),
		uint8_t((p_val >> 16) & 0xFFu),
		uint8_t((p_val >> 24) & 0xFFu),
	};
	p_ctx.update(le, sizeof(le));
}

void hash_string(CryptoCore::SHA256Context &p_ctx, const String &p_str) {
	const CharString utf8 = p_str.utf8();
	hash_u32(p_ctx, uint32_t(utf8.length()));
	if (utf8.length() > 0) {
		p_ctx.update(reinterpret_cast<const uint8_t *>(utf8.get_data()), size_t(utf8.length()));
	}
}

void append_tracked_dependency(Vector<TrackedDependency> &r_deps, const String &p_path, bool p_is_virtual, const uint8_t p_sha256[32]) {
	for (const TrackedDependency &existing : r_deps) {
		if (existing.path == p_path && existing.is_virtual == p_is_virtual) {
			return;
		}
	}
	TrackedDependency dep;
	dep.path = p_path;
	dep.is_virtual = p_is_virtual;
	memcpy(dep.sha256, p_sha256, 32);
	r_deps.push_back(dep);
}

class OverlaySlangFileSystem final : public ISlangFileSystemExt {
	HashMap<String, String> files;
	const Vector<String> &search_paths;
	Vector<String> &dependencies;
	Vector<TrackedDependency> &tracked_deps;
	bool overlay;

	String resolve(const char *p_path) const {
		const String path = String::utf8(p_path).simplify_path();
		if (files.has(path) || !overlay) {
			return path;
		}
		// Slang can ask for either the import spelling or the path combined with a search root.
		for (const String &root : search_paths) {
			const String candidate = path.is_absolute_path() ? path.trim_prefix(root.path_join("")) : root.path_join(path).simplify_path();
			if (files.has(candidate)) {
				return candidate;
			}
		}
		if (!path.is_absolute_path()) {
			for (const String &root : search_paths) {
				const String candidate = root.path_join(path).simplify_path();
				if (FileAccess::exists(candidate)) {
					return candidate;
				}
			}
		}
		return path;
	}

	bool contains(const String &p_path) const {
		return files.has(p_path) || (overlay && FileAccess::exists(p_path));
	}

	SafeNumeric<uint32_t> ref_count{ 1 };

	static SlangResult get_path_blob(const String &p_path, ISlangBlob **r_blob) {
		const CharString path = p_path.utf8();
		*r_blob = slang_createBlob(path.get_data(), path.length() + 1);
		return *r_blob ? SLANG_OK : SLANG_E_OUT_OF_MEMORY;
	}

public:
	OverlaySlangFileSystem(const SlangCompilerService::SlangCompileRequest &p_request, Vector<String> &r_dependencies, Vector<TrackedDependency> &r_tracked_deps) :
			search_paths(p_request.search_paths), dependencies(r_dependencies), tracked_deps(r_tracked_deps), overlay(p_request.virtual_files_overlay) {
		for (const auto &file : *p_request.virtual_files) {
			files.insert(file.key.simplify_path(), file.value);
		}
	}

	void *SLANG_MCALL castAs(const SlangUUID &p_uuid) override {
		static constexpr SlangUUID interfaces[] = {
			ISlangUnknown::getTypeGuid(),
			ISlangCastable::getTypeGuid(),
			ISlangFileSystem::getTypeGuid(),
			ISlangFileSystemExt::getTypeGuid(),
		};
		for (const SlangUUID &uuid : interfaces) {
			if (memcmp(&p_uuid, &uuid, sizeof(uuid)) == 0) {
				return static_cast<ISlangFileSystemExt *>(this);
			}
		}
		return nullptr;
	}

	SlangResult SLANG_MCALL queryInterface(const SlangUUID &p_uuid, void **r_object) override {
		*r_object = castAs(p_uuid);
		if (!*r_object) {
			return SLANG_E_NO_INTERFACE;
		}
		addRef();
		return SLANG_OK;
	}

	uint32_t SLANG_MCALL addRef() override { return ref_count.increment(); }

	uint32_t SLANG_MCALL release() override {
		const uint32_t remaining = ref_count.decrement();
		if (remaining == 0) {
			memdelete(this);
		}
		return remaining;
	}

	SlangResult SLANG_MCALL loadFile(const char *p_path, ISlangBlob **r_blob) override {
		*r_blob = nullptr;
		const String path = resolve(p_path);
		const String *source = files.getptr(path);
		bool loaded_from_virtual = source != nullptr;
		String disk_source;
		uint8_t dep_hash[32] = {};
		bool has_dep_hash = false;
		if (!source && overlay && FileAccess::exists(path)) {
			Error error;
			disk_source = FileAccess::get_file_as_string(path, &error);
			if (error == OK) {
				source = &disk_source;
				if (!dependencies.has(path)) {
					dependencies.push_back(path);
				}
				has_dep_hash = sha256_disk_file(path, dep_hash);
			}
		}
		if (!source) {
			return SLANG_E_NOT_FOUND;
		}
		const CharString utf8 = source->utf8();
		if (loaded_from_virtual) {
			has_dep_hash = sha256_bytes(utf8.get_data(), size_t(utf8.length()), dep_hash);
		}
		if (has_dep_hash) {
			append_tracked_dependency(tracked_deps, path, loaded_from_virtual, dep_hash);
		}
		// Slang's blob factory requires at least one byte, even for an empty source file.
		*r_blob = slang_createBlob(utf8.get_data(), MAX(1, utf8.length()));
		return *r_blob ? SLANG_OK : SLANG_E_OUT_OF_MEMORY;
	}

	SlangResult SLANG_MCALL getFileUniqueIdentity(const char *p_path, ISlangBlob **r_blob) override {
		const String path = resolve(p_path);
		return contains(path) ? get_path_blob(path, r_blob) : SLANG_E_NOT_FOUND;
	}

	SlangResult SLANG_MCALL calcCombinedPath(SlangPathType p_from_type, const char *p_from, const char *p_path, ISlangBlob **r_blob) override {
		const String from = String::utf8(p_from);
		const String directory = p_from_type == SLANG_PATH_TYPE_FILE ? from.get_base_dir() : from;
		const String path = String::utf8(p_path);
		return get_path_blob((path.is_absolute_path() ? path : directory.path_join(path)).simplify_path(), r_blob);
	}

	SlangResult SLANG_MCALL getPathType(const char *p_path, SlangPathType *r_type) override {
		if (!contains(resolve(p_path))) {
			return SLANG_E_NOT_FOUND;
		}
		*r_type = SLANG_PATH_TYPE_FILE;
		return SLANG_OK;
	}

	SlangResult SLANG_MCALL getPath(PathKind p_kind, const char *p_path, ISlangBlob **r_blob) override {
		if (p_kind == PathKind::OperatingSystem) {
			return SLANG_E_NOT_IMPLEMENTED;
		}
		return get_path_blob(resolve(p_path), r_blob);
	}

	void SLANG_MCALL clearCache() override {}
	SlangResult SLANG_MCALL enumeratePathContents(const char *, FileSystemContentsCallBack, void *) override { return SLANG_E_NOT_IMPLEMENTED; }
	OSPathKind SLANG_MCALL getOSPathKind() override { return OSPathKind::None; }
};

bool from_slang_stage(SlangStage p_stage, SlangCompilerService::ShaderStage &r_stage) {
	using Stage = SlangCompilerService::ShaderStage;
	switch (p_stage) {
		case SLANG_STAGE_VERTEX:
			r_stage = Stage::VERTEX;
			break;
		case SLANG_STAGE_HULL:
			r_stage = Stage::TESSELLATION_CONTROL;
			break;
		case SLANG_STAGE_DOMAIN:
			r_stage = Stage::TESSELLATION_EVALUATION;
			break;
		case SLANG_STAGE_GEOMETRY:
			r_stage = Stage::GEOMETRY;
			break;
		case SLANG_STAGE_FRAGMENT:
			r_stage = Stage::FRAGMENT;
			break;
		case SLANG_STAGE_COMPUTE:
			r_stage = Stage::COMPUTE;
			break;
		case SLANG_STAGE_RAY_GENERATION:
			r_stage = Stage::RAY_GENERATION;
			break;
		case SLANG_STAGE_INTERSECTION:
			r_stage = Stage::INTERSECTION;
			break;
		case SLANG_STAGE_ANY_HIT:
			r_stage = Stage::ANY_HIT;
			break;
		case SLANG_STAGE_CLOSEST_HIT:
			r_stage = Stage::CLOSEST_HIT;
			break;
		case SLANG_STAGE_MISS:
			r_stage = Stage::MISS;
			break;
		case SLANG_STAGE_CALLABLE:
			r_stage = Stage::CALLABLE;
			break;
		case SLANG_STAGE_MESH:
			r_stage = Stage::MESH;
			break;
		case SLANG_STAGE_AMPLIFICATION:
			r_stage = Stage::AMPLIFICATION;
			break;
		default:
			return false;
	}
	return true;
}

void append_diagnostics(slang::IBlob *p_diagnostics, String &r_diagnostics) {
	if (p_diagnostics == nullptr || p_diagnostics->getBufferPointer() == nullptr || p_diagnostics->getBufferSize() == 0) {
		return;
	}

	const char *text = static_cast<const char *>(p_diagnostics->getBufferPointer());
	int64_t length = static_cast<int64_t>(p_diagnostics->getBufferSize());
	if (length > 0 && text[length - 1] == '\0') {
		--length;
	}
	if (length == 0) {
		return;
	}

	if (!r_diagnostics.is_empty() && !r_diagnostics.ends_with("\n")) {
		r_diagnostics += "\n";
	}
	r_diagnostics += String::utf8(text, length);
}

bool reflect_material(slang::ProgramLayout *p_layout, const String &p_name, SlangCompilerService::SlangCompileResult &r_result) {
	using Reflection = SlangCompilerService::SlangMaterialReflection;
	using Category = slang::ParameterCategory;
	using Type = slang::TypeReflection;
	auto &out = r_result.reflection;
	for (unsigned i = 0; i < p_layout->getParameterCount(); i++) {
		auto *param = p_layout->getParameterByIndex(i);
		auto *param_type = param->getTypeLayout();
		if (String::utf8(param->getName()) != p_name ||
				param_type->getKind() != Type::Kind::Resource ||
				param_type->getResourceShape() != SLANG_STRUCTURED_BUFFER) {
			continue;
		}
		auto *element = param_type->getElementTypeLayout();
		if (!element || element->getFieldCount() == 0) {
			return true; // Empty MaterialParams struct needs no parameter buffer.
		}
		out.ubo_set = param->getOffset(Category::SubElementRegisterSpace);
		out.ubo_binding = param->getOffset(Category::DescriptorTableSlot);
		const size_t elem_size = element->getSize(SLANG_PARAMETER_CATEGORY_UNIFORM);
		const size_t elem_stride = element->getStride(SLANG_PARAMETER_CATEGORY_UNIFORM);
		out.ubo_size = uint32_t(MAX(elem_size, elem_stride));
		out.has_ubo = out.ubo_size > 0;
		for (unsigned j = 0; j < element->getFieldCount(); j++) {
			auto *field = element->getFieldByIndex(j);
			auto *type = field->getTypeLayout();
			const String name = String::utf8(field->getName());
			const uint32_t field_offset = uint32_t(field->getOffset(Category::Uniform));
			if (type->getKind() == Type::Kind::Struct && type->getName()) {
				const String struct_name = String::utf8(type->getName());
				if (struct_name == "Tex2D") {
					out.textures.push_back({ name, out.ubo_set, field_offset, Reflection::TEX_2D });
					continue;
				}
				if (struct_name == "Tex2DArray") {
					out.textures.push_back({ name, out.ubo_set, field_offset, Reflection::TEX_2D_ARRAY });
					continue;
				}
				if (struct_name == "Tex3D") {
					out.textures.push_back({ name, out.ubo_set, field_offset, Reflection::TEX_3D });
					continue;
				}
			}
			Reflection::FieldKind kind;
			if (type->getKind() == Type::Kind::Vector && type->getScalarType() == Type::Float32 && type->getElementCount() >= 2 && type->getElementCount() <= 4) {
				kind = Reflection::FieldKind(Reflection::VEC2 + type->getElementCount() - 2);
			} else if (type->getKind() == Type::Kind::Scalar && type->getScalarType() == Type::Float32) {
				kind = Reflection::FLOAT;
			} else if (type->getKind() == Type::Kind::Scalar && type->getScalarType() == Type::Int32) {
				kind = Reflection::INT;
			} else if (type->getKind() == Type::Kind::Scalar && type->getScalarType() == Type::UInt32) {
				kind = Reflection::UINT;
			} else if (type->getKind() == Type::Kind::Scalar && type->getScalarType() == Type::Bool) {
				kind = Reflection::BOOL;
			} else {
				r_result.diagnostics += "Unsupported material field: " + name;
				return false;
			}
			out.fields.push_back({ name, kind, field_offset, uint32_t(type->getSize(SLANG_PARAMETER_CATEGORY_UNIFORM)) });
		}
		return true;
	}
	r_result.diagnostics += "Missing StructuredBuffer: " + p_name;
	return false;
}

String reflect_function_return_type(slang::ISession *p_session, slang::ProgramLayout *p_layout, const String &p_name) {
	const CharString name_utf8 = p_name.utf8();
	auto extract = [](slang::FunctionReflection *p_func) -> String {
		if (!p_func || p_func->isOverloaded()) {
			return String();
		}
		if (slang::TypeReflection *ret = p_func->getReturnType()) {
			if (const char *type_name = ret->getName()) {
				return String::utf8(type_name);
			}
		}
		return String();
	};
	if (slang::FunctionReflection *func = p_layout->findFunctionByName(name_utf8.get_data())) {
		if (func->isOverloaded()) {
			return String();
		}
		const String ret = extract(func);
		if (!ret.is_empty()) {
			return ret;
		}
	}
	String found;
	for (SlangInt m = 0; m < p_session->getLoadedModuleCount(); ++m) {
		slang::IModule *loaded = p_session->getLoadedModule(m);
		slang::DeclReflection *root = loaded ? loaded->getModuleReflection() : nullptr;
		if (!root) {
			continue;
		}
		for (unsigned i = 0; i < root->getChildrenCount(); ++i) {
			slang::DeclReflection *child = root->getChild(i);
			if (!child || child->getKind() != slang::DeclReflection::Kind::Func) {
				continue;
			}
			const char *decl_name = child->getName();
			if (!decl_name || String::utf8(decl_name) != p_name) {
				continue;
			}
			const String ret = extract(child->asFunction());
			if (ret.is_empty()) {
				return String();
			}
			if (!found.is_empty() && found != ret) {
				return String();
			}
			found = ret;
		}
	}
	return found;
}

Mutex slang_service_mutex;
String slang_disk_cache_dir;
std::atomic<uint64_t> slang_disk_cache_hits{ 0 };
std::atomic<uint64_t> slang_disk_cache_tmp_seq{ 0 };

bool is_spirv_opt_disabled() {
	static const bool disabled = OS::get_singleton() && OS::get_singleton()->get_environment("YUTREL_DISABLE_SPIRV_OPT") == "1";
	return disabled;
}

bool is_spirv_cache_disabled() {
	static const bool disabled = OS::get_singleton() && OS::get_singleton()->get_environment("YUTREL_DISABLE_SPIRV_CACHE") == "1";
	return disabled;
}

const String *find_virtual_file(const HashMap<String, String> *p_virtual_files, const String &p_simplified_path) {
	if (!p_virtual_files) {
		return nullptr;
	}
	if (const String *direct = p_virtual_files->getptr(p_simplified_path)) {
		return direct;
	}
	for (const KeyValue<String, String> &kv : *p_virtual_files) {
		if (kv.key.simplify_path() == p_simplified_path) {
			return &kv.value;
		}
	}
	return nullptr;
}

String build_toolchain_fingerprint(slang::IGlobalSession *p_global_session) {
	const char *build_tag = p_global_session ? p_global_session->getBuildTagString() : nullptr;
	return vformat(
			"v%d|rev=%s|tag=%s|profile=spirv_1_6|spv=vulkan1.4:perf_pi+compact",
			int(DISK_CACHE_FORMAT_VERSION),
			String::utf8(SLANG_SOURCE_REVISION),
			build_tag ? String::utf8(build_tag) : String("unknown"));
}

String compute_request_cache_key(const SlangCompilerService::SlangCompileRequest &p_request, bool p_effective_optimize, const String &p_toolchain_fingerprint) {
	CryptoCore::SHA256Context ctx;
	if (ctx.start() != OK) {
		return String();
	}
	hash_string(ctx, p_toolchain_fingerprint);
	const String norm_module = p_request.module_path.simplify_path();
	hash_string(ctx, norm_module);
	hash_u32(ctx, uint32_t(p_request.search_paths.size()));
	for (const String &sp : p_request.search_paths) {
		hash_string(ctx, sp.simplify_path());
	}
	hash_u32(ctx, uint32_t(p_request.entry_points.size()));
	for (const String &ep : p_request.entry_points) {
		hash_string(ctx, ep);
	}
	hash_u8(ctx, p_request.debug_info ? 1 : 0);
	hash_u8(ctx, p_effective_optimize ? 1 : 0);
	hash_u8(ctx, p_request.virtual_files != nullptr ? 1 : 0);
	hash_u8(ctx, p_request.virtual_files_overlay ? 1 : 0);
	hash_string(ctx, p_request.reflect_parameter_block);
	hash_string(ctx, p_request.reflect_function);

	if (p_request.virtual_files != nullptr) {
		if (p_request.virtual_files_overlay) {
			// Overlay callers (e.g. custom materials) share a fixed synthetic module_path; hash all virtual files in sorted order so distinct shaders never collide.
			std::vector<String> keys;
			keys.reserve(p_request.virtual_files->size());
			for (const KeyValue<String, String> &kv : *p_request.virtual_files) {
				keys.push_back(kv.key);
			}
			std::sort(keys.begin(), keys.end());
			hash_u32(ctx, uint32_t(keys.size()));
			for (const String &k : keys) {
				hash_string(ctx, k.simplify_path());
				const String *v = p_request.virtual_files->getptr(k);
				if (v) {
					hash_string(ctx, *v);
				}
			}
		} else if (const String *primary = find_virtual_file(p_request.virtual_files, norm_module)) {
			hash_string(ctx, *primary);
		}
	}

	uint8_t digest[32] = {};
	if (ctx.finish(digest) != OK) {
		return String();
	}
	return String::hex_encode_buffer(digest, sizeof(digest));
}

struct ByteWriter {
	Vector<uint8_t> data;

	void write_bytes(const void *p_src, size_t p_len) {
		if (p_len == 0) {
			return;
		}
		const int64_t pos = data.size();
		data.resize(pos + int64_t(p_len));
		memcpy(data.ptrw() + pos, p_src, p_len);
	}

	void write_u8(uint8_t p_val) { write_bytes(&p_val, 1); }

	void write_u32(uint32_t p_val) {
		uint8_t le[4] = {
			uint8_t(p_val & 0xFFu),
			uint8_t((p_val >> 8) & 0xFFu),
			uint8_t((p_val >> 16) & 0xFFu),
			uint8_t((p_val >> 24) & 0xFFu),
		};
		write_bytes(le, sizeof(le));
	}

	void write_string(const String &p_str) {
		const CharString utf8 = p_str.utf8();
		write_u32(uint32_t(utf8.length()));
		if (utf8.length() > 0) {
			write_bytes(utf8.get_data(), size_t(utf8.length()));
		}
	}
};

struct ByteReader {
	const uint8_t *ptr = nullptr;
	size_t size = 0;
	size_t pos = 0;

	bool read_bytes(void *r_dst, size_t p_len) {
		if (p_len > size - pos) {
			return false;
		}
		if (p_len > 0) {
			memcpy(r_dst, ptr + pos, p_len);
			pos += p_len;
		}
		return true;
	}

	bool read_u8(uint8_t &r_val) { return read_bytes(&r_val, 1); }

	bool read_u32(uint32_t &r_val) {
		uint8_t le[4];
		if (!read_bytes(le, sizeof(le))) {
			return false;
		}
		r_val = uint32_t(le[0]) | (uint32_t(le[1]) << 8) | (uint32_t(le[2]) << 16) | (uint32_t(le[3]) << 24);
		return true;
	}

	bool read_string(String &r_str) {
		uint32_t len = 0;
		if (!read_u32(len) || len > size - pos) {
			return false;
		}
		if (len == 0) {
			r_str = String();
			return true;
		}
		r_str = String::utf8(reinterpret_cast<const char *>(ptr + pos), int(len));
		pos += len;
		return true;
	}
};

void remove_cache_file(const String &p_dir, const String &p_filename) {
	Ref<DirAccess> da = DirAccess::open(p_dir);
	if (da.is_valid()) {
		da->remove(p_filename);
	}
}

bool try_load_disk_cache(
		const String &p_cache_dir,
		const String &p_cache_key,
		const String &p_toolchain_fingerprint,
		const SlangCompilerService::SlangCompileRequest &p_request,
		SlangCompilerService::SlangCompileResult &r_result) {
	if (p_cache_dir.is_empty() || p_cache_key.is_empty()) {
		return false;
	}
	const String filename = p_cache_key + ".yspv";
	const String full_path = p_cache_dir.path_join(filename);
	if (!FileAccess::exists(full_path)) {
		return false;
	}

	Error err = OK;
	const Vector<uint8_t> bytes = FileAccess::get_file_as_bytes(full_path, &err);
	constexpr size_t HEADER_SIZE = 8 + 4 + 4 + 32;
	if (err != OK || size_t(bytes.size()) < HEADER_SIZE) {
		remove_cache_file(p_cache_dir, filename);
		return false;
	}

	ByteReader header{ bytes.ptr(), size_t(bytes.size()), 0 };
	char magic[8] = {};
	uint32_t version = 0;
	uint32_t payload_size = 0;
	uint8_t expected_sha256[32] = {};
	if (!header.read_bytes(magic, 8) || memcmp(magic, DISK_CACHE_MAGIC, 8) != 0 ||
			!header.read_u32(version) || version != DISK_CACHE_FORMAT_VERSION ||
			!header.read_u32(payload_size) || payload_size != size_t(bytes.size()) - HEADER_SIZE ||
			!header.read_bytes(expected_sha256, 32)) {
		remove_cache_file(p_cache_dir, filename);
		return false;
	}

	uint8_t actual_sha256[32] = {};
	if (!sha256_bytes(bytes.ptr() + HEADER_SIZE, payload_size, actual_sha256) || memcmp(actual_sha256, expected_sha256, 32) != 0) {
		remove_cache_file(p_cache_dir, filename);
		return false;
	}

	ByteReader reader{ bytes.ptr() + HEADER_SIZE, payload_size, 0 };
	String cached_fingerprint;
	if (!reader.read_string(cached_fingerprint) || cached_fingerprint != p_toolchain_fingerprint) {
		remove_cache_file(p_cache_dir, filename);
		return false;
	}

	uint32_t dep_count = 0;
	if (!reader.read_u32(dep_count) || dep_count == 0 || dep_count > 4096) {
		remove_cache_file(p_cache_dir, filename);
		return false;
	}
	for (uint32_t i = 0; i < dep_count; ++i) {
		uint8_t is_virtual = 0;
		String dep_path;
		uint8_t dep_sha256[32] = {};
		if (!reader.read_u8(is_virtual) || !reader.read_string(dep_path) || !reader.read_bytes(dep_sha256, 32)) {
			remove_cache_file(p_cache_dir, filename);
			return false;
		}
		uint8_t cur_sha256[32] = {};
		if (is_virtual != 0) {
			const String *vsrc = find_virtual_file(p_request.virtual_files, dep_path);
			if (!vsrc || !sha256_string(*vsrc, cur_sha256) || memcmp(cur_sha256, dep_sha256, 32) != 0) {
				return false;
			}
		} else {
			// If virtual files now shadow a formerly disk-resolved dependency, treat as a cache miss.
			if (p_request.virtual_files != nullptr) {
				if (!p_request.virtual_files_overlay || find_virtual_file(p_request.virtual_files, dep_path) != nullptr) {
					return false;
				}
			}
			if (!sha256_disk_file(dep_path, cur_sha256) || memcmp(cur_sha256, dep_sha256, 32) != 0) {
				return false;
			}
		}
	}

	SlangCompilerService::SlangCompileResult parsed;
	uint32_t result_dep_count = 0;
	if (!reader.read_u32(result_dep_count) || result_dep_count > 4096) {
		remove_cache_file(p_cache_dir, filename);
		return false;
	}
	for (uint32_t i = 0; i < result_dep_count; ++i) {
		String path;
		if (!reader.read_string(path)) {
			remove_cache_file(p_cache_dir, filename);
			return false;
		}
		parsed.dependency_paths.push_back(path);
	}

	uint32_t ep_count = 0;
	if (!reader.read_u32(ep_count) || ep_count == 0 || ep_count > 64) {
		remove_cache_file(p_cache_dir, filename);
		return false;
	}
	for (uint32_t i = 0; i < ep_count; ++i) {
		SlangCompilerService::SlangEntryPoint ep;
		uint32_t stage_u32 = 0;
		uint32_t spirv_size = 0;
		if (!reader.read_string(ep.name) || !reader.read_u32(stage_u32) ||
				stage_u32 > uint32_t(SlangCompilerService::ShaderStage::AMPLIFICATION) ||
				!reader.read_u32(spirv_size) || spirv_size < 20 || (spirv_size % 4) != 0 ||
				spirv_size > reader.size - reader.pos) {
			remove_cache_file(p_cache_dir, filename);
			return false;
		}
		ep.stage = SlangCompilerService::ShaderStage(stage_u32);
		if (ep.spirv.resize(spirv_size) != OK || !reader.read_bytes(ep.spirv.ptrw(), spirv_size)) {
			remove_cache_file(p_cache_dir, filename);
			return false;
		}
		uint32_t spv_magic = 0;
		memcpy(&spv_magic, ep.spirv.ptr(), sizeof(uint32_t));
		if (spv_magic != SPIRV_MAGIC_WORD) {
			remove_cache_file(p_cache_dir, filename);
			return false;
		}
		parsed.entry_points.push_back(ep);
	}

	uint8_t has_ubo = 0;
	if (!reader.read_u8(has_ubo) ||
			!reader.read_u32(parsed.reflection.ubo_set) ||
			!reader.read_u32(parsed.reflection.ubo_binding) ||
			!reader.read_u32(parsed.reflection.ubo_size) ||
			!reader.read_string(parsed.reflection.reflected_return_type)) {
		remove_cache_file(p_cache_dir, filename);
		return false;
	}
	parsed.reflection.has_ubo = has_ubo != 0;

	uint32_t field_count = 0;
	if (!reader.read_u32(field_count) || field_count > 4096) {
		remove_cache_file(p_cache_dir, filename);
		return false;
	}
	for (uint32_t i = 0; i < field_count; ++i) {
		SlangCompilerService::SlangMaterialReflection::ReflectedField field;
		uint32_t kind_u32 = 0;
		if (!reader.read_string(field.name) || !reader.read_u32(kind_u32) ||
				kind_u32 > uint32_t(SlangCompilerService::SlangMaterialReflection::BOOL) ||
				!reader.read_u32(field.offset) || !reader.read_u32(field.size)) {
			remove_cache_file(p_cache_dir, filename);
			return false;
		}
		field.kind = SlangCompilerService::SlangMaterialReflection::FieldKind(kind_u32);
		parsed.reflection.fields.push_back(field);
	}

	uint32_t tex_count = 0;
	if (!reader.read_u32(tex_count) || tex_count > 4096) {
		remove_cache_file(p_cache_dir, filename);
		return false;
	}
	for (uint32_t i = 0; i < tex_count; ++i) {
		SlangCompilerService::SlangMaterialReflection::ReflectedTexture tex;
		uint8_t kind_u8 = 0;
		if (!reader.read_string(tex.name) || !reader.read_u32(tex.set) || !reader.read_u32(tex.offset) || !reader.read_u8(kind_u8) ||
				kind_u8 > uint8_t(SlangCompilerService::SlangMaterialReflection::TEX_3D)) {
			remove_cache_file(p_cache_dir, filename);
			return false;
		}
		tex.kind = SlangCompilerService::SlangMaterialReflection::TextureKind(kind_u8);
		parsed.reflection.textures.push_back(tex);
	}

	uint32_t sampler_count = 0;
	if (!reader.read_u32(sampler_count) || sampler_count > 4096) {
		remove_cache_file(p_cache_dir, filename);
		return false;
	}
	for (uint32_t i = 0; i < sampler_count; ++i) {
		SlangCompilerService::SlangMaterialReflection::ReflectedSampler smp;
		if (!reader.read_string(smp.name) || !reader.read_u32(smp.set) || !reader.read_u32(smp.offset)) {
			remove_cache_file(p_cache_dir, filename);
			return false;
		}
		parsed.reflection.samplers.push_back(smp);
	}

	uint32_t active_set_count = 0;
	if (!reader.read_u32(active_set_count) || active_set_count > 256) {
		remove_cache_file(p_cache_dir, filename);
		return false;
	}
	for (uint32_t i = 0; i < active_set_count; ++i) {
		uint32_t set_id = 0;
		uint32_t binding_count = 0;
		if (!reader.read_u32(set_id) || !reader.read_u32(binding_count) || binding_count > 4096) {
			remove_cache_file(p_cache_dir, filename);
			return false;
		}
		Vector<uint32_t> bindings;
		for (uint32_t j = 0; j < binding_count; ++j) {
			uint32_t b = 0;
			if (!reader.read_u32(b)) {
				remove_cache_file(p_cache_dir, filename);
				return false;
			}
			bindings.push_back(b);
		}
		parsed.reflection.active_bindings.insert(set_id, bindings);
	}

	if (!reader.read_string(parsed.diagnostics) || reader.pos != reader.size) {
		remove_cache_file(p_cache_dir, filename);
		return false;
	}

	r_result = std::move(parsed);
	slang_disk_cache_hits.fetch_add(1, std::memory_order_relaxed);
	return true;
}

void save_disk_cache(
		const String &p_cache_dir,
		const String &p_cache_key,
		const String &p_toolchain_fingerprint,
		const Vector<TrackedDependency> &p_tracked_deps,
		const SlangCompilerService::SlangCompileResult &p_result) {
	if (p_cache_dir.is_empty() || p_cache_key.is_empty() || p_tracked_deps.is_empty() || p_result.entry_points.is_empty()) {
		return;
	}

	ByteWriter payload;
	payload.write_string(p_toolchain_fingerprint);
	payload.write_u32(uint32_t(p_tracked_deps.size()));
	for (const TrackedDependency &dep : p_tracked_deps) {
		payload.write_u8(dep.is_virtual ? 1 : 0);
		payload.write_string(dep.path);
		payload.write_bytes(dep.sha256, 32);
	}

	payload.write_u32(uint32_t(p_result.dependency_paths.size()));
	for (const String &path : p_result.dependency_paths) {
		payload.write_string(path);
	}

	payload.write_u32(uint32_t(p_result.entry_points.size()));
	for (const SlangCompilerService::SlangEntryPoint &ep : p_result.entry_points) {
		payload.write_string(ep.name);
		payload.write_u32(uint32_t(ep.stage));
		payload.write_u32(uint32_t(ep.spirv.size()));
		payload.write_bytes(ep.spirv.ptr(), size_t(ep.spirv.size()));
	}

	payload.write_u8(p_result.reflection.has_ubo ? 1 : 0);
	payload.write_u32(p_result.reflection.ubo_set);
	payload.write_u32(p_result.reflection.ubo_binding);
	payload.write_u32(p_result.reflection.ubo_size);
	payload.write_string(p_result.reflection.reflected_return_type);

	payload.write_u32(uint32_t(p_result.reflection.fields.size()));
	for (const auto &field : p_result.reflection.fields) {
		payload.write_string(field.name);
		payload.write_u32(uint32_t(field.kind));
		payload.write_u32(field.offset);
		payload.write_u32(field.size);
	}

	payload.write_u32(uint32_t(p_result.reflection.textures.size()));
	for (const auto &tex : p_result.reflection.textures) {
		payload.write_string(tex.name);
		payload.write_u32(tex.set);
		payload.write_u32(tex.offset);
		payload.write_u8(uint8_t(tex.kind));
	}

	payload.write_u32(uint32_t(p_result.reflection.samplers.size()));
	for (const auto &smp : p_result.reflection.samplers) {
		payload.write_string(smp.name);
		payload.write_u32(smp.set);
		payload.write_u32(smp.offset);
	}

	payload.write_u32(uint32_t(p_result.reflection.active_bindings.size()));
	for (const KeyValue<uint32_t, Vector<uint32_t>> &kv : p_result.reflection.active_bindings) {
		payload.write_u32(kv.key);
		payload.write_u32(uint32_t(kv.value.size()));
		for (uint32_t b : kv.value) {
			payload.write_u32(b);
		}
	}

	payload.write_string(p_result.diagnostics);

	uint8_t payload_sha256[32] = {};
	if (!sha256_bytes(payload.data.ptr(), size_t(payload.data.size()), payload_sha256)) {
		return;
	}

	ByteWriter file_bytes;
	file_bytes.write_bytes(DISK_CACHE_MAGIC, 8);
	file_bytes.write_u32(DISK_CACHE_FORMAT_VERSION);
	file_bytes.write_u32(uint32_t(payload.data.size()));
	file_bytes.write_bytes(payload_sha256, 32);
	file_bytes.write_bytes(payload.data.ptr(), size_t(payload.data.size()));

	Ref<DirAccess> da = DirAccess::open(p_cache_dir);
	if (da.is_null()) {
		if (DirAccess::make_dir_recursive_absolute(p_cache_dir) != OK) {
			return;
		}
		da = DirAccess::open(p_cache_dir);
		if (da.is_null()) {
			return;
		}
	}

	const uint64_t pid = OS::get_singleton() ? uint64_t(OS::get_singleton()->get_process_id()) : 0;
	const uint64_t seq = slang_disk_cache_tmp_seq.fetch_add(1, std::memory_order_relaxed);
	const String final_name = p_cache_key + ".yspv";
	const String tmp_name = vformat("%s.%d.%d.tmp", p_cache_key, int64_t(pid), int64_t(seq));
	const String tmp_path = p_cache_dir.path_join(tmp_name);

	{
		Ref<FileAccess> f = FileAccess::open(tmp_path, FileAccess::WRITE);
		if (f.is_null()) {
			return;
		}
		f->store_buffer(file_bytes.data.ptr(), file_bytes.data.size());
		if (f->get_error() != OK) {
			f.unref();
			da->remove(tmp_name);
			return;
		}
	}

	if (da->rename(tmp_name, final_name) != OK) {
		da->remove(tmp_name);
	}
}

bool optimize_spirv(const uint32_t *p_words, size_t p_word_count, std::vector<uint32_t> &r_optimized, String &r_diagnostics) {
	spvtools::Optimizer optimizer(SPV_ENV_VULKAN_1_4);
	optimizer.SetMessageConsumer([&r_diagnostics](spv_message_level_t p_level, const char *, const spv_position_t &, const char *p_message) {
		if (p_level <= SPV_MSG_WARNING && p_message && *p_message) {
			if (!r_diagnostics.is_empty() && !r_diagnostics.ends_with("\n")) {
				r_diagnostics += "\n";
			}
			r_diagnostics += String("spirv-opt: ") + String::utf8(p_message);
		}
	});
	// Preserve entry-point interface variables so RenderingDevice reflection stays ABI-compatible with fixed pass bindings.
	optimizer.RegisterPerformancePasses(true);
	optimizer.RegisterPass(spvtools::CreateCompactIdsPass());

	spvtools::OptimizerOptions options;
	// Match Slang's slang-glslang.cpp: intermediate passes on complex shaders can temporarily exceed the default ID bound before CompactIds runs.
	options.set_max_id_bound(0x3FFFFFFF);
	options.set_run_validator(false);
	return optimizer.Run(p_words, p_word_count, &r_optimized, options) && !r_optimized.empty();
}

} // namespace

slang::IGlobalSession *SlangCompilerService::global_session = nullptr;

Error SlangCompilerService::initialize() {
	MutexLock lock(slang_service_mutex);
	if (global_session != nullptr) {
		return OK;
	}

	const SlangResult result = slang_createGlobalSession(SLANG_API_VERSION, &global_session);
	if (SLANG_FAILED(result)) {
		global_session = nullptr;
		ERR_PRINT(vformat("Failed to create the Slang global session (result %d).", result));
		return ERR_CANT_CREATE;
	}

	const char *build_tag = global_session->getBuildTagString();
	print_verbose(vformat("Slang compiler initialized: %s", build_tag != nullptr ? build_tag : "unknown"));
	return OK;
}

void SlangCompilerService::set_disk_cache_dir(const String &p_dir) {
	MutexLock lock(slang_service_mutex);
	slang_disk_cache_dir = p_dir;
}

String SlangCompilerService::get_disk_cache_dir() {
	MutexLock lock(slang_service_mutex);
	return slang_disk_cache_dir;
}

uint64_t SlangCompilerService::get_disk_cache_hit_count() {
	return slang_disk_cache_hits.load(std::memory_order_relaxed);
}

Error SlangCompilerService::compile_slang_to_spirv(const SlangCompileRequest &p_request, SlangCompileResult &r_result) {
	MutexLock lock(slang_service_mutex);
	r_result = {};
	if (!global_session) {
		r_result.diagnostics = "The Slang global session is not initialized.";
		return ERR_UNCONFIGURED;
	}
	if (p_request.module_path.is_empty()) {
		r_result.diagnostics = "The Slang module path is empty.";
		return ERR_INVALID_PARAMETER;
	}

	const bool effective_optimize = p_request.optimize && !is_spirv_opt_disabled();
	const bool use_disk_cache = !slang_disk_cache_dir.is_empty() && !is_spirv_cache_disabled();
	String toolchain_fingerprint;
	String disk_cache_key;
	if (use_disk_cache) {
		toolchain_fingerprint = build_toolchain_fingerprint(global_session);
		disk_cache_key = compute_request_cache_key(p_request, effective_optimize, toolchain_fingerprint);
		if (try_load_disk_cache(slang_disk_cache_dir, disk_cache_key, toolchain_fingerprint, p_request, r_result)) {
			return OK;
		}
	}

	slang::TargetDesc target_desc = {};
	target_desc.format = SLANG_SPIRV;
	target_desc.profile = global_session->findProfile("spirv_1_6");
	target_desc.flags = SLANG_TARGET_FLAG_GENERATE_SPIRV_DIRECTLY;
	if (target_desc.profile == SLANG_PROFILE_UNKNOWN) {
		r_result.diagnostics = "Slang does not provide the spirv_1_6 target profile.";
		return ERR_UNAVAILABLE;
	}

	LocalVector<CharString> search_paths_utf8;
	LocalVector<const char *> search_paths;
	search_paths_utf8.reserve(p_request.search_paths.size());
	for (const String &path : p_request.search_paths) {
		search_paths_utf8.push_back(path.utf8());
		search_paths.push_back(search_paths_utf8[search_paths_utf8.size() - 1].get_data());
	}

	Vector<TrackedDependency> tracked_deps;
	Slang::ComPtr<ISlangFileSystem> file_system;
	if (p_request.virtual_files) {
		file_system.attach(memnew(OverlaySlangFileSystem(p_request, r_result.dependency_paths, tracked_deps)));
	}

	const slang::CompilerOptionEntry compiler_options[] = {
		{
			slang::CompilerOptionName::DebugInformation,
			{ slang::CompilerOptionValueKind::Int, int32_t(p_request.debug_info ? SLANG_DEBUG_INFO_LEVEL_STANDARD : SLANG_DEBUG_INFO_LEVEL_NONE) },
		},
		{
			// Slang's own IR optimizations always run; OptimizationLevel only controls downstream spirv-opt loading.
			// Disable downstream spirv-opt here and run our statically linked SPIRV-Tools-opt directly below.
			slang::CompilerOptionName::Optimization,
			{ slang::CompilerOptionValueKind::Int, int32_t(SLANG_OPTIMIZATION_LEVEL_NONE) },
		},
	};
	slang::SessionDesc session_desc = {};
	session_desc.targets = &target_desc;
	session_desc.targetCount = 1;
	session_desc.searchPaths = search_paths.ptr();
	session_desc.searchPathCount = search_paths.size();
	session_desc.fileSystem = file_system.get();
	session_desc.compilerOptionEntries = compiler_options;
	session_desc.compilerOptionEntryCount = sizeof(compiler_options) / sizeof(compiler_options[0]);

	Slang::ComPtr<slang::ISession> session;
	SlangResult result = global_session->createSession(session_desc, session.writeRef());
	if (SLANG_FAILED(result) || !session) {
		r_result.diagnostics = vformat("Failed to create the Slang compilation session (result %d).", result);
		return ERR_CANT_CREATE;
	}

	const CharString module_path = p_request.module_path.utf8();
	Slang::ComPtr<slang::IBlob> diagnostics;
	Slang::ComPtr<slang::IModule> module(session->loadModule(module_path.get_data(), diagnostics.writeRef()));
	append_diagnostics(diagnostics, r_result.diagnostics);
	if (!module) {
		return ERR_COMPILATION_FAILED;
	}

	for (SlangInt m = 0; m < session->getLoadedModuleCount(); ++m) {
		auto *dependency = session->getLoadedModule(m);
		for (SlangInt32 i = 0; i < dependency->getDependencyFileCount(); ++i) {
			if (const char *path = dependency->getDependencyFilePath(i)) {
				String simplified = String::utf8(path).simplify_path();
				if (!r_result.dependency_paths.has(simplified)) {
					r_result.dependency_paths.push_back(simplified);
				}
			}
		}
	}

	const SlangInt32 entry_point_count = p_request.entry_points.is_empty() ? module->getDefinedEntryPointCount() : p_request.entry_points.size();
	if (entry_point_count == 0) {
		r_result.diagnostics += "The Slang module has no entry points marked with [shader(...)].";
		return ERR_COMPILATION_FAILED;
	}

	LocalVector<Slang::ComPtr<slang::IEntryPoint>> entry_points;
	entry_points.resize(entry_point_count);
	LocalVector<slang::IComponentType *> components;
	components.push_back(module.get());
	for (SlangInt32 i = 0; i < entry_point_count; ++i) {
		auto &ep = entry_points[i];
		if (p_request.entry_points.is_empty()) {
			result = module->getDefinedEntryPoint(i, ep.writeRef());
			if (SLANG_FAILED(result) || !ep) {
				r_result.diagnostics += vformat("Failed to retrieve Slang entry point %d (result %d).", i, result);
				return ERR_COMPILATION_FAILED;
			}
		} else {
			const String &name = p_request.entry_points[i];
			result = module->findEntryPointByName(name.utf8().get_data(), ep.writeRef());
			if (SLANG_FAILED(result) || !ep) {
				r_result.diagnostics += vformat("Slang entry point '%s' was not found in %s.", name, p_request.module_path);
				return ERR_COMPILATION_FAILED;
			}
		}
		components.push_back(ep.get());
	}

	// Link the selected entry points in the same program so they share a binding layout.
	Slang::ComPtr<slang::IComponentType> composite_program;
	result = session->createCompositeComponentType(components.ptr(), components.size(), composite_program.writeRef(), diagnostics.writeRef());
	append_diagnostics(diagnostics, r_result.diagnostics);
	if (SLANG_FAILED(result) || !composite_program) {
		return ERR_COMPILATION_FAILED;
	}

	Slang::ComPtr<slang::IComponentType> linked_program;
	result = composite_program->link(linked_program.writeRef(), diagnostics.writeRef());
	append_diagnostics(diagnostics, r_result.diagnostics);
	if (SLANG_FAILED(result) || !linked_program) {
		return ERR_LINK_FAILED;
	}

	slang::ProgramLayout *layout = linked_program->getLayout(0, diagnostics.writeRef());
	append_diagnostics(diagnostics, r_result.diagnostics);
	if (!layout) {
		return ERR_COMPILATION_FAILED;
	}

	const bool reflect = !p_request.reflect_parameter_block.is_empty();
	if (reflect && !reflect_material(layout, p_request.reflect_parameter_block, r_result)) {
		return ERR_INVALID_DATA;
	}
	if (!p_request.reflect_function.is_empty()) {
		r_result.reflection.reflected_return_type = reflect_function_return_type(session.get(), layout, p_request.reflect_function);
	}
	Vector<SlangEntryPoint> compiled_entry_points;
	for (uint32_t i = 0; i < entry_points.size(); ++i) {
		slang::EntryPointReflection *reflection = layout->getEntryPointByIndex(i);
		SlangEntryPoint entry_point;
		if (!reflection || !from_slang_stage(reflection->getStage(), entry_point.stage)) {
			r_result.diagnostics += vformat("Unsupported stage for Slang entry point %d.", i);
			return ERR_UNAVAILABLE;
		}
		entry_point.name = String::utf8(reflection->getName());

		Slang::ComPtr<slang::IBlob> code;
		result = linked_program->getEntryPointCode(i, 0, code.writeRef(), diagnostics.writeRef());
		append_diagnostics(diagnostics, r_result.diagnostics);
		if (SLANG_FAILED(result) || !code || !code->getBufferPointer() || code->getBufferSize() == 0) {
			return ERR_COMPILATION_FAILED;
		}

		const void *final_spirv_ptr = code->getBufferPointer();
		size_t final_spirv_size = code->getBufferSize();
		std::vector<uint32_t> optimized_spirv;
		if (effective_optimize) {
			if (final_spirv_size % sizeof(uint32_t) != 0) {
				r_result.diagnostics += "Slang emitted SPIR-V with a non-word-aligned size.";
				return ERR_COMPILATION_FAILED;
			}
			if (!optimize_spirv(static_cast<const uint32_t *>(final_spirv_ptr), final_spirv_size / sizeof(uint32_t), optimized_spirv, r_result.diagnostics)) {
				if (!r_result.diagnostics.is_empty() && !r_result.diagnostics.ends_with("\n")) {
					r_result.diagnostics += "\n";
				}
				r_result.diagnostics += vformat("SPIRV-Tools optimization failed for entry point '%s'.", entry_point.name);
				return ERR_COMPILATION_FAILED;
			}
			final_spirv_ptr = optimized_spirv.data();
			final_spirv_size = optimized_spirv.size() * sizeof(uint32_t);
		}

		const Error resize_error = entry_point.spirv.resize(final_spirv_size);
		if (resize_error != OK) {
			r_result.diagnostics += "Failed to allocate memory for the compiled SPIR-V.";
			return resize_error;
		}
		memcpy(entry_point.spirv.ptrw(), final_spirv_ptr, final_spirv_size);
		if (reflect) {
			SpvReflectShaderModule module_info;
			if (spvReflectCreateShaderModule(final_spirv_size, final_spirv_ptr, &module_info) != SPV_REFLECT_RESULT_SUCCESS) {
				r_result.diagnostics += "Could not reflect the linked SPIR-V.";
				return ERR_INVALID_DATA;
			}
			for (uint32_t j = 0; j < module_info.descriptor_binding_count; j++) {
				const auto &binding = module_info.descriptor_bindings[j];
				auto &bindings = r_result.reflection.active_bindings[binding.set];
				if (!bindings.has(binding.binding)) {
					bindings.push_back(binding.binding);
				}
			}
			spvReflectDestroyShaderModule(&module_info);
		}
		compiled_entry_points.push_back(entry_point);
	}

	r_result.entry_points = std::move(compiled_entry_points);

	if (use_disk_cache && !disk_cache_key.is_empty()) {
		bool can_save_cache = true;
		if (!p_request.virtual_files) {
			Vector<String> disk_paths = r_result.dependency_paths;
			const String primary_path = p_request.module_path.simplify_path();
			if (!disk_paths.has(primary_path)) {
				disk_paths.push_back(primary_path);
			}
			for (const String &dep_path : disk_paths) {
				uint8_t dep_hash[32] = {};
				if (!sha256_disk_file(dep_path, dep_hash)) {
					can_save_cache = false;
					break;
				}
				append_tracked_dependency(tracked_deps, dep_path, false, dep_hash);
			}
		}
		if (can_save_cache) {
			save_disk_cache(slang_disk_cache_dir, disk_cache_key, toolchain_fingerprint, tracked_deps, r_result);
		}
	}

	return OK;
}

void SlangCompilerService::finalize() {
	MutexLock lock(slang_service_mutex);
	if (global_session == nullptr) {
		return;
	}

	global_session->release();
	global_session = nullptr;
	slang_shutdown();
}
