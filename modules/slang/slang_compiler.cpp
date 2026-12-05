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

#include "core/error/error_macros.h"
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

#include <cstring>
#include <vector>

namespace {

class OverlaySlangFileSystem final : public ISlangFileSystemExt {
	HashMap<String, String> files;
	const Vector<String> &search_paths;
	Vector<String> &dependencies;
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
	OverlaySlangFileSystem(const SlangCompilerService::SlangCompileRequest &p_request, Vector<String> &r_dependencies) :
			search_paths(p_request.search_paths), dependencies(r_dependencies), overlay(p_request.virtual_files_overlay) {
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
		String disk_source;
		if (!source && overlay && FileAccess::exists(path)) {
			Error error;
			disk_source = FileAccess::get_file_as_string(path, &error);
			if (error == OK) {
				source = &disk_source;
				if (!dependencies.has(path)) {
					dependencies.push_back(path);
				}
			}
		}
		if (!source) {
			return SLANG_E_NOT_FOUND;
		}
		const CharString utf8 = source->utf8();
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
		if (String::utf8(param->getName()) != p_name || param->getTypeLayout()->getKind() != Type::Kind::ParameterBlock) {
			continue;
		}
		auto *block = param->getTypeLayout();
		auto *element = block->getElementTypeLayout(); // Includes the container's descriptor offset.
		if (element->getFieldCount() == 0) {
			return true; // Empty structs have neither storage nor a descriptor set.
		}
		out.ubo_set = param->getOffset(Category::SubElementRegisterSpace);
		out.ubo_binding = block->getContainerVarLayout()->getOffset(Category::DescriptorTableSlot);
		out.ubo_size = element->getSize(SLANG_PARAMETER_CATEGORY_UNIFORM);
		out.has_ubo = out.ubo_size > 0;
		for (unsigned j = 0; j < element->getFieldCount(); j++) {
			auto *field = element->getFieldByIndex(j);
			auto *type = field->getTypeLayout();
			const String name = String::utf8(field->getName());
			const uint32_t binding = field->getOffset(Category::DescriptorTableSlot);
			if (type->getKind() == Type::Kind::Resource && type->getResourceShape() == SLANG_TEXTURE_2D && type->getResourceAccess() == SLANG_RESOURCE_ACCESS_READ) {
				slang::TypeReflection *result_type = type->getResourceResultType();
				const auto scalar = result_type ? result_type->getScalarType() : Type::Float32;
				if (scalar != Type::Float32 && scalar != Type::Float16 && scalar != Type::Float64) {
					r_result.diagnostics += "Unsupported non-float texture parameter: " + name;
					return false;
				}
				out.textures.push_back({ name, out.ubo_set, binding });
				continue;
			}
			if (type->getKind() == Type::Kind::SamplerState) {
				out.samplers.push_back({ name, out.ubo_set, binding });
				continue;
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
			out.fields.push_back({ name, kind, uint32_t(field->getOffset(Category::Uniform)), uint32_t(type->getSize(SLANG_PARAMETER_CATEGORY_UNIFORM)) });
		}
		return true;
	}
	r_result.diagnostics += "Missing ParameterBlock: " + p_name;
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

bool is_spirv_opt_disabled() {
	static const bool disabled = OS::get_singleton() && OS::get_singleton()->get_environment("YUTREL_DISABLE_SPIRV_OPT") == "1";
	return disabled;
}

bool optimize_spirv(const uint32_t *p_words, size_t p_word_count, std::vector<uint32_t> &r_optimized, String &r_diagnostics) {
	spvtools::Optimizer optimizer(SPV_ENV_UNIVERSAL_1_5);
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

	slang::TargetDesc target_desc = {};
	target_desc.format = SLANG_SPIRV;
	target_desc.profile = global_session->findProfile("spirv_1_5");
	target_desc.flags = SLANG_TARGET_FLAG_GENERATE_SPIRV_DIRECTLY;
	if (target_desc.profile == SLANG_PROFILE_UNKNOWN) {
		r_result.diagnostics = "Slang does not provide the spirv_1_5 target profile.";
		return ERR_UNAVAILABLE;
	}

	LocalVector<CharString> search_paths_utf8;
	LocalVector<const char *> search_paths;
	search_paths_utf8.reserve(p_request.search_paths.size());
	for (const String &path : p_request.search_paths) {
		search_paths_utf8.push_back(path.utf8());
		search_paths.push_back(search_paths_utf8[search_paths_utf8.size() - 1].get_data());
	}

	Slang::ComPtr<ISlangFileSystem> file_system;
	if (p_request.virtual_files) {
		file_system.attach(memnew(OverlaySlangFileSystem(p_request, r_result.dependency_paths)));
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
		if (p_request.optimize && !is_spirv_opt_disabled()) {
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
