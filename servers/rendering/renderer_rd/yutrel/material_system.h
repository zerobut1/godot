/**************************************************************************/
/*  material_system.h                                                     */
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

#include "material_types.h"

#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"

class RenderGeometryInstanceBase;

namespace yutrel {

class MaterialSystem {
public:
	using ShadingModel = yutrel::ShadingModel;
	static constexpr ShadingModel SHADING_UNLIT = yutrel::SHADING_UNLIT;
	static constexpr ShadingModel SHADING_STANDARD = yutrel::SHADING_STANDARD;
	static constexpr ShadingModel SHADING_SUBSURFACE_PROFILE = yutrel::SHADING_SUBSURFACE_PROFILE;
	static constexpr ShadingModel SHADING_EYE = yutrel::SHADING_EYE;
	static constexpr ShadingModel SHADING_HAIR = yutrel::SHADING_HAIR;
	static constexpr ShadingModel SHADING_CLOTH = yutrel::SHADING_CLOTH;
	static constexpr ShadingModel SHADING_CLEAR_COAT = yutrel::SHADING_CLEAR_COAT;
	static constexpr ShadingModel SHADING_TWO_SIDED_FOLIAGE = yutrel::SHADING_TWO_SIDED_FOLIAGE;
	static constexpr ShadingModel SHADING_MODEL_COUNT = yutrel::SHADING_MODEL_COUNT;

	static constexpr uint32_t shading_model_bit(ShadingModel p_model) { return yutrel::shading_model_bit(p_model); }
	static constexpr uint32_t SHADING_ALL_MODELS = yutrel::SHADING_ALL_MODELS;
	static constexpr uint32_t SHADING_SSS_MODELS = yutrel::SHADING_SSS_MODELS;
	static constexpr uint32_t SHADING_COMPLEX_MODELS = yutrel::SHADING_COMPLEX_MODELS;

	static uint32_t shading_model_mask_from_return_type(const String &p_type) {
		return yutrel::shading_model_mask_from_return_type(p_type);
	}

	using BlendMode = yutrel::MaterialBlendMode;
	static constexpr BlendMode BLEND_MIX = yutrel::MATERIAL_BLEND_MIX;
	static constexpr BlendMode BLEND_ADD = yutrel::MATERIAL_BLEND_ADD;
	static constexpr BlendMode BLEND_SUB = yutrel::MATERIAL_BLEND_SUB;
	static constexpr BlendMode BLEND_MUL = yutrel::MATERIAL_BLEND_MUL;
	static constexpr BlendMode BLEND_PREMUL = yutrel::MATERIAL_BLEND_PREMUL;
	static constexpr BlendMode BLEND_MODE_COUNT = yutrel::MATERIAL_BLEND_MODE_COUNT;

	using TextureSlot = yutrel::MaterialTextureSlot;
	static constexpr TextureSlot ALBEDO = yutrel::MATERIAL_TEX_ALBEDO;
	static constexpr TextureSlot NORMAL = yutrel::MATERIAL_TEX_NORMAL;
	static constexpr TextureSlot ROUGHNESS = yutrel::MATERIAL_TEX_ROUGHNESS;
	static constexpr TextureSlot METALLIC = yutrel::MATERIAL_TEX_METALLIC;
	static constexpr TextureSlot AO = yutrel::MATERIAL_TEX_AO;
	static constexpr TextureSlot EMISSION = yutrel::MATERIAL_TEX_EMISSION;
	static constexpr TextureSlot TEXTURE_COUNT = yutrel::MATERIAL_TEXTURE_COUNT;

	struct Material : CustomMaterialData {
		bool transparent = false;
		BlendMode blend_mode = BLEND_MIX;
		int32_t render_priority = 0;
		RID next_pass;
		MaterialData data;
		RID textures[TEXTURE_COUNT];

		bool is_forward() const { return custom_shader_rid.is_valid() && render_config.domain == ShaderDomain::FORWARD; }
		bool is_decal() const { return custom_shader_rid.is_valid() && render_config.domain == ShaderDomain::DECAL; }
		bool is_light_function() const { return custom_shader_rid.is_valid() && render_config.domain == ShaderDomain::LIGHT_FUNCTION; }
		bool is_sky() const { return custom_shader_rid.is_valid() && render_config.domain == ShaderDomain::SKY; }
		bool is_volumetric_fog() const { return custom_shader_rid.is_valid() && render_config.domain == ShaderDomain::VOLUMETRIC_FOG; }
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

	static constexpr uint32_t MAX_BINDLESS_TEXTURES = 2048;
	static constexpr uint32_t MAX_BINDLESS_TEXTURE_ARRAYS = 256;
	static constexpr uint32_t MAX_BINDLESS_TEXTURES_3D = 256;
	static constexpr uint32_t BINDLESS_SLOT_WHITE = 0;
	static constexpr uint32_t BINDLESS_SLOT_FLAT_NORMAL = 1;
	static constexpr uint32_t BINDLESS_BOUND_BIT = 0x80000000u;

	MaterialSystem();
	~MaterialSystem();

	static RID get_surface_material(const RenderGeometryInstanceBase &p_instance, RID p_mesh, int p_surface_index);
	static RID get_surface_material_from_surface(const RenderGeometryInstanceBase &p_instance, void *p_surface, int p_surface_index);
	static LocalVector<RID> get_surface_passes(const RenderGeometryInstanceBase &p_instance, void *p_surface, int p_surface_index);
	uint64_t get_change_revision() const;
	RID get_white_texture();
	RID get_flat_normal_texture();
	RID get_white_texture_array();
	RID get_flat_normal_texture_array();
	RID get_white_texture_3d();
	RID get_flat_normal_texture_3d();
	RID get_empty_sh_buffer();
	void begin_frame();
	void notify_rd_texture_replaced(RID p_old_texture, RID p_new_texture);
	uint32_t resolve_bindless_texture(RID p_rs_texture, bool p_srgb, bool p_is_normal_hint, const String *p_slot_name = nullptr);
	uint32_t resolve_bindless_rd_texture(RID p_rd_texture, bool p_is_normal_hint);
	uint32_t resolve_bindless_texture_array(RID p_rs_texture, bool p_srgb, bool p_is_normal_hint, const String *p_slot_name = nullptr);
	uint32_t resolve_bindless_rd_texture_array(RID p_rd_texture, bool p_is_normal_hint);
	uint32_t resolve_bindless_texture_3d(RID p_rs_texture, bool p_srgb, bool p_is_normal_hint, const String *p_slot_name = nullptr);
	uint32_t resolve_bindless_rd_texture_3d(RID p_rd_texture, bool p_is_normal_hint);
	uint32_t resolve_custom_texture(const CustomTextureBinding &p_binding);
	const Vector<RID> &get_bindless_textures();
	uint64_t get_bindless_texture_generation() const { return bindless_2d.generation; }
	const Vector<RID> &get_bindless_texture_arrays();
	uint64_t get_bindless_texture_array_generation() const { return bindless_2d_array.generation; }
	const Vector<RID> &get_bindless_textures_3d();
	uint64_t get_bindless_texture_3d_generation() const { return bindless_3d.generation; }
	void set_sampler_state(float p_mip_lod_bias, float p_anisotropy_max);
	RID get_material_sampler() const;
	RID get_linear_clamp_sampler();
	RID get_point_clamp_sampler();
	void warn_if_missing_mipmaps(RID p_texture_rid, RID p_rd_texture, const String &p_slot_name);
	void warn_if_missing_mipmaps(RID p_texture_rid, RID p_rd_texture, const char *p_slot_name);
	bool get_material(RID p_material, Material &r_material, bool p_fetch_next_pass = false, bool p_resolve_proxy_textures = true, bool p_allow_light_function = false);

private:
	struct BindlessSlotTable {
		Vector<RID> textures;
		HashMap<RID, uint32_t> slots;
		uint32_t used_count = 0;
		uint64_t generation = 1;

		void ensure_initialized(uint32_t p_capacity, RID p_white, RID p_flat_normal);
		void prune_dead(RID p_white);
		void check_and_prune(RID p_white);
		void replace(RID p_old_texture, RID p_new_texture, RID p_fallback);
		uint32_t resolve_rd(RID p_rd_texture, bool p_is_normal_hint, uint32_t p_capacity, RID p_white, RID p_flat_normal,
				int p_required_rd_type, const char *p_type_warn, const char *p_full_warn);
	};

	uint32_t _resolve_rs_texture_common(RID p_rs_texture, bool p_srgb, bool p_is_normal_hint, const String *p_slot_name, bool p_check_mipmaps_and_editor, RID &r_rd_tex);
	void _ensure_bindless_initialized();
	void _ensure_bindless_arrays_initialized();
	void _ensure_bindless_3d_initialized();
	void _pack_standard_material(const MaterialData &p_data, const RID (&p_rd_textures)[TEXTURE_COUNT], Material &r_material);

	HashMap<uint64_t, RID> material_samplers;
	HashSet<RID> checked_mipmap_textures;
#ifdef TOOLS_ENABLED
	HashSet<RID> detected_3d_textures;
	HashSet<RID> detected_normal_textures;
	HashSet<RID> detected_roughness_textures;
#endif
	uint32_t missing_mipmap_warning_count = 0;
	RID active_sampler;
	RID linear_clamp_sampler;
	RID point_clamp_sampler;
	RID white_texture;
	RID flat_normal_texture;
	RID white_texture_array;
	RID flat_normal_texture_array;
	RID white_texture_3d;
	RID flat_normal_texture_3d;
	RID empty_sh_buffer;
	BindlessSlotTable bindless_2d;
	BindlessSlotTable bindless_2d_array;
	BindlessSlotTable bindless_3d;
	uint64_t standard_layout_version = 0;
	uint32_t standard_param_size = 0;
	struct StandardFieldOffsets {
		uint32_t shading_model = UINT32_MAX;
		uint32_t vertex_color_use_as_albedo = UINT32_MAX;
		uint32_t vertex_color_is_srgb = UINT32_MAX;
		uint32_t base_color = UINT32_MAX;
		uint32_t base_color_texture = UINT32_MAX;
		uint32_t metallic = UINT32_MAX;
		uint32_t metallic_texture = UINT32_MAX;
		uint32_t metallic_channel = UINT32_MAX;
		uint32_t roughness = UINT32_MAX;
		uint32_t roughness_texture = UINT32_MAX;
		uint32_t roughness_channel = UINT32_MAX;
		uint32_t specular = UINT32_MAX;
		uint32_t normal_texture = UINT32_MAX;
		uint32_t normal_scale = UINT32_MAX;
		uint32_t occlusion_texture = UINT32_MAX;
		uint32_t occlusion_strength = UINT32_MAX;
		uint32_t occlusion_channel = UINT32_MAX;
		uint32_t emissive_color = UINT32_MAX;
		uint32_t emissive_strength = UINT32_MAX;
		uint32_t emissive_texture = UINT32_MAX;
		uint32_t emission_operator = UINT32_MAX;
		uint32_t uv_scale = UINT32_MAX;
		uint32_t uv_offset = UINT32_MAX;
	} standard_offsets;
};

} // namespace yutrel
