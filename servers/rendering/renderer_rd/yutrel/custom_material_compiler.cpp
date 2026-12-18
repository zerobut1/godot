/**************************************************************************/
/*  custom_material_compiler.cpp                                          */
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

#include "custom_material_compiler.h"

#include "shader_paths.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/object/message_queue.h"
#include "core/os/os.h"

#include "modules/modules_enabled.gen.h"

#include <filesystem>
#ifdef MODULE_SLANG_ENABLED
#include "servers/rendering/renderer_rd/shaders/yutrel/yutrel_embedded_shaders.gen.h"
#endif

namespace yutrel {

// Godot file timestamps have second precision. Preserve the native resolution for rapid editor saves.
static uint64_t shader_mtime(const String &p_path) {
	const String path = ProjectSettings::get_singleton()->globalize_path(p_path);
	std::error_code error;
	const auto stamp = std::filesystem::last_write_time(std::filesystem::path(path.utf16().get_data()), error);
	return error ? 0 : uint64_t(stamp.time_since_epoch().count());
}

void ShaderRegistry::publish(RID p_id, const ShaderSource &p_source, const CompileResult &p_initial, CustomPass p_initial_pass) {
	MutexLock lock(mutex);
	Entry &entry = sources[p_id];
	entry.source = p_source;
	entry.passes.clear();
	entry.passes.insert(p_initial_pass, p_initial);
	watched.erase(p_id);
}

bool ShaderRegistry::get(RID p_id, ShaderSource &r_source) {
	MutexLock lock(mutex);
	const auto *source = sources.getptr(p_id);
	if (source) {
		r_source = source->source;
	}
	return source != nullptr;
}

uint64_t ShaderRegistry::get_version(RID p_id) {
	MutexLock lock(mutex);
	const Entry *entry = sources.getptr(p_id);
	return entry ? entry->source.version : 0;
}

bool ShaderRegistry::get_reflection(RID p_id, SlangCompilerService::SlangMaterialReflection &r_reflection, uint64_t &r_version) {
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

void ShaderRegistry::set_standard_shader_rid(RID p_id) {
	MutexLock lock(mutex);
	standard_shader_rid = p_id;
}

void ShaderRegistry::set_standard_shader_provider(RID (*p_provider)()) {
	MutexLock lock(mutex);
	standard_shader_provider = p_provider;
}

RID ShaderRegistry::get_standard_shader_rid() {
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

bool ShaderRegistry::load_builtin_material_source(const char *p_filename, String &r_code, String &r_path) {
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

Error ShaderRegistry::compile_pass(RID p_id, const ShaderSource &p_source, CustomPass p_pass, CompileResult &r_result) {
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

void ShaderRegistry::erase(RID p_id) {
	MutexLock lock(mutex);
	sources.erase(p_id);
	watched.erase(p_id);
}

void ShaderRegistry::watch(RID p_id, const Vector<String> &p_paths, uint64_t p_version) {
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

void ShaderRegistry::poll() {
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
	bool geom_front = geom_mirrored ? !front : front;
	bool cull_front = (mat.flags & CULL_FRONT) != 0;
	if ((mat.flags & DOUBLE_SIDED) == 0 && (cull_front ? geom_front : !geom_front)) discard;
	SurfaceData s = camera_surface(v, geom_front);
	if (s.alpha <= 0.0 || ((mat.flags & ALPHA_SCISSOR) != 0 && s.alpha < mat.alpha_scissor_threshold)) discard;
	return shade_transparent_surface(v, s, v.world_pos, shadows, %s);
}
)", p_shadow_import, p_indirect_import, pulled_camera_pass_source(p_has_custom_vertex), p_shadows, p_indirect);
}

String custom_pass_source(CustomPass p_pass, const ShaderRenderConfig &p_cfg) {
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
	bool geom_front = (materials[v.material_id].flags & CULL_FRONT) != 0 ? !front : front;
	if (scissor && camera_surface(v, geom_front).alpha < materials[v.material_id].alpha_scissor_threshold) discard;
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
	bool geom_front = (materials[v.material_id].flags & CULL_FRONT) != 0 ? !front : front;
	SurfaceData s = camera_surface(v, geom_front);
	if (scissor && s.alpha < materials[v.material_id].alpha_scissor_threshold) discard;
	return encode_gbuffer(s, motion_vector_3d(v.curr_clip, v.prev_clip), frame.transparent_bg != 0u);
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
		bool geom_front = (material.flags & CULL_FRONT) != 0 ? !front : front;
		SurfaceData s = evaluate_custom_surface(v, geom_front, material, normalize_or(draw.vp[2].xyz, float3(0, 0, 1)),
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
		bool geom_front = (material.flags & CULL_FRONT) != 0 ? !front : front;
		SurfaceData s = evaluate_custom_surface(v, geom_front, material, normalize_or(draw.vp[2].xyz, float3(0, 0, 1)),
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
	}
	ERR_FAIL_V_MSG(String(), "Unknown custom material pass.");
}

bool is_forward_pass(CustomPass p_pass) {
	return p_pass == CustomPass::FORWARD_PREPASS || p_pass == CustomPass::FORWARD || p_pass == CustomPass::FORWARD_RT ||
			p_pass == CustomPass::FORWARD_TRANSPARENT || p_pass == CustomPass::FORWARD_TRANSPARENT_RT || p_pass == CustomPass::FORWARD_SHADOW;
}

bool is_light_function_pass(CustomPass p_pass) {
	return p_pass == CustomPass::LIGHT_FUNCTION_SCREEN || p_pass == CustomPass::LIGHT_FUNCTION_WORLD_CACHE ||
			p_pass == CustomPass::LIGHT_FUNCTION_REFLECTION || p_pass == CustomPass::LIGHT_FUNCTION_VOLUMETRIC;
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
	result.color = float4(clamp(sanitize_finite(color), 0.0, 65504.0), 0.0);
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
		case CustomPass::LIGHT_FUNCTION_WORLD_CACHE:
			return R"(
import lumen_world_cache;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> lf_frame;
[[vk::binding(1, 0)]] ConstantBuffer<WorldCacheParams> lf_cache;
[[vk::binding(2, 0)]] StructuredBuffer<WorldCacheLightQueue> lf_queue;
[[vk::binding(3, 0)]] StructuredBuffer<WorldCacheLightSample> lf_samples;
[[vk::binding(4, 0)]] RWStructuredBuffer<uint4> lf_sums;
[[vk::binding(5, 0)]] SamplerState lf_linear_repeat;
[[vk::binding(6, 0)]] SamplerState lf_linear_clamp;

struct LightFunctionWorldCacheParams
{
	float3 light_dir;
	uint light_index;
};
[[vk::push_constant]] ConstantBuffer<LightFunctionWorldCacheParams> lf_params;

[shader("compute")]
[numthreads(64, 1, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	if (tid.x >= lf_queue[0].count)
		return;
	WorldCacheLightSample work = lf_samples[tid.x];
	if (work.light_index != lf_params.light_index)
		return;

	float3 normal = unpack_octahedral_normal(float2(work.packed_normal & 65535u, work.packed_normal >> 16) / 65535.0);
	LightFunctionInput lf_in;
	lf_in.world_pos = work.world;
	world_cache_footprint(lf_cache, work.world, normal, lf_in.world_ddx, lf_in.world_ddy);
	lf_in.light_dir = lf_params.light_dir;
	lf_in.camera_pos = lf_frame.camera_position.xyz;
	lf_in.camera_distance = length(work.world - lf_in.camera_pos);
	lf_in.screen_uv = float2(0.5);
	lf_in.frame_index = lf_frame.frame_index;
	lf_in.time = lf_frame.time;
	lf_in.is_world_pass = true;
	lf_in.sampler = lf_linear_repeat;
	lf_in.linear_clamp = lf_linear_clamp;
	float factor = light_function_to_scalar(evaluate_light_function(lf_in, g_material_params[0]));
	accumulate_world_lighting(lf_cache, lf_sums, work.slot, work.emissive + work.sunlight * factor);
}
)";
		case CustomPass::LIGHT_FUNCTION_REFLECTION:
			return R"(
struct ReflectionLightSample
{
	float3 world;
	uint light_and_cone;
	float3 sunlight;
	uint next;
};

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> lf_frame;
[[vk::binding(1, 0)]] StructuredBuffer<uint> lf_counts;
[[vk::binding(2, 0)]] RWStructuredBuffer<ReflectionLightSample> lf_samples;
[[vk::binding(3, 0)]] SamplerState lf_linear_repeat;
[[vk::binding(4, 0)]] SamplerState lf_linear_clamp;

struct LightFunctionReflectionParams
{
	float3 light_dir;
	uint light_index;
	uint max_samples;
	uint max_groups_x;
	uint _pad0;
	uint _pad1;
};
[[vk::push_constant]] ConstantBuffer<LightFunctionReflectionParams> lf_params;

[shader("compute")]
[numthreads(64, 1, 1)]
void compute_main(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	uint idx = (group.y * lf_params.max_groups_x + group.x) * 64u + lane;
	if (idx >= min(lf_counts[2], lf_params.max_samples))
		return;
	ReflectionLightSample work = lf_samples[idx];
	if ((work.light_and_cone & 0xffffu) != lf_params.light_index)
		return;

	float cone_width = max(f16tof32(work.light_and_cone >> 16u), 0.001);
	float3 axis = abs(lf_params.light_dir.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(0.0, 1.0, 0.0);
	float3 dx = normalize(cross(axis, lf_params.light_dir)) * cone_width;
	float3 dy = cross(lf_params.light_dir, dx);

	LightFunctionInput lf_in;
	lf_in.world_pos = work.world;
	lf_in.world_ddx = dx;
	lf_in.world_ddy = dy;
	lf_in.light_dir = lf_params.light_dir;
	lf_in.camera_pos = lf_frame.camera_position.xyz;
	lf_in.camera_distance = length(work.world - lf_in.camera_pos);
	lf_in.screen_uv = float2(0.5);
	lf_in.frame_index = lf_frame.frame_index;
	lf_in.time = lf_frame.time;
	lf_in.is_world_pass = true;
	lf_in.sampler = lf_linear_repeat;
	lf_in.linear_clamp = lf_linear_clamp;
	float factor = light_function_to_scalar(evaluate_light_function(lf_in, g_material_params[0]));
	lf_samples[idx].sunlight = work.sunlight * factor;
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

	// Match UE 5.9 MaterialSetupCS: evaluate custom medium & local volumes at unjittered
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

String forward_pass_source(CustomPass p_pass, const ShaderRenderConfig &p_cfg) {
	const String vertex_call = p_cfg.has_custom_vertex ? "evaluate_vertex(vin, g_material_params[material.param_index])" : "default_vertex_transform(vin)";
	const char *use_prev_delta = (p_pass == CustomPass::FORWARD_SHADOW) ? "false" : "true";
	const String vertex_helper = vformat(R"(
VertexOutput forward_transform_vertex(uint vertex_id, uint draw_id, uint inst_idx)
{
	InstanceData instance = yutrel_instances[inst_idx];
	RasterMaterialData material = yutrel_materials[instance.material_id];
	VertexTransformInput vin = make_pulled_vertex_transform_input(vertex_id, draw_id, instance, material, yutrel_frame, %s);
	VertexTransformOutput vout = %s;
	VertexOutput out_v = pack_vertex_transform_output(vout, instance, yutrel_frame);
	out_v.draw_instance_id = inst_idx;
	return out_v;
}
)", use_prev_delta, vertex_call);

	switch (p_pass) {
		case CustomPass::FORWARD_PREPASS: {
			const String prepass_call = p_cfg.has_custom_prepass ? "evaluate_prepass(s_in, g_material_params[yutrel_materials[v.material_id].param_index])" : "default_forward_prepass(s_in)";
			const char *frag_sig = p_cfg.prepass.depth_offset
					? "GBufferTargets fragment_main(VertexOutput v, bool front : SV_IsFrontFace, out float out_depth : SV_DepthLessEqual)"
					: "GBufferTargets fragment_main(VertexOutput v, bool front : SV_IsFrontFace)";
			const char *depth_assign = p_cfg.prepass.depth_offset
					? "\n\tout_depth = (p.custom_depth >= 0.0 && isfinite(p.custom_depth)) ? min(p.custom_depth, v.position.z) : v.position.z;"
					: "";
			return String("import gbuffer;\n") + vertex_helper + vformat(R"(
struct CustomDraw { uint draw_id; };
[[vk::push_constant]] ConstantBuffer<CustomDraw> draw;

[shader("vertex")]
VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID, uint inst_idx : SV_VulkanInstanceID)
{
	return forward_transform_vertex(vertex_id, draw.draw_id, inst_idx);
}

[shader("fragment")]
%s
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
	s_in.custom0 = v.custom0;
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
	}%s
	GBufferTargets out_gb;
	float out_alpha = yutrel_frame.transparent_bg != 0u ? 1.0 : saturate(isfinite(p.subject_grading) ? p.subject_grading : 0.0);
	out_gb.scene_color = float4(0.0, 0.0, 0.0, out_alpha);
	out_gb.gbuffer_a = float4(saturate(p.base_color), saturate(p.material_ao));
	out_gb.gbuffer_b = float4(normalize_or(p.normal_ws, float3(0, 1, 0)) * 0.5 + 0.5, saturate(p.shadow_wrap));
	out_gb.gbuffer_c = float4(clamp(p.roughness, 0.0, 1.0), saturate(p.metallic), saturate(p.specular), p.receive_indirect ? float(SHADING_FORWARD_LIT) / 255.0 : 0.0);
	out_gb.gbuffer_d = saturate(p.aux);
	out_gb.velocity = float4(motion_vector_3d(v.curr_clip, v.prev_clip), 0.0);
	return out_gb;
}
)", frag_sig, prepass_call, depth_assign);
		}
		case CustomPass::FORWARD:
		case CustomPass::FORWARD_RT:
		case CustomPass::FORWARD_TRANSPARENT:
		case CustomPass::FORWARD_TRANSPARENT_RT: {
			const bool is_transparent = p_pass == CustomPass::FORWARD_TRANSPARENT || p_pass == CustomPass::FORWARD_TRANSPARENT_RT;
			const bool has_depth_offset = p_cfg.forward.depth_offset;
			String reactive_expr = "saturate(color.a * 0.9)";
			if (p_cfg.forward.blend == ForwardBlendMode::OPAQUE || p_cfg.forward.blend == ForwardBlendMode::NONE) {
				reactive_expr = "0.0";
			} else if (p_cfg.forward.blend == ForwardBlendMode::MULTIPLY) {
				reactive_expr = "saturate((1.0 - min(color.r, min(color.g, color.b))) * 0.9)";
			} else if (p_cfg.forward.blend == ForwardBlendMode::ADD || p_cfg.forward.blend == ForwardBlendMode::SUB) {
				reactive_expr = "saturate(max(color.r, max(color.g, color.b)) * 0.9)";
			}
			const String frag_code = is_transparent
					? vformat(R"(struct ForwardTransparentTargets
{
	float4 color : SV_Target0;
	float reactive : SV_Target1;
};

[shader("fragment")]
ForwardTransparentTargets fragment_main(VertexOutput v, bool front : SV_IsFrontFace%s)
{
	ForwardOutput fout = resolve_forward(evaluate_forward(make_forward_input(v, front), g_material_params[yutrel_materials[v.material_id].param_index]));
	if (fout.discard_pixel)
	{
		discard;
	}%s
	float4 color = fout.color;
	color.rgb = clamp(sanitize_finite(color.rgb), 0.0, 65504.0);
	color.a = saturate(isfinite(color.a) ? color.a : 0.0);
	ForwardTransparentTargets out_t;
	out_t.color = color;
	out_t.reactive = %s;
	return out_t;
})",
							  has_depth_offset ? ", out float out_depth : SV_DepthLessEqual" : "",
							  has_depth_offset ? "\n\tout_depth = (fout.custom_depth >= 0.0 && isfinite(fout.custom_depth)) ? min(fout.custom_depth, v.position.z) : v.position.z;" : "",
							  reactive_expr)
					: vformat(R"([shader("fragment")]
float4 fragment_main(VertexOutput v, bool front : SV_IsFrontFace%s) : SV_Target0
{
	ForwardOutput fout = resolve_forward(evaluate_forward(make_forward_input(v, front), g_material_params[yutrel_materials[v.material_id].param_index]));
	if (fout.discard_pixel)
	{
		discard;
	}%s
	float4 color = fout.color;
	color.rgb = clamp(sanitize_finite(color.rgb), 0.0, 65504.0);
	color.a = saturate(isfinite(color.a) ? color.a : 0.0);
	return color;
})",
							  has_depth_offset ? ", out float out_depth : SV_DepthLessEqual" : "",
							  has_depth_offset ? "\n\tout_depth = (fout.custom_depth >= 0.0 && isfinite(fout.custom_depth)) ? min(fout.custom_depth, v.position.z) : v.position.z;" : "");
			return vertex_helper + vformat(R"(
[[vk::push_constant]] ConstantBuffer<ForwardDrawData> draw;

[shader("vertex")]
VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID, uint inst_idx : SV_VulkanInstanceID)
{
	return forward_transform_vertex(vertex_id, draw.draw_id, inst_idx);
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
	fin.custom0 = v.custom0;
	fin.frag_coord = v.position;
	fin.curr_clip = v.curr_clip;
	fin.prev_clip = v.prev_clip;
	fin.frame_index = yutrel_frame.frame_index;
	fin.blend_mode = yutrel_materials[v.material_id].blend_mode;
	fin.is_front_face = front;
	fin.has_temporal_aa = yutrel_frame.camera_position.w != 0.0;
	fin.instance = yutrel_instances[v.draw_instance_id];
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
)", frag_code);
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
	s_in.custom0 = v.custom0;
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
[[vk::constant_id(1)]] const bool clip_heightfield = false;

[shader("vertex")]
VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID)
{
	VertexOutput v = forward_transform_vertex(vertex_id, draw.draw_id, draw.draw_id);
	v.position = mul_4x4(draw.vp, float4(v.world_pos, 1.0));
	if (!clip_heightfield) v.position.z = min(v.position.z, v.position.w);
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

String decal_pass_source(const ShaderRenderConfig &p_cfg) {
	const String vertex_call = p_cfg.has_custom_vertex ? "evaluate_vertex(vin, g_material_params[material.param_index])" : "default_decal_vertex(vin)";
	const String color_expr = p_cfg.decal.color_blend == DecalBlendMode::STAIN
			? "float4(lerp(float3(1.0, 1.0, 1.0), saturate(sanitize_finite(d.base_color)), base_a), 1.0)"
			: "(yutrel_materials[v.material_id].blend_mode == 3u ? float4(lerp(float3(1.0, 1.0, 1.0), saturate(sanitize_finite(d.base_color)), base_a), 1.0) : float4(saturate(sanitize_finite(d.base_color)), base_a))";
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
	din.custom0 = v.custom0;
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

Error compile_custom_material(const ShaderSource &p_source, CustomPass p_pass, SlangCompilerService::SlangCompileResult &r_result) {
#ifdef MODULE_SLANG_ENABLED
	using Service = SlangCompilerService;
	Service::SlangCompileRequest request;
	HashMap<String, String> files;
	const bool forward = is_forward_pass(p_pass);
	const bool decal = is_decal_pass(p_pass);
	const bool light_function = is_light_function_pass(p_pass);
	const bool sky = is_sky_pass(p_pass);
	const bool volumetric_fog = is_volumetric_fog_pass(p_pass);
	const bool is_fwd_domain = p_source.render_config.domain == ShaderDomain::FORWARD;
	const bool is_decal_domain = p_source.render_config.domain == ShaderDomain::DECAL;
	const bool is_lf_domain = p_source.render_config.domain == ShaderDomain::LIGHT_FUNCTION;
	const bool is_sky_domain = p_source.render_config.domain == ShaderDomain::SKY;
	const bool is_vf_domain = p_source.render_config.domain == ShaderDomain::VOLUMETRIC_FOG;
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
	auto append_unique_search_path = [&](const String &p_dir) {
		const String clean = p_dir.simplify_path();
		if (!clean.is_empty() && !request.search_paths.has(clean)) {
			request.search_paths.push_back(clean);
		}
	};

	String dir = p_source.path.is_empty() ? String("res://") : p_source.path.get_base_dir();
	// Use native paths for loose project sources and keep res:// lookup for packed projects.
	if (ProjectSettings *ps = ProjectSettings::get_singleton()) {
		if (!p_source.path.is_empty()) {
			const String native_path = ps->globalize_path(p_source.path);
			if (FileAccess::exists(native_path)) {
				dir = native_path.get_base_dir();
			}
		} else {
			const String native_res = ps->globalize_path("res://").simplify_path();
			if (DirAccess::dir_exists_absolute(native_res)) {
				dir = native_res;
			}
		}
	}
	if (dir.is_empty()) {
		dir = ".";
	}
	dir = dir.simplify_path();
	files.insert(dir.path_join("yutrel_user_material.slang").simplify_path(), p_source.code);
	append_unique_search_path(dir);

	if (ProjectSettings *ps = ProjectSettings::get_singleton()) {
		auto append_project_search_root = [&](const String &p_res_dir) {
			const String native_dir = ps->globalize_path(p_res_dir).simplify_path();
			if (DirAccess::dir_exists_absolute(native_dir)) {
				append_unique_search_path(native_dir);
			} else if (DirAccess::dir_exists_absolute(p_res_dir)) {
				append_unique_search_path(p_res_dir);
			}
		};
		append_project_search_root("res://shaders");
		append_project_search_root("res://");
	}

#ifdef YUTREL_SHADER_SOURCE_DIR
	static const bool force_embedded = OS::get_singleton()->get_environment("YUTREL_FORCE_EMBEDDED_SHADERS") == "1";
	const String engine_dir = String::utf8(YUTREL_SHADER_SOURCE_DIR);
	if (!force_embedded && FileAccess::exists(engine_dir.path_join("materials/custom_material_pass.slang"))) {
		request.search_paths.push_back(engine_dir);
		for (const char *subdir : YUTREL_SHADER_SUBDIRS) {
			request.search_paths.push_back(engine_dir.path_join(String::utf8(subdir)));
		}
	} else
#endif
	{
		for (const auto &file : YutrelEmbeddedShaders::files) {
			files.insert(String::utf8(file.path), String::utf8(reinterpret_cast<const char *>(file.source), file.size));
		}
		request.search_paths.push_back(".");
		for (const char *subdir : YUTREL_SHADER_SUBDIRS) {
			request.search_paths.push_back(String::utf8(subdir));
		}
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

} // namespace yutrel
