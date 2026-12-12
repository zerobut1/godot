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

void YutrelShaderRegistry::publish(RID p_id, const YutrelShaderSource &p_source, const CompileResult &p_initial, CustomPass p_initial_pass) {
	MutexLock lock(mutex);
	Entry &entry = sources[p_id];
	entry.source = p_source;
	entry.passes.clear();
	entry.passes.insert(p_initial_pass, p_initial);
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

uint64_t YutrelShaderRegistry::get_version(RID p_id) {
	MutexLock lock(mutex);
	const Entry *entry = sources.getptr(p_id);
	return entry ? entry->source.version : 0;
}

bool YutrelShaderRegistry::get_reflection(RID p_id, SlangCompilerService::SlangMaterialReflection &r_reflection, uint64_t &r_version) {
	MutexLock lock(mutex);
	const Entry *entry = sources.getptr(p_id);
	if (!entry || entry->passes.is_empty()) {
		return false;
	}
	r_version = entry->source.version;
	if (const CompileResult *base = entry->passes.getptr(CustomPass::BASE)) {
		r_reflection = base->reflection;
		return true;
	}
	r_reflection = entry->passes.begin()->value.reflection;
	return true;
}

void YutrelShaderRegistry::set_standard_shader_rid(RID p_id) {
	MutexLock lock(mutex);
	standard_shader_rid = p_id;
}

void YutrelShaderRegistry::set_standard_shader_provider(RID (*p_provider)()) {
	MutexLock lock(mutex);
	standard_shader_provider = p_provider;
}

RID YutrelShaderRegistry::get_standard_shader_rid() {
	RID (*provider)() = nullptr;
	{
		MutexLock lock(mutex);
		if (standard_shader_rid.is_valid()) {
			return standard_shader_rid;
		}
		provider = standard_shader_provider;
	}
	if (provider) {
		return provider();
	}
	return RID();
}

bool YutrelShaderRegistry::load_builtin_material_source(const char *p_filename, String &r_code, String &r_path) {
	ERR_FAIL_COND_V(!p_filename || !p_filename[0], false);
	const String rel_path = String("materials").path_join(p_filename);
#ifdef YUTREL_SHADER_SOURCE_DIR
	static const bool force_embedded = OS::get_singleton()->get_environment("YUTREL_FORCE_EMBEDDED_SHADERS") == "1";
	const String disk_path = String::utf8(YUTREL_SHADER_SOURCE_DIR).path_join(rel_path);
	if (!force_embedded && FileAccess::exists(disk_path)) {
		Error err = OK;
		r_code = FileAccess::get_file_as_string(disk_path, &err);
		if (err == OK) {
			r_path = disk_path;
			return true;
		}
	}
#endif
#ifdef MODULE_SLANG_ENABLED
	for (const auto &file : YutrelEmbeddedShaders::files) {
		if (String::utf8(file.path) == rel_path) {
			r_code = String::utf8(reinterpret_cast<const char *>(file.source), file.size);
			r_path = rel_path;
			return true;
		}
	}
#endif
	return false;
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
String pulled_camera_pass_source(bool p_has_custom_vertex) {
	if (!p_has_custom_vertex) {
		return R"(
[[vk::binding(4, 0)]] StructuredBuffer<GpuVertexPosition> mega_positions;
[[vk::binding(5, 0)]] StructuredBuffer<GpuVertexAttributes> mega_attributes;
[[vk::binding(6, 0)]] StructuredBuffer<GpuDrawRecord> draw_records;

VertexOutput pulled_camera_vertex(uint vertex_id, uint draw_id)
{
	InstanceData instance = instances[draw_id];
	GpuVertexPosition pos = mega_positions[vertex_id];
	GpuVertexAttributes attr = mega_attributes[vertex_id];
	VertexOutput output = transform_pulled_geometry(pos, attr, instance);
	output.position = clip_position_from_local(pos.position, instance, frame);
	output.curr_clip = mul_4x4(frame.unjittered_view_projection, float4(output.world_pos, 1));
	GpuDrawRecord draw_rec = draw_records[draw_id];
	bool use_prev_stream = frame.history_valid != 0u && draw_rec.prev_vertex_offset != draw_rec.vertex_offset;
	float3 prev_world_pos = output.world_pos;
	[branch]
	if (use_prev_stream || (instance.flags & INSTANCE_STATIC_TRANSFORM) == 0u)
	{
		float3 prev_local_pos = pos.position;
		[branch]
		if (use_prev_stream)
		{
			int prev_vid = int(vertex_id) + (draw_rec.prev_vertex_offset - draw_rec.vertex_offset);
			prev_local_pos = mega_positions[uint(prev_vid)].position;
		}
		prev_world_pos = mul_3x4(instances[draw_id].prev_model, float4(prev_local_pos, 1.0));
	}
	output.prev_clip = mul_4x4(frame.prev_unjittered_view_projection, float4(prev_world_pos, 1));
	return output;
}

SurfaceData camera_surface(VertexOutput v, bool front)
{
	RasterMaterialData mat = materials[v.material_id];
	float3 view_dir = frame.camera_forward.w != 0 ? frame.camera_forward.xyz : frame.camera_position.xyz - v.world_pos;
	return evaluate_custom_surface(v, front, mat, normalize_or(view_dir, float3(0, 0, 1)),
			frame.frame_index, yutrel_material_sampler, g_material_params[mat.param_index], false, frame.camera_position.w != 0.0);
}
)";
	}
	return R"(
import yutrel_material;
[[vk::binding(4, 0)]] StructuredBuffer<GpuVertexPosition> mega_positions;
[[vk::binding(5, 0)]] StructuredBuffer<GpuVertexAttributes> mega_attributes;
[[vk::binding(6, 0)]] StructuredBuffer<GpuDrawRecord> draw_records;

VertexOutput pulled_camera_vertex(uint vertex_id, uint draw_id)
{
	InstanceData instance = instances[draw_id];
	GpuVertexPosition pos = mega_positions[vertex_id];
	GpuVertexAttributes attr = mega_attributes[vertex_id];
	GpuDrawRecord draw_rec = draw_records[draw_id];
	bool use_prev_stream = frame.history_valid != 0u && draw_rec.prev_vertex_offset != draw_rec.vertex_offset;
	float3 prev_local_pos = pos.position;
	[branch]
	if (use_prev_stream)
	{
		int prev_vid = int(vertex_id) + (draw_rec.prev_vertex_offset - draw_rec.vertex_offset);
		prev_local_pos = mega_positions[uint(prev_vid)].position;
	}
	MaterialVertexInput vin = make_material_vertex_input(pos, attr, prev_local_pos, instance, frame, yutrel_material_sampler);
	RasterMaterialData mat = materials[instance.material_id];
	MaterialVertexOutput vout = evaluate_vertex(vin, g_material_params[mat.param_index]);
	VertexOutput output = pack_material_vertex_output(vout, instance);
	output.position = mul_4x4(frame.view_projection, float4(vout.world_pos, 1.0));
	output.curr_clip = mul_4x4(frame.unjittered_view_projection, float4(vout.world_pos, 1.0));
	float3 prev_world_pos = frame.history_valid != 0u ? vout.prev_world_pos : vout.world_pos;
	output.prev_clip = mul_4x4(frame.prev_unjittered_view_projection, float4(prev_world_pos, 1.0));
	return output;
}

SurfaceData camera_surface(VertexOutput v, bool front)
{
	RasterMaterialData mat = materials[v.material_id];
	float3 view_dir = frame.camera_forward.w != 0 ? frame.camera_forward.xyz : frame.camera_position.xyz - v.world_pos;
	return evaluate_custom_surface(v, front, mat, normalize_or(view_dir, float3(0, 0, 1)),
			frame.frame_index, yutrel_material_sampler, g_material_params[mat.param_index], false, frame.camera_position.w != 0.0);
}
)";
}

String transparent_pass(const char *p_shadow_import, const char *p_shadows, const char *p_indirect_import, const char *p_indirect, bool p_has_custom_vertex) {
	return vformat(R"(
import surface;
import transparent_lighting;
import %s;
import %s;
[[vk::binding(31, 0)]] SamplerState yutrel_material_sampler;
%s
[shader("vertex")]
VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID, uint draw_id : SV_StartInstanceLocation)
{
	return pulled_camera_vertex(vertex_id, draw_id);
}

[shader("fragment")]
TransparentTargets fragment_main(VertexOutput v, bool front : SV_IsFrontFace)
{
	%s
	RasterMaterialData mat = materials[v.material_id];
	bool inst_mirrored = (v.instance_flags & INSTANCE_MIRRORED) != 0;
	bool geom_mirrored = inst_mirrored != (draw.camera_mirrored != 0);
	bool eff_mirrored = geom_mirrored != ((mat.flags & CULL_FRONT) != 0);
	bool eff_front = eff_mirrored ? !front : front;
	if ((mat.flags & DOUBLE_SIDED) == 0 && !eff_front) discard;
	SurfaceData s = camera_surface(v, eff_front);
	if (s.alpha <= 0.0 || ((mat.flags & ALPHA_SCISSOR) != 0 && s.alpha < mat.alpha_scissor_threshold)) discard;
	return shade_transparent_surface(v, s, v.world_pos, shadows, %s);
}
)", p_shadow_import, p_indirect_import, pulled_camera_pass_source(p_has_custom_vertex), p_shadows, p_indirect);
}

String custom_pass_source(CustomPass p_pass, const YutrelShaderRenderConfig &p_cfg) {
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
	if (scissor && camera_surface(v, front).alpha < materials[v.material_id].alpha_scissor_threshold) discard;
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
			source += pulled_camera_pass_source(p_cfg.has_custom_vertex);
			source += R"(
[[vk::binding(7, 0)]] StructuredBuffer<uint> visible_instance_slots;

[shader("vertex")]
VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID, uint instance_id : SV_VulkanInstanceID)
{
	return pulled_camera_vertex(vertex_id, visible_instance_slots[instance_id]);
}
)";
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
		case CustomPass::SHADOW: {
			if (!p_cfg.has_custom_vertex) {
				return String(raster_bindings) + R"(
import surface_geometry;
[[vk::binding(1, 0)]] StructuredBuffer<InstanceData> instances;
[[vk::binding(2, 0)]] StructuredBuffer<RasterMaterialData> materials;
[[vk::binding(4, 0)]] StructuredBuffer<GpuVertexPosition> mega_positions;
[[vk::binding(5, 0)]] StructuredBuffer<GpuVertexAttributes> mega_attributes;
struct ShadowDraw { float4 vp[4]; uint frame_index; uint _pad; };
[[vk::push_constant]] ConstantBuffer<ShadowDraw> draw;

[shader("vertex")]
VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID, uint draw_id : SV_StartInstanceLocation)
{
	InstanceData instance = instances[draw_id];
	GpuVertexPosition pos = mega_positions[vertex_id];
	GpuVertexAttributes attr = mega_attributes[vertex_id];
	VertexOutput v = transform_pulled_geometry(pos, attr, instance);
	v.position = mul_4x4(draw.vp, float4(v.world_pos, 1));
	v.position.z = min(v.position.z, v.position.w);
	return v;
}

[shader("fragment")]
void fragment_main(VertexOutput v, bool front : SV_IsFrontFace)
{
	if (scissor)
	{
		RasterMaterialData material = materials[v.material_id];
		SurfaceData s = evaluate_custom_surface(v, front, material, normalize_or(draw.vp[2].xyz, float3(0, 0, 1)),
				draw.frame_index, yutrel_material_sampler, g_material_params[material.param_index]);
		if (s.alpha < material.alpha_scissor_threshold) discard;
	}
}
)";
			}
			return String(raster_bindings) + R"(
import surface_geometry;
import yutrel_material;
[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] StructuredBuffer<InstanceData> instances;
[[vk::binding(2, 0)]] StructuredBuffer<RasterMaterialData> materials;
[[vk::binding(4, 0)]] StructuredBuffer<GpuVertexPosition> mega_positions;
[[vk::binding(5, 0)]] StructuredBuffer<GpuVertexAttributes> mega_attributes;
struct ShadowDraw { float4 vp[4]; uint frame_index; uint _pad; };
[[vk::push_constant]] ConstantBuffer<ShadowDraw> draw;

[shader("vertex")]
VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID, uint draw_id : SV_StartInstanceLocation)
{
	InstanceData instance = instances[draw_id];
	GpuVertexPosition pos = mega_positions[vertex_id];
	GpuVertexAttributes attr = mega_attributes[vertex_id];
	MaterialVertexInput vin = make_material_vertex_input(pos, attr, pos.position, instance, frame, yutrel_material_sampler);
	RasterMaterialData mat = materials[instance.material_id];
	MaterialVertexOutput vout = evaluate_vertex(vin, g_material_params[mat.param_index]);
	VertexOutput v = pack_material_vertex_output(vout, instance);
	v.position = mul_4x4(draw.vp, float4(v.world_pos, 1));
	v.position.z = min(v.position.z, v.position.w);
	return v;
}

[shader("fragment")]
void fragment_main(VertexOutput v, bool front : SV_IsFrontFace)
{
	if (scissor)
	{
		RasterMaterialData material = materials[v.material_id];
		SurfaceData s = evaluate_custom_surface(v, front, material, normalize_or(draw.vp[2].xyz, float3(0, 0, 1)),
				draw.frame_index, yutrel_material_sampler, g_material_params[material.param_index]);
		if (s.alpha < material.alpha_scissor_threshold) discard;
	}
}
)";
		}
		case CustomPass::TRANSPARENT:
			return transparent_pass("transparent_csm", csm, "transparent_standard_indirect", "StandardTransparentIndirect()", p_cfg.has_custom_vertex);
		case CustomPass::TRANSPARENT_RT:
			return transparent_pass("transparent_rt_shadows", rt, "transparent_standard_indirect", "StandardTransparentIndirect()", p_cfg.has_custom_vertex);
		case CustomPass::TRANSPARENT_LUMEN:
			return transparent_pass("transparent_csm", csm, "lumen_transparent_lighting", "LumenTransparentIndirect()", p_cfg.has_custom_vertex);
		case CustomPass::TRANSPARENT_LUMEN_RT:
			return transparent_pass("transparent_rt_shadows", rt, "lumen_transparent_lighting", "LumenTransparentIndirect()", p_cfg.has_custom_vertex);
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
	VertexOutput v = transform_geometry(input, instance, unpack_position(input.position, instance));
	v.position = mul_4x4(capture_views[draw.view_id].view_projection, float4(v.world_pos, 1));
	return v;
}

[shader("fragment")]
CaptureTargets fragment_main(VertexOutput v, bool front : SV_IsFrontFace)
{
	CaptureView view = capture_views[draw.view_id];
	RasterMaterialData material = materials[v.material_id];
	SurfaceData s = evaluate_custom_surface(v, front, material, normalize_or(view.view_projection[2].xyz, float3(0, 0, 1)),
			view.frame_index, yutrel_material_sampler, g_material_params[material.param_index], true);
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

bool is_forward_pass(CustomPass p_pass) {
	return p_pass == CustomPass::FORWARD_PREPASS || p_pass == CustomPass::FORWARD || p_pass == CustomPass::FORWARD_RT ||
			p_pass == CustomPass::FORWARD_TRANSPARENT || p_pass == CustomPass::FORWARD_TRANSPARENT_RT || p_pass == CustomPass::FORWARD_SHADOW;
}

bool is_light_function_pass(CustomPass p_pass) {
	return p_pass == CustomPass::LIGHT_FUNCTION_SCREEN || p_pass == CustomPass::LIGHT_FUNCTION_LUMEN || p_pass == CustomPass::LIGHT_FUNCTION_VOLUMETRIC;
}

bool is_sky_pass(CustomPass p_pass) {
	return p_pass == CustomPass::SKY_SCREEN || p_pass == CustomPass::SKY_IBL_CUBE;
}

bool is_volumetric_fog_pass(CustomPass p_pass) {
	return p_pass == CustomPass::VOLUMETRIC_FOG_SETUP;
}

bool is_decal_pass(CustomPass p_pass) {
	return p_pass == CustomPass::DECAL;
}

String sky_pass_source(CustomPass p_pass) {
	switch (p_pass) {
		case CustomPass::SKY_SCREEN:
			return R"(
struct CustomSkyUniforms
{
	float4 sun_dir_cos_half;
	float4 sun_color_intensity;
	float4 camera_pos_time;
	uint frame_index;
	uint has_sun;
	uint _pad0;
	uint _pad1;
};

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> sky_frame;
[[vk::binding(1, 0)]] ConstantBuffer<CustomSkyUniforms> sky_uniforms;
[[vk::binding(2, 0)]] SamplerState sky_linear_repeat;
[[vk::binding(3, 0)]] SamplerState sky_linear_clamp;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

struct SkyTargets
{
	float4 color : SV_Target0;
	float4 velocity : SV_Target1;
};

[shader("fragment")]
[earlydepthstencil]
SkyTargets fragment_main(float4 position : SV_Position)
{
	SkyTargets result;
	result.velocity = float4(0.0);

	float3 ray = -sky_frame.camera_forward.xyz;
	if (sky_frame.camera_forward.w == 0.0)
	{
		float3 world = reconstruct_world_position(position.xy, 0.5, sky_frame);
		ray = normalize_or(world - sky_frame.camera_position.xyz, ray);
		result.velocity = float4(motion_vector(mul_4x4(sky_frame.unjittered_view_projection, float4(ray, 0.0)),
				mul_4x4(sky_frame.prev_unjittered_view_projection, float4(ray, 0.0))), 0.0, 0.0);
	}

	SkyInput sky_in;
	sky_in.view_dir = ray;
	sky_in.camera_pos = sky_frame.camera_position.xyz;
	sky_in.sun_dir = sky_uniforms.sun_dir_cos_half.xyz;
	sky_in.sun_color = sky_uniforms.sun_color_intensity.xyz;
	sky_in.sun_cos_half_angle = sky_uniforms.sun_dir_cos_half.w;
	sky_in.time = sky_frame.time;
	sky_in.frame_index = sky_frame.frame_index;
	sky_in.screen_uv = (position.xy - sky_frame.viewport_origin) * sky_frame.inv_viewport_size;
	sky_in.has_sun = sky_uniforms.has_sun != 0u;
	sky_in.is_ibl_capture = false;
	sky_in.sampler = sky_linear_repeat;
	sky_in.linear_clamp = sky_linear_clamp;

	float3 color = sky_to_rgb(evaluate_sky(sky_in, g_material_params[0])) * sky_uniforms.sun_color_intensity.w;
	result.color = float4(clamp(sanitize_finite(color), 0.0, 65504.0), 1.0);
	return result;
}
)";
		case CustomPass::SKY_IBL_CUBE:
			return R"(
import ibl_common;

struct CustomSkyUniforms
{
	float4 sun_dir_cos_half;
	float4 sun_color_intensity;
	float4 camera_pos_time;
	uint frame_index;
	uint has_sun;
	uint _pad0;
	uint _pad1;
};

[[vk::binding(0, 0)]] ConstantBuffer<CustomSkyUniforms> sky_uniforms;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> sky_cube_face;
[[vk::binding(2, 0)]] SamplerState sky_linear_repeat;
[[vk::binding(3, 0)]] SamplerState sky_linear_clamp;

struct CustomSkyCubeParams
{
	uint face;
	uint size;
};
[[vk::push_constant]] ConstantBuffer<CustomSkyCubeParams> sky_cube_params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	if (tid.x >= sky_cube_params.size || tid.y >= sky_cube_params.size)
		return;

	float2 face_uv = (float2(tid.xy) + 0.5) * (2.0 / float(sky_cube_params.size)) - 1.0;
	float3 dir = normalize(cube_direction(sky_cube_params.face, face_uv));

	SkyInput sky_in;
	sky_in.view_dir = dir;
	sky_in.camera_pos = sky_uniforms.camera_pos_time.xyz;
	sky_in.sun_dir = sky_uniforms.sun_dir_cos_half.xyz;
	sky_in.sun_color = sky_uniforms.sun_color_intensity.xyz;
	sky_in.sun_cos_half_angle = sky_uniforms.sun_dir_cos_half.w;
	sky_in.time = sky_uniforms.camera_pos_time.w;
	sky_in.frame_index = sky_uniforms.frame_index;
	sky_in.screen_uv = float2(0.5, 0.5);
	sky_in.has_sun = sky_uniforms.has_sun != 0u;
	sky_in.is_ibl_capture = true;
	sky_in.sampler = sky_linear_repeat;
	sky_in.linear_clamp = sky_linear_clamp;

	float3 color = sky_to_rgb(evaluate_sky(sky_in, g_material_params[0]));
	sky_cube_face[tid.xy] = float4(clamp(sanitize_finite(color), 0.0, 65504.0), 1.0);
}
)";
		default:
			ERR_FAIL_V_MSG(String(), "Unknown custom sky pass.");
	}
}

String light_function_pass_source(CustomPass p_pass) {
	switch (p_pass) {
		case CustomPass::LIGHT_FUNCTION_SCREEN:
			return R"(
[[vk::binding(0, 0)]] ConstantBuffer<FrameData> lf_frame;
[[vk::binding(1, 0)]] Texture2D<float> lf_scene_depth;
[[vk::binding(2, 0)]] [[vk::image_format("r16f")]] RWTexture2D<float> lf_shadow_mask;
[[vk::binding(3, 0)]] SamplerState lf_linear_repeat;
[[vk::binding(4, 0)]] SamplerState lf_linear_clamp;

struct LightFunctionScreenParams
{
	float4 light_dir;
	int2 region_origin;
	int2 region_size;
	uint has_existing_shadow;
	uint _pad0;
	uint _pad1;
	uint _pad2;
};
[[vk::push_constant]] ConstantBuffer<LightFunctionScreenParams> lf_params;

float3 lf_neighbor_world_delta(int2 pixel, int2 offset, float depth, float3 world_pos)
{
	int2 min_px = lf_params.region_origin;
	int2 max_px = lf_params.region_origin + lf_params.region_size - 1;
	int2 p_pos = clamp(pixel + offset, min_px, max_px);
	int2 p_neg = clamp(pixel - offset, min_px, max_px);
	float d_pos = lf_scene_depth.Load(int3(p_pos, 0));
	float d_neg = lf_scene_depth.Load(int3(p_neg, 0));
	float err_pos = d_pos > 0.0 ? abs(d_pos - depth) : 1e9;
	float err_neg = d_neg > 0.0 ? abs(d_neg - depth) : 1e9;
	float threshold = depth * 0.05;
	if (err_pos <= err_neg && d_pos > 0.0 && err_pos < threshold)
		return reconstruct_world_position(float2(p_pos) + 0.5, d_pos, lf_frame) - world_pos;
	if (d_neg > 0.0 && err_neg < threshold)
		return world_pos - reconstruct_world_position(float2(p_neg) + 0.5, d_neg, lf_frame);
	return reconstruct_world_position(float2(pixel + offset) + 0.5, depth, lf_frame) - world_pos;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	if (int(tid.x) >= lf_params.region_size.x || int(tid.y) >= lf_params.region_size.y)
		return;
	int2 pixel = lf_params.region_origin + int2(tid.xy);
	float depth = lf_scene_depth.Load(int3(pixel, 0));
	if (depth <= 0.0)
	{
		if (lf_params.has_existing_shadow == 0u)
			lf_shadow_mask[pixel] = 1.0;
		return;
	}
	float prev = 1.0;
	if (lf_params.has_existing_shadow != 0u)
	{
		prev = lf_shadow_mask[pixel];
		if (prev <= 0.0)
			return;
	}
	float2 pixel_center = float2(pixel) + 0.5;
	float3 world_pos = reconstruct_world_position(pixel_center, depth, lf_frame);
	LightFunctionInput lf_in;
	lf_in.world_pos = world_pos;
	lf_in.world_ddx = lf_neighbor_world_delta(pixel, int2(1, 0), depth, world_pos);
	lf_in.world_ddy = lf_neighbor_world_delta(pixel, int2(0, 1), depth, world_pos);
	lf_in.light_dir = lf_params.light_dir.xyz;
	lf_in.camera_pos = lf_frame.camera_position.xyz;
	lf_in.camera_distance = length(world_pos - lf_frame.camera_position.xyz);
	lf_in.screen_uv = (pixel_center - lf_frame.viewport_origin) * lf_frame.inv_viewport_size;
	lf_in.frame_index = lf_frame.frame_index;
	lf_in.time = lf_frame.time;
	lf_in.is_world_pass = false;
	lf_in.sampler = lf_linear_repeat;
	lf_in.linear_clamp = lf_linear_clamp;
	float factor = light_function_to_scalar(evaluate_light_function(lf_in, g_material_params[0]));
	lf_shadow_mask[pixel] = prev * factor;
}
)";
		case CustomPass::LIGHT_FUNCTION_LUMEN:
			return R"(
import lumen_lighting_surface;

[[vk::binding(8, 0)]] StructuredBuffer<uint> lf_counts;
[[vk::binding(9, 0)]] StructuredBuffer<uint> lf_offsets;
[[vk::binding(10, 0)]] StructuredBuffer<uint2> lf_compact_tiles;
[[vk::binding(11, 0)]] RWStructuredBuffer<uint> lf_shadow_masks;
[[vk::binding(12, 0)]] SamplerState lf_linear_repeat;
[[vk::binding(13, 0)]] SamplerState lf_linear_clamp;

struct LightFunctionLumenParams
{
	float4 camera_pos_time;
	uint slot;
	uint frame_index;
	uint _pad0;
	uint _pad1;
};
[[vk::push_constant]] ConstantBuffer<LightFunctionLumenParams> lf_params;

groupshared uint lf_group_masks[16];

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 group : SV_GroupID, uint2 lane : SV_GroupThreadID, uint i : SV_GroupIndex)
{
	uint index = linear_group(group);
	if (index >= lf_counts[lf_params.slot])
		return;
	if (i < 16)
		lf_group_masks[i] = 0;
	GroupMemoryBarrierWithGroupSync();

	index += lf_offsets[lf_params.slot];
	uint2 tile = lf_compact_tiles[index];
	uint2 pixel;
	SurfaceCacheData surface = load_surface(tile.y, lane, pixel);
	uint raw_word = lf_shadow_masks[index * 16 + i / 4];
	uint shift = 8 * (i % 4);
	uint raw_byte = (raw_word >> shift) & 0xFFu;
	uint vis7 = raw_byte & 127u;
	uint flags_bit = raw_byte & 128u;
	if (surface.valid && vis7 > 0u)
	{
		LumenPackedLight light = lights[tile.x];
		LumenCardPageData page = pages[tile.y & 0xffffff];
		LumenCardData card = cards[page.card_index];
		LightFunctionInput lf_in;
		lf_in.world_pos = surface.world_position;
		lf_in.world_ddx = card.world_to_card_x.xyz * (2.0 * card.world_extent.x * page.card_uv_texel_scale.x);
		lf_in.world_ddy = -card.world_to_card_y.xyz * (2.0 * card.world_extent.y * page.card_uv_texel_scale.y);
		lf_in.light_dir = light.light.direction;
		lf_in.camera_pos = lf_params.camera_pos_time.xyz;
		lf_in.camera_distance = length(surface.world_position - lf_params.camera_pos_time.xyz);
		lf_in.screen_uv = float2(0.5, 0.5);
		lf_in.frame_index = lf_params.frame_index;
		lf_in.time = lf_params.camera_pos_time.w;
		lf_in.is_world_pass = true;
		lf_in.sampler = lf_linear_repeat;
		lf_in.linear_clamp = lf_linear_clamp;
		float factor = light_function_to_scalar(evaluate_light_function(lf_in, g_material_params[0]));
		vis7 = uint(round(float(vis7) * factor));
	}
	uint out_byte = min(vis7, 127u) | flags_bit;
	InterlockedOr(lf_group_masks[i / 4], out_byte << shift);
	GroupMemoryBarrierWithGroupSync();
	if (i < 16)
		lf_shadow_masks[index * 16 + i] = lf_group_masks[i];
}
)";
		case CustomPass::LIGHT_FUNCTION_VOLUMETRIC:
			return R"(
import fog_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> lf_frame;
[[vk::binding(1, 0)]] ConstantBuffer<FogUniforms> lf_fog;
[[vk::binding(2, 0)]] Texture2D<float4> lf_stbn;
[[vk::binding(3, 0)]] [[vk::image_format("r16f")]] RWTexture3D<float> lf_volumetric_out;
[[vk::binding(4, 0)]] SamplerState lf_linear_repeat;
[[vk::binding(5, 0)]] SamplerState lf_linear_clamp;
[[vk::binding(6, 0)]] Texture2D<float> lf_furthest_hzb;

struct LightFunctionVolumetricParams
{
	float4 light_dir;
};
[[vk::push_constant]] ConstantBuffer<LightFunctionVolumetricParams> lf_params;

[shader("compute")]
[numthreads(4, 4, 4)]
void compute_main(uint3 cell : SV_DispatchThreadID)
{
	if (any(cell >= lf_fog.grid_size_flags.xyz))
		return;
	if (fog_froxel_is_occluded(cell, lf_frame, lf_fog, lf_furthest_hzb))
		return;
	float3 jitter = fog_froxel_jitter(cell, lf_fog, lf_stbn);
	float linear_depth;
	float3 world_pos = fog_froxel_world_pos(cell, jitter, lf_fog, linear_depth);
	float dummy_d;
	float3 world_dx = fog_froxel_world_pos(cell + uint3(1, 0, 0), jitter, lf_fog, dummy_d) - world_pos;
	float3 world_dy = fog_froxel_world_pos(cell + uint3(0, 1, 0), jitter, lf_fog, dummy_d) - world_pos;

	LightFunctionInput lf_in;
	lf_in.world_pos = world_pos;
	lf_in.world_ddx = world_dx;
	lf_in.world_ddy = world_dy;
	lf_in.light_dir = lf_params.light_dir.xyz;
	lf_in.camera_pos = lf_frame.camera_position.xyz;
	lf_in.camera_distance = length(world_pos - lf_frame.camera_position.xyz);
	lf_in.screen_uv = (float2(cell.xy) + jitter.xy) * lf_fog.inv_grid_size_dist_scale.xy;
	lf_in.frame_index = lf_frame.frame_index;
	lf_in.time = lf_frame.time;
	lf_in.is_world_pass = true;
	lf_in.sampler = lf_linear_repeat;
	lf_in.linear_clamp = lf_linear_clamp;
	lf_volumetric_out[cell] = light_function_to_scalar(evaluate_light_function(lf_in, g_material_params[0]));
}
)";
		default:
			ERR_FAIL_V_MSG(String(), "Unknown custom light function pass.");
	}
}

String volumetric_fog_pass_source(CustomPass p_pass) {
	switch (p_pass) {
		case CustomPass::VOLUMETRIC_FOG_SETUP:
			return R"(
[[vk::binding(0, 0)]] ConstantBuffer<FrameData> vf_frame;
[[vk::binding(1, 0)]] ConstantBuffer<FogUniforms> vf_fog;
[[vk::binding(2, 0)]] Texture2D<float4> vf_stbn;
[[vk::binding(3, 0)]] Texture2D<float4> vf_heightmap;
[[vk::binding(4, 0)]] StructuredBuffer<FogVolumeGPU> vf_volumes;
[[vk::binding(5, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> vf_vbuffer_a;
[[vk::binding(6, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> vf_vbuffer_b;
[[vk::binding(7, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> vf_vbuffer_c;
[[vk::binding(8, 0)]] RWTexture3D<float4> vf_vbuffer_emissive;
[[vk::binding(9, 0)]] SamplerState vf_linear_repeat;
[[vk::binding(10, 0)]] SamplerState vf_linear_clamp;
[[vk::binding(11, 0)]] Texture2D<float> vf_furthest_hzb;

[shader("compute")]
[numthreads(4, 4, 4)]
void compute_main(uint3 cell : SV_DispatchThreadID)
{
	if (any(cell >= vf_fog.grid_size_flags.xyz))
		return;
	if (fog_froxel_is_occluded(cell, vf_frame, vf_fog, vf_furthest_hzb))
		return;

	// Match UE 5.8.4 MaterialSetupCS: evaluate custom medium & local volumes at unjittered
	// cell centers so steep heightmaps and fog volumes stay temporally stable across thick far slices.
	float3 center_offset = float3(0.5, 0.5, 0.5);
	float linear_depth, d_front, d_back;
	float3 world_pos = fog_froxel_world_pos(cell, center_offset, vf_fog, linear_depth);
	float3 p_front = fog_froxel_world_pos(cell, float3(0.5, 0.5, 0.0), vf_fog, d_front);
	float3 p_back = fog_froxel_world_pos(cell, float3(0.5, 0.5, 1.0), vf_fog, d_back);
	float3 delta = world_pos - vf_frame.camera_position.xyz;
	float view_dist = length(delta);
	float3 view_dir = view_dist > 1e-6 ? (delta / view_dist) : -vf_frame.camera_forward.xyz;

	VolumetricFogInput vf_in;
	vf_in.world_pos = world_pos;
	vf_in.slice_front_pos = p_front;
	vf_in.slice_back_pos = p_back;
	vf_in.slice_thickness = length(p_back - p_front);
	vf_in.view_dir = view_dir;
	vf_in.view_distance = view_dist;
	vf_in.linear_depth = linear_depth;
	vf_in.froxel_uvw = (float3(cell) + center_offset) * vf_fog.inv_grid_size_dist_scale.xyz;
	vf_in.camera_pos = vf_frame.camera_position.xyz;
	vf_in.sun_dir = vf_fog.sun_dir_and_dir_start.xyz;
	vf_in.sun_color = vf_fog.sun_radiance_and_sky.xyz;
	vf_in.time = vf_frame.time;
	vf_in.delta_time = vf_frame.delta_time;
	vf_in.frame_index = vf_frame.frame_index;
	vf_in.has_sun = (vf_fog.grid_size_flags.w & FOG_FLAG_HAS_SUN) != 0u;
	vf_in.sampler = vf_linear_repeat;
	vf_in.linear_clamp = vf_linear_clamp;
	vf_in.base_sample = evaluate_builtin_volumetric_global(world_pos, p_front, p_back, view_dist, vf_fog, vf_heightmap, vf_linear_clamp);

	VolumetricFogSample s = evaluate_volumetric_fog(vf_in, g_material_params[0]);
	apply_volumetric_fog_volumes(s, p_front, p_back, vf_fog, vf_volumes);
	float3 mie = clamp(sanitize_finite(s.mie_scattering), 0.0, 65504.0);
	float3 ray = clamp(sanitize_finite(s.rayleigh_scattering), 0.0, 65504.0);
	float3 abs_c = clamp(sanitize_finite(s.absorption), 0.0, 65504.0);
	float3 em = clamp(sanitize_finite(s.emissive), 0.0, 65504.0);
	float phase_g = clamp(isfinite(s.phase_g) ? s.phase_g : 0.0, -0.95, 0.95);
	float lf_weight = saturate(isfinite(s.light_function_weight) ? s.light_function_weight : 1.0);
	float main_scale = clamp(isfinite(s.main_light_scale) ? s.main_light_scale : 1.0, 0.0, 65504.0);

	vf_vbuffer_a[cell] = float4(mie, phase_g);
	vf_vbuffer_b[cell] = float4(ray, lf_weight);
	vf_vbuffer_c[cell] = float4(abs_c, main_scale);
	vf_vbuffer_emissive[cell] = float4(em, 0.0);
}
)";
		default:
			ERR_FAIL_V_MSG(String(), "Unknown custom volumetric fog pass.");
	}
}

String forward_pass_source(CustomPass p_pass, const YutrelShaderRenderConfig &p_cfg) {
	const String vertex_call = p_cfg.has_custom_vertex ? "evaluate_vertex(vin, g_material_params[material.param_index])" : "default_vertex_transform(vin)";
	const char *use_prev_delta = (p_pass == CustomPass::FORWARD_SHADOW) ? "false" : "true";
	const String vertex_helper = vformat(R"(
VertexOutput forward_transform_vertex(uint vertex_id, uint draw_id)
{
	InstanceData instance = yutrel_instances[draw_id];
	RasterMaterialData material = yutrel_materials[instance.material_id];
	VertexTransformInput vin = make_pulled_vertex_transform_input(vertex_id, draw_id, instance, material, yutrel_frame, %s);
	VertexTransformOutput vout = %s;
	return pack_vertex_transform_output(vout, instance, yutrel_frame);
}
)", use_prev_delta, vertex_call);

	switch (p_pass) {
		case CustomPass::FORWARD_PREPASS: {
			const String prepass_call = p_cfg.has_custom_prepass ? "evaluate_prepass(s_in, g_material_params[yutrel_materials[v.material_id].param_index])" : "default_forward_prepass(s_in)";
			return String("import gbuffer;\n") + vertex_helper + vformat(R"(
struct CustomDraw { uint draw_id; };
[[vk::push_constant]] ConstantBuffer<CustomDraw> draw;

[shader("vertex")]
VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID)
{
	return forward_transform_vertex(vertex_id, draw.draw_id);
}

[shader("fragment")]
GBufferTargets fragment_main(VertexOutput v, bool front : SV_IsFrontFace)
{
	float3 view_dir = yutrel_frame.camera_forward.w != 0.0 ? yutrel_frame.camera_forward.xyz : yutrel_frame.camera_position.xyz - v.world_pos;
	float3 n = normalize_or(v.normal, float3(0, 1, 0));
	float3 t = normalize_or(v.tangent - n * dot(n, v.tangent), float3(0));
	SurfaceInput s_in;
	s_in.subsurface_profile_id = 0;
	s_in.world_pos = v.world_pos;
	s_in.view_dir_ws = normalize_or(view_dir, float3(0, 0, 1));
	s_in.normal_ws = n;
	s_in.tangent_ws = t;
	s_in.binormal_ws = cross(n, t) * (dot(cross(n, t), v.binormal) < 0.0 ? -1.0 : 1.0);
	s_in.uv0 = v.raw_uv;
	s_in.uv1 = v.uv2;
	s_in.vertex_color = v.raw_color;
	s_in.instance_color = v.instance_color;
	s_in.instance_custom = v.instance_custom;
	s_in.screen_pos = v.position.xy;
	s_in.frame_index = yutrel_frame.frame_index;
	s_in.is_front_face = front;
	s_in.is_capture = false;
	s_in.has_temporal_aa = yutrel_frame.camera_position.w != 0.0;
	s_in.sampler = yutrel_linear_repeat;

	ForwardPrepassOutput p = %s;
	if (p.discard_pixel)
	{
		discard;
	}
	GBufferTargets out_gb;
	out_gb.scene_color = float4(0.0, 0.0, 0.0, 1.0);
	out_gb.gbuffer_a = float4(saturate(p.base_color), saturate(p.material_ao));
	out_gb.gbuffer_b = float4(normalize_or(p.normal_ws, float3(0, 1, 0)) * 0.5 + 0.5, saturate(p.shadow_wrap));
	out_gb.gbuffer_c = float4(clamp(p.roughness, 0.0, 1.0), saturate(p.metallic), saturate(p.specular), p.receive_indirect ? float(SHADING_FORWARD_LIT) / 255.0 : 0.0);
	out_gb.gbuffer_d = saturate(p.aux);
	out_gb.velocity = float4(motion_vector_3d(v.curr_clip, v.prev_clip), 0.0);
	return out_gb;
}
)", prepass_call);
		}
		case CustomPass::FORWARD:
		case CustomPass::FORWARD_RT:
		case CustomPass::FORWARD_TRANSPARENT:
		case CustomPass::FORWARD_TRANSPARENT_RT: {
			const bool is_transparent = p_pass == CustomPass::FORWARD_TRANSPARENT || p_pass == CustomPass::FORWARD_TRANSPARENT_RT;
			return vertex_helper + vformat(R"(
[[vk::push_constant]] ConstantBuffer<ForwardDrawData> draw;

[shader("vertex")]
VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID)
{
	return forward_transform_vertex(vertex_id, draw.draw_id);
}

ForwardInput make_forward_input(VertexOutput v, bool front)
{
	float3 view_dir = yutrel_frame.camera_forward.w != 0.0 ? yutrel_frame.camera_forward.xyz : yutrel_frame.camera_position.xyz - v.world_pos;
	float3 n = normalize_or(v.normal, float3(0, 1, 0));
	float3 t = normalize_or(v.tangent - n * dot(n, v.tangent), float3(0));
	ForwardInput fin;
	fin.world_pos = v.world_pos;
	fin.view_dir_ws = normalize_or(view_dir, float3(0, 0, 1));
	fin.normal_ws = n;
	fin.tangent_ws = t;
	fin.binormal_ws = cross(n, t) * (dot(cross(n, t), v.binormal) < 0.0 ? -1.0 : 1.0);
	fin.uv0 = v.raw_uv;
	fin.uv1 = v.uv2;
	fin.vertex_color = v.raw_color;
	fin.frag_coord = v.position;
	fin.curr_clip = v.curr_clip;
	fin.prev_clip = v.prev_clip;
	fin.frame_index = yutrel_frame.frame_index;
	fin.is_front_face = front;
	fin.has_temporal_aa = yutrel_frame.camera_position.w != 0.0;
	fin.instance = yutrel_instances[draw.draw_id];
	fin.frame = yutrel_frame;
	fin.light_count = draw.light_count;
	fin.main_light = {};
	if (draw.light_count > 0)
	{
		fin.main_light = yutrel_directional_lights[0];
	}
	fin.main_light_shadow = draw.has_primary_shadow != 0 ? yutrel_load_shadow_mask(int2(v.position.xy)) : 1.0;
	fin.has_ibl = draw.has_ibl != 0;
	fin.sky_intensity = draw.sky_intensity;
	fin.sky_sin_rot = draw.sky_sin_rot;
	fin.sky_cos_rot = draw.sky_cos_rot;
	fin.prefilter_max_mip = draw.prefilter_max_mip;
	fin.sampler = yutrel_linear_repeat;
	fin.linear_clamp = yutrel_linear_clamp;
	fin.point_clamp = yutrel_point_clamp;
	return fin;
}

%s
)", is_transparent ? R"(struct ForwardTransparentTargets
{
	float4 color : SV_Target0;
	float reactive : SV_Target1;
};

[shader("fragment")]
ForwardTransparentTargets fragment_main(VertexOutput v, bool front : SV_IsFrontFace)
{
	float4 color = evaluate_forward(make_forward_input(v, front), g_material_params[yutrel_materials[v.material_id].param_index]);
	color.rgb = clamp(sanitize_finite(color.rgb), 0.0, 65504.0);
	color.a = saturate(color.a);
	ForwardTransparentTargets out_t;
	out_t.color = color;
	out_t.reactive = saturate(color.a * 0.9);
	return out_t;
})" : R"([shader("fragment")]
float4 fragment_main(VertexOutput v, bool front : SV_IsFrontFace) : SV_Target0
{
	float4 color = evaluate_forward(make_forward_input(v, front), g_material_params[yutrel_materials[v.material_id].param_index]);
	color.rgb = clamp(sanitize_finite(color.rgb), 0.0, 65504.0);
	color.a = saturate(color.a);
	return color;
})");
		}
		case CustomPass::FORWARD_SHADOW: {
			const String prepass_check = p_cfg.has_custom_prepass ? R"(
	float3 n = normalize_or(v.normal, float3(0, 1, 0));
	float3 t = normalize_or(v.tangent - n * dot(n, v.tangent), float3(0));
	SurfaceInput s_in;
	s_in.subsurface_profile_id = 0;
	s_in.world_pos = v.world_pos;
	s_in.view_dir_ws = normalize_or(draw.vp[2].xyz, float3(0, 0, 1));
	s_in.normal_ws = n;
	s_in.tangent_ws = t;
	s_in.binormal_ws = cross(n, t) * (dot(cross(n, t), v.binormal) < 0.0 ? -1.0 : 1.0);
	s_in.uv0 = v.raw_uv;
	s_in.uv1 = v.uv2;
	s_in.vertex_color = v.raw_color;
	s_in.instance_color = v.instance_color;
	s_in.instance_custom = v.instance_custom;
	s_in.screen_pos = v.position.xy;
	s_in.frame_index = draw.frame_index;
	s_in.is_front_face = front;
	s_in.is_capture = false;
	s_in.has_temporal_aa = false;
	s_in.sampler = yutrel_linear_repeat;
	ForwardPrepassOutput p = evaluate_prepass(s_in, g_material_params[yutrel_materials[v.material_id].param_index]);
	if (p.discard_pixel)
	{
		discard;
	}
)" : "";
			return vertex_helper + vformat(R"(
struct CustomDraw { float4 vp[4]; uint draw_id; uint frame_index; };
[[vk::push_constant]] ConstantBuffer<CustomDraw> draw;

[shader("vertex")]
VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID)
{
	VertexOutput v = forward_transform_vertex(vertex_id, draw.draw_id);
	v.position = mul_4x4(draw.vp, float4(v.world_pos, 1.0));
	v.position.z = min(v.position.z, v.position.w);
	return v;
}

[shader("fragment")]
void fragment_main(VertexOutput v, bool front : SV_IsFrontFace)
{
%s
}
)", prepass_check);
		}
		default:
			ERR_FAIL_V_MSG(String(), "Unknown custom forward pass.");
	}
}

String decal_pass_source(const YutrelShaderRenderConfig &p_cfg) {
	const String vertex_call = p_cfg.has_custom_vertex ? "evaluate_vertex(vin, g_material_params[material.param_index])" : "default_decal_vertex(vin)";
	const String color_expr = p_cfg.decal.color_blend == YutrelDecalBlendMode::STAIN
			? "float4(lerp(float3(1.0, 1.0, 1.0), saturate(sanitize_finite(d.base_color)), base_a), 1.0)"
			: "float4(saturate(sanitize_finite(d.base_color)), base_a)";
	return vformat(R"(
[[vk::push_constant]] ConstantBuffer<DecalDrawData> draw;

[shader("vertex")]
VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID)
{
	InstanceData instance = yutrel_instances[draw.draw_id];
	RasterMaterialData material = yutrel_materials[instance.material_id];
	DecalVertexInput vin = make_pulled_decal_vertex_input(vertex_id, instance, yutrel_frame);
	DecalVertexOutput vout = %s;
	return pack_decal_vertex_output(vout, instance, yutrel_frame);
}

struct DecalTargets
{
	float4 scene_color : SV_Target0;
	float4 gbuffer_a : SV_Target1;
	float4 gbuffer_b : SV_Target2;
	float4 gbuffer_c : SV_Target3;
};

[shader("fragment")]
DecalTargets fragment_main(VertexOutput v, bool front : SV_IsFrontFace)
{
	float3 view_dir = yutrel_frame.camera_forward.w != 0.0 ? yutrel_frame.camera_forward.xyz : yutrel_frame.camera_position.xyz - v.world_pos;
	float3 n = normalize_or(v.normal, float3(0.0, 1.0, 0.0));
	float3 t = normalize_or(v.tangent - n * dot(n, v.tangent), float3(0.0));
	float3 b = cross(n, t) * (dot(cross(n, t), v.binormal) < 0.0 ? -1.0 : 1.0);
	if (!front)
	{
		n = -n;
	}
	DecalInput din;
	din.world_pos = v.world_pos;
	din.view_dir_ws = normalize_or(view_dir, float3(0.0, 0.0, 1.0));
	din.normal_ws = n;
	din.tangent_ws = t;
	din.binormal_ws = b;
	din.uv0 = v.raw_uv;
	din.uv1 = v.uv2;
	din.vertex_color = v.raw_color;
	din.instance_color = v.instance_color;
	din.instance_custom = v.instance_custom;
	din.screen_pos = v.position.xy;
	din.frag_coord = v.position;
	din.frame_index = yutrel_frame.frame_index;
	din.time = yutrel_frame.time;
	din.is_front_face = front;
	din.has_temporal_aa = yutrel_frame.camera_position.w != 0.0;
	din.instance = yutrel_instances[draw.draw_id];
	din.frame = yutrel_frame;
	din.sampler = yutrel_linear_repeat;
	din.linear_clamp = yutrel_linear_clamp;
	din.point_clamp = yutrel_point_clamp;

	DecalOutput d = evaluate_decal(din, g_material_params[yutrel_materials[v.material_id].param_index]);
	float base_a = saturate(isfinite(d.alpha) ? d.alpha : 0.0);
	float nrm_a = d.normal_alpha >= 0.0 ? saturate(isfinite(d.normal_alpha) ? d.normal_alpha : 0.0) : base_a;
	float rma_a = d.rma_alpha >= 0.0 ? saturate(isfinite(d.rma_alpha) ? d.rma_alpha : 0.0) : base_a;
	float em_a = d.emissive_alpha >= 0.0 ? saturate(isfinite(d.emissive_alpha) ? d.emissive_alpha : 0.0) : base_a;
	if (d.discard_pixel || (base_a <= 0.0 && nrm_a <= 0.0 && rma_a <= 0.0 && em_a <= 0.0))
	{
		discard;
	}

	float3 out_n = normalize_or(sanitize_finite(d.normal_ws), n);
	float3 out_em = clamp(sanitize_finite(d.emissive), 0.0, 65504.0) * em_a;
	float rough = saturate(isfinite(d.roughness) ? d.roughness : 0.5);
	float metal = saturate(isfinite(d.metallic) ? d.metallic : 0.0);
	float spec = saturate(isfinite(d.specular) ? d.specular : 0.5);

	DecalTargets out_gb;
	out_gb.scene_color = float4(out_em, 0.0);
	out_gb.gbuffer_a = %s;
	out_gb.gbuffer_b = float4(out_n * 0.5 + 0.5, nrm_a);
	out_gb.gbuffer_c = float4(rough, metal, spec, rma_a);
	return out_gb;
}
)", vertex_call, color_expr);
}
} // namespace
#endif

Error compile_custom_material(const YutrelShaderSource &p_source, CustomPass p_pass, SlangCompilerService::SlangCompileResult &r_result) {
#ifdef MODULE_SLANG_ENABLED
	using Service = SlangCompilerService;
	Service::SlangCompileRequest request;
	HashMap<String, String> files;
	const bool forward = is_forward_pass(p_pass);
	const bool decal = is_decal_pass(p_pass);
	const bool light_function = is_light_function_pass(p_pass);
	const bool sky = is_sky_pass(p_pass);
	const bool volumetric_fog = is_volumetric_fog_pass(p_pass);
	const bool is_fwd_domain = p_source.render_config.domain == YutrelShaderDomain::FORWARD;
	const bool is_decal_domain = p_source.render_config.domain == YutrelShaderDomain::DECAL;
	const bool is_lf_domain = p_source.render_config.domain == YutrelShaderDomain::LIGHT_FUNCTION;
	const bool is_sky_domain = p_source.render_config.domain == YutrelShaderDomain::SKY;
	const bool is_vf_domain = p_source.render_config.domain == YutrelShaderDomain::VOLUMETRIC_FOG;
	if (light_function != is_lf_domain || forward != is_fwd_domain || decal != is_decal_domain || sky != is_sky_domain || volumetric_fog != is_vf_domain) {
		r_result.diagnostics = "Shader domain does not match requested custom pass.";
		return ERR_INVALID_PARAMETER;
	}
	request.module_path = "yutrel_pass_wrapper.slang";
	request.reflect_parameter_block = "g_material_params";
	request.reflect_function = (forward || decal || light_function || sky || volumetric_fog) ? "" : "evaluate_material";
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
	if (dir.is_empty()) {
		dir = ".";
	}
	files.insert(dir.path_join("yutrel_user_material.slang").simplify_path(), p_source.code);
	request.search_paths.push_back(dir);

#ifdef YUTREL_SHADER_SOURCE_DIR
	static const bool force_embedded = OS::get_singleton()->get_environment("YUTREL_FORCE_EMBEDDED_SHADERS") == "1";
	const String engine_dir = String::utf8(YUTREL_SHADER_SOURCE_DIR);
	if (!force_embedded && FileAccess::exists(engine_dir.path_join("custom_material_pass.slang"))) {
		request.search_paths.push_back(engine_dir);
		request.search_paths.push_back(engine_dir.path_join("lumen"));
		request.search_paths.push_back(engine_dir.path_join("materials"));
	} else
#endif
	{
		for (const auto &file : YutrelEmbeddedShaders::files) {
			files.insert(String::utf8(file.path), String::utf8(reinterpret_cast<const char *>(file.source), file.size));
		}
		request.search_paths.push_back(".");
		request.search_paths.push_back("lumen");
		request.search_paths.push_back("materials");
	}

	if (sky) {
		const String wrapper = R"(import common;
import yutrel_sky;
import yutrel_user_material;
[[vk::binding(0, 1)]] StructuredBuffer<MaterialParams> g_material_params;
)";
		files.insert(request.module_path, wrapper + sky_pass_source(p_pass));
	} else if (volumetric_fog) {
		const String wrapper = R"(import common;
import fog_common;
import yutrel_volumetric_fog;
import yutrel_user_material;
[[vk::binding(0, 1)]] StructuredBuffer<MaterialParams> g_material_params;
)";
		files.insert(request.module_path, wrapper + volumetric_fog_pass_source(p_pass));
	} else if (light_function) {
		const String wrapper = R"(import common;
import yutrel_light_function;
import yutrel_user_material;
[[vk::binding(0, 1)]] StructuredBuffer<MaterialParams> g_material_params;
)";
		files.insert(request.module_path, wrapper + light_function_pass_source(p_pass));
	} else if (decal) {
		const String wrapper = R"(import common;
import yutrel_decal;
import yutrel_user_material;
[[vk::binding(0, 1)]] StructuredBuffer<MaterialParams> g_material_params;
)";
		files.insert(request.module_path, wrapper + decal_pass_source(p_source.render_config));
	} else if (forward) {
		const bool is_rt_pass = p_pass == CustomPass::FORWARD_RT || p_pass == CustomPass::FORWARD_TRANSPARENT_RT;
		const String rt_bridge = is_rt_pass ? "__exported import yutrel_forward_rt_impl;\n" : "__exported import yutrel_forward_rt_stub;\n";
		files.insert(dir.path_join("yutrel_forward_rt.slang").simplify_path(), rt_bridge);
		const String wrapper = R"(import common;
import yutrel_forward;
import yutrel_user_material;
[[vk::binding(0, 1)]] StructuredBuffer<MaterialParams> g_material_params;
)";
		files.insert(request.module_path, wrapper + forward_pass_source(p_pass, p_source.render_config));
	} else {
		const String wrapper = R"(import common;
import yutrel_user_material;
import custom_material_pass;
[[vk::binding(0, 1)]] StructuredBuffer<MaterialParams> g_material_params;
)";
		files.insert(request.module_path, wrapper + custom_pass_source(p_pass, p_source.render_config));
	}
	return Service::compile_slang_to_spirv(request, r_result);
#else
	r_result.diagnostics = "Custom materials require the Slang compiler.";
	return ERR_UNAVAILABLE;
#endif
}

bool YutrelCustomProgram::compile(const YutrelShaderSource &p_source, CustomPass p_pass, RID p_id) {
	version = p_source.version;
	SlangCompilerService::SlangCompileResult result;
	Error error = YutrelShaderRegistry::compile_pass(p_id, p_source, p_pass, result);
	ERR_FAIL_COND_V_MSG(error != OK, false, result.diagnostics);
	Vector<RD::ShaderStageSPIRVData> stages;
	for (const auto &entry : result.entry_points) {
		RD::ShaderStage stage = RD::SHADER_STAGE_FRAGMENT;
		if (entry.stage == SlangCompilerService::ShaderStage::VERTEX) {
			stage = RD::SHADER_STAGE_VERTEX;
		} else if (entry.stage == SlangCompilerService::ShaderStage::COMPUTE) {
			stage = RD::SHADER_STAGE_COMPUTE;
		}
		stages.push_back({ stage, entry.spirv });
	}
	shader = RD::get_singleton()->shader_create_from_spirv(stages, vformat("Yutrel %s pass %d", p_source.path, int(p_pass)));
	reflection = std::move(result.reflection);
	return shader.is_valid();
}

RID YutrelCustomProgram::get_compute_pipeline() {
	if (shader.is_null()) {
		return RID();
	}
	if (compute_pipeline.is_null()) {
		compute_pipeline = RD::get_singleton()->compute_pipeline_create(shader);
	}
	return compute_pipeline;
}

namespace {
RD::CompareOperator to_rd_depth_compare(YutrelDepthCompare p_cmp) {
	// Yutrel uses reversed-Z (near = 1.0, far = 0.0).
	switch (p_cmp) {
		case YutrelDepthCompare::LESS_EQUAL:
			return RD::COMPARE_OP_GREATER_OR_EQUAL;
		case YutrelDepthCompare::EQUAL:
			return RD::COMPARE_OP_EQUAL;
		case YutrelDepthCompare::LESS:
			return RD::COMPARE_OP_GREATER;
		case YutrelDepthCompare::ALWAYS:
			return RD::COMPARE_OP_ALWAYS;
		case YutrelDepthCompare::GREATER_EQUAL:
			return RD::COMPARE_OP_LESS_OR_EQUAL;
		case YutrelDepthCompare::GREATER:
			return RD::COMPARE_OP_LESS;
	}
	return RD::COMPARE_OP_GREATER_OR_EQUAL;
}

RD::CompareOperator to_rd_compare(YutrelCompareOp p_cmp) {
	switch (p_cmp) {
		case YutrelCompareOp::ALWAYS:
			return RD::COMPARE_OP_ALWAYS;
		case YutrelCompareOp::NEVER:
			return RD::COMPARE_OP_NEVER;
		case YutrelCompareOp::EQUAL:
			return RD::COMPARE_OP_EQUAL;
		case YutrelCompareOp::NOT_EQUAL:
			return RD::COMPARE_OP_NOT_EQUAL;
		case YutrelCompareOp::LESS:
			return RD::COMPARE_OP_LESS;
		case YutrelCompareOp::LESS_EQUAL:
			return RD::COMPARE_OP_LESS_OR_EQUAL;
		case YutrelCompareOp::GREATER:
			return RD::COMPARE_OP_GREATER;
		case YutrelCompareOp::GREATER_EQUAL:
			return RD::COMPARE_OP_GREATER_OR_EQUAL;
	}
	return RD::COMPARE_OP_ALWAYS;
}

RD::StencilOperation to_rd_stencil_op(YutrelStencilOp p_op) {
	switch (p_op) {
		case YutrelStencilOp::KEEP:
			return RD::STENCIL_OP_KEEP;
		case YutrelStencilOp::ZERO:
			return RD::STENCIL_OP_ZERO;
		case YutrelStencilOp::REPLACE:
			return RD::STENCIL_OP_REPLACE;
		case YutrelStencilOp::INCREMENT_CLAMP:
			return RD::STENCIL_OP_INCREMENT_AND_CLAMP;
		case YutrelStencilOp::DECREMENT_CLAMP:
			return RD::STENCIL_OP_DECREMENT_AND_CLAMP;
		case YutrelStencilOp::INVERT:
			return RD::STENCIL_OP_INVERT;
		case YutrelStencilOp::INCREMENT_WRAP:
			return RD::STENCIL_OP_INCREMENT_AND_WRAP;
		case YutrelStencilOp::DECREMENT_WRAP:
			return RD::STENCIL_OP_DECREMENT_AND_WRAP;
	}
	return RD::STENCIL_OP_KEEP;
}

RD::PipelineColorBlendState::Attachment to_rd_blend_attachment(const YutrelPassRenderState &p_state) {
	RD::PipelineColorBlendState::Attachment a;
	a.write_r = a.write_g = a.write_b = a.write_a = p_state.color_write;
	switch (p_state.blend) {
		case YutrelForwardBlendMode::OPAQUE:
			a.enable_blend = false;
			break;
		case YutrelForwardBlendMode::ALPHA:
			a.enable_blend = true;
			a.src_color_blend_factor = RD::BLEND_FACTOR_SRC_ALPHA;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			a.color_blend_op = RD::BLEND_OP_ADD;
			a.src_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			a.alpha_blend_op = RD::BLEND_OP_ADD;
			break;
		case YutrelForwardBlendMode::PREMULTIPLIED:
			a.enable_blend = true;
			a.src_color_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			a.color_blend_op = RD::BLEND_OP_ADD;
			a.src_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			a.alpha_blend_op = RD::BLEND_OP_ADD;
			break;
		case YutrelForwardBlendMode::MULTIPLY:
			a.enable_blend = true;
			a.src_color_blend_factor = RD::BLEND_FACTOR_ZERO;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_SRC_COLOR;
			a.color_blend_op = RD::BLEND_OP_ADD;
			a.src_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.alpha_blend_op = RD::BLEND_OP_ADD;
			break;
		case YutrelForwardBlendMode::ADD:
			a.enable_blend = true;
			a.src_color_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE;
			a.color_blend_op = RD::BLEND_OP_ADD;
			a.src_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.alpha_blend_op = RD::BLEND_OP_ADD;
			break;
		case YutrelForwardBlendMode::SUB:
			a.enable_blend = true;
			a.src_color_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE;
			a.color_blend_op = RD::BLEND_OP_REVERSE_SUBTRACT;
			a.src_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.alpha_blend_op = RD::BLEND_OP_ADD;
			break;
		case YutrelForwardBlendMode::NONE:
			a.enable_blend = true;
			a.src_color_blend_factor = RD::BLEND_FACTOR_ZERO;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE;
			a.color_blend_op = RD::BLEND_OP_ADD;
			a.src_alpha_blend_factor = RD::BLEND_FACTOR_ZERO;
			a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.alpha_blend_op = RD::BLEND_OP_ADD;
			break;
	}
	return a;
}
} // namespace

RID YutrelCustomProgram::get_state_pipeline(RD::VertexFormatID p_vertex_format, RD::FramebufferFormatID p_fb_format,
		const YutrelPassRenderState &p_state, uint32_t p_color_attachment_count, bool p_transparent_reactive) {
	if (shader.is_null()) {
		return RID();
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_COND_V(!rd->has_feature(RD::SUPPORTS_EXTENDED_DYNAMIC_STATE), RID());

	// Cull, front-face, depth test/write/compare, and stencil state are all dynamic via EDS1 + Vulkan 1.0 stencil dynamic states.
	uint64_t key = (uint64_t(p_state.blend) << 1) | uint64_t(p_state.color_write);
	key ^= uint64_t(p_vertex_format) * 1099511628211ull;
	key ^= uint64_t(p_fb_format) * 0x9e3779b97f4a7c15ull;
	key ^= (uint64_t(p_color_attachment_count) << 56) ^ (uint64_t(p_transparent_reactive) << 63);
	if (const RID *cached = state_pipelines.getptr(key); cached && cached->is_valid()) {
		return *cached;
	}

	RD::PipelineRasterizationState raster;
	raster.front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;
	raster.cull_mode = RD::POLYGON_CULL_BACK;

	RD::PipelineDepthStencilState depth;
	depth.enable_depth_test = true;
	depth.enable_depth_write = true;
	depth.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;

	RD::PipelineColorBlendState blend;
	if (p_color_attachment_count > 0) {
		blend.attachments.resize(p_color_attachment_count);
		if (p_transparent_reactive && p_color_attachment_count == 2) {
			blend.attachments.write[0] = to_rd_blend_attachment(p_state);
			auto &reactive = blend.attachments.write[1];
			reactive.enable_blend = true;
			reactive.color_blend_op = reactive.alpha_blend_op = RD::BLEND_OP_MAXIMUM;
			reactive.src_color_blend_factor = reactive.dst_color_blend_factor = RD::BLEND_FACTOR_ONE;
			reactive.src_alpha_blend_factor = reactive.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			reactive.write_r = reactive.write_g = reactive.write_b = reactive.write_a = p_state.color_write;
		} else if (p_color_attachment_count == 1) {
			blend.attachments.write[0] = to_rd_blend_attachment(p_state);
		} else {
			for (uint32_t i = 0; i < p_color_attachment_count; ++i) {
				auto &a = blend.attachments.write[i];
				a.enable_blend = false;
				a.write_r = a.write_g = a.write_b = a.write_a = p_state.color_write;
			}
		}
	}

	const BitField<RD::PipelineDynamicStateFlags> dynamic_states =
			RD::DYNAMIC_STATE_CULL_MODE |
			RD::DYNAMIC_STATE_FRONT_FACE |
			RD::DYNAMIC_STATE_DEPTH_TEST_ENABLE |
			RD::DYNAMIC_STATE_DEPTH_WRITE_ENABLE |
			RD::DYNAMIC_STATE_DEPTH_COMPARE_OP |
			RD::DYNAMIC_STATE_STENCIL_TEST_ENABLE |
			RD::DYNAMIC_STATE_STENCIL_OP |
			RD::DYNAMIC_STATE_STENCIL_COMPARE_MASK |
			RD::DYNAMIC_STATE_STENCIL_WRITE_MASK |
			RD::DYNAMIC_STATE_STENCIL_REFERENCE;

	const RID pipeline = rd->render_pipeline_create(shader, p_fb_format, p_vertex_format, RD::RENDER_PRIMITIVE_TRIANGLES, raster, {}, depth, blend, dynamic_states, 0);
	ERR_FAIL_COND_V(pipeline.is_null(), RID());
	state_pipelines.insert(key, pipeline);
	return pipeline;
}

RID YutrelCustomProgram::get_decal_pipeline(RD::VertexFormatID p_vertex_format, RD::FramebufferFormatID p_fb_format, const YutrelDecalRenderState &p_state) {
	if (shader.is_null()) {
		return RID();
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_COND_V(!rd->has_feature(RD::SUPPORTS_EXTENDED_DYNAMIC_STATE), RID());

	uint64_t key = (1ull << 62) | uint64_t(p_state.write_mask_bits()) | (uint64_t(p_state.color_blend) << 8);
	key ^= uint64_t(p_vertex_format) * 1099511628211ull;
	key ^= uint64_t(p_fb_format) * 0x9e3779b97f4a7c15ull;
	if (const RID *cached = state_pipelines.getptr(key); cached && cached->is_valid()) {
		return *cached;
	}

	RD::PipelineRasterizationState raster;
	raster.front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;
	raster.cull_mode = RD::POLYGON_CULL_BACK;
	raster.depth_bias_enabled = true;

	RD::PipelineDepthStencilState depth;
	depth.enable_depth_test = true;
	depth.enable_depth_write = false;
	depth.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;

	// 4 GBuffer MRTs: scene_color (emissive), gbuffer_a (base_color, protect .a=ao),
	// gbuffer_b (normal, protect .a=aux), gbuffer_c (rough/metal/spec, protect .a=shading_model_id).
	// gbuffer_d and velocity are intentionally NOT bound to the decal framebuffer.
	RD::PipelineColorBlendState blend;
	blend.attachments.resize(4);

	// Attachment 0: scene_color (additive HDR emissive; .a preserved).
	{
		auto &a = blend.attachments.write[0];
		a.enable_blend = true;
		a.src_color_blend_factor = RD::BLEND_FACTOR_ONE;
		a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE;
		a.color_blend_op = RD::BLEND_OP_ADD;
		a.src_alpha_blend_factor = RD::BLEND_FACTOR_ZERO;
		a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
		a.alpha_blend_op = RD::BLEND_OP_ADD;
		a.write_r = a.write_g = a.write_b = p_state.write_emissive;
		a.write_a = false;
	}

	// Attachment 1: gbuffer_a (sRGB hardware linear alpha or stain multiply; .a=material_ao preserved).
	{
		auto &a = blend.attachments.write[1];
		a.enable_blend = true;
		if (p_state.color_blend == YutrelDecalBlendMode::STAIN) {
			a.src_color_blend_factor = RD::BLEND_FACTOR_ZERO;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_SRC_COLOR;
		} else {
			a.src_color_blend_factor = RD::BLEND_FACTOR_SRC_ALPHA;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		}
		a.color_blend_op = RD::BLEND_OP_ADD;
		a.src_alpha_blend_factor = RD::BLEND_FACTOR_ZERO;
		a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
		a.alpha_blend_op = RD::BLEND_OP_ADD;
		a.write_r = a.write_g = a.write_b = p_state.write_color;
		a.write_a = false;
	}

	// Attachment 2: gbuffer_b (linear 3D world normal; .a=gbuffer_b_aux preserved).
	{
		auto &a = blend.attachments.write[2];
		a.enable_blend = true;
		a.src_color_blend_factor = RD::BLEND_FACTOR_SRC_ALPHA;
		a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		a.color_blend_op = RD::BLEND_OP_ADD;
		a.src_alpha_blend_factor = RD::BLEND_FACTOR_ZERO;
		a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
		a.alpha_blend_op = RD::BLEND_OP_ADD;
		a.write_r = a.write_g = a.write_b = p_state.write_normal;
		a.write_a = false;
	}

	// Attachment 3: gbuffer_c (r=roughness, g=metallic, b=specular; .a=shading_model_id STRICTLY preserved).
	{
		auto &a = blend.attachments.write[3];
		a.enable_blend = true;
		a.src_color_blend_factor = RD::BLEND_FACTOR_SRC_ALPHA;
		a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		a.color_blend_op = RD::BLEND_OP_ADD;
		a.src_alpha_blend_factor = RD::BLEND_FACTOR_ZERO;
		a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
		a.alpha_blend_op = RD::BLEND_OP_ADD;
		a.write_r = p_state.write_roughness;
		a.write_g = p_state.write_metallic;
		a.write_b = p_state.write_specular;
		a.write_a = false;
	}

	const BitField<RD::PipelineDynamicStateFlags> dynamic_states =
			RD::DYNAMIC_STATE_CULL_MODE |
			RD::DYNAMIC_STATE_FRONT_FACE |
			RD::DYNAMIC_STATE_DEPTH_TEST_ENABLE |
			RD::DYNAMIC_STATE_DEPTH_WRITE_ENABLE |
			RD::DYNAMIC_STATE_DEPTH_COMPARE_OP |
			RD::DYNAMIC_STATE_DEPTH_BIAS |
			RD::DYNAMIC_STATE_STENCIL_TEST_ENABLE |
			RD::DYNAMIC_STATE_STENCIL_OP |
			RD::DYNAMIC_STATE_STENCIL_COMPARE_MASK |
			RD::DYNAMIC_STATE_STENCIL_WRITE_MASK |
			RD::DYNAMIC_STATE_STENCIL_REFERENCE;

	const RID pipeline = rd->render_pipeline_create(shader, p_fb_format, p_vertex_format, RD::RENDER_PRIMITIVE_TRIANGLES, raster, {}, depth, blend, dynamic_states, 0);
	ERR_FAIL_COND_V(pipeline.is_null(), RID());
	state_pipelines.insert(key, pipeline);
	return pipeline;
}

void YutrelCustomProgram::apply_forward_dynamic_state(RD::DrawListID p_list, const YutrelPassRenderState &p_state, bool p_mirrored, YutrelForwardDynamicStateTracker &r_tracker) {
	RD *rd = RD::get_singleton();
	RD::PolygonCullMode cull_mode = RD::POLYGON_CULL_BACK;
	switch (p_state.cull) {
		case YutrelCullMode::BACK:
			cull_mode = RD::POLYGON_CULL_BACK;
			break;
		case YutrelCullMode::FRONT:
			cull_mode = RD::POLYGON_CULL_FRONT;
			break;
		case YutrelCullMode::DISABLED:
			cull_mode = RD::POLYGON_CULL_DISABLED;
			break;
	}
	const RD::PolygonFrontFace front_face = p_mirrored ? RD::POLYGON_FRONT_FACE_COUNTER_CLOCKWISE : RD::POLYGON_FRONT_FACE_CLOCKWISE;
	const bool depth_write = p_state.depth_write;
	const RD::CompareOperator depth_compare = to_rd_depth_compare(p_state.depth_test);
	const bool depth_test = (p_state.depth_test != YutrelDepthCompare::ALWAYS) || depth_write;
	const bool stencil_enabled = p_state.stencil.enabled;
	const RD::StencilOperation stencil_fail = stencil_enabled ? to_rd_stencil_op(p_state.stencil.fail_op) : RD::STENCIL_OP_KEEP;
	const RD::StencilOperation stencil_pass = stencil_enabled ? to_rd_stencil_op(p_state.stencil.pass_op) : RD::STENCIL_OP_KEEP;
	const RD::StencilOperation stencil_depth_fail = stencil_enabled ? to_rd_stencil_op(p_state.stencil.depth_fail_op) : RD::STENCIL_OP_KEEP;
	const RD::CompareOperator stencil_compare = stencil_enabled ? to_rd_compare(p_state.stencil.compare_op) : RD::COMPARE_OP_ALWAYS;
	const uint32_t stencil_read_mask = stencil_enabled ? uint32_t(p_state.stencil.read_mask) : 0xFFu;
	const uint32_t stencil_write_mask = stencil_enabled ? uint32_t(p_state.stencil.write_mask) : 0xFFu;
	const uint32_t stencil_reference = stencil_enabled ? uint32_t(p_state.stencil.reference) : 0u;

	const bool force = !r_tracker.initialized;
	if (force || cull_mode != r_tracker.cull_mode) {
		rd->draw_list_set_cull_mode(p_list, cull_mode);
		r_tracker.cull_mode = cull_mode;
	}
	if (force || front_face != r_tracker.front_face) {
		rd->draw_list_set_front_face(p_list, front_face);
		r_tracker.front_face = front_face;
	}
	if (force || depth_test != r_tracker.depth_test) {
		rd->draw_list_set_depth_test_enable(p_list, depth_test);
		r_tracker.depth_test = depth_test;
	}
	if (force || depth_write != r_tracker.depth_write) {
		rd->draw_list_set_depth_write_enable(p_list, depth_write);
		r_tracker.depth_write = depth_write;
	}
	if (force || depth_compare != r_tracker.depth_compare) {
		rd->draw_list_set_depth_compare_op(p_list, depth_compare);
		r_tracker.depth_compare = depth_compare;
	}
	if (force || stencil_enabled != r_tracker.stencil_enabled) {
		rd->draw_list_set_stencil_test_enable(p_list, stencil_enabled);
		r_tracker.stencil_enabled = stencil_enabled;
	}
	if (force || stencil_fail != r_tracker.stencil_fail || stencil_pass != r_tracker.stencil_pass ||
			stencil_depth_fail != r_tracker.stencil_depth_fail || stencil_compare != r_tracker.stencil_compare) {
		rd->draw_list_set_stencil_op(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_fail, stencil_pass, stencil_depth_fail, stencil_compare);
		r_tracker.stencil_fail = stencil_fail;
		r_tracker.stencil_pass = stencil_pass;
		r_tracker.stencil_depth_fail = stencil_depth_fail;
		r_tracker.stencil_compare = stencil_compare;
	}
	if (force || stencil_read_mask != r_tracker.stencil_read_mask) {
		rd->draw_list_set_stencil_compare_mask(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_read_mask);
		r_tracker.stencil_read_mask = stencil_read_mask;
	}
	if (force || stencil_write_mask != r_tracker.stencil_write_mask) {
		rd->draw_list_set_stencil_write_mask(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_write_mask);
		r_tracker.stencil_write_mask = stencil_write_mask;
	}
	if (force || stencil_reference != r_tracker.stencil_reference) {
		rd->draw_list_set_stencil_reference(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_reference);
		r_tracker.stencil_reference = stencil_reference;
	}
	r_tracker.initialized = true;
}

void YutrelCustomProgram::apply_decal_dynamic_state(RD::DrawListID p_list, const YutrelDecalRenderState &p_state, bool p_mirrored, YutrelDecalDynamicStateTracker &r_tracker) {
	RD *rd = RD::get_singleton();
	RD::PolygonCullMode cull_mode = RD::POLYGON_CULL_BACK;
	switch (p_state.cull) {
		case YutrelCullMode::BACK:
			cull_mode = RD::POLYGON_CULL_BACK;
			break;
		case YutrelCullMode::FRONT:
			cull_mode = RD::POLYGON_CULL_FRONT;
			break;
		case YutrelCullMode::DISABLED:
			cull_mode = RD::POLYGON_CULL_DISABLED;
			break;
	}
	const RD::PolygonFrontFace front_face = p_mirrored ? RD::POLYGON_FRONT_FACE_COUNTER_CLOCKWISE : RD::POLYGON_FRONT_FACE_CLOCKWISE;
	const RD::CompareOperator depth_compare = to_rd_depth_compare(p_state.depth_test);
	const bool depth_test = p_state.depth_test != YutrelDepthCompare::ALWAYS;
	const bool stencil_enabled = p_state.stencil.enabled;
	const RD::StencilOperation stencil_fail = stencil_enabled ? to_rd_stencil_op(p_state.stencil.fail_op) : RD::STENCIL_OP_KEEP;
	const RD::StencilOperation stencil_pass = stencil_enabled ? to_rd_stencil_op(p_state.stencil.pass_op) : RD::STENCIL_OP_KEEP;
	const RD::StencilOperation stencil_depth_fail = stencil_enabled ? to_rd_stencil_op(p_state.stencil.depth_fail_op) : RD::STENCIL_OP_KEEP;
	const RD::CompareOperator stencil_compare = stencil_enabled ? to_rd_compare(p_state.stencil.compare_op) : RD::COMPARE_OP_ALWAYS;
	const uint32_t stencil_read_mask = stencil_enabled ? uint32_t(p_state.stencil.read_mask) : 0xFFu;
	const uint32_t stencil_write_mask = stencil_enabled ? uint32_t(p_state.stencil.write_mask) : 0xFFu;
	const uint32_t stencil_reference = stencil_enabled ? uint32_t(p_state.stencil.reference) : 0u;

	const bool force = !r_tracker.initialized;
	if (force) {
		// Decals strictly never write to the depth buffer.
		rd->draw_list_set_depth_write_enable(p_list, false);
	}
	if (force || cull_mode != r_tracker.cull_mode) {
		rd->draw_list_set_cull_mode(p_list, cull_mode);
		r_tracker.cull_mode = cull_mode;
	}
	if (force || front_face != r_tracker.front_face) {
		rd->draw_list_set_front_face(p_list, front_face);
		r_tracker.front_face = front_face;
	}
	if (force || depth_test != r_tracker.depth_test) {
		rd->draw_list_set_depth_test_enable(p_list, depth_test);
		r_tracker.depth_test = depth_test;
	}
	if (force || depth_compare != r_tracker.depth_compare) {
		rd->draw_list_set_depth_compare_op(p_list, depth_compare);
		r_tracker.depth_compare = depth_compare;
	}
	if (force || p_state.depth_bias != r_tracker.depth_bias || p_state.slope_bias != r_tracker.slope_bias) {
		rd->draw_list_set_depth_bias(p_list, p_state.depth_bias, 0.0f, p_state.slope_bias);
		r_tracker.depth_bias = p_state.depth_bias;
		r_tracker.slope_bias = p_state.slope_bias;
	}
	if (force || stencil_enabled != r_tracker.stencil_enabled) {
		rd->draw_list_set_stencil_test_enable(p_list, stencil_enabled);
		r_tracker.stencil_enabled = stencil_enabled;
	}
	if (force || stencil_fail != r_tracker.stencil_fail || stencil_pass != r_tracker.stencil_pass ||
			stencil_depth_fail != r_tracker.stencil_depth_fail || stencil_compare != r_tracker.stencil_compare) {
		rd->draw_list_set_stencil_op(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_fail, stencil_pass, stencil_depth_fail, stencil_compare);
		r_tracker.stencil_fail = stencil_fail;
		r_tracker.stencil_pass = stencil_pass;
		r_tracker.stencil_depth_fail = stencil_depth_fail;
		r_tracker.stencil_compare = stencil_compare;
	}
	if (force || stencil_read_mask != r_tracker.stencil_read_mask) {
		rd->draw_list_set_stencil_compare_mask(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_read_mask);
		r_tracker.stencil_read_mask = stencil_read_mask;
	}
	if (force || stencil_write_mask != r_tracker.stencil_write_mask) {
		rd->draw_list_set_stencil_write_mask(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_write_mask);
		r_tracker.stencil_write_mask = stencil_write_mask;
	}
	if (force || stencil_reference != r_tracker.stencil_reference) {
		rd->draw_list_set_stencil_reference(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_reference);
		r_tracker.stencil_reference = stencil_reference;
	}
	r_tracker.initialized = true;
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

RID YutrelCustomProgram::material_set(RID p_param_buffer, YutrelMaterialBridge &p_bridge) const {
	const bool uses_params = reflection.uses(1, 0);
	const bool uses_textures = reflection.uses(1, 1);
	const bool uses_texture_arrays = reflection.uses(1, 2);
	const bool uses_textures_3d = reflection.uses(1, 3);
	if (!uses_params && !uses_textures && !uses_texture_arrays && !uses_textures_3d) {
		return RID();
	}
	RD *rd = RD::get_singleton();
	const uint64_t tex_gen = uses_textures ? p_bridge.get_bindless_texture_generation() : 0;
	const uint64_t tex_array_gen = uses_texture_arrays ? p_bridge.get_bindless_texture_array_generation() : 0;
	const uint64_t tex_3d_gen = uses_textures_3d ? p_bridge.get_bindless_texture_3d_generation() : 0;
	const RID effective_buf = uses_params ? p_param_buffer : RID();
	if (cached_material_set.is_valid() && cached_param_buffer == effective_buf && cached_texture_gen == tex_gen &&
			cached_texture_array_gen == tex_array_gen && cached_texture_3d_gen == tex_3d_gen && rd->uniform_set_is_valid(cached_material_set)) {
		return cached_material_set;
	}
	if (cached_material_set.is_valid()) {
		if (rd->uniform_set_is_valid(cached_material_set)) {
			rd->free_rid(cached_material_set);
		}
		cached_material_set = RID();
	}
	LocalVector<RD::Uniform> uniforms;
	if (uses_params) {
		ERR_FAIL_COND_V(effective_buf.is_null(), RID());
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, effective_buf));
	}
	if (uses_textures) {
		RD::Uniform tex_uniform;
		tex_uniform.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
		tex_uniform.binding = 1;
		for (const RID &tex : p_bridge.get_bindless_textures()) {
			tex_uniform.append_id(tex);
		}
		uniforms.push_back(std::move(tex_uniform));
	}
	if (uses_texture_arrays) {
		RD::Uniform arr_uniform;
		arr_uniform.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
		arr_uniform.binding = 2;
		for (const RID &tex : p_bridge.get_bindless_texture_arrays()) {
			arr_uniform.append_id(tex);
		}
		uniforms.push_back(std::move(arr_uniform));
	}
	if (uses_textures_3d) {
		RD::Uniform t3d_uniform;
		t3d_uniform.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
		t3d_uniform.binding = 3;
		for (const RID &tex : p_bridge.get_bindless_textures_3d()) {
			t3d_uniform.append_id(tex);
		}
		uniforms.push_back(std::move(t3d_uniform));
	}
	cached_material_set = rd->uniform_set_create(uniforms, shader, 1);
	cached_param_buffer = effective_buf;
	cached_texture_gen = tex_gen;
	cached_texture_array_gen = tex_array_gen;
	cached_texture_3d_gen = tex_3d_gen;
	return cached_material_set;
}

YutrelCustomProgram::~YutrelCustomProgram() {
	if (RD *rd = RD::get_singleton()) {
		if (cached_material_set.is_valid() && rd->uniform_set_is_valid(cached_material_set)) {
			rd->free_rid(cached_material_set);
		}
		cached_material_set = RID();
		for (const KeyValue<uint64_t, RID> &E : state_pipelines) {
			if (E.value.is_valid()) {
				rd->free_rid(E.value);
			}
		}
		state_pipelines.clear();
		if (compute_pipeline.is_valid()) {
			rd->free_rid(compute_pipeline);
		}
		compute_pipeline = RID();
		if (shader.is_valid()) {
			rd->free_rid(shader);
		}
	}
}

} // namespace RendererSceneRenderImplementation
