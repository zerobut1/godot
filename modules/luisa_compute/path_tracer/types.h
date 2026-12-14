/**************************************************************************/
/*  types.h                                                               */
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

#include <luisa/dsl/struct.h>

#include "servers/rendering/renderer_rd/yutrel/light_snapshot.h"
#include "servers/rendering/renderer_rd/yutrel/material_system.h"
#include "servers/rendering/renderer_rd/yutrel/ray_tracing_scene.h"
#include "servers/rendering/renderer_rd/yutrel/subsurface_profile_registry.h"

namespace luisa_pt {

// All SSBO structures use 16-byte vector members exclusively so host C++ and
// LuisaCompute XIR/SPIR-V layouts match Yutrel's std430 buffers byte-for-byte.
// (Never put luisa::float3 inside shared SSBO structs — LC aligns float3 to 16B.)

struct LcRTVertex {
	luisa::float4 pos_u; // xyz = position, w = u
	luisa::float4 norm_v; // xyz = normal, w = v
	luisa::float4 tangent; // xyz = tangent, w = sign
	luisa::float4 color;
};
static_assert(sizeof(LcRTVertex) == sizeof(yutrel::RTVertex));

struct LcRTInstance {
	luisa::float4 model0;
	luisa::float4 model1;
	luisa::float4 model2;
	luisa::float4 normal0;
	luisa::float4 normal1;
	luisa::float4 normal2;
	luisa::uint4 meta; // x = first_surface, y = surface_count, z = flags, w = padding
};
static_assert(sizeof(LcRTInstance) == sizeof(yutrel::RTInstance));

struct LcRTSurface {
	luisa::uint4 data; // x = vertex_offset, y = index_offset, z = material_id, w = flags
};
static_assert(sizeof(LcRTSurface) == sizeof(yutrel::RTSurface));

struct LcMaterialData {
	luisa::float4 albedo;
	luisa::float4 emission_energy; // xyz = emission, w = emission_energy
	luisa::float4 uv_transform;
	luisa::float4 roughness_channel;
	luisa::float4 metallic_channel;
	luisa::float4 ao_channel;
	luisa::float4 pbr_params; // x = roughness, y = metallic, z = specular, w = normal_scale
	luisa::uint4 extra; // x = asuint(alpha_scissor_threshold), y = flags, z = asuint(ao_strength), w = blend_mode
};
static_assert(sizeof(LcMaterialData) == sizeof(yutrel::MaterialData));

struct LcRTMaterialTextures {
	luisa::uint4 slots0; // x = Albedo, y = Normal, z = Roughness, w = Metallic
	luisa::uint4 slots1; // x = Occlusion, y = Emissive, z = pad0, w = pad1
};
static_assert(sizeof(LcRTMaterialTextures) == sizeof(yutrel::RTMaterialTextures));

struct LcDirectionalLight {
	luisa::float4 direction; // xyz = toward light, w = angular radius (radians)
	luisa::float4 radiance_flags; // xyz = radiance, w = asfloat(shadow opacity in [0, 255])
};
static_assert(sizeof(LcDirectionalLight) == sizeof(yutrel::DirectionalLightParams));

struct LcLocalLight {
	luisa::float4 pos_inv_range; // xyz = position, w = inv_range
	luisa::float4 rad_attenuation; // xyz = radiance, w = attenuation
	luisa::float4 dir_spot_cos_outer; // xyz = direction, w = spot_cos_outer
	luisa::uint4 extra; // x = asuint(spot_attenuation), y = asuint(shadow_opacity), z = asuint(range), w = flags
	luisa::float4 tangent_half_width;
	luisa::uint4 rect; // x = asuint(half_height), yz = packed atlas offset/scale, w = asuint(max_level)
};
static_assert(sizeof(LcLocalLight) == sizeof(yutrel::LocalLightData));

struct LcSubsurfaceProfile {
	luisa::float4 mean_free_path; // xyz = color, w = distance (centimeters)
	luisa::float4 scatter; // xyz = tint, w = world unit scale
	luisa::float4 transmission; // xyz = tint, w = strength
};
static_assert(sizeof(LcSubsurfaceProfile) == sizeof(yutrel::SubsurfaceProfileGPU));
static_assert(offsetof(LcSubsurfaceProfile, scatter) == offsetof(yutrel::SubsurfaceProfileGPU, scatter_tint));
static_assert(offsetof(LcSubsurfaceProfile, transmission) == offsetof(yutrel::SubsurfaceProfileGPU, transmission_tint));

struct LcPTParams {
	luisa::float4 inv_vp0;
	luisa::float4 inv_vp1;
	luisa::float4 inv_vp2;
	luisa::float4 inv_vp3;
	luisa::float4 camera_position; // xyz = position
	luisa::float4 camera_forward; // xyz = forward, w = is_ortho
	luisa::float4 viewport_params; // xy = viewport_origin, zw = inv_viewport_size
	luisa::float4 sky_params; // x = sky_intensity, y = sky_sin_rot, z = sky_cos_rot, w = firefly_clamp
	luisa::uint4 region_rect; // xy = region.position, zw = region.size
	luisa::uint4 counts; // x = dir_light_count, y = local_light_count, z = max_bounces, w = samples_per_pixel
	luisa::uint4 flags; // x = frame_index, y = sample_count, z = accumulate, w = bitflags (sky, TLAS, lighting only, transparency, sky background, DFG, STBN, SSS diffuse)
};
static_assert(sizeof(LcPTParams) == 11 * sizeof(luisa::float4));

} // namespace luisa_pt

LUISA_STRUCT(luisa_pt::LcRTVertex, pos_u, norm_v, tangent, color){};
LUISA_STRUCT(luisa_pt::LcRTInstance, model0, model1, model2, normal0, normal1, normal2, meta){};
LUISA_STRUCT(luisa_pt::LcRTSurface, data){};
LUISA_STRUCT(luisa_pt::LcMaterialData, albedo, emission_energy, uv_transform, roughness_channel, metallic_channel, ao_channel, pbr_params, extra){};
LUISA_STRUCT(luisa_pt::LcRTMaterialTextures, slots0, slots1){};
LUISA_STRUCT(luisa_pt::LcDirectionalLight, direction, radiance_flags){};
LUISA_STRUCT(luisa_pt::LcLocalLight, pos_inv_range, rad_attenuation, dir_spot_cos_outer, extra, tangent_half_width, rect){};
LUISA_STRUCT(luisa_pt::LcSubsurfaceProfile, mean_free_path, scatter, transmission){};
LUISA_STRUCT(luisa_pt::LcPTParams, inv_vp0, inv_vp1, inv_vp2, inv_vp3, camera_position, camera_forward, viewport_params, sky_params, region_rect, counts, flags){};
