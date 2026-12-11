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

struct YutrelRasterMaterialData {
	uint32_t param_index = 0;
	uint32_t flags = 0;
	float alpha_scissor_threshold = 0.5f;
	uint32_t blend_mode = 0;
};
static_assert(sizeof(YutrelRasterMaterialData) == 16);

enum class YutrelTextureKind : uint8_t {
	TEX_2D = 0,
	TEX_2D_ARRAY = 1,
	TEX_3D = 2,
};

struct CustomTextureBinding {
	String name;
	RID texture_rid;
	uint32_t param_offset = 0;
	bool srgb = false;
	bool is_normal_hint = false;
	bool is_rd_texture = false;
	YutrelTextureKind kind = YutrelTextureKind::TEX_2D;
};

enum class YutrelShaderDomain : uint8_t {
	DEFERRED = 0,
	FORWARD = 1,
	LIGHT_FUNCTION = 2,
	SKY = 3,
	VOLUMETRIC_FOG = 4,
	DECAL = 5,
};

enum class YutrelDecalBlendMode : uint8_t {
	ALPHA = 0,
	STAIN = 1,
};

enum class YutrelForwardQueue : uint8_t {
	OPAQUE = 0,
	TRANSPARENT = 1,
	PRE_TRANSPARENT = 2,
};

enum class YutrelCullMode : uint8_t {
	BACK = 0,
	FRONT = 1,
	DISABLED = 2,
};

enum class YutrelDepthCompare : uint8_t {
	LESS_EQUAL = 0,
	EQUAL = 1,
	LESS = 2,
	ALWAYS = 3,
	GREATER_EQUAL = 4,
	GREATER = 5,
};

enum class YutrelForwardBlendMode : uint8_t {
	OPAQUE = 0,
	ALPHA = 1,
	PREMULTIPLIED = 2,
	MULTIPLY = 3,
	ADD = 4,
	SUB = 5,
	NONE = 6,
};

enum class YutrelCompareOp : uint8_t {
	ALWAYS = 0,
	NEVER = 1,
	EQUAL = 2,
	NOT_EQUAL = 3,
	LESS = 4,
	LESS_EQUAL = 5,
	GREATER = 6,
	GREATER_EQUAL = 7,
};

enum class YutrelStencilOp : uint8_t {
	KEEP = 0,
	ZERO = 1,
	REPLACE = 2,
	INCREMENT_CLAMP = 3,
	DECREMENT_CLAMP = 4,
	INVERT = 5,
	INCREMENT_WRAP = 6,
	DECREMENT_WRAP = 7,
};

struct YutrelStencilState {
	bool enabled = false;
	uint8_t reference = 0;
	uint8_t read_mask = 255;
	uint8_t write_mask = 255;
	YutrelCompareOp compare_op = YutrelCompareOp::ALWAYS;
	YutrelStencilOp pass_op = YutrelStencilOp::KEEP;
	YutrelStencilOp fail_op = YutrelStencilOp::KEEP;
	YutrelStencilOp depth_fail_op = YutrelStencilOp::KEEP;

	bool operator==(const YutrelStencilState &p_other) const {
		return enabled == p_other.enabled && reference == p_other.reference &&
				read_mask == p_other.read_mask && write_mask == p_other.write_mask &&
				compare_op == p_other.compare_op && pass_op == p_other.pass_op &&
				fail_op == p_other.fail_op && depth_fail_op == p_other.depth_fail_op;
	}
};

struct YutrelPassRenderState {
	bool enabled = false;
	YutrelCullMode cull = YutrelCullMode::BACK;
	YutrelDepthCompare depth_test = YutrelDepthCompare::LESS_EQUAL;
	bool depth_write = true;
	bool color_write = true;
	YutrelForwardBlendMode blend = YutrelForwardBlendMode::OPAQUE;
	YutrelStencilState stencil;

	uint64_t hash(bool p_mirrored) const {
		uint64_t h = 1469598103934665603ull;
		auto mix = [&](uint64_t p_v) {
			h ^= p_v;
			h *= 1099511628211ull;
		};
		mix(uint64_t(enabled));
		mix(uint64_t(cull));
		mix(uint64_t(p_mirrored));
		mix(uint64_t(depth_test));
		mix(uint64_t(depth_write));
		mix(uint64_t(color_write));
		mix(uint64_t(blend));
		mix(uint64_t(stencil.enabled));
		if (stencil.enabled) {
			mix(uint64_t(stencil.reference));
			mix(uint64_t(stencil.read_mask));
			mix(uint64_t(stencil.write_mask));
			mix(uint64_t(stencil.compare_op));
			mix(uint64_t(stencil.pass_op));
			mix(uint64_t(stencil.fail_op));
			mix(uint64_t(stencil.depth_fail_op));
		}
		return h;
	}

	bool operator==(const YutrelPassRenderState &p_other) const {
		return enabled == p_other.enabled && cull == p_other.cull &&
				depth_test == p_other.depth_test && depth_write == p_other.depth_write &&
				color_write == p_other.color_write && blend == p_other.blend &&
				stencil == p_other.stencil;
	}
};

struct YutrelDecalRenderState {
	YutrelCullMode cull = YutrelCullMode::BACK;
	YutrelDepthCompare depth_test = YutrelDepthCompare::LESS_EQUAL;
	YutrelDecalBlendMode color_blend = YutrelDecalBlendMode::ALPHA;
	bool write_color = true;
	bool write_normal = true;
	bool write_roughness = true;
	bool write_metallic = true;
	bool write_specular = true;
	bool write_emissive = false;
	float depth_bias = 2.0f;
	float slope_bias = 1.5f;
	YutrelStencilState stencil;

	uint32_t write_mask_bits() const {
		return (write_color ? (1u << 0) : 0u) |
				(write_normal ? (1u << 1) : 0u) |
				(write_roughness ? (1u << 2) : 0u) |
				(write_metallic ? (1u << 3) : 0u) |
				(write_specular ? (1u << 4) : 0u) |
				(write_emissive ? (1u << 5) : 0u);
	}

	bool has_any_write() const {
		return write_mask_bits() != 0u;
	}

	bool operator==(const YutrelDecalRenderState &p_other) const {
		return cull == p_other.cull && depth_test == p_other.depth_test &&
				color_blend == p_other.color_blend &&
				write_color == p_other.write_color && write_normal == p_other.write_normal &&
				write_roughness == p_other.write_roughness && write_metallic == p_other.write_metallic &&
				write_specular == p_other.write_specular && write_emissive == p_other.write_emissive &&
				depth_bias == p_other.depth_bias && slope_bias == p_other.slope_bias &&
				stencil == p_other.stencil;
	}
};

struct YutrelShaderRenderConfig {
	YutrelShaderDomain domain = YutrelShaderDomain::DEFERRED;
	YutrelForwardQueue queue = YutrelForwardQueue::OPAQUE;
	bool has_custom_vertex = false;
	bool has_custom_prepass = false;
	bool cast_shadow = true;
	bool has_emissive_output = false;
	bool uses_world_position = false;
	bool uses_scene_color = false;
	bool uses_rt_scene = false;
	YutrelPassRenderState prepass;
	YutrelPassRenderState forward;
	YutrelDecalRenderState decal;
};

struct YutrelCustomMaterialData {
	RID custom_shader_rid;
	uint64_t custom_shader_version = 0;
	uint64_t revision = 0;
	uint32_t possible_shading_models = 0;
	YutrelShaderRenderConfig render_config;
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
		SHADING_TWO_SIDED_FOLIAGE = 7,
		SHADING_MODEL_COUNT = 8,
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
		if (p_type == "TwoSidedFoliageSurface") {
			return shading_model_bit(SHADING_TWO_SIDED_FOLIAGE);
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
		RID next_pass;
		YutrelMaterialData data;
		RID textures[TEXTURE_COUNT];

		bool is_forward() const { return custom_shader_rid.is_valid() && render_config.domain == YutrelShaderDomain::FORWARD; }
		bool is_decal() const { return custom_shader_rid.is_valid() && render_config.domain == YutrelShaderDomain::DECAL; }
		bool is_light_function() const { return custom_shader_rid.is_valid() && render_config.domain == YutrelShaderDomain::LIGHT_FUNCTION; }
		bool is_sky() const { return custom_shader_rid.is_valid() && render_config.domain == YutrelShaderDomain::SKY; }
		bool is_volumetric_fog() const { return custom_shader_rid.is_valid() && render_config.domain == YutrelShaderDomain::VOLUMETRIC_FOG; }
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

	YutrelMaterialBridge();
	~YutrelMaterialBridge();

	static RID get_surface_material(const RenderGeometryInstanceBase &p_instance, RID p_mesh, int p_surface_index);
	static RID get_surface_material_from_surface(const RenderGeometryInstanceBase &p_instance, void *p_surface, int p_surface_index);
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
	uint64_t get_bindless_texture_generation() const { return bindless_texture_generation; }
	const Vector<RID> &get_bindless_texture_arrays();
	uint64_t get_bindless_texture_array_generation() const { return bindless_texture_array_generation; }
	const Vector<RID> &get_bindless_textures_3d();
	uint64_t get_bindless_texture_3d_generation() const { return bindless_texture_3d_generation; }
	void set_sampler_state(float p_mip_lod_bias, float p_anisotropy_max);
	RID get_material_sampler() const;
	RID get_linear_clamp_sampler();
	RID get_point_clamp_sampler();
	void warn_if_missing_mipmaps(RID p_texture_rid, RID p_rd_texture, const String &p_slot_name);
	void warn_if_missing_mipmaps(RID p_texture_rid, RID p_rd_texture, const char *p_slot_name);
	bool get_material(RID p_material, Material &r_material, bool p_fetch_next_pass = false, bool p_resolve_proxy_textures = true, bool p_allow_light_function = false);

private:
	void _ensure_bindless_initialized();
	void _prune_dead_bindless_textures();
	void _ensure_bindless_arrays_initialized();
	void _prune_dead_bindless_texture_arrays();
	void _ensure_bindless_3d_initialized();
	void _prune_dead_bindless_textures_3d();
	void _pack_standard_material(const YutrelMaterialData &p_data, const RID (&p_rd_textures)[TEXTURE_COUNT], Material &r_material);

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
	Vector<RID> bindless_textures;
	HashMap<RID, uint32_t> bindless_texture_slots;
	uint32_t bindless_used_count = 0;
	uint64_t bindless_texture_generation = 1;
	Vector<RID> bindless_texture_arrays;
	HashMap<RID, uint32_t> bindless_texture_array_slots;
	uint32_t bindless_array_used_count = 0;
	uint64_t bindless_texture_array_generation = 1;
	Vector<RID> bindless_textures_3d;
	HashMap<RID, uint32_t> bindless_texture_3d_slots;
	uint32_t bindless_3d_used_count = 0;
	uint64_t bindless_texture_3d_generation = 1;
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

} // namespace RendererSceneRenderImplementation
