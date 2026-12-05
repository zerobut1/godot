/**************************************************************************/
/*  yutrel_material_bridge.cpp                                            */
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

#include "yutrel_material_bridge.h"

#include "yutrel_material_settings.h"

#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

#include <atomic>

namespace RendererSceneRenderImplementation {

namespace {

using MaterialStorage = RendererRD::MaterialStorage;
using TextureStorage = RendererRD::TextureStorage;

std::atomic<uint64_t> g_bridge_material_revision{ 1 };

struct BridgeShaderData : MaterialStorage::ShaderData {
	using Bridge = YutrelMaterialBridge;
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
	YutrelMaterialBridge::GizmoStyle gizmo;
#endif

	void set_code(const String &p_code) override {
		using Data = YutrelMaterialData;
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
	mutable YutrelMaterialData cached_data;
	mutable RID cached_raw_textures[YutrelMaterialBridge::TEXTURE_COUNT];
	mutable bool cached_transparent = false;
	mutable YutrelMaterialBridge::BlendMode cached_blend_mode = YutrelMaterialBridge::BLEND_MIX;
	mutable int32_t cached_render_priority = 0;
	mutable uint32_t cached_possible_shading_models = 0;

	explicit BridgeMaterialData(MaterialStorage::ShaderData *p_shader) :
			shader(static_cast<const BridgeShaderData *>(p_shader)) {
		g_bridge_material_revision.fetch_add(1, std::memory_order_relaxed);
	}
	void set_render_priority(int p_priority) override {
		if (priority != p_priority) {
			priority = p_priority;
			++revision;
			g_bridge_material_revision.fetch_add(1, std::memory_order_relaxed);
		}
	}
	void set_next_pass(RID p_pass) override {
		++revision;
		g_bridge_material_revision.fetch_add(1, std::memory_order_relaxed);
	}
	bool update_parameters(const HashMap<StringName, Variant> &p_parameters, bool p_uniform_dirty, bool p_textures_dirty) override {
		if (p_uniform_dirty || p_textures_dirty) {
			++revision;
			g_bridge_material_revision.fetch_add(1, std::memory_order_relaxed);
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
	static constexpr const char *NAMES[YutrelMaterialBridge::TEXTURE_COUNT] = {
		"albedo",
		"normal",
		"roughness",
		"metallic",
		"ao",
		"emission",
	};
	return (p_slot >= 0 && p_slot < YutrelMaterialBridge::TEXTURE_COUNT) ? NAMES[p_slot] : "unknown";
}

void finalize_texture_flags(YutrelMaterialBridge::Material &r_material, RID p_white_texture) {
	constexpr uint32_t mask = YutrelMaterialData::HAS_ALBEDO_TEXTURE | YutrelMaterialData::HAS_ROUGHNESS_TEXTURE |
			YutrelMaterialData::HAS_METALLIC_TEXTURE | YutrelMaterialData::HAS_OCCLUSION_TEXTURE |
			YutrelMaterialData::METALLIC_SHARES_ROUGHNESS | YutrelMaterialData::OCCLUSION_SHARES_ROUGHNESS;
	uint32_t &flags = r_material.data.flags;
	flags &= ~mask;
	const RID albedo = r_material.textures[YutrelMaterialBridge::ALBEDO];
	const RID roughness = r_material.textures[YutrelMaterialBridge::ROUGHNESS];
	const RID metallic = r_material.textures[YutrelMaterialBridge::METALLIC];
	const RID ao = r_material.textures[YutrelMaterialBridge::AO];
	if (albedo.is_valid() && albedo != p_white_texture) {
		flags |= YutrelMaterialData::HAS_ALBEDO_TEXTURE;
	}
	const bool has_roughness = roughness.is_valid() && roughness != p_white_texture;
	if (has_roughness) {
		flags |= YutrelMaterialData::HAS_ROUGHNESS_TEXTURE;
	}
	if (metallic.is_valid() && metallic != p_white_texture) {
		flags |= YutrelMaterialData::HAS_METALLIC_TEXTURE;
		if (has_roughness && metallic == roughness) {
			flags |= YutrelMaterialData::METALLIC_SHARES_ROUGHNESS;
		}
	}
	if (ao.is_valid() && ao != p_white_texture) {
		flags |= YutrelMaterialData::HAS_OCCLUSION_TEXTURE;
		if (has_roughness && ao == roughness) {
			flags |= YutrelMaterialData::OCCLUSION_SHARES_ROUGHNESS;
		}
	}
}

} // namespace

YutrelMaterialBridge::YutrelMaterialBridge() {
	auto *materials = MaterialStorage::get_singleton();
	materials->shader_set_data_request_function(MaterialStorage::SHADER_TYPE_3D, []() -> MaterialStorage::ShaderData * {
		return memnew(BridgeShaderData);
	});
	materials->material_set_data_request_function(MaterialStorage::SHADER_TYPE_3D, [](MaterialStorage::ShaderData *p_shader) -> MaterialStorage::MaterialData * {
		return memnew(BridgeMaterialData(p_shader));
	});
}

YutrelMaterialBridge::~YutrelMaterialBridge() {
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
}

RID YutrelMaterialBridge::get_surface_material(const RenderGeometryInstanceBase &p_instance, RID p_mesh, int p_surface_index) {
	const auto &overrides = *p_instance.data;
	if (overrides.material_override.is_valid()) {
		return overrides.material_override;
	}
	if (p_surface_index < overrides.surface_materials.size() && overrides.surface_materials[p_surface_index].is_valid()) {
		return overrides.surface_materials[p_surface_index];
	}
	return RendererRD::MeshStorage::get_singleton()->mesh_surface_get_material(p_mesh, p_surface_index);
}

RID YutrelMaterialBridge::get_surface_material_from_surface(const RenderGeometryInstanceBase &p_instance, void *p_surface, int p_surface_index) {
	const auto &overrides = *p_instance.data;
	if (overrides.material_override.is_valid()) {
		return overrides.material_override;
	}
	if (p_surface_index < overrides.surface_materials.size() && overrides.surface_materials[p_surface_index].is_valid()) {
		return overrides.surface_materials[p_surface_index];
	}
	return RendererRD::MeshStorage::get_singleton()->mesh_surface_get_material(p_surface);
}

uint64_t YutrelMaterialBridge::get_change_revision() const {
	return g_bridge_material_revision.load(std::memory_order_relaxed) + YutrelMaterialSettings::get_change_revision();
}

#ifdef TOOLS_ENABLED
const YutrelMaterialBridge::GizmoStyle *YutrelMaterialBridge::get_gizmo_style(RID p_material, int32_t &r_priority) {
	const BridgeMaterialData *material = get_bridge_data(p_material);
	if (!material || !material->shader->gizmo.supported) {
		return nullptr;
	}
	r_priority = material->priority;
	return &material->shader->gizmo;
}
#endif

RID YutrelMaterialBridge::get_white_texture() {
	if (white_texture.is_null()) {
		white_texture = make_fallback({ 255, 255, 255, 255 }, "Yutrel White");
	}
	return white_texture;
}

void YutrelMaterialBridge::warn_if_missing_mipmaps(RID p_texture_rid, RID p_rd_texture, const String &p_slot_name) {
	if (p_rd_texture.is_null() || p_rd_texture == white_texture || p_rd_texture == flat_normal_texture) {
		return;
	}
	if (checked_mipmap_textures.has(p_rd_texture)) {
		return;
	}
	checked_mipmap_textures.insert(p_rd_texture);

	const RD::TextureFormat fmt = RD::get_singleton()->texture_get_format(p_rd_texture);
	if (fmt.texture_type != RD::TEXTURE_TYPE_2D || fmt.mipmaps > 1 || fmt.width < 64 || fmt.height < 64) {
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

void YutrelMaterialBridge::warn_if_missing_mipmaps(RID p_texture_rid, RID p_rd_texture, const char *p_slot_name) {
	if (p_rd_texture.is_null() || p_rd_texture == white_texture || p_rd_texture == flat_normal_texture || checked_mipmap_textures.has(p_rd_texture)) {
		return;
	}
	warn_if_missing_mipmaps(p_texture_rid, p_rd_texture, String(p_slot_name));
}

bool YutrelMaterialBridge::get_material(RID p_material, Material &r_material, bool p_fetch_next_pass) {
	get_white_texture();
	if (flat_normal_texture.is_null()) {
		flat_normal_texture = make_fallback({ 128, 128, 255, 255 }, "Yutrel Flat Normal");
	}
	ERR_FAIL_COND_V(white_texture.is_null() || flat_normal_texture.is_null(), false);

	for (int i = 0; i < TEXTURE_COUNT; ++i) {
		r_material.textures[i] = i == NORMAL ? flat_normal_texture : white_texture;
	}
	if (p_material.is_null()) {
		r_material.possible_shading_models = shading_model_bit(SHADING_STANDARD);
		r_material.next_pass = RID();
		return true;
	}
	r_material.next_pass = p_fetch_next_pass ? MaterialStorage::get_singleton()->material_get_next_pass(p_material) : RID();
	YutrelMaterialSettings native;
	if (YutrelMaterialSettings::get(p_material, native)) {
		auto *textures = TextureStorage::get_singleton();
		static_cast<YutrelCustomMaterialData &>(r_material) = native;
		r_material.data = native.data;
		if (r_material.is_forward()) {
			r_material.possible_shading_models = shading_model_bit(SHADING_UNLIT);
			r_material.transparent = r_material.render_config.queue == YutrelForwardQueue::TRANSPARENT;
		} else {
			if (r_material.custom_shader_rid.is_null() || r_material.possible_shading_models == 0) {
				r_material.possible_shading_models = (r_material.data.flags & YutrelMaterialData::UNLIT) ? shading_model_bit(SHADING_UNLIT) : shading_model_bit(SHADING_STANDARD);
			}
			r_material.transparent = (native.data.flags & YutrelMaterialData::TRANSPARENT) != 0;
		}
		r_material.blend_mode = BlendMode(native.data.blend_mode);
		r_material.render_priority = native.render_priority;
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
		return true;
	}
	const BridgeMaterialData *source = get_bridge_data(p_material);
	if (!source || !source->shader->standard) {
		return false;
	}

	auto *textures = TextureStorage::get_singleton();
	const BridgeShaderData &shader = *source->shader;
	if (!source->cached_valid || source->cached_shader_revision != shader.revision || source->cached_material_revision != source->revision) {
		auto *materials = MaterialStorage::get_singleton();
		YutrelMaterialData data;
		data.flags = shader.flags;
		if (shader.transparent) {
			data.flags |= YutrelMaterialData::TRANSPARENT;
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
		source->cached_possible_shading_models = (data.flags & YutrelMaterialData::UNLIT) ? shading_model_bit(SHADING_UNLIT) : shading_model_bit(SHADING_STANDARD);
		source->cached_shader_revision = shader.revision;
		source->cached_material_revision = source->revision;
		source->cached_valid = true;
	}

	r_material.transparent = source->cached_transparent;
	r_material.blend_mode = source->cached_blend_mode;
	r_material.render_priority = source->cached_render_priority;
	r_material.possible_shading_models = source->cached_possible_shading_models;
	r_material.data = source->cached_data;
	YutrelMaterialData &data = r_material.data;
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
		data.flags |= YutrelMaterialData::HAS_NORMAL_MAP;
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
		data.flags |= YutrelMaterialData::HAS_EMISSION_TEXTURE;
	}
	finalize_texture_flags(r_material, white_texture);
	return true;
}

void YutrelMaterialBridge::set_sampler_state(float p_mip_lod_bias, float p_anisotropy_max) {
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

RID YutrelMaterialBridge::get_material_sampler() const {
	return active_sampler.is_valid() ? active_sampler : MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS_ANISOTROPIC, RSE::CANVAS_ITEM_TEXTURE_REPEAT_ENABLED);
}

RID YutrelMaterialBridge::get_linear_clamp_sampler() {
	if (linear_clamp_sampler.is_null()) {
		RD::SamplerState state;
		state.mag_filter = state.min_filter = state.mip_filter = RD::SAMPLER_FILTER_LINEAR;
		state.repeat_u = state.repeat_v = state.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		linear_clamp_sampler = RD::get_singleton()->sampler_create(state);
	}
	return linear_clamp_sampler;
}

RID YutrelMaterialBridge::get_point_clamp_sampler() {
	if (point_clamp_sampler.is_null()) {
		RD::SamplerState state;
		state.mag_filter = state.min_filter = state.mip_filter = RD::SAMPLER_FILTER_NEAREST;
		state.repeat_u = state.repeat_v = state.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		point_clamp_sampler = RD::get_singleton()->sampler_create(state);
	}
	return point_clamp_sampler;
}

YutrelMaterialBridge::Bindings YutrelMaterialBridge::get_bindings(const Material &p_material) const {
	Bindings bindings;
	for (int i = 0; i < TEXTURE_COUNT; i++) {
		bindings.textures[i] = p_material.textures[i];
	}
	bindings.sampler = get_material_sampler();
	return bindings;
}

RID YutrelMaterialBridge::get_uniform_set(RID p_shader, const Bindings &p_bindings) {
	return UniformSetCacheRD::get_singleton()->get_cache(p_shader, 1,
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, ALBEDO, p_bindings.textures[ALBEDO]),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, NORMAL, p_bindings.textures[NORMAL]),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, ROUGHNESS, p_bindings.textures[ROUGHNESS]),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, METALLIC, p_bindings.textures[METALLIC]),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, AO, p_bindings.textures[AO]),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, EMISSION, p_bindings.textures[EMISSION]),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, TEXTURE_COUNT, p_bindings.sampler));
}

} // namespace RendererSceneRenderImplementation
