/**************************************************************************/
/*  yutrel_custom_material.cpp                                            */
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

#include "yutrel_custom_material.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/object/message_queue.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

#include "modules/modules_enabled.gen.h"

#include <filesystem>
#ifdef MODULE_SLANG_ENABLED
#include "servers/rendering/renderer_rd/shaders/yutrel/yutrel_embedded_shaders.gen.h"
#endif

namespace RendererSceneRenderImplementation {

// Godot file timestamps have second precision. Preserve the native resolution for rapid editor saves.
static uint64_t shader_mtime(const String &p_path) {
	const String path = ProjectSettings::get_singleton()->globalize_path(p_path);
	std::error_code error;
	const auto stamp = std::filesystem::last_write_time(std::filesystem::path(path.utf16().get_data()), error);
	return error ? 0 : uint64_t(stamp.time_since_epoch().count());
}

void YutrelShaderRegistry::publish(RID p_id, const YutrelShaderSource &p_source, const CompileResult &p_base) {
	MutexLock lock(mutex);
	Entry &entry = sources[p_id];
	entry.source = p_source;
	entry.passes.clear();
	entry.passes.insert(CustomPass::BASE, p_base);
	watched.erase(p_id);
}

bool YutrelShaderRegistry::get(RID p_id, YutrelShaderSource &r_source) {
	MutexLock lock(mutex);
	const auto *source = sources.getptr(p_id);
	if (source) {
		r_source = source->source;
	}
	return source != nullptr;
}

Error YutrelShaderRegistry::compile_pass(RID p_id, const YutrelShaderSource &p_source, CustomPass p_pass, CompileResult &r_result) {
	{
		MutexLock lock(mutex);
		const Entry *entry = sources.getptr(p_id);
		if (!entry || entry->source.version != p_source.version) {
			return ERR_BUSY;
		}
		if (const auto *cached = entry->passes.getptr(p_pass)) {
			r_result = *cached;
			return OK;
		}
	}
	Error error = compile_custom_material(p_source, p_pass, r_result);
	watch(p_id, r_result.dependency_paths, p_source.version);
	if (error == OK) {
		MutexLock lock(mutex);
		Entry *entry = sources.getptr(p_id);
		if (entry && entry->source.version == p_source.version) {
			entry->passes.insert(p_pass, r_result);
		}
	}
	return error;
}

void YutrelShaderRegistry::erase(RID p_id) {
	MutexLock lock(mutex);
	sources.erase(p_id);
	watched.erase(p_id);
}

void YutrelShaderRegistry::watch(RID p_id, const Vector<String> &p_paths, uint64_t p_version) {
	MutexLock lock(mutex);
	if (p_version) {
		const auto *source = sources.getptr(p_id);
		if (!source || source->source.version != p_version) {
			return;
		}
	}
	for (const String &path : p_paths) {
		if (!path.is_empty() && path.is_absolute_path() && !watched[p_id].has(path) && FileAccess::exists(path)) {
			watched[p_id].insert(path, shader_mtime(path));
		}
	}
}

void YutrelShaderRegistry::poll() {
	static const bool disabled = OS::get_singleton()->get_environment("YUTREL_DISABLE_HOT_RELOAD") == "1";
	if (disabled) {
		return;
	}
	static const uint64_t poll_interval_ms = []() -> uint64_t {
		const String env = OS::get_singleton()->get_environment("YUTREL_HOT_RELOAD_POLL_MS");
		return env.is_valid_int() ? uint64_t(MAX(int64_t(1), env.to_int())) : uint64_t(300);
	}();
	static uint64_t last_poll = 0;
	const uint64_t now = OS::get_singleton()->get_ticks_msec();
	if (now - last_poll < poll_interval_ms) {
		return;
	}
	last_poll = now;
	MutexLock lock(mutex);
	HashMap<String, uint64_t> mtimes;
	for (auto &shader : watched) {
		bool changed = false;
		bool source_changed = false;
		for (auto &file : shader.value) {
			if (!mtimes.has(file.key)) {
				mtimes.insert(file.key, shader_mtime(file.key));
			}
			const uint64_t mtime = mtimes[file.key];
			if (mtime != file.value) {
				file.value = mtime;
				changed = true;
				const auto *source = sources.getptr(shader.key);
				source_changed |= !source || source->source.path == file.key;
			}
		}
		if (changed) {
			MessageQueue::get_singleton()->push_call(ObjectID(shader.key.get_id()), "_reload_material", source_changed);
		}
	}
}

#ifdef MODULE_SLANG_ENABLED
namespace {
constexpr char camera_pass[] = R"(
[shader("vertex")]
VertexOutput vertex_main(VertexInput input)
{
	return transform_vertex(input, draw.draw_id);
}

SurfaceData camera_surface(VertexOutput v, bool front)
{
	float3 view_dir = frame.camera_forward.w != 0 ? frame.camera_forward.xyz : frame.camera_position.xyz - v.world_pos;
	return evaluate_custom_surface(v, front, materials[v.material_id], normalize_or(view_dir, float3(0, 0, 1)),
			frame.frame_index, yutrel_material_sampler, g_material, false, frame.camera_position.w != 0.0);
}
)";

String transparent_pass(const char *p_shadow_import, const char *p_shadows, const char *p_indirect_import, const char *p_indirect) {
	return vformat(R"(
import surface;
import transparent_lighting;
import %s;
import %s;
[[vk::binding(31, 0)]] SamplerState yutrel_material_sampler;
%s
[shader("fragment")]
TransparentTargets fragment_main(VertexOutput v, bool front : SV_IsFrontFace)
{
	%s
	SurfaceData s = camera_surface(v, front);
	if (s.alpha <= 0) discard;
	return shade_transparent_surface(v, s, v.world_pos, shadows, %s);
}
)", p_shadow_import, p_indirect_import, camera_pass, p_shadows, p_indirect);
}

String custom_pass_source(CustomPass p_pass) {
	constexpr char csm[] = "CascadeShadows shadows = { dot(frame.camera_position.xyz - v.world_pos, frame.camera_forward.xyz), floor(v.position.xy) };";
	constexpr char rt[] = "RayTracedShadows shadows = make_transparent_rt_shadows(v, v.world_pos);";
	constexpr char raster_bindings[] = R"(
[[vk::binding(3, 0)]] SamplerState yutrel_material_sampler;
[[vk::constant_id(0)]] const bool scissor = false;
)";
	constexpr char depth_fragment[] = R"(
[shader("fragment")]
void fragment_main(VertexOutput v, bool front : SV_IsFrontFace)
{
	if (camera_surface(v, front).alpha < materials[v.material_id].alpha_scissor_threshold) discard;
}
)";
	switch (p_pass) {
		case CustomPass::BASE:
		case CustomPass::DEPTH: {
			String source = "import surface;\n";
			if (p_pass == CustomPass::BASE) {
				source += "import gbuffer;\n";
			}
			source += raster_bindings;
			source += "struct CustomDraw { uint draw_id; };\n[[vk::push_constant]] ConstantBuffer<CustomDraw> draw;\n";
			source += camera_pass;
			return source + (p_pass == CustomPass::DEPTH ? depth_fragment : R"(
[shader("fragment")]
GBufferTargets fragment_main(VertexOutput v, bool front : SV_IsFrontFace)
{
	SurfaceData s = camera_surface(v, front);
	if (scissor && s.alpha < materials[v.material_id].alpha_scissor_threshold) discard;
	return encode_gbuffer(s, motion_vector_3d(v.curr_clip, v.prev_clip));
}
)");
		}
		case CustomPass::SHADOW:
			return String(raster_bindings) + R"(
import surface_geometry;
[[vk::binding(1, 0)]] StructuredBuffer<InstanceData> instances;
[[vk::binding(2, 0)]] StructuredBuffer<MaterialData> materials;
struct CustomDraw { float4 vp[4]; uint draw_id; uint frame_index; };
[[vk::push_constant]] ConstantBuffer<CustomDraw> draw;

[shader("vertex")]
VertexOutput vertex_main(VertexInput input)
{
	InstanceData instance = instances[draw.draw_id];
	VertexOutput v = transform_geometry(input, instance, materials[instance.material_id], unpack_position(input.position, instance), false);
	v.position = mul_4x4(draw.vp, float4(v.world_pos, 1));
	v.position.z = min(v.position.z, v.position.w);
	return v;
}

[shader("fragment")]
void fragment_main(VertexOutput v, bool front : SV_IsFrontFace)
{
	MaterialData material = materials[v.material_id];
	SurfaceData s = evaluate_custom_surface(v, front, material, normalize_or(draw.vp[2].xyz, float3(0, 0, 1)),
			draw.frame_index, yutrel_material_sampler, g_material);
	if (s.alpha < material.alpha_scissor_threshold) discard;
}
)";
		case CustomPass::TRANSPARENT:
			return transparent_pass("transparent_csm", csm, "transparent_standard_indirect", "StandardTransparentIndirect()");
		case CustomPass::TRANSPARENT_RT:
			return transparent_pass("transparent_rt_shadows", rt, "transparent_standard_indirect", "StandardTransparentIndirect()");
		case CustomPass::TRANSPARENT_LUMEN:
			return transparent_pass("transparent_csm", csm, "lumen_transparent_lighting", "LumenTransparentIndirect()");
		case CustomPass::TRANSPARENT_LUMEN_RT:
			return transparent_pass("transparent_rt_shadows", rt, "lumen_transparent_lighting", "LumenTransparentIndirect()");
		case CustomPass::CAPTURE:
		case CustomPass::CARD: {
			const bool card = p_pass == CustomPass::CARD;
			return vformat(R"(
import capture_surface;
import surface_geometry;
%s
%s
struct CustomDraw { uint draw_id; uint view_id; };
[[vk::push_constant]] ConstantBuffer<CustomDraw> draw;

[shader("vertex")]
VertexOutput vertex_main(VertexInput input)
{
	InstanceData instance = instances[draw.draw_id];
	VertexOutput v = transform_geometry(input, instance, materials[instance.material_id], unpack_position(input.position, instance), false);
	v.position = mul_4x4(capture_views[draw.view_id].view_projection, float4(v.world_pos, 1));
	return v;
}

[shader("fragment")]
CaptureTargets fragment_main(VertexOutput v, bool front : SV_IsFrontFace)
{
	CaptureView view = capture_views[draw.view_id];
	MaterialData material = materials[v.material_id];
	SurfaceData s = evaluate_custom_surface(v, front, material, normalize_or(view.view_projection[2].xyz, float3(0, 0, 1)),
			view.frame_index, yutrel_material_sampler, g_material, true);
	if (scissor && s.alpha < material.alpha_scissor_threshold) discard;
	%s
}
)", card ? "import lumen_card_encoding;" : R"(struct CaptureTargets
{
	float4 albedo_roughness : SV_Target0;
	float4 normal_metallic : SV_Target1;
	float4 emissive_opacity : SV_Target2;
};)", raster_bindings, card ? "return encode_card(s, view);" : R"(return { float4(s.base_color, s.roughness), float4(s.normal_ws * 0.5 + 0.5, s.metallic),
			float4(clamp(sanitize_finite(s.self_illumination()), 0.0, 65504.0), s.alpha) };)");
		}
	}
	ERR_FAIL_V_MSG(String(), "Unknown custom material pass.");
}
} // namespace
#endif

Error compile_custom_material(const YutrelShaderSource &p_source, CustomPass p_pass, SlangCompilerService::SlangCompileResult &r_result) {
#ifdef MODULE_SLANG_ENABLED
	using Service = SlangCompilerService;
	Service::SlangCompileRequest request;
	HashMap<String, String> files;
	request.module_path = "yutrel_pass_wrapper.slang";
	request.reflect_parameter_block = "g_material";
	request.reflect_function = "evaluate_material";
	request.debug_info = Engine::get_singleton()->is_generate_spirv_debug_info_enabled();
	request.virtual_files = &files;
	request.virtual_files_overlay = true;
	String dir = p_source.path.is_empty() ? String("res://") : p_source.path.get_base_dir();
	// Use native paths for loose project sources and keep res:// lookup for packed projects.
	if (!p_source.path.is_empty()) {
		const String native_path = ProjectSettings::get_singleton()->globalize_path(p_source.path);
		if (FileAccess::exists(native_path)) {
			dir = native_path.get_base_dir();
		}
	}
	files.insert(dir.path_join("yutrel_user_material.slang").simplify_path(), p_source.code);
	request.search_paths.push_back(dir);

#ifdef YUTREL_SHADER_SOURCE_DIR
	static const bool force_embedded = OS::get_singleton()->get_environment("YUTREL_FORCE_EMBEDDED_SHADERS") == "1";
	const String engine_dir = String::utf8(YUTREL_SHADER_SOURCE_DIR);
	if (!force_embedded && FileAccess::exists(engine_dir.path_join("custom_material_pass.slang"))) {
		request.search_paths.push_back(engine_dir);
		request.search_paths.push_back(engine_dir.path_join("lumen"));
	} else
#endif
	{
		for (const auto &file : YutrelEmbeddedShaders::files) {
			files.insert(String::utf8(file.path), String::utf8(reinterpret_cast<const char *>(file.source), file.size));
		}
		request.search_paths.push_back(".");
		request.search_paths.push_back("lumen");
	}

	const String wrapper = R"(import common;
import yutrel_user_material;
import custom_material_pass;
[[vk::binding(0, 1)]] ParameterBlock<MaterialParams> g_material;
)";
	files.insert(request.module_path, wrapper + custom_pass_source(p_pass));
	return Service::compile_slang_to_spirv(request, r_result);
#else
	r_result.diagnostics = "Custom materials require the Slang compiler.";
	return ERR_UNAVAILABLE;
#endif
}

namespace {
struct CustomBuffer {
	RID rid;
	PackedByteArray bytes;
};
// Accessed exclusively on the render thread, including the queued destruction callback.
HashMap<RID, CustomBuffer> buffers;

RID material_buffer(RID p_id, const PackedByteArray &p_bytes) {
	CustomBuffer &buffer = buffers[p_id];
	RD *rd = RD::get_singleton();
	if (buffer.rid.is_null() || buffer.bytes.size() != p_bytes.size()) {
		if (buffer.rid.is_valid()) {
			rd->free_rid(buffer.rid);
		}
		buffer.rid = rd->uniform_buffer_create(p_bytes.size(), p_bytes);
	} else if (buffer.bytes != p_bytes) {
		ERR_FAIL_COND_V(rd->buffer_update(buffer.rid, 0, p_bytes.size(), p_bytes.ptr()) != OK, RID());
	}
	buffer.bytes = p_bytes;
	return buffer.rid;
}
} // namespace

void free_custom_material_buffer(RID p_material) {
	if (const auto *buffer = buffers.getptr(p_material)) {
		if (buffer->rid.is_valid() && RD::get_singleton()) {
			RD::get_singleton()->free_rid(buffer->rid);
		}
		buffers.erase(p_material);
	}
}

bool YutrelCustomProgram::compile(const YutrelShaderSource &p_source, CustomPass p_pass, RID p_id) {
	version = p_source.version;
	SlangCompilerService::SlangCompileResult result;
	Error error = YutrelShaderRegistry::compile_pass(p_id, p_source, p_pass, result);
	ERR_FAIL_COND_V_MSG(error != OK, false, result.diagnostics);
	Vector<RD::ShaderStageSPIRVData> stages;
	for (const auto &entry : result.entry_points) {
		const auto stage = entry.stage == SlangCompilerService::ShaderStage::VERTEX ? RD::SHADER_STAGE_VERTEX : RD::SHADER_STAGE_FRAGMENT;
		stages.push_back({ stage, entry.spirv });
	}
	shader = RD::get_singleton()->shader_create_from_spirv(stages, vformat("Yutrel %s pass %d", p_source.path, int(p_pass)));
	reflection = std::move(result.reflection);
	return shader.is_valid();
}

RID YutrelCustomProgram::uniform_set(uint32_t p_set, const LocalVector<RD::Uniform> &p_uniforms) const {
	LocalVector<RD::Uniform> active;
	for (const auto &uniform : p_uniforms) {
		if (reflection.uses(p_set, uniform.binding)) {
			active.push_back(uniform);
		}
	}
	return active.is_empty() ? RID() : UniformSetCacheRD::get_singleton()->get_cache_vec(shader, p_set, active);
}

RID YutrelCustomProgram::material_set(RID p_id, const YutrelCustomMaterialData &p_data, YutrelMaterialBridge &p_bridge) const {
	LocalVector<RD::Uniform> uniforms;
	if (reflection.has_ubo && reflection.uses(1, reflection.ubo_binding)) {
		ERR_FAIL_COND_V(uint32_t(p_data.custom_ubo_bytes.size()) != reflection.ubo_size, RID());
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, reflection.ubo_binding, material_buffer(p_id, p_data.custom_ubo_bytes)));
	}
	auto *storage = RendererRD::TextureStorage::get_singleton();
	for (const auto &texture : reflection.textures) {
		if (!reflection.uses(1, texture.binding)) {
			continue;
		}
		RID rd_texture;
		for (const CustomTextureBinding &binding : p_data.custom_textures) {
			if (binding.name == texture.name && binding.texture_rid.is_valid()) {
				rd_texture = storage->texture_get_rd_texture(binding.texture_rid, binding.srgb);
				if (rd_texture.is_valid()) {
					p_bridge.warn_if_missing_mipmaps(binding.texture_rid, rd_texture, texture.name);
				}
#ifdef TOOLS_ENABLED
				storage->texture_trigger_detect_3d(binding.texture_rid);
#endif
				break;
			}
		}
		if (rd_texture.is_null()) {
			rd_texture = texture.name.containsn("normal") ? p_bridge.get_flat_normal_texture() : p_bridge.get_white_texture();
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, texture.binding, rd_texture));
	}
	for (const auto &sampler : reflection.samplers) {
		if (reflection.uses(1, sampler.binding)) {
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, sampler.binding, p_bridge.get_material_sampler()));
		}
	}
	return uniforms.is_empty() ? RID() : UniformSetCacheRD::get_singleton()->get_cache_vec(shader, 1, uniforms);
}

YutrelCustomProgram::~YutrelCustomProgram() {
	if (shader.is_valid()) {
		RD::get_singleton()->free_rid(shader);
	}
}

} // namespace RendererSceneRenderImplementation
