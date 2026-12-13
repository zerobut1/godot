/**************************************************************************/
/*  material_system.cpp                                                   */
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

#include "material_system.h"

#include "custom_material.h"
#include "material_settings.h"
#include "rd_helpers.h"

#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

#include <atomic>

namespace yutrel {

namespace {

using MaterialStorage = RendererRD::MaterialStorage;
using TextureStorage = RendererRD::TextureStorage;

std::atomic<uint64_t> g_bridge_material_revision{ 1 };

struct BridgeShaderData : MaterialStorage::ShaderData {
	using Bridge = MaterialSystem;
	uint64_t revision = 0;
	Bridge::BlendMode blend_mode = Bridge::BLEND_MIX;
	bool standard = false;
	bool orm = false;
	bool transparent = false;
	bool normal_enabled = false;
	bool ao_enabled = false;
	bool emission_enabled = false;
	uint32_t flags = 0;
	Vector4 roughness_channel;
#ifdef TOOLS_ENABLED
	MaterialSystem::GizmoStyle gizmo;
#endif

	void set_code(const String &p_code) override {
		using Data = MaterialData;
		// BaseMaterial3D exposes feature switches through its generated shader,
		// while its scalar and texture values remain regular MaterialStorage parameters.
		const bool generated = p_code.contains("Shader automatically converted from");
		orm = generated && p_code.contains("ORMMaterial3D.");
		standard = orm || (generated && p_code.contains("StandardMaterial3D."));
		const bool scissor = p_code.contains("ALPHA_SCISSOR_THRESHOLD =");
		blend_mode = Bridge::BLEND_MIX;
		if (p_code.contains("blend_add")) {
			blend_mode = Bridge::BLEND_ADD;
		} else if (p_code.contains("blend_sub")) {
			blend_mode = Bridge::BLEND_SUB;
		} else if (p_code.contains("blend_mul")) {
			blend_mode = Bridge::BLEND_MUL;
		}
		transparent = (!scissor && (p_code.contains("ALPHA *=") || p_code.contains("ALPHA ="))) || blend_mode != Bridge::BLEND_MIX;
		normal_enabled = p_code.contains("NORMAL_MAP =");
		ao_enabled = p_code.contains("AO_LIGHT_AFFECT =");
		emission_enabled = p_code.contains("uniform float emission_energy");
		const bool vertex_color = p_code.contains("albedo_tex *= COLOR");
		const bool srgb_vertex_color = p_code.contains("Vertex Color is sRGB: Enabled");
		flags = 0;
		if (scissor) {
			flags |= Data::ALPHA_SCISSOR;
		}
		if (p_code.contains("cull_disabled")) {
			flags |= Data::DOUBLE_SIDED;
		} else if (p_code.contains("cull_front")) {
			flags |= Data::CULL_FRONT;
		}
		if (vertex_color) {
			flags |= Data::VERTEX_COLOR;
		}
		if (srgb_vertex_color) {
			flags |= Data::SRGB_VERTEX_COLOR;
		}
		if (p_code.contains("emission.rgb * emission_tex")) {
			flags |= Data::EMISSION_OP_MULTIPLY;
		}
		if (p_code.contains(", unshaded")) {
			flags |= Data::UNLIT;
		}

		// StandardMaterial3D specializes this mask in the shader instead of setting a uniform.
		roughness_channel = Vector4(1, 0, 0, 0);
		if (p_code.contains("hint_roughness_g,")) {
			roughness_channel = Vector4(0, 1, 0, 0);
		} else if (p_code.contains("hint_roughness_b,")) {
			roughness_channel = Vector4(0, 0, 1, 0);
		} else if (p_code.contains("hint_roughness_a,")) {
			roughness_channel = Vector4(0, 0, 0, 1);
		} else if (p_code.contains("hint_roughness_gray,")) {
			roughness_channel = Vector4(1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0, 0);
		}

#ifdef TOOLS_ENABLED
		gizmo = {};
		gizmo.on_top = p_code.contains("depth_test_disabled");
		gizmo.alpha_scissor = scissor;
		gizmo.supported = true;
		if (p_code.contains("camera_world_pos_on_plane") && p_code.contains("grid_size")) {
			gizmo.flags = Bridge::GRID | Bridge::VERTEX_COLOR | Bridge::SRGB_VERTEX_COLOR;
		} else if (p_code.contains("screen_point_final") && p_code.contains("clip_final")) {
			gizmo.flags = Bridge::ORIGIN_AXIS;
		} else if (gizmo.on_top && p_code.contains("orientation <= 0.005") && p_code.contains("VERTEX += NORMAL")) {
			gizmo.flags = Bridge::AXIS_RING;
		} else if (gizmo.on_top && p_code.contains("camera_dir_local") && p_code.contains("rotation_matrix")) {
			gizmo.flags = Bridge::VIEW_RING;
		} else if (standard) {
			if (vertex_color) {
				gizmo.flags |= Bridge::VERTEX_COLOR;
			}
			if (srgb_vertex_color) {
				gizmo.flags |= Bridge::SRGB_VERTEX_COLOR;
			}
			if (p_code.contains("Billboard Mode: Enabled") || p_code.contains("Billboard Mode: Y-Billboard")) {
				gizmo.flags |= Bridge::BILLBOARD;
			}
			if (p_code.contains("Fixed Size: Enabled")) {
				gizmo.flags |= Bridge::FIXED_SIZE;
			}
			if (p_code.contains("POINT_SIZE = point_size")) {
				gizmo.flags |= Bridge::POINT_SPRITE;
			}
		} else {
			gizmo.supported = false;
		}
#endif
		++revision;
		g_bridge_material_revision.fetch_add(1, std::memory_order_relaxed);
	}

	bool is_animated() const override { return false; }
	bool casts_shadows() const override { return true; }
	RenderingServerTypes::ShaderNativeSourceCode get_native_source_code() const override { return {}; }
	Pair<ShaderRD *, RID> get_native_shader_and_version() const override { return {}; }
};

struct BridgeMaterialData : MaterialStorage::MaterialData {
	const BridgeShaderData *shader;
	int32_t priority = 0;
	uint64_t revision = 1;

	mutable uint64_t cached_shader_revision = 0;
	mutable uint64_t cached_material_revision = 0;
	mutable bool cached_valid = false;
	mutable yutrel::MaterialData cached_data;
	mutable RID cached_raw_textures[MaterialSystem::TEXTURE_COUNT];
	mutable bool cached_transparent = false;
	mutable MaterialSystem::BlendMode cached_blend_mode = MaterialSystem::BLEND_MIX;
	mutable int32_t cached_render_priority = 0;
	mutable uint32_t cached_possible_shading_models = 0;

	explicit BridgeMaterialData(MaterialStorage::ShaderData *p_shader) :
			shader(static_cast<const BridgeShaderData *>(p_shader)),
			revision(g_bridge_material_revision.fetch_add(1, std::memory_order_relaxed)) {
	}
	~BridgeMaterialData() override {
		g_bridge_material_revision.fetch_add(1, std::memory_order_relaxed);
	}
	void set_render_priority(int p_priority) override {
		if (priority != p_priority) {
			priority = p_priority;
			revision = g_bridge_material_revision.fetch_add(1, std::memory_order_relaxed);
		}
	}
	void set_next_pass(RID p_pass) override {
		revision = g_bridge_material_revision.fetch_add(1, std::memory_order_relaxed);
	}
	bool update_parameters(const HashMap<StringName, Variant> &p_parameters, bool p_uniform_dirty, bool p_textures_dirty) override {
		if (p_uniform_dirty || p_textures_dirty) {
			revision = g_bridge_material_revision.fetch_add(1, std::memory_order_relaxed);
		}
		return false;
	}
};

const BridgeMaterialData *get_bridge_data(RID p_material) {
	return static_cast<const BridgeMaterialData *>(MaterialStorage::get_singleton()->material_get_data(p_material, MaterialStorage::SHADER_TYPE_3D));
}

RID make_fallback(const Vector<uint8_t> &p_pixel, const char *p_name) {
	RD *rd = RD::get_singleton();
	RD::TextureFormat format;
	format.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
	format.width = 1;
	format.height = 1;
	format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
	const ScopedGpuLabel upload_label(p_name ? Span<char>(p_name, strlen(p_name)) : Span<char>("Yutrel Material Fallback"), Color(0.4, 0.7, 0.6));
	const RID texture = rd->texture_create(format, {}, Vector<Vector<uint8_t>>{ p_pixel });
	if (texture.is_valid()) {
		rd->set_resource_name(texture, p_name);
	}
	return texture;
}

RID make_fallback_array(const Vector<uint8_t> &p_pixel, const char *p_name) {
	RD *rd = RD::get_singleton();
	RD::TextureFormat format;
	format.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
	format.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
	format.width = 1;
	format.height = 1;
	format.array_layers = 1;
	format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
	const ScopedGpuLabel upload_label(p_name ? Span<char>(p_name, strlen(p_name)) : Span<char>("Yutrel Material Fallback"), Color(0.4, 0.7, 0.6));
	const RID texture = rd->texture_create(format, {}, Vector<Vector<uint8_t>>{ p_pixel });
	if (texture.is_valid()) {
		rd->set_resource_name(texture, p_name);
	}
	return texture;
}

RID make_fallback_3d(const Vector<uint8_t> &p_pixel, const char *p_name) {
	RD *rd = RD::get_singleton();
	RD::TextureFormat format;
	format.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
	format.texture_type = RD::TEXTURE_TYPE_3D;
	format.width = 1;
	format.height = 1;
	format.depth = 1;
	format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
	const ScopedGpuLabel upload_label(p_name ? Span<char>(p_name, strlen(p_name)) : Span<char>("Yutrel Material Fallback"), Color(0.4, 0.7, 0.6));
	const RID texture = rd->texture_create(format, {}, Vector<Vector<uint8_t>>{ p_pixel });
	if (texture.is_valid()) {
		rd->set_resource_name(texture, p_name);
	}
	return texture;
}

void store_mask(float (&r_mask)[4], const Vector4 &p_mask) {
	for (int i = 0; i < 4; ++i) {
		r_mask[i] = p_mask[i];
	}
}

const char *texture_slot_name(int p_slot) {
	static constexpr const char *NAMES[MaterialSystem::TEXTURE_COUNT] = {
		"albedo",
		"normal",
		"roughness",
		"metallic",
		"ao",
		"emission",
	};
	return (p_slot >= 0 && p_slot < MaterialSystem::TEXTURE_COUNT) ? NAMES[p_slot] : "unknown";
}

void finalize_texture_flags(MaterialSystem::Material &r_material, RID p_white_texture) {
	constexpr uint32_t mask = MaterialData::HAS_ALBEDO_TEXTURE | MaterialData::HAS_ROUGHNESS_TEXTURE |
			MaterialData::HAS_METALLIC_TEXTURE | MaterialData::HAS_OCCLUSION_TEXTURE |
			MaterialData::METALLIC_SHARES_ROUGHNESS | MaterialData::OCCLUSION_SHARES_ROUGHNESS;
	uint32_t &flags = r_material.data.flags;
	flags &= ~mask;
	const RID albedo = r_material.textures[MaterialSystem::ALBEDO];
	const RID roughness = r_material.textures[MaterialSystem::ROUGHNESS];
	const RID metallic = r_material.textures[MaterialSystem::METALLIC];
	const RID ao = r_material.textures[MaterialSystem::AO];
	if (albedo.is_valid() && albedo != p_white_texture) {
		flags |= MaterialData::HAS_ALBEDO_TEXTURE;
	}
	const bool has_roughness = roughness.is_valid() && roughness != p_white_texture;
	if (has_roughness) {
		flags |= MaterialData::HAS_ROUGHNESS_TEXTURE;
	}
	if (metallic.is_valid() && metallic != p_white_texture) {
		flags |= MaterialData::HAS_METALLIC_TEXTURE;
		if (has_roughness && metallic == roughness) {
			flags |= MaterialData::METALLIC_SHARES_ROUGHNESS;
		}
	}
	if (ao.is_valid() && ao != p_white_texture) {
		flags |= MaterialData::HAS_OCCLUSION_TEXTURE;
		if (has_roughness && ao == roughness) {
			flags |= MaterialData::OCCLUSION_SHARES_ROUGHNESS;
		}
	}
}

} // namespace

MaterialSystem::MaterialSystem() {
	auto *materials = MaterialStorage::get_singleton();
	materials->shader_set_data_request_function(MaterialStorage::SHADER_TYPE_3D, []() -> MaterialStorage::ShaderData * {
		return memnew(BridgeShaderData);
	});
	materials->material_set_data_request_function(MaterialStorage::SHADER_TYPE_3D, [](MaterialStorage::ShaderData *p_shader) -> MaterialStorage::MaterialData * {
		return memnew(BridgeMaterialData(p_shader));
	});
}

MaterialSystem::~MaterialSystem() {
	auto *materials = MaterialStorage::get_singleton();
	materials->material_set_data_request_function(MaterialStorage::SHADER_TYPE_3D, nullptr);
	materials->shader_set_data_request_function(MaterialStorage::SHADER_TYPE_3D, nullptr);
	RD *rd = RD::get_singleton();
	for (const KeyValue<uint64_t, RID> &E : material_samplers) {
		if (E.value.is_valid()) {
			rd->free_rid(E.value);
		}
	}
	material_samplers.clear();
	checked_mipmap_textures.clear();
#ifdef TOOLS_ENABLED
	detected_3d_textures.clear();
	detected_normal_textures.clear();
	detected_roughness_textures.clear();
#endif
	missing_mipmap_warning_count = 0;
	active_sampler = RID();
	if (linear_clamp_sampler.is_valid()) {
		rd->free_rid(linear_clamp_sampler);
	}
	if (point_clamp_sampler.is_valid()) {
		rd->free_rid(point_clamp_sampler);
	}
	if (white_texture.is_valid()) {
		rd->free_rid(white_texture);
	}
	if (flat_normal_texture.is_valid()) {
		rd->free_rid(flat_normal_texture);
	}
	if (white_texture_array.is_valid()) {
		rd->free_rid(white_texture_array);
	}
	if (flat_normal_texture_array.is_valid()) {
		rd->free_rid(flat_normal_texture_array);
	}
	if (white_texture_3d.is_valid()) {
		rd->free_rid(white_texture_3d);
	}
	if (flat_normal_texture_3d.is_valid()) {
		rd->free_rid(flat_normal_texture_3d);
	}
	if (empty_sh_buffer.is_valid()) {
		rd->free_rid(empty_sh_buffer);
	}
}

RID MaterialSystem::get_surface_material(const RenderGeometryInstanceBase &p_instance, RID p_mesh, int p_surface_index) {
	const auto &overrides = *p_instance.data;
	if (overrides.material_override.is_valid()) {
		return overrides.material_override;
	}
	if (p_surface_index < overrides.surface_materials.size() && overrides.surface_materials[p_surface_index].is_valid()) {
		return overrides.surface_materials[p_surface_index];
	}
	return RendererRD::MeshStorage::get_singleton()->mesh_surface_get_material(p_mesh, p_surface_index);
}

RID MaterialSystem::get_surface_material_from_surface(const RenderGeometryInstanceBase &p_instance, void *p_surface, int p_surface_index) {
	const auto &overrides = *p_instance.data;
	if (overrides.material_override.is_valid()) {
		return overrides.material_override;
	}
	if (p_surface_index < overrides.surface_materials.size() && overrides.surface_materials[p_surface_index].is_valid()) {
		return overrides.surface_materials[p_surface_index];
	}
	return RendererRD::MeshStorage::get_singleton()->mesh_surface_get_material(p_surface);
}

LocalVector<RID> MaterialSystem::get_surface_passes(const RenderGeometryInstanceBase &p_instance, void *p_surface, int p_surface_index) {
	LocalVector<RID> passes;
	auto append_chain = [&](RID p_material) {
		const uint32_t start = passes.size();
		// A null base selects the default material. Check cycles within each chain
		// independently so the overlay can intentionally reuse a base material.
		do {
			passes.push_back(p_material);
			p_material = p_material.is_valid() ? MaterialStorage::get_singleton()->material_get_next_pass(p_material) : RID();
		} while (p_material.is_valid() && passes.find(p_material, start) < 0);
	};
	append_chain(get_surface_material_from_surface(p_instance, p_surface, p_surface_index));
	if (p_instance.data->material_overlay.is_valid()) {
		append_chain(p_instance.data->material_overlay);
	}
	return passes;
}

uint64_t MaterialSystem::get_change_revision() const {
	return g_bridge_material_revision.load(std::memory_order_relaxed) + MaterialSettings::get_change_revision();
}

#ifdef TOOLS_ENABLED
const MaterialSystem::GizmoStyle *MaterialSystem::get_gizmo_style(RID p_material, int32_t &r_priority) {
	const BridgeMaterialData *material = get_bridge_data(p_material);
	if (!material || !material->shader->gizmo.supported) {
		return nullptr;
	}
	r_priority = material->priority;
	return &material->shader->gizmo;
}
#endif

RID MaterialSystem::get_white_texture() {
	if (white_texture.is_null()) {
		white_texture = make_fallback({ 255, 255, 255, 255 }, "Yutrel White");
	}
	return white_texture;
}

RID MaterialSystem::get_flat_normal_texture() {
	if (flat_normal_texture.is_null()) {
		flat_normal_texture = make_fallback({ 128, 128, 255, 255 }, "Yutrel Flat Normal");
	}
	return flat_normal_texture;
}

RID MaterialSystem::get_white_texture_array() {
	if (white_texture_array.is_null()) {
		white_texture_array = make_fallback_array({ 255, 255, 255, 255 }, "Yutrel White Array");
	}
	return white_texture_array;
}

RID MaterialSystem::get_flat_normal_texture_array() {
	if (flat_normal_texture_array.is_null()) {
		flat_normal_texture_array = make_fallback_array({ 128, 128, 255, 255 }, "Yutrel Flat Normal Array");
	}
	return flat_normal_texture_array;
}

RID MaterialSystem::get_white_texture_3d() {
	if (white_texture_3d.is_null()) {
		white_texture_3d = make_fallback_3d({ 255, 255, 255, 255 }, "Yutrel White 3D");
	}
	return white_texture_3d;
}

RID MaterialSystem::get_flat_normal_texture_3d() {
	if (flat_normal_texture_3d.is_null()) {
		flat_normal_texture_3d = make_fallback_3d({ 128, 128, 255, 255 }, "Yutrel Flat Normal 3D");
	}
	return flat_normal_texture_3d;
}

RID MaterialSystem::get_empty_sh_buffer() {
	if (empty_sh_buffer.is_null()) {
		RD *rd = RD::get_singleton();
		static constexpr float zeros[9 * 4] = {};
		const ScopedGpuLabel upload_label("Yutrel Empty SH Upload", Color(0.4, 0.7, 0.6));
		empty_sh_buffer = rd->storage_buffer_create(sizeof(zeros), { reinterpret_cast<const uint8_t *>(zeros), sizeof(zeros) });
		if (empty_sh_buffer.is_valid()) {
			rd->set_resource_name(empty_sh_buffer, "Yutrel Empty SH");
		}
	}
	return empty_sh_buffer;
}

void MaterialSystem::_ensure_bindless_initialized() {
	if (!bindless_textures.is_empty()) {
		return;
	}
	const RID white = get_white_texture();
	const RID flat_normal = get_flat_normal_texture();
	ERR_FAIL_COND(white.is_null() || flat_normal.is_null());
	bindless_textures.resize(MAX_BINDLESS_TEXTURES);
	RID *dst = bindless_textures.ptrw();
	dst[BINDLESS_SLOT_WHITE] = white;
	dst[BINDLESS_SLOT_FLAT_NORMAL] = flat_normal;
	for (uint32_t i = 2; i < MAX_BINDLESS_TEXTURES; ++i) {
		dst[i] = white;
	}
	bindless_texture_slots.clear();
	bindless_used_count = 2;
	++bindless_texture_generation;
}

void MaterialSystem::_prune_dead_bindless_textures() {
	_ensure_bindless_initialized();
	RD *rd = RD::get_singleton();
	const RID white = get_white_texture();
	RID *dst = bindless_textures.ptrw();
	uint32_t write_idx = 2;
	bool changed = false;
	for (uint32_t i = 2; i < bindless_used_count; ++i) {
		const RID tex = dst[i];
		if (tex.is_valid() && rd->texture_is_valid(tex)) {
			if (write_idx != i) {
				dst[write_idx] = tex;
				changed = true;
			}
			++write_idx;
		} else {
			changed = true;
		}
	}
	if (!changed) {
		return;
	}
	for (uint32_t i = write_idx; i < bindless_used_count; ++i) {
		dst[i] = white;
	}
	bindless_used_count = write_idx;
	bindless_texture_slots.clear();
	for (uint32_t i = 2; i < bindless_used_count; ++i) {
		bindless_texture_slots.insert(dst[i], i);
	}
	++bindless_texture_generation;
}

void MaterialSystem::_ensure_bindless_arrays_initialized() {
	if (!bindless_texture_arrays.is_empty()) {
		return;
	}
	const RID white = get_white_texture_array();
	const RID flat_normal = get_flat_normal_texture_array();
	ERR_FAIL_COND(white.is_null() || flat_normal.is_null());
	bindless_texture_arrays.resize(MAX_BINDLESS_TEXTURE_ARRAYS);
	RID *dst = bindless_texture_arrays.ptrw();
	dst[BINDLESS_SLOT_WHITE] = white;
	dst[BINDLESS_SLOT_FLAT_NORMAL] = flat_normal;
	for (uint32_t i = 2; i < MAX_BINDLESS_TEXTURE_ARRAYS; ++i) {
		dst[i] = white;
	}
	bindless_texture_array_slots.clear();
	bindless_array_used_count = 2;
	++bindless_texture_array_generation;
}

void MaterialSystem::_prune_dead_bindless_texture_arrays() {
	_ensure_bindless_arrays_initialized();
	RD *rd = RD::get_singleton();
	const RID white = get_white_texture_array();
	RID *dst = bindless_texture_arrays.ptrw();
	uint32_t write_idx = 2;
	bool changed = false;
	for (uint32_t i = 2; i < bindless_array_used_count; ++i) {
		const RID tex = dst[i];
		if (tex.is_valid() && rd->texture_is_valid(tex)) {
			if (write_idx != i) {
				dst[write_idx] = tex;
				changed = true;
			}
			++write_idx;
		} else {
			changed = true;
		}
	}
	if (!changed) {
		return;
	}
	for (uint32_t i = write_idx; i < bindless_array_used_count; ++i) {
		dst[i] = white;
	}
	bindless_array_used_count = write_idx;
	bindless_texture_array_slots.clear();
	for (uint32_t i = 2; i < bindless_array_used_count; ++i) {
		bindless_texture_array_slots.insert(dst[i], i);
	}
	++bindless_texture_array_generation;
}

void MaterialSystem::_ensure_bindless_3d_initialized() {
	if (!bindless_textures_3d.is_empty()) {
		return;
	}
	const RID white = get_white_texture_3d();
	const RID flat_normal = get_flat_normal_texture_3d();
	ERR_FAIL_COND(white.is_null() || flat_normal.is_null());
	bindless_textures_3d.resize(MAX_BINDLESS_TEXTURES_3D);
	RID *dst = bindless_textures_3d.ptrw();
	dst[BINDLESS_SLOT_WHITE] = white;
	dst[BINDLESS_SLOT_FLAT_NORMAL] = flat_normal;
	for (uint32_t i = 2; i < MAX_BINDLESS_TEXTURES_3D; ++i) {
		dst[i] = white;
	}
	bindless_texture_3d_slots.clear();
	bindless_3d_used_count = 2;
	++bindless_texture_3d_generation;
}

void MaterialSystem::_prune_dead_bindless_textures_3d() {
	_ensure_bindless_3d_initialized();
	RD *rd = RD::get_singleton();
	const RID white = get_white_texture_3d();
	RID *dst = bindless_textures_3d.ptrw();
	uint32_t write_idx = 2;
	bool changed = false;
	for (uint32_t i = 2; i < bindless_3d_used_count; ++i) {
		const RID tex = dst[i];
		if (tex.is_valid() && rd->texture_is_valid(tex)) {
			if (write_idx != i) {
				dst[write_idx] = tex;
				changed = true;
			}
			++write_idx;
		} else {
			changed = true;
		}
	}
	if (!changed) {
		return;
	}
	for (uint32_t i = write_idx; i < bindless_3d_used_count; ++i) {
		dst[i] = white;
	}
	bindless_3d_used_count = write_idx;
	bindless_texture_3d_slots.clear();
	for (uint32_t i = 2; i < bindless_3d_used_count; ++i) {
		bindless_texture_3d_slots.insert(dst[i], i);
	}
	++bindless_texture_3d_generation;
}

void MaterialSystem::notify_rd_texture_replaced(RID p_old_texture, RID p_new_texture) {
	if (p_old_texture.is_null() || p_old_texture == p_new_texture) {
		return;
	}
	checked_mipmap_textures.erase(p_old_texture);

	auto replace_table = [&](Vector<RID> &r_table, HashMap<RID, uint32_t> &r_slots, uint32_t p_used_count, RID p_fallback, uint64_t &r_generation) {
		if (r_table.is_empty() || p_used_count <= 2) {
			return;
		}
		const RID replacement = p_new_texture.is_valid() ? p_new_texture : p_fallback;
		uint32_t first_slot = UINT32_MAX;
		RID *dst = r_table.ptrw();
		for (uint32_t i = 2; i < p_used_count; ++i) {
			if (dst[i] == p_old_texture) {
				dst[i] = replacement;
				if (first_slot == UINT32_MAX) {
					first_slot = i;
				}
			}
		}
		if (first_slot != UINT32_MAX) {
			r_slots.erase(p_old_texture);
			if (p_new_texture.is_valid() && p_new_texture != p_fallback && !r_slots.has(p_new_texture)) {
				r_slots.insert(p_new_texture, first_slot);
			}
			++r_generation;
		}
	};

	replace_table(bindless_textures, bindless_texture_slots, bindless_used_count, white_texture, bindless_texture_generation);
	replace_table(bindless_texture_arrays, bindless_texture_array_slots, bindless_array_used_count, white_texture_array, bindless_texture_array_generation);
	replace_table(bindless_textures_3d, bindless_texture_3d_slots, bindless_3d_used_count, white_texture_3d, bindless_texture_3d_generation);
}

void MaterialSystem::begin_frame() {
	_ensure_bindless_initialized();
	RD *rd = RD::get_singleton();
	const RID *tex_ptr = bindless_textures.ptr();
	for (uint32_t i = 2; i < bindless_used_count; ++i) {
		if (!rd->texture_is_valid(tex_ptr[i])) {
			_prune_dead_bindless_textures();
			break;
		}
	}
	if (!bindless_texture_arrays.is_empty()) {
		const RID *arr_ptr = bindless_texture_arrays.ptr();
		for (uint32_t i = 2; i < bindless_array_used_count; ++i) {
			if (!rd->texture_is_valid(arr_ptr[i])) {
				_prune_dead_bindless_texture_arrays();
				break;
			}
		}
	}
	if (!bindless_textures_3d.is_empty()) {
		const RID *t3d_ptr = bindless_textures_3d.ptr();
		for (uint32_t i = 2; i < bindless_3d_used_count; ++i) {
			if (!rd->texture_is_valid(t3d_ptr[i])) {
				_prune_dead_bindless_textures_3d();
				break;
			}
		}
	}
}

uint32_t MaterialSystem::resolve_bindless_rd_texture(RID p_rd_texture, bool p_is_normal_hint) {
	_ensure_bindless_initialized();
	const uint32_t fallback = p_is_normal_hint ? BINDLESS_SLOT_FLAT_NORMAL : BINDLESS_SLOT_WHITE;
	if (p_rd_texture.is_null() || p_rd_texture == white_texture || p_rd_texture == flat_normal_texture) {
		return fallback;
	}
	if (const uint32_t *existing = bindless_texture_slots.getptr(p_rd_texture)) {
		return BINDLESS_BOUND_BIT | *existing;
	}
	if (bindless_used_count >= MAX_BINDLESS_TEXTURES) {
		_prune_dead_bindless_textures();
		if (const uint32_t *existing = bindless_texture_slots.getptr(p_rd_texture)) {
			return BINDLESS_BOUND_BIT | *existing;
		}
		if (bindless_used_count >= MAX_BINDLESS_TEXTURES) {
			WARN_PRINT_ONCE("Yutrel: Bindless material texture table reached MAX_BINDLESS_TEXTURES (2048); additional textures will fall back to default.");
			return fallback;
		}
	}
	const uint32_t slot = bindless_used_count++;
	bindless_textures.write[slot] = p_rd_texture;
	bindless_texture_slots.insert(p_rd_texture, slot);
	++bindless_texture_generation;
	return BINDLESS_BOUND_BIT | slot;
}

uint32_t MaterialSystem::resolve_bindless_texture(RID p_rs_texture, bool p_srgb, bool p_is_normal_hint, const String *p_slot_name) {
	_ensure_bindless_initialized();
	const uint32_t fallback = p_is_normal_hint ? BINDLESS_SLOT_FLAT_NORMAL : BINDLESS_SLOT_WHITE;
	if (p_rs_texture.is_null()) {
		return fallback;
	}
	auto *storage = TextureStorage::get_singleton();
	const RID rd_tex = storage->texture_get_rd_texture(p_rs_texture, p_srgb);
	if (rd_tex.is_null()) {
		return fallback;
	}
	if (p_slot_name && !checked_mipmap_textures.has(rd_tex)) {
		warn_if_missing_mipmaps(p_rs_texture, rd_tex, *p_slot_name);
	}
#ifdef TOOLS_ENABLED
	if (!detected_3d_textures.has(p_rs_texture)) {
		detected_3d_textures.insert(p_rs_texture);
		storage->texture_trigger_detect_3d(p_rs_texture);
	}
	if (p_is_normal_hint && !detected_normal_textures.has(p_rs_texture)) {
		detected_normal_textures.insert(p_rs_texture);
		storage->texture_trigger_detect_normal(p_rs_texture);
	}
#endif
	return resolve_bindless_rd_texture(rd_tex, p_is_normal_hint);
}

const Vector<RID> &MaterialSystem::get_bindless_textures() {
	_ensure_bindless_initialized();
	return bindless_textures;
}

uint32_t MaterialSystem::resolve_bindless_rd_texture_array(RID p_rd_texture, bool p_is_normal_hint) {
	_ensure_bindless_arrays_initialized();
	const uint32_t fallback = p_is_normal_hint ? BINDLESS_SLOT_FLAT_NORMAL : BINDLESS_SLOT_WHITE;
	if (p_rd_texture.is_null() || p_rd_texture == white_texture_array || p_rd_texture == flat_normal_texture_array) {
		return fallback;
	}
	if (const uint32_t *existing = bindless_texture_array_slots.getptr(p_rd_texture)) {
		return BINDLESS_BOUND_BIT | *existing;
	}
	RD *rd = RD::get_singleton();
	if (!rd->texture_is_valid(p_rd_texture) || rd->texture_get_format(p_rd_texture).texture_type != RD::TEXTURE_TYPE_2D_ARRAY) {
		WARN_PRINT_ONCE("Yutrel: Expected a TEXTURE_TYPE_2D_ARRAY resource for Tex2DArray shader parameter; falling back to default.");
		return fallback;
	}
	if (bindless_array_used_count >= MAX_BINDLESS_TEXTURE_ARRAYS) {
		_prune_dead_bindless_texture_arrays();
		if (const uint32_t *existing = bindless_texture_array_slots.getptr(p_rd_texture)) {
			return BINDLESS_BOUND_BIT | *existing;
		}
		if (bindless_array_used_count >= MAX_BINDLESS_TEXTURE_ARRAYS) {
			WARN_PRINT_ONCE("Yutrel: Bindless material texture array table reached MAX_BINDLESS_TEXTURE_ARRAYS (256); additional texture arrays will fall back to default.");
			return fallback;
		}
	}
	const uint32_t slot = bindless_array_used_count++;
	bindless_texture_arrays.write[slot] = p_rd_texture;
	bindless_texture_array_slots.insert(p_rd_texture, slot);
	++bindless_texture_array_generation;
	return BINDLESS_BOUND_BIT | slot;
}

uint32_t MaterialSystem::resolve_bindless_texture_array(RID p_rs_texture, bool p_srgb, bool p_is_normal_hint, const String *p_slot_name) {
	_ensure_bindless_arrays_initialized();
	const uint32_t fallback = p_is_normal_hint ? BINDLESS_SLOT_FLAT_NORMAL : BINDLESS_SLOT_WHITE;
	if (p_rs_texture.is_null()) {
		return fallback;
	}
	auto *storage = TextureStorage::get_singleton();
	const RID rd_tex = storage->texture_get_rd_texture(p_rs_texture, p_srgb);
	if (rd_tex.is_null()) {
		return fallback;
	}
	if (p_slot_name && !checked_mipmap_textures.has(rd_tex)) {
		warn_if_missing_mipmaps(p_rs_texture, rd_tex, *p_slot_name);
	}
#ifdef TOOLS_ENABLED
	if (!detected_3d_textures.has(p_rs_texture)) {
		detected_3d_textures.insert(p_rs_texture);
		storage->texture_trigger_detect_3d(p_rs_texture);
	}
	if (p_is_normal_hint && !detected_normal_textures.has(p_rs_texture)) {
		detected_normal_textures.insert(p_rs_texture);
		storage->texture_trigger_detect_normal(p_rs_texture);
	}
#endif
	return resolve_bindless_rd_texture_array(rd_tex, p_is_normal_hint);
}

uint32_t MaterialSystem::resolve_bindless_rd_texture_3d(RID p_rd_texture, bool p_is_normal_hint) {
	_ensure_bindless_3d_initialized();
	const uint32_t fallback = p_is_normal_hint ? BINDLESS_SLOT_FLAT_NORMAL : BINDLESS_SLOT_WHITE;
	if (p_rd_texture.is_null() || p_rd_texture == white_texture_3d || p_rd_texture == flat_normal_texture_3d) {
		return fallback;
	}
	if (const uint32_t *existing = bindless_texture_3d_slots.getptr(p_rd_texture)) {
		return BINDLESS_BOUND_BIT | *existing;
	}
	RD *rd = RD::get_singleton();
	if (!rd->texture_is_valid(p_rd_texture) || rd->texture_get_format(p_rd_texture).texture_type != RD::TEXTURE_TYPE_3D) {
		WARN_PRINT_ONCE("Yutrel: Expected a TEXTURE_TYPE_3D resource for Tex3D shader parameter; falling back to default.");
		return fallback;
	}
	if (bindless_3d_used_count >= MAX_BINDLESS_TEXTURES_3D) {
		_prune_dead_bindless_textures_3d();
		if (const uint32_t *existing = bindless_texture_3d_slots.getptr(p_rd_texture)) {
			return BINDLESS_BOUND_BIT | *existing;
		}
		if (bindless_3d_used_count >= MAX_BINDLESS_TEXTURES_3D) {
			WARN_PRINT_ONCE("Yutrel: Bindless material 3D texture table reached MAX_BINDLESS_TEXTURES_3D (256); additional 3D textures will fall back to default.");
			return fallback;
		}
	}
	const uint32_t slot = bindless_3d_used_count++;
	bindless_textures_3d.write[slot] = p_rd_texture;
	bindless_texture_3d_slots.insert(p_rd_texture, slot);
	++bindless_texture_3d_generation;
	return BINDLESS_BOUND_BIT | slot;
}

uint32_t MaterialSystem::resolve_bindless_texture_3d(RID p_rs_texture, bool p_srgb, bool p_is_normal_hint, const String * /*p_slot_name*/) {
	_ensure_bindless_3d_initialized();
	const uint32_t fallback = p_is_normal_hint ? BINDLESS_SLOT_FLAT_NORMAL : BINDLESS_SLOT_WHITE;
	if (p_rs_texture.is_null()) {
		return fallback;
	}
	auto *storage = TextureStorage::get_singleton();
	const RID rd_tex = storage->texture_get_rd_texture(p_rs_texture, p_srgb);
	if (rd_tex.is_null()) {
		return fallback;
	}
	return resolve_bindless_rd_texture_3d(rd_tex, p_is_normal_hint);
}

uint32_t MaterialSystem::resolve_custom_texture(const CustomTextureBinding &p_binding) {
	if (p_binding.kind == TextureKind::TEX_2D_ARRAY) {
		return p_binding.is_rd_texture
				? resolve_bindless_rd_texture_array(p_binding.texture_rid, p_binding.is_normal_hint)
				: resolve_bindless_texture_array(p_binding.texture_rid, p_binding.srgb, p_binding.is_normal_hint, &p_binding.name);
	}
	if (p_binding.kind == TextureKind::TEX_3D) {
		return p_binding.is_rd_texture
				? resolve_bindless_rd_texture_3d(p_binding.texture_rid, p_binding.is_normal_hint)
				: resolve_bindless_texture_3d(p_binding.texture_rid, p_binding.srgb, p_binding.is_normal_hint, &p_binding.name);
	}
	return p_binding.is_rd_texture
			? resolve_bindless_rd_texture(p_binding.texture_rid, p_binding.is_normal_hint)
			: resolve_bindless_texture(p_binding.texture_rid, p_binding.srgb, p_binding.is_normal_hint, &p_binding.name);
}

const Vector<RID> &MaterialSystem::get_bindless_texture_arrays() {
	_ensure_bindless_arrays_initialized();
	return bindless_texture_arrays;
}

const Vector<RID> &MaterialSystem::get_bindless_textures_3d() {
	_ensure_bindless_3d_initialized();
	return bindless_textures_3d;
}

static int channel_index_from_mask(const float (&p_mask)[4]) {
	if (p_mask[0] > 0.5f) {
		return 0;
	}
	if (p_mask[1] > 0.5f) {
		return 1;
	}
	if (p_mask[2] > 0.5f) {
		return 2;
	}
	if (p_mask[3] > 0.5f) {
		return 3;
	}
	return 4; // Gray
}

void MaterialSystem::_pack_standard_material(const MaterialData &p_data, const RID (&p_rd_textures)[TEXTURE_COUNT], Material &r_material) {
	const RID std_shader_rid = ShaderRegistry::get_standard_shader_rid();
	ERR_FAIL_COND(std_shader_rid.is_null());
	uint64_t version = ShaderRegistry::get_version(std_shader_rid);
	ERR_FAIL_COND(version == 0);

	if (standard_layout_version != version) {
		SlangCompilerService::SlangMaterialReflection refl;
		ERR_FAIL_COND(!ShaderRegistry::get_reflection(std_shader_rid, refl, version));
		standard_offsets = {};
		standard_param_size = refl.ubo_size;
		for (const auto &f : refl.fields) {
			if (f.name == "shading_model") {
				standard_offsets.shading_model = f.offset;
			} else if (f.name == "vertex_color_use_as_albedo") {
				standard_offsets.vertex_color_use_as_albedo = f.offset;
			} else if (f.name == "vertex_color_is_srgb") {
				standard_offsets.vertex_color_is_srgb = f.offset;
			} else if (f.name == "base_color") {
				standard_offsets.base_color = f.offset;
			} else if (f.name == "metallic") {
				standard_offsets.metallic = f.offset;
			} else if (f.name == "metallic_channel") {
				standard_offsets.metallic_channel = f.offset;
			} else if (f.name == "roughness") {
				standard_offsets.roughness = f.offset;
			} else if (f.name == "roughness_channel") {
				standard_offsets.roughness_channel = f.offset;
			} else if (f.name == "specular") {
				standard_offsets.specular = f.offset;
			} else if (f.name == "normal_scale") {
				standard_offsets.normal_scale = f.offset;
			} else if (f.name == "occlusion_strength") {
				standard_offsets.occlusion_strength = f.offset;
			} else if (f.name == "occlusion_channel") {
				standard_offsets.occlusion_channel = f.offset;
			} else if (f.name == "emissive_color") {
				standard_offsets.emissive_color = f.offset;
			} else if (f.name == "emissive_strength") {
				standard_offsets.emissive_strength = f.offset;
			} else if (f.name == "emission_operator") {
				standard_offsets.emission_operator = f.offset;
			} else if (f.name == "uv_scale") {
				standard_offsets.uv_scale = f.offset;
			} else if (f.name == "uv_offset") {
				standard_offsets.uv_offset = f.offset;
			}
		}
		for (const auto &t : refl.textures) {
			if (t.name == "base_color_texture") {
				standard_offsets.base_color_texture = t.offset;
			} else if (t.name == "metallic_texture") {
				standard_offsets.metallic_texture = t.offset;
			} else if (t.name == "roughness_texture") {
				standard_offsets.roughness_texture = t.offset;
			} else if (t.name == "normal_texture") {
				standard_offsets.normal_texture = t.offset;
			} else if (t.name == "occlusion_texture") {
				standard_offsets.occlusion_texture = t.offset;
			} else if (t.name == "emissive_texture") {
				standard_offsets.emissive_texture = t.offset;
			}
		}
		standard_layout_version = version;
	}

	r_material.custom_shader_rid = std_shader_rid;
	r_material.custom_shader_version = version;
	r_material.render_config = {};
	r_material.custom_ubo_bytes.resize_initialized(standard_param_size);
	uint8_t *dst = r_material.custom_ubo_bytes.ptrw();
	auto write_u32 = [&](uint32_t p_off, uint32_t p_val) {
		if (p_off + sizeof(uint32_t) <= standard_param_size) {
			memcpy(dst + p_off, &p_val, sizeof(uint32_t));
		}
	};
	auto write_bytes = [&](uint32_t p_off, const void *p_src, size_t p_sz) {
		if (p_off + p_sz <= standard_param_size) {
			memcpy(dst + p_off, p_src, p_sz);
		}
	};

	write_u32(standard_offsets.shading_model, (p_data.flags & MaterialData::UNLIT) ? 1u : 0u);
	write_u32(standard_offsets.vertex_color_use_as_albedo, (p_data.flags & MaterialData::VERTEX_COLOR) ? 1u : 0u);
	write_u32(standard_offsets.vertex_color_is_srgb, (p_data.flags & MaterialData::SRGB_VERTEX_COLOR) ? 1u : 0u);
	write_bytes(standard_offsets.base_color, p_data.albedo, sizeof(p_data.albedo));
	write_bytes(standard_offsets.metallic, &p_data.metallic, sizeof(float));
	write_u32(standard_offsets.metallic_channel, uint32_t(channel_index_from_mask(p_data.metallic_channel)));
	write_bytes(standard_offsets.roughness, &p_data.roughness, sizeof(float));
	write_u32(standard_offsets.roughness_channel, uint32_t(channel_index_from_mask(p_data.roughness_channel)));
	write_bytes(standard_offsets.specular, &p_data.specular, sizeof(float));
	write_bytes(standard_offsets.normal_scale, &p_data.normal_scale, sizeof(float));
	write_bytes(standard_offsets.occlusion_strength, &p_data.ao_strength, sizeof(float));
	write_u32(standard_offsets.occlusion_channel, uint32_t(channel_index_from_mask(p_data.ao_channel)));
	write_bytes(standard_offsets.emissive_color, p_data.emission, sizeof(p_data.emission));
	write_bytes(standard_offsets.emissive_strength, &p_data.emission_energy, sizeof(float));
	write_u32(standard_offsets.emission_operator, (p_data.flags & MaterialData::EMISSION_OP_MULTIPLY) ? 0u : 1u);
	write_bytes(standard_offsets.uv_scale, &p_data.uv_transform[0], 2 * sizeof(float));
	write_bytes(standard_offsets.uv_offset, &p_data.uv_transform[2], 2 * sizeof(float));

	r_material.custom_textures.clear();
	auto add_rd_tex = [&](const char *p_name, RID p_rd_tex, uint32_t p_off, bool p_srgb, bool p_normal) {
		if (p_off == UINT32_MAX) {
			return;
		}
		const RID fallback = p_normal ? flat_normal_texture : white_texture;
		const RID effective = (p_rd_tex.is_valid() && p_rd_tex != fallback) ? p_rd_tex : RID();
		r_material.custom_textures.push_back({ p_name, effective, p_off, p_srgb, p_normal, true });
	};
	add_rd_tex("base_color_texture", p_rd_textures[ALBEDO], standard_offsets.base_color_texture, true, false);
	add_rd_tex("metallic_texture", p_rd_textures[METALLIC], standard_offsets.metallic_texture, false, false);
	add_rd_tex("roughness_texture", p_rd_textures[ROUGHNESS], standard_offsets.roughness_texture, false, false);
	add_rd_tex("normal_texture", p_rd_textures[NORMAL], standard_offsets.normal_texture, false, true);
	add_rd_tex("occlusion_texture", p_rd_textures[AO], standard_offsets.occlusion_texture, false, false);
	add_rd_tex("emissive_texture", p_rd_textures[EMISSION], standard_offsets.emissive_texture, true, false);
}

void MaterialSystem::warn_if_missing_mipmaps(RID p_texture_rid, RID p_rd_texture, const String &p_slot_name) {
	if (p_rd_texture.is_null() || p_rd_texture == white_texture || p_rd_texture == flat_normal_texture ||
			p_rd_texture == white_texture_array || p_rd_texture == flat_normal_texture_array ||
			p_rd_texture == white_texture_3d || p_rd_texture == flat_normal_texture_3d) {
		return;
	}
	if (checked_mipmap_textures.has(p_rd_texture)) {
		return;
	}
	checked_mipmap_textures.insert(p_rd_texture);

	const RD::TextureFormat fmt = RD::get_singleton()->texture_get_format(p_rd_texture);
	if ((fmt.texture_type != RD::TEXTURE_TYPE_2D && fmt.texture_type != RD::TEXTURE_TYPE_2D_ARRAY) || fmt.mipmaps > 1 || fmt.width < 64 || fmt.height < 64) {
		return;
	}
	constexpr uint32_t DYNAMIC_USAGE_MASK = RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT |
			RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
	if ((fmt.usage_bits & DYNAMIC_USAGE_MASK) != 0) {
		return;
	}

	constexpr uint32_t MAX_WARNINGS = 8;
	++missing_mipmap_warning_count;
	if (missing_mipmap_warning_count <= MAX_WARNINGS) {
		const String path = p_texture_rid.is_valid() ? TextureStorage::get_singleton()->texture_get_path(p_texture_rid) : String();
		if (!path.is_empty()) {
			WARN_PRINT(vformat("Yutrel: Material texture '%s' (slot '%s', %dx%d) has no mipmaps. Enable mipmaps in import settings or regenerate the KTX2 asset with mipmaps to avoid distant aliasing and L1 texture cache thrashing.",
					path, p_slot_name, fmt.width, fmt.height));
		} else {
			WARN_PRINT(vformat("Yutrel: Material texture in slot '%s' (%dx%d) has no mipmaps. Enable mipmaps in import settings or regenerate the KTX2 asset with mipmaps to avoid distant aliasing and L1 texture cache thrashing.",
					p_slot_name, fmt.width, fmt.height));
		}
	} else if (missing_mipmap_warning_count == MAX_WARNINGS + 1) {
		WARN_PRINT("Yutrel: Additional material textures without mipmaps detected; suppressing further missing-mipmap warnings for this session.");
	}
}

void MaterialSystem::warn_if_missing_mipmaps(RID p_texture_rid, RID p_rd_texture, const char *p_slot_name) {
	if (p_rd_texture.is_null() || p_rd_texture == white_texture || p_rd_texture == flat_normal_texture || checked_mipmap_textures.has(p_rd_texture)) {
		return;
	}
	warn_if_missing_mipmaps(p_texture_rid, p_rd_texture, String(p_slot_name));
}

bool MaterialSystem::get_material(RID p_material, Material &r_material, bool p_fetch_next_pass, bool p_resolve_proxy_textures, bool p_allow_light_function) {
	get_white_texture();
	if (flat_normal_texture.is_null()) {
		flat_normal_texture = make_fallback({ 128, 128, 255, 255 }, "Yutrel Flat Normal");
	}
	ERR_FAIL_COND_V(white_texture.is_null() || flat_normal_texture.is_null(), false);

	if (p_resolve_proxy_textures) {
		for (int i = 0; i < TEXTURE_COUNT; ++i) {
			r_material.textures[i] = i == NORMAL ? flat_normal_texture : white_texture;
		}
	}
	if (p_material.is_null()) {
		if (!p_resolve_proxy_textures) {
			for (int i = 0; i < TEXTURE_COUNT; ++i) {
				r_material.textures[i] = i == NORMAL ? flat_normal_texture : white_texture;
			}
		}
		r_material.possible_shading_models = shading_model_bit(SHADING_STANDARD);
		r_material.next_pass = RID();
		r_material.data.flags = MaterialData::EMISSION_OP_MULTIPLY;
		_pack_standard_material(r_material.data, r_material.textures, r_material);
		return true;
	}
	r_material.next_pass = p_fetch_next_pass ? MaterialStorage::get_singleton()->material_get_next_pass(p_material) : RID();
	MaterialSettings native;
	if (MaterialSettings::get(p_material, native)) {
		static_cast<CustomMaterialData &>(r_material) = std::move(static_cast<CustomMaterialData &>(native));
		r_material.data = native.data;
		if (r_material.is_forward()) {
			r_material.possible_shading_models = shading_model_bit(SHADING_UNLIT);
			r_material.transparent = r_material.render_config.queue != ForwardQueue::OPAQUE;
		} else if (r_material.is_decal()) {
			r_material.possible_shading_models = 0;
			r_material.transparent = false;
		} else if (r_material.is_light_function() || r_material.is_sky() || r_material.is_volumetric_fog()) {
			if (!p_allow_light_function) {
				return false;
			}
			r_material.possible_shading_models = 0;
			r_material.transparent = false;
		} else {
			if (r_material.custom_shader_rid.is_null() || r_material.possible_shading_models == 0) {
				r_material.possible_shading_models = (r_material.data.flags & MaterialData::UNLIT) ? shading_model_bit(SHADING_UNLIT) : shading_model_bit(SHADING_STANDARD);
			}
			r_material.transparent = (native.data.flags & MaterialData::TRANSPARENT) != 0;
		}
		r_material.blend_mode = BlendMode(native.data.blend_mode);
		r_material.render_priority = native.render_priority;
		if (p_resolve_proxy_textures) {
			auto *textures = TextureStorage::get_singleton();
			for (int i = 0; i < TEXTURE_COUNT; i++) {
				if (native.textures[i].is_valid()) {
					const RID texture = textures->texture_get_rd_texture(native.textures[i], (i == ALBEDO && native.albedo_srgb) || i == EMISSION);
					if (texture.is_valid()) {
						r_material.textures[i] = texture;
						warn_if_missing_mipmaps(native.textures[i], texture, texture_slot_name(i));
					}
#ifdef TOOLS_ENABLED
					if (!detected_3d_textures.has(native.textures[i])) {
						detected_3d_textures.insert(native.textures[i]);
						textures->texture_trigger_detect_3d(native.textures[i]);
					}
					if (i == NORMAL && !detected_normal_textures.has(native.textures[i])) {
						detected_normal_textures.insert(native.textures[i]);
						textures->texture_trigger_detect_normal(native.textures[i]);
					}
#endif
				}
			}
#ifdef TOOLS_ENABLED
			if (native.textures[ROUGHNESS].is_valid() && native.textures[NORMAL].is_valid() && !detected_roughness_textures.has(native.textures[ROUGHNESS])) {
				detected_roughness_textures.insert(native.textures[ROUGHNESS]);
				RSE::TextureDetectRoughnessChannel channel = RSE::TEXTURE_DETECT_ROUGHNESS_R;
				if (native.data.roughness_channel[1] > 0.5f) {
					channel = RSE::TEXTURE_DETECT_ROUGHNESS_G;
				} else if (native.data.roughness_channel[2] > 0.5f) {
					channel = RSE::TEXTURE_DETECT_ROUGHNESS_B;
				} else if (native.data.roughness_channel[3] > 0.5f) {
					channel = RSE::TEXTURE_DETECT_ROUGHNESS_A;
				}
				textures->texture_trigger_detect_roughness(native.textures[ROUGHNESS], native.textures[NORMAL], channel);
			}
#endif
			finalize_texture_flags(r_material, white_texture);
		}
		return true;
	}
	if (!p_resolve_proxy_textures) {
		for (int i = 0; i < TEXTURE_COUNT; ++i) {
			r_material.textures[i] = i == NORMAL ? flat_normal_texture : white_texture;
		}
	}
	const BridgeMaterialData *source = get_bridge_data(p_material);
	if (!source || !source->shader->standard) {
		return false;
	}

	auto *textures = TextureStorage::get_singleton();
	const BridgeShaderData &shader = *source->shader;
	if (!source->cached_valid || source->cached_shader_revision != shader.revision || source->cached_material_revision != source->revision) {
		auto *materials = MaterialStorage::get_singleton();
		MaterialData data;
		data.flags = shader.flags;
		if (shader.transparent) {
			data.flags |= MaterialData::TRANSPARENT;
		}
		data.blend_mode = shader.blend_mode;
		const auto param = [&](const StringName &p_name) { return materials->material_get_param(p_material, p_name); };
		const auto scalar = [&](const StringName &p_name, float p_default) {
			const Variant value = param(p_name);
			return value.is_num() ? float(value) : p_default;
		};
		const auto raw_tex = [&](const StringName &p_name) -> RID {
			const Variant value = param(p_name);
			return value.get_type() == Variant::RID ? RID(value) : RID();
		};
		for (int i = 0; i < TEXTURE_COUNT; ++i) {
			source->cached_raw_textures[i] = RID();
		}

		const Variant albedo = param(SNAME("albedo"));
		if (albedo.get_type() == Variant::COLOR) {
			const Color linear = Color(albedo).srgb_to_linear();
			for (int i = 0; i < 4; ++i) {
				data.albedo[i] = linear[i];
			}
		}
		source->cached_raw_textures[ALBEDO] = raw_tex(SNAME("texture_albedo"));
		if (shader.normal_enabled) {
			source->cached_raw_textures[NORMAL] = raw_tex(SNAME("texture_normal"));
		}
		data.normal_scale = scalar(SNAME("normal_scale"), 1.0f);
		data.specular = scalar(SNAME("specular"), 0.5f);
		data.alpha_scissor_threshold = scalar(SNAME("alpha_scissor_threshold"), 0.5f);
		if (shader.orm) {
			source->cached_raw_textures[ROUGHNESS] = raw_tex(SNAME("texture_orm"));
		} else {
			data.roughness = scalar(SNAME("roughness"), 1.0f);
			data.metallic = scalar(SNAME("metallic"), 0.0f);
			source->cached_raw_textures[ROUGHNESS] = raw_tex(SNAME("texture_roughness"));
			source->cached_raw_textures[METALLIC] = raw_tex(SNAME("texture_metallic"));
			store_mask(data.roughness_channel, shader.roughness_channel);
			const Variant metallic_channel = param(SNAME("metallic_texture_channel"));
			if (metallic_channel.get_type() == Variant::VECTOR4) {
				store_mask(data.metallic_channel, metallic_channel);
			}
			if (shader.ao_enabled) {
				source->cached_raw_textures[AO] = raw_tex(SNAME("texture_ambient_occlusion"));
				const Variant ao_channel = param(SNAME("ao_texture_channel"));
				if (ao_channel.get_type() == Variant::VECTOR4) {
					store_mask(data.ao_channel, ao_channel);
				}
			}
		}

		if (shader.emission_enabled) {
			const Variant emission = param(SNAME("emission"));
			if (emission.get_type() == Variant::COLOR) {
				const Color linear = Color(emission).srgb_to_linear();
				for (int i = 0; i < 3; ++i) {
					data.emission[i] = linear[i];
				}
			}
			data.emission_energy = scalar(SNAME("emission_energy"), 1.0f);
			source->cached_raw_textures[EMISSION] = raw_tex(SNAME("texture_emission"));
		}
		const Variant uv_scale = param(SNAME("uv1_scale"));
		const Variant uv_offset = param(SNAME("uv1_offset"));
		if (uv_scale.get_type() == Variant::VECTOR3) {
			const Vector3 uv = uv_scale;
			data.uv_transform[0] = uv.x;
			data.uv_transform[1] = uv.y;
		}
		if (uv_offset.get_type() == Variant::VECTOR3) {
			const Vector3 uv = uv_offset;
			data.uv_transform[2] = uv.x;
			data.uv_transform[3] = uv.y;
		}
		source->cached_data = data;
		source->cached_transparent = shader.transparent;
		source->cached_blend_mode = shader.blend_mode;
		source->cached_render_priority = source->priority;
		source->cached_possible_shading_models = (data.flags & MaterialData::UNLIT) ? shading_model_bit(SHADING_UNLIT) : shading_model_bit(SHADING_STANDARD);
		source->cached_shader_revision = shader.revision;
		source->cached_material_revision = source->revision;
		source->cached_valid = true;
	}

	r_material.transparent = source->cached_transparent;
	r_material.blend_mode = source->cached_blend_mode;
	r_material.render_priority = source->cached_render_priority;
	r_material.possible_shading_models = source->cached_possible_shading_models;
	r_material.data = source->cached_data;
	MaterialData &data = r_material.data;
	bool has_rd[TEXTURE_COUNT] = {};
	for (int i = 0; i < TEXTURE_COUNT; ++i) {
		if (source->cached_raw_textures[i].is_valid()) {
			const bool srgb = (i == ALBEDO) || (i == EMISSION);
			const RID rd_texture = textures->texture_get_rd_texture(source->cached_raw_textures[i], srgb);
			if (rd_texture.is_valid()) {
				r_material.textures[i] = rd_texture;
				has_rd[i] = true;
				warn_if_missing_mipmaps(source->cached_raw_textures[i], rd_texture, texture_slot_name(i));
			}
		}
	}
	if (shader.normal_enabled && has_rd[NORMAL]) {
		data.flags |= MaterialData::HAS_NORMAL_MAP;
	}
	if (shader.orm && has_rd[ROUGHNESS]) {
		r_material.textures[METALLIC] = r_material.textures[ROUGHNESS];
		if (shader.ao_enabled) {
			r_material.textures[AO] = r_material.textures[ROUGHNESS];
		}
		data.metallic = 1;
		store_mask(data.roughness_channel, Vector4(0, 1, 0, 0));
		store_mask(data.metallic_channel, Vector4(0, 0, 1, 0));
	}
	if (!shader.orm && shader.ao_enabled && !has_rd[AO]) {
		store_mask(data.ao_channel, Vector4(1, 0, 0, 0));
	}
	if (shader.emission_enabled && has_rd[EMISSION]) {
		data.flags |= MaterialData::HAS_EMISSION_TEXTURE;
	}
	finalize_texture_flags(r_material, white_texture);
	r_material.revision = source->revision ^ (shader.revision << 32);
	_pack_standard_material(r_material.data, r_material.textures, r_material);
	return true;
}

void MaterialSystem::set_sampler_state(float p_mip_lod_bias, float p_anisotropy_max) {
	// Quantize LOD bias so continuous viewport resizing reuses a bounded sampler set.
	const float quantized = Math::round(p_mip_lod_bias * 64.0f) / 64.0f;
	const float bias = quantized == 0.0f ? 0.0f : quantized;
	const float anisotropy = CLAMP(p_anisotropy_max, 1.0f, 16.0f);
	uint32_t bias_bits = 0;
	memcpy(&bias_bits, &bias, sizeof(bias_bits));
	const uint64_t key = (uint64_t(bias_bits) << 32) | uint32_t(anisotropy);
	if (const RID *cached = material_samplers.getptr(key); cached && cached->is_valid()) {
		active_sampler = *cached;
		return;
	}
	RD::SamplerState state;
	state.mag_filter = state.min_filter = state.mip_filter = RD::SAMPLER_FILTER_LINEAR;
	state.repeat_u = state.repeat_v = state.repeat_w = RD::SAMPLER_REPEAT_MODE_REPEAT;
	state.lod_bias = bias;
	state.use_anisotropy = anisotropy > 1.0f;
	state.anisotropy_max = anisotropy;
	const RID sampler = RD::get_singleton()->sampler_create(state);
	if (sampler.is_valid()) {
		material_samplers.insert(key, sampler);
		active_sampler = sampler;
	}
}

RID MaterialSystem::get_material_sampler() const {
	return active_sampler.is_valid() ? active_sampler : MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS_ANISOTROPIC, RSE::CANVAS_ITEM_TEXTURE_REPEAT_ENABLED);
}

RID MaterialSystem::get_linear_clamp_sampler() {
	if (linear_clamp_sampler.is_null()) {
		RD::SamplerState state;
		state.mag_filter = state.min_filter = state.mip_filter = RD::SAMPLER_FILTER_LINEAR;
		state.repeat_u = state.repeat_v = state.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		linear_clamp_sampler = RD::get_singleton()->sampler_create(state);
	}
	return linear_clamp_sampler;
}

RID MaterialSystem::get_point_clamp_sampler() {
	if (point_clamp_sampler.is_null()) {
		RD::SamplerState state;
		state.mag_filter = state.min_filter = state.mip_filter = RD::SAMPLER_FILTER_NEAREST;
		state.repeat_u = state.repeat_v = state.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		point_clamp_sampler = RD::get_singleton()->sampler_create(state);
	}
	return point_clamp_sampler;
}

} // namespace yutrel
