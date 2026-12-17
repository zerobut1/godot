/**************************************************************************/
/*  material_types.h                                                      */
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

#include "core/string/ustring.h"
#include "core/templates/rid.h"
#include "core/templates/vector.h"
#include "core/variant/variant.h"

#include <cstddef>
#include <cstdint>

namespace yutrel {

struct MaterialData {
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

static_assert(sizeof(MaterialData) == 128);
static_assert(offsetof(MaterialData, emission) == 16);
static_assert(offsetof(MaterialData, emission_energy) == 28);
static_assert(offsetof(MaterialData, uv_transform) == 32);
static_assert(offsetof(MaterialData, roughness_channel) == 48);
static_assert(offsetof(MaterialData, metallic_channel) == 64);
static_assert(offsetof(MaterialData, ao_channel) == 80);
static_assert(offsetof(MaterialData, roughness) == 96);
static_assert(offsetof(MaterialData, alpha_scissor_threshold) == 112);
static_assert(offsetof(MaterialData, flags) == 116);
static_assert(offsetof(MaterialData, ao_strength) == 120);
static_assert(offsetof(MaterialData, blend_mode) == 124);

struct RasterMaterialData {
	uint32_t param_index = 0;
	uint32_t flags = 0;
	float alpha_scissor_threshold = 0.5f;
	uint32_t blend_mode = 0;
};
static_assert(sizeof(RasterMaterialData) == 16);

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

inline constexpr uint32_t shading_model_bit(ShadingModel p_model) {
	return 1u << uint32_t(p_model);
}
inline constexpr uint32_t SHADING_ALL_MODELS = (1u << SHADING_MODEL_COUNT) - 1u;
inline constexpr uint32_t SHADING_SSS_MODELS = (1u << uint32_t(SHADING_SUBSURFACE_PROFILE)) | (1u << uint32_t(SHADING_EYE));
inline constexpr uint32_t SHADING_COMPLEX_MODELS = SHADING_ALL_MODELS & ~((1u << uint32_t(SHADING_UNLIT)) | (1u << uint32_t(SHADING_STANDARD)));

inline uint32_t shading_model_mask_from_return_type(const String &p_type) {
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

enum MaterialBlendMode {
	MATERIAL_BLEND_MIX = 0,
	MATERIAL_BLEND_ADD = 1,
	MATERIAL_BLEND_SUB = 2,
	MATERIAL_BLEND_MUL = 3,
	MATERIAL_BLEND_PREMUL = 4,
	MATERIAL_BLEND_MODE_COUNT = 5,
};

enum MaterialTextureSlot {
	MATERIAL_TEX_ALBEDO = 0,
	MATERIAL_TEX_NORMAL = 1,
	MATERIAL_TEX_ROUGHNESS = 2,
	MATERIAL_TEX_METALLIC = 3,
	MATERIAL_TEX_AO = 4,
	MATERIAL_TEX_EMISSION = 5,
	MATERIAL_TEXTURE_COUNT = 6,
};

inline constexpr uint32_t MAX_BINDLESS_TEXTURES = 2048;
inline constexpr uint32_t MAX_BINDLESS_TEXTURE_ARRAYS = 256;
inline constexpr uint32_t MAX_BINDLESS_TEXTURES_3D = 256;

enum class TextureKind : uint8_t {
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
	TextureKind kind = TextureKind::TEX_2D;
};

enum class ShaderDomain : uint8_t {
	DEFERRED = 0,
	FORWARD = 1,
	LIGHT_FUNCTION = 2,
	SKY = 3,
	VOLUMETRIC_FOG = 4,
	DECAL = 5,
};

enum class CustomPass : uint8_t {
	BASE = 0,
	DEPTH,
	SHADOW,
	TRANSPARENT,
	TRANSPARENT_RT,
	TRANSPARENT_LUMEN,
	TRANSPARENT_LUMEN_RT,
	FORWARD_PREPASS,
	FORWARD,
	FORWARD_RT,
	FORWARD_TRANSPARENT,
	FORWARD_TRANSPARENT_RT,
	FORWARD_SHADOW,
	LIGHT_FUNCTION_SCREEN,
	LIGHT_FUNCTION_WORLD_CACHE,
	LIGHT_FUNCTION_REFLECTION,
	LIGHT_FUNCTION_VOLUMETRIC,
	SKY_SCREEN,
	SKY_IBL_CUBE,
	VOLUMETRIC_FOG_SETUP,
	DECAL,
};

enum class DecalBlendMode : uint8_t {
	ALPHA = 0,
	STAIN = 1,
};

enum class ForwardQueue : uint8_t {
	OPAQUE = 0,
	TRANSPARENT = 1,
	PRE_TRANSPARENT = 2,
};

enum class CullMode : uint8_t {
	BACK = 0,
	FRONT = 1,
	DISABLED = 2,
};

enum class DepthCompare : uint8_t {
	LESS_EQUAL = 0,
	EQUAL = 1,
	LESS = 2,
	ALWAYS = 3,
	GREATER_EQUAL = 4,
	GREATER = 5,
};

enum class ForwardBlendMode : uint8_t {
	OPAQUE = 0,
	ALPHA = 1,
	PREMULTIPLIED = 2,
	MULTIPLY = 3,
	ADD = 4,
	SUB = 5,
	NONE = 6,
};

enum class CompareOp : uint8_t {
	ALWAYS = 0,
	NEVER = 1,
	EQUAL = 2,
	NOT_EQUAL = 3,
	LESS = 4,
	LESS_EQUAL = 5,
	GREATER = 6,
	GREATER_EQUAL = 7,
};

enum class StencilOp : uint8_t {
	KEEP = 0,
	ZERO = 1,
	REPLACE = 2,
	INCREMENT_CLAMP = 3,
	DECREMENT_CLAMP = 4,
	INVERT = 5,
	INCREMENT_WRAP = 6,
	DECREMENT_WRAP = 7,
};

struct StencilState {
	bool enabled = false;
	uint8_t reference = 0;
	uint8_t read_mask = 255;
	uint8_t write_mask = 255;
	CompareOp compare_op = CompareOp::ALWAYS;
	StencilOp pass_op = StencilOp::KEEP;
	StencilOp fail_op = StencilOp::KEEP;
	StencilOp depth_fail_op = StencilOp::KEEP;

	bool operator==(const StencilState &p_other) const {
		return enabled == p_other.enabled && reference == p_other.reference &&
				read_mask == p_other.read_mask && write_mask == p_other.write_mask &&
				compare_op == p_other.compare_op && pass_op == p_other.pass_op &&
				fail_op == p_other.fail_op && depth_fail_op == p_other.depth_fail_op;
	}
};

struct PassRenderState {
	static constexpr uint8_t COLOR_WRITE_R = 1u << 0;
	static constexpr uint8_t COLOR_WRITE_G = 1u << 1;
	static constexpr uint8_t COLOR_WRITE_B = 1u << 2;
	static constexpr uint8_t COLOR_WRITE_A = 1u << 3;
	static constexpr uint8_t COLOR_WRITE_RGB = COLOR_WRITE_R | COLOR_WRITE_G | COLOR_WRITE_B;
	static constexpr uint8_t COLOR_WRITE_ALL = COLOR_WRITE_RGB | COLOR_WRITE_A;

	bool enabled = false;
	CullMode cull = CullMode::BACK;
	DepthCompare depth_test = DepthCompare::LESS_EQUAL;
	bool depth_write = true;
	bool depth_offset = false;
	uint8_t color_write_mask = COLOR_WRITE_ALL;
	ForwardBlendMode blend = ForwardBlendMode::OPAQUE;
	StencilState stencil;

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
		mix(uint64_t(depth_offset));
		mix(uint64_t(color_write_mask));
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

	bool operator==(const PassRenderState &p_other) const {
		return enabled == p_other.enabled && cull == p_other.cull &&
				depth_test == p_other.depth_test && depth_write == p_other.depth_write &&
				depth_offset == p_other.depth_offset && color_write_mask == p_other.color_write_mask &&
				blend == p_other.blend && stencil == p_other.stencil;
	}
};

struct DecalRenderState {
	CullMode cull = CullMode::BACK;
	DepthCompare depth_test = DepthCompare::LESS_EQUAL;
	DecalBlendMode color_blend = DecalBlendMode::ALPHA;
	bool write_color = true;
	bool write_normal = true;
	bool write_roughness = true;
	bool write_metallic = true;
	bool write_specular = true;
	bool write_emissive = false;
	float depth_bias = 2.0f;
	float slope_bias = 1.5f;
	StencilState stencil;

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

	bool operator==(const DecalRenderState &p_other) const {
		return cull == p_other.cull && depth_test == p_other.depth_test &&
				color_blend == p_other.color_blend &&
				write_color == p_other.write_color && write_normal == p_other.write_normal &&
				write_roughness == p_other.write_roughness && write_metallic == p_other.write_metallic &&
				write_specular == p_other.write_specular && write_emissive == p_other.write_emissive &&
				depth_bias == p_other.depth_bias && slope_bias == p_other.slope_bias &&
				stencil == p_other.stencil;
	}
};

struct ShaderRenderConfig {
	ShaderDomain domain = ShaderDomain::DEFERRED;
	ForwardQueue queue = ForwardQueue::OPAQUE;
	bool has_custom_vertex = false;
	bool has_custom_prepass = false;
	bool cast_shadow = true;
	bool has_emissive_output = false;
	bool uses_world_position = false;
	bool uses_scene_color = false;
	bool uses_rt_scene = false;
	PassRenderState prepass;
	PassRenderState forward;
	DecalRenderState decal;
};

struct CustomMaterialData {
	RID custom_shader_rid;
	uint64_t custom_shader_version = 0;
	uint64_t revision = 0;
	uint32_t possible_shading_models = 0;
	ShaderRenderConfig render_config;
	PackedByteArray custom_ubo_bytes;
	Vector<CustomTextureBinding> custom_textures;
};

} // namespace yutrel
