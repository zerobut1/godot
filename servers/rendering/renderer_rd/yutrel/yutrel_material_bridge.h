/**************************************************************************/
/*  yutrel_material_bridge.h                                              */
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

#include "core/templates/hash_set.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"

class RenderGeometryInstanceBase;

namespace RendererSceneRenderImplementation {

struct YutrelMaterialData {
	enum Flags : uint32_t {
		HAS_NORMAL_MAP = 1 << 0,
		ALPHA_SCISSOR = 1 << 1,
		DOUBLE_SIDED = 1 << 2,
		VERTEX_COLOR = 1 << 3,
		SRGB_VERTEX_COLOR = 1 << 4,
		EMISSION_OP_MULTIPLY = 1 << 5,
		HAS_EMISSION_TEXTURE = 1 << 6,
		UNLIT = 1 << 7,
		CULL_FRONT = 1 << 8,
		TRANSPARENT = 1 << 9,
		HAS_ALBEDO_TEXTURE = 1 << 10,
		HAS_ROUGHNESS_TEXTURE = 1 << 11,
		HAS_METALLIC_TEXTURE = 1 << 12,
		HAS_OCCLUSION_TEXTURE = 1 << 13,
		METALLIC_SHARES_ROUGHNESS = 1 << 14,
		OCCLUSION_SHARES_ROUGHNESS = 1 << 15,
	};
	static constexpr uint32_t SUBSURFACE_PROFILE_SHIFT = 16;
	static constexpr uint32_t SUBSURFACE_PROFILE_MASK = 0xFFu << SUBSURFACE_PROFILE_SHIFT;

	float albedo[4] = { 1, 1, 1, 1 };
	float emission[3] = {};
	float emission_energy = 0;
	float uv_transform[4] = { 1, 1, 0, 0 };
	float roughness_channel[4] = { 1, 0, 0, 0 };
	float metallic_channel[4] = { 1, 0, 0, 0 };
	float ao_channel[4] = { 1, 0, 0, 0 };
	float roughness = 1;
	float metallic = 0;
	float specular = 0.5;
	float normal_scale = 1;
	float alpha_scissor_threshold = 0.5;
	uint32_t flags = 0;
	float ao_strength = 1.0f;
	uint32_t blend_mode = 0;
};

static_assert(sizeof(YutrelMaterialData) == 128);
static_assert(offsetof(YutrelMaterialData, emission) == 16);
static_assert(offsetof(YutrelMaterialData, emission_energy) == 28);
static_assert(offsetof(YutrelMaterialData, uv_transform) == 32);
static_assert(offsetof(YutrelMaterialData, roughness_channel) == 48);
static_assert(offsetof(YutrelMaterialData, metallic_channel) == 64);
static_assert(offsetof(YutrelMaterialData, ao_channel) == 80);
static_assert(offsetof(YutrelMaterialData, roughness) == 96);
static_assert(offsetof(YutrelMaterialData, alpha_scissor_threshold) == 112);
static_assert(offsetof(YutrelMaterialData, flags) == 116);
static_assert(offsetof(YutrelMaterialData, ao_strength) == 120);
static_assert(offsetof(YutrelMaterialData, blend_mode) == 124);

struct CustomTextureBinding {
	String name;
	RID texture_rid;
	bool srgb = false;
	bool is_normal_hint = false;
};

struct YutrelCustomMaterialData {
	RID custom_shader_rid;
	uint64_t custom_shader_version = 0;
	uint64_t revision = 0;
	uint32_t possible_shading_models = 0;
	PackedByteArray custom_ubo_bytes;
	Vector<CustomTextureBinding> custom_textures;
};

class YutrelMaterialBridge {
public:
	enum ShadingModel : uint32_t {
		SHADING_UNLIT = 0,
		SHADING_STANDARD = 1,
		SHADING_SUBSURFACE_PROFILE = 2,
		SHADING_EYE = 3,
		SHADING_HAIR = 4,
		SHADING_CLOTH = 5,
		SHADING_CLEAR_COAT = 6,
		SHADING_MODEL_COUNT = 7,
	};

	static constexpr uint32_t shading_model_bit(ShadingModel p_model) { return 1u << uint32_t(p_model); }
	static constexpr uint32_t SHADING_ALL_MODELS = (1u << SHADING_MODEL_COUNT) - 1u;
	static constexpr uint32_t SHADING_SSS_MODELS = (1u << uint32_t(SHADING_SUBSURFACE_PROFILE)) | (1u << uint32_t(SHADING_EYE));
	static constexpr uint32_t SHADING_COMPLEX_MODELS = SHADING_ALL_MODELS & ~((1u << uint32_t(SHADING_UNLIT)) | (1u << uint32_t(SHADING_STANDARD)));

	static uint32_t shading_model_mask_from_return_type(const String &p_type) {
		if (p_type == "UnlitSurface") {
			return shading_model_bit(SHADING_UNLIT);
		}
		if (p_type == "StandardSurface") {
			return shading_model_bit(SHADING_STANDARD);
		}
		if (p_type == "SubsurfaceProfileSurface") {
			return shading_model_bit(SHADING_SUBSURFACE_PROFILE);
		}
		if (p_type == "EyeSurface") {
			return shading_model_bit(SHADING_EYE);
		}
		if (p_type == "HairSurface") {
			return shading_model_bit(SHADING_HAIR);
		}
		if (p_type == "ClothSurface") {
			return shading_model_bit(SHADING_CLOTH);
		}
		if (p_type == "ClearCoatSurface") {
			return shading_model_bit(SHADING_CLEAR_COAT);
		}
		return SHADING_ALL_MODELS;
	}

	enum BlendMode {
		BLEND_MIX,
		BLEND_ADD,
		BLEND_SUB,
		BLEND_MUL,
		BLEND_MODE_COUNT,
	};

	enum TextureSlot {
		ALBEDO,
		NORMAL,
		ROUGHNESS,
		METALLIC,
		AO,
		EMISSION,
		TEXTURE_COUNT,
	};

	struct Material : YutrelCustomMaterialData {
		bool transparent = false;
		BlendMode blend_mode = BLEND_MIX;
		int32_t render_priority = 0;
		YutrelMaterialData data;
		RID textures[TEXTURE_COUNT];
	};

	struct Bindings {
		RID textures[TEXTURE_COUNT];
		RID sampler;
	};

#ifdef TOOLS_ENABLED
	enum GizmoFlags : uint32_t {
		VERTEX_COLOR = 1 << 0,
		SRGB_VERTEX_COLOR = 1 << 1,
		BILLBOARD = 1 << 2,
		FIXED_SIZE = 1 << 3,
		GRID = 1 << 4,
		AXIS_RING = 1 << 5,
		VIEW_RING = 1 << 6,
		ORIGIN_AXIS = 1 << 7,
		POINT_SPRITE = 1 << 8,
	};

	struct GizmoStyle {
		uint32_t flags = 0;
		bool on_top = false;
		bool alpha_scissor = false;
		bool supported = false;
	};

	static const GizmoStyle *get_gizmo_style(RID p_material, int32_t &r_priority);
#endif

	YutrelMaterialBridge();
	~YutrelMaterialBridge();

	static RID get_surface_material(const RenderGeometryInstanceBase &p_instance, RID p_mesh, int p_surface_index);
	uint64_t get_change_revision() const;
	RID get_white_texture();
	RID get_flat_normal_texture() const { return flat_normal_texture; }
	void set_sampler_state(float p_mip_lod_bias, float p_anisotropy_max);
	RID get_material_sampler() const;
	void warn_if_missing_mipmaps(RID p_texture_rid, RID p_rd_texture, const String &p_slot_name);
	bool get_material(RID p_material, Material &r_material);
	Bindings get_bindings(const Material &p_material) const;
	static RID get_uniform_set(RID p_shader, const Bindings &p_bindings);
	RID get_uniform_set(RID p_shader, const Material &p_material) const { return get_uniform_set(p_shader, get_bindings(p_material)); }

private:
	HashMap<uint64_t, RID> material_samplers;
	HashSet<RID> checked_mipmap_textures;
	uint32_t missing_mipmap_warning_count = 0;
	RID active_sampler;
	RID white_texture;
	RID flat_normal_texture;
};

} // namespace RendererSceneRenderImplementation
