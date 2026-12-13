/**************************************************************************/
/*  lumen_common.slang                                                    */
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

import common;
import brdf;
import shading_models;
import subsurface_common;

// UE 5.8.4 Epic settings. Keep in sync with lumen_constants.h.
// World units
public static const float UE_TO_METERS = 0.01f;
public static const float METERS_TO_UE = 100.0f;

// Fixed surface-cache pre-exposure (UE5 1/16) keeps physical sunlight (~100,000+ lx)
// within R11G11B10F / FP16 finite range across card atlases (up to ~1,040,000 lx).
public static const float SURFACE_CACHE_EXPOSURE = 1.0f / 16.0f;
public static const float INV_SURFACE_CACHE_EXPOSURE = 16.0f;

// Surface cache pages (Lumen.h)
public static const uint PHYSICAL_PAGE_SIZE = 128;
public static const uint VIRTUAL_PAGE_SIZE = 127;
public static const uint MIN_CARD_RESOLUTION = 8;
public static const uint MIN_RES_LEVEL = 3;
public static const uint MAX_RES_LEVEL = 11;
public static const uint SUB_ALLOCATION_RES_LEVEL = 7;
public static const uint NUM_RES_LEVELS = 9;
public static const uint MAX_MIP_SIZE_IN_PAGES = 16;
public static const uint CARD_TILE_SIZE = 8;
public static const uint CARD_TILE_SHADOW_DOWNSAMPLE_DWORDS = 8;
public static const uint NUM_DISTANCE_BUCKETS = 16;

// Mesh card generation
public static const uint MAX_LUMEN_MESH_CARDS = 12;
public static const uint MAX_LOOKUP_CARDS = 32;
public static const float CARD_BUILD_VOXEL_SIZE_M = 0.10f;
public static const uint CARD_BUILD_MAX_VOXELS_PER_AXIS = 64;
public static const uint CARD_BUILD_TARGET_SURFELS = 10000;
public static const uint CARD_BUILD_SAMPLES_PER_CELL = 32;
public static const float CARD_BUILD_NORMAL_THRESHOLD = 0.25f;

// Surface cache capture
public static const uint DEFAULT_ATLAS_SIZE = 4096;
public static const uint CAPTURE_SIZE = 1024;
public static const uint CARD_CAPTURES_PER_FRAME = 300;
public static const uint CARD_CAPTURE_FACTOR = 64;
public static const uint CARD_MAX_RESOLUTION = 512;
public static const float CARD_CAPTURE_REFRESH_FRACTION = 0.125f;
public static const uint UNUSED_PAGE_RETENTION_FRAMES = 256;

// Direct lighting and radiosity
public static const uint MAX_LIGHTING_PRIORITY_VIEWS = 8;
public static const uint MAX_LIGHTS_PER_CARD_TILE = 8;
public static const uint DIRECT_LIGHTING_UPDATE_FACTOR = 32;
public static const uint RADIOSITY_UPDATE_FACTOR = 64;
public static const uint RADIOSITY_PROBE_SPACING = 4;
public static const uint RADIOSITY_HEMISPHERE_RESOLUTION = 4;
public static const uint RADIOSITY_MAX_FRAMES_ACCUMULATED = 4;
public static const float RADIOSITY_MAX_RAY_INTENSITY = 40.0f;

// World-space radiance cache
public static const uint RC_NUM_CLIPMAPS = 4;
public static const uint RC_CLIPMAP_GRID_RES = 48;
public static const float RC_CLIPMAP0_HALF_EXTENT_M = 25.0f;
public static const uint RC_PROBE_RESOLUTION = 32;
public static const uint RC_FINAL_PROBE_BORDER = 1;
public static const uint RC_FINAL_PROBE_RESOLUTION = 34;
public static const uint RC_ATLAS_PROBES_X = 128;
public static const uint RC_ATLAS_PROBES_Y = 128;
public static const uint RC_TRACE_BUDGET_EPIC = 150;
public static const uint RC_UNUSED_PROBE_FRAMES = 8;

// Translucency GI volume
public static const uint TV_GRID_PIXEL_SIZE = 32;
public static const uint TV_GRID_PIXEL_SIZE_SHIFT = 5;
public static const float TV_GRID_LOG_Z_SCALE_M = 1.0f;
public static const float TV_GRID_LOG_Z_OFFSET = 1.0f;
public static const float TV_GRID_Z_SCALE = 4.0f;
public static const float TV_END_DISTANCE_M = 80.0f;
public static const uint TV_OCT_RESOLUTION = 3;
public static const uint TV_SPATIAL_FILTER_SAMPLE_COUNT = 3;
public static const float TV_SPATIAL_FILTER_STD_DEV = 5.0f;
public static const float TV_TEMPORAL_HISTORY_WEIGHT = 0.9f;
public static const uint TV_TEMPORAL_MAX_RAY_DIRECTIONS = 8;
public static const float TV_DEPTH_BUFFER_OFFSET = 0.5f;
public static const float TV_DEPTH_BUFFER_OFFSET_THRESHOLD = 1.0f;
public static const float TV_MAX_RAY_INTENSITY = 20.0f;
public static const uint TV_RC_CLIPMAP_BIAS = 3;

// Screen probe gather
public static const uint SPG_DOWNSAMPLE_FACTOR = 16;
public static const uint SPG_OCT_RESOLUTION = 8;
public static const float SPG_ADAPTIVE_ALLOCATION_FRACTION = 0.5f;
public static const uint SPG_SPATIAL_FILTER_PASSES = 3;
public static const uint SPG_TEMPORAL_MAX_FRAMES = 10;
public static const uint SPG_SCREEN_TRACE_ITERATIONS = 50;
public static const float SPG_SCREEN_TRACE_DEPTH_THICKNESS = 0.02f;
public static const float REFLECTION_SCREEN_TRACE_DEPTH_THICKNESS = 0.005f;
public static const uint SPG_SCREEN_TRACE_CERTAINTY_STEPS = 4;
public static const float SPG_HISTORY_DEPTH_THICKNESS = 0.005f;
public static const float SPG_ROUGH_DIFFUSE_LERP_THRESHOLD = 0.8f;
public static const float SPG_PROBE_MAX_HIT_DISTANCE_M = 655.04f;
public static const float SPG_MAX_RAY_INTENSITY = 10.0f;
public static const float SPG_SPATIAL_FILTER_MAX_ANGLE_DEG = 10.0f;
public static const float SPG_SPATIAL_FILTER_POSITION_WEIGHT_SCALE = 1000.0f;
public static const float SPG_FULL_RES_JITTER_WIDTH = 1.0f;
public static const float SPG_FULL_RES_JITTER_FADE_DIST_M = 5.0f;
public static const float SPG_MAX_AO_MULTIBOUNCE_ALBEDO = 0.5f;
public static const float SPG_TEMPORAL_DISTANCE_THRESHOLD = 0.01f;
public static const float SPG_TEMPORAL_NORMAL_THRESHOLD_DEG = 45.0f;
public static const float SPG_TEMPORAL_NORMAL_COS_THRESHOLD = 0.70710678f;
public static const float SPG_TEMPORAL_FRACTION_MOVING = 0.1f;
public static const float SPG_TEMPORAL_MAX_FAST_UPDATE = 0.9f;
public static const float SPG_ROUGH_SPECULAR_MIN_ROUGHNESS = 0.2f;

// Short-range ambient occlusion
public static const uint SRAO_NUM_SLICES = 2;
public static const uint SRAO_STEPS_PER_SLICE = 3;
public static const float SRAO_NEIGHBORHOOD_CLAMP_SCALE = 1.0f;
public static const float SRAO_FOREGROUND_REJECT_DIST_FRACTION = 0.3f;
public static const float SRAO_FOREGROUND_REJECT_POWER = 1.0f;
public static const float SRAO_MIN_VISIBILITY = 0.03f;

// Reflections
public static const uint REFLECTION_TILE_SIZE = 8;
public static const uint REFLECTION_RESOLVE_SAMPLES = 5;
public static const uint REFLECTION_TEMPORAL_MAX_FRAMES = 12;
public static const uint REFLECTION_SPATIAL_SAMPLES = 4;
public static const float REFLECTION_RC_MIN_ROUGHNESS = 0.2f;
public static const float REFLECTION_RC_MAX_ROUGHNESS = 0.35f;
public static const float REFLECTION_RC_MIN_DIST_M = 10.0f;
public static const float REFLECTION_RC_MAX_DIST_M = 50.0f;
public static const float REFLECTION_GGX_SAMPLING_BIAS = 0.1f;
public static const float REFLECTION_MAX_RAY_INTENSITY = 40.0f;
public static const float REFLECTION_SKYLIGHT_LEAKING_AVERAGE_ALBEDO = 0.25f;
public static const float REFLECTION_RESOLVE_KERNEL_RADIUS = 8.0f;
public static const float REFLECTION_DENOISER_TONEMAP_RANGE = 10.0f;
public static const float REFLECTION_TEMPORAL_CLAMP_SCALE = 1.0f;
public static const float REFLECTION_HISTORY_DISTANCE_THRESHOLD = 0.03f;
public static const float REFLECTION_SPATIAL_KERNEL_RADIUS = 8.0f;
public static const float REFLECTION_SPATIAL_DEPTH_WEIGHT_SCALE = 10000.0f;
public static const float REFLECTION_SPATIAL_MAX_DISOCCLUSION_FRAMES = 2.0f;
public static const float REFLECTION_RC_ROUGHNESS_FADE_LENGTH = 0.05f;

// History UV is viewport-local and includes the previous frame's raster jitter.
public struct LumenHistoryReprojection
{
	public float2 uv;
	public float device_z;
	public bool valid;
	public bool is_dynamic;
};

// surface_world is reconstructed at the center of the GBuffer texel that supplied velocity.
// Yutrel stores previous minus current motion for every surface, quantized to FP16.
public bool lumen_is_dynamic_surface(float3 surface_world, float3 velocity_3d, FrameData frame,
		out float3 surface_cam_motion, out bool surface_cam_valid)
{
	float4 curr_surf_clip = mul_4x4(frame.unjittered_view_projection, float4(surface_world, 1.0));
	float4 prev_surf_clip = mul_4x4(frame.prev_unjittered_view_projection, float4(surface_world, 1.0));
	surface_cam_valid = curr_surf_clip.w > 1e-6 && prev_surf_clip.w > 1e-6;
	surface_cam_motion = surface_cam_valid ? motion_vector_3d(curr_surf_clip, prev_surf_clip) : float3(0.0);
	// Use FP16 quantization-aware tolerance so subpixel object motion is not discarded as static.
	float2 tol_xy = max(float2(1e-5), 0.002 * abs(surface_cam_motion.xy));
	float tol_z = max(1e-5, 0.002 * abs(surface_cam_motion.z));
	return surface_cam_valid && (any(abs(velocity_3d.xy - surface_cam_motion.xy) > tol_xy) || abs(velocity_3d.z - surface_cam_motion.z) > tol_z);
}

// LumenPosition.ush, three-argument GetHistoryScreenPosition. Surface depth identifies
// moving objects. The caller's continuous UV and reprojection depth locate the history point.
public LumenHistoryReprojection lumen_reproject_history_uvz(float2 uv, float surface_device_z, float reproject_device_z,
		float3 velocity_3d, float2 viewport_origin, float2 viewport_size, FrameData frame)
{
	LumenHistoryReprojection result = {};
	bool surface_cam_valid = false;
	if (surface_device_z > 0.0)
	{
		float2 surface_pixel = viewport_origin + float2(uint2(clamp(uv * viewport_size, 0.0, viewport_size - 1.0))) + 0.5;
		float3 surface_world = reconstruct_world_position(surface_pixel, surface_device_z, frame);
		float3 surface_cam_motion;
		result.is_dynamic = lumen_is_dynamic_surface(surface_world, velocity_3d, frame, surface_cam_motion, surface_cam_valid);
	}

	if (!result.is_dynamic)
	{
		float3 reproj_world = reconstruct_world_position(viewport_origin + uv * viewport_size, reproject_device_z, frame);
		float4 prev_clip = mul_4x4(frame.prev_unjittered_view_projection, float4(reproj_world, 1.0));
		if (prev_clip.w > 1e-6)
		{
			result.uv = prev_clip.xy / prev_clip.w * 0.5 + 0.5 + frame.prev_jitter_uv;
			result.device_z = prev_clip.z / prev_clip.w;
			result.valid = all(isfinite(result.uv)) && isfinite(result.device_z);
			return result;
		}
		if (surface_cam_valid)
			return result;
	}

	// Object velocity also supplies a fallback when both camera projections failed.
	result.uv = uv + velocity_3d.xy + (frame.prev_jitter_uv - frame.jitter_uv);
	result.device_z = reproject_device_z + velocity_3d.z;
	result.valid = all(isfinite(result.uv)) && isfinite(result.device_z);
	return result;
}

// LumenPosition.ush, four-argument GetHistoryScreenPosition. The reflection pass supplies
// surface_world at the pixel center. Extend its view depth by the hit distance along the camera ray.
public LumenHistoryReprojection lumen_reproject_virtual_hit_uv(float2 uv, float surface_device_z, float3 surface_world,
		float reflection_hit_distance, float3 velocity_3d, float2 viewport_origin, float2 viewport_size, FrameData frame)
{
	LumenHistoryReprojection result = {};
	float3 virtual_world;
	if (frame.camera_forward.w == 0.0)
	{
		float scene_z = dot(frame.camera_position.xyz - surface_world, frame.camera_forward.xyz);
		virtual_world = surface_world + (surface_world - frame.camera_position.xyz) * (reflection_hit_distance / max(scene_z, 1e-6));
	}
	else
	{
		virtual_world = surface_world - frame.camera_forward.xyz * reflection_hit_distance;
	}
	float4 prev_clip = mul_4x4(frame.prev_unjittered_view_projection, float4(virtual_world, 1.0));
	if (prev_clip.w <= 1e-6)
		return result;
	result.uv = prev_clip.xy / prev_clip.w * 0.5 + 0.5 + frame.prev_jitter_uv;
	if (surface_device_z > 0.0)
	{
		float3 surface_cam_motion;
		bool surface_cam_valid;
		result.is_dynamic = lumen_is_dynamic_surface(surface_world, velocity_3d, frame, surface_cam_motion, surface_cam_valid);
		// The virtual point already includes camera parallax. Apply the surface's object motion.
		if (result.is_dynamic)
			result.uv += velocity_3d.xy - surface_cam_motion.xy;
	}
	result.device_z = prev_clip.z / prev_clip.w;
	result.valid = all(isfinite(result.uv));
	return result;
}

public uint3 rand3d_pcg16(uint3 seed)
{
	uint3 v = seed * 1664525u + 1013904223u;
	v.x += v.y * v.z;
	v.y += v.z * v.x;
	v.z += v.x * v.y;
	v.x += v.y * v.z;
	v.y += v.z * v.x;
	v.z += v.x * v.y;
	return v >> 16u;
}

public static const uint BLUE_NOISE_DIM_XY = 128u;
public static const uint BLUE_NOISE_DIM_Z = 64u;
public static const uint BLUE_NOISE_MASK_XY = BLUE_NOISE_DIM_XY - 1u;
public static const uint BLUE_NOISE_MASK_Z = BLUE_NOISE_DIM_Z - 1u;

// Matches UE 5.8.4 BlueNoiseCommon.ush (128x128x64 stacked 2D STBN texture: .rg = Vec2, .b = Scalar).
public float3 sample_blue_noise(Texture2D<float4> stbn, uint2 coord, uint frame_index)
{
	uint3 p = uint3(coord & BLUE_NOISE_MASK_XY, frame_index & BLUE_NOISE_MASK_Z);
	return stbn.Load(int3(int(p.x), int((p.z << 7u) | p.y), 0)).rgb;
}

public float2 sample_blue_noise_vec2(Texture2D<float4> stbn, uint2 coord, uint frame_index)
{
	return sample_blue_noise(stbn, coord, frame_index).rg;
}

public float sample_blue_noise_scalar(Texture2D<float4> stbn, uint2 coord, uint frame_index)
{
	return sample_blue_noise(stbn, coord, frame_index).b;
}

public float lumen_interleaved_gradient_noise(float2 pixel, uint temporal_index)
{
	pixel += float(temporal_index) * (float2(47.0, 17.0) * 0.695);
	return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

public float3 quantize_for_float_render_target(float3 color, float noise, float3 quantization_error)
{
	// Vulkan desktop GPUs round-to-nearest-even when storing to B10G11R11_UFLOAT_PACK32;
	// center dither noise around 0 so chained/temporal writes stay unbiased and energy-conserving.
	return max(color + asfloat(asuint(color * quantization_error) & 0xff800000u) * (noise - 0.5), 0.0);
}

public float3 quantize_for_float_render_target(float3 color, uint3 seed, float3 quantization_error)
{
	return quantize_for_float_render_target(color, float(rand3d_pcg16(seed).x) / 65536.0, quantization_error);
}

public float3 quantize_signed_float_render_target(float3 color, uint3 seed, float3 quantization_error)
{
	float noise = float(rand3d_pcg16(seed).x) / 65536.0;
	float3 step = asfloat(asuint(abs(color) * quantization_error) & 0xff800000u);
	return clamp(sanitize_finite(color + step * (noise - 0.5)), -65504.0, 65504.0);
}

// UE6 40fbf7d866ee / 1c0ef493a9ea: select prefiltered source cubemap mip from probe ray resolution.
// Yutrel's IBL source cubemap is 512x512 with 10 mips (max mip = 9.0), default bias = 1.0.
public float lumen_sky_prefilter_mip(float probe_resolution, float source_max_mip = 9.0, float mip_bias = 1.0)
{
	return clamp(source_max_mip - mip_bias - log2(max(probe_resolution, 1e-5)), 0.0, source_max_mip);
}

// UE5 StochasticLightingUpsample.ush:16 4-rooks 2x2 downsample jitter pattern.
public uint2 get_srao_downsample_jitter(uint2 downsampled_coord, uint frame_index)
{
	uint linear_index = (downsampled_coord.x & 1u) + downsampled_coord.y * 2u + frame_index;
	return uint2((linear_index & 2u) != 0u ? 1u : 0u, (linear_index & 1u) != 0u ? 0u : 1u);
}

// UE5 FastMathThirdParty.ush:108 Eberly degree-1 acos approximation (max err 9e-3).
public float acos_fast(float in_x)
{
	float x = abs(in_x);
	float res = (-0.156583 * x + 1.57079632679) * sqrt(max(1.0 - x, 0.0));
	return in_x >= 0.0 ? res : 3.14159265359 - res;
}

// RGB111110 stores world-space direction and visibility together as a scaled vector.
public uint pack_screen_bent_normal(float3 bent_normal)
{
	float3 e = saturate(bent_normal * 0.5 + 0.5);
	return (uint(round(e.x * 2047.0)) << 21) | (uint(round(e.y * 2047.0)) << 10) | uint(round(e.z * 1023.0));
}

public float3 unpack_screen_bent_normal(uint packed)
{
	float3 e = float3(float(packed >> 21) / 2047.0, float((packed >> 10) & 2047u) / 2047.0, float(packed & 1023u) / 1023.0);
	return e * 2.0 - 1.0;
}

public uint pack_shared_short_range_ao(float4 unit_bent_normal_and_ao)
{
	return pack_screen_bent_normal(normalize_or(unit_bent_normal_and_ao.xyz, float3(0, 1, 0)) * saturate(unit_bent_normal_and_ao.w));
}

public float4 unpack_shared_short_range_ao(uint packed)
{
	float3 bent = unpack_screen_bent_normal(packed);
	float len = length(bent);
	return float4(len > 1e-4 ? bent / len : float3(0, 1, 0), saturate(len));
}

public float3 ao_multi_bounce(float3 albedo, float ao)
{
	float3 a = 2.0404 * albedo - 0.3324;
	float3 b = -4.7951 * albedo + 0.6417;
	float3 c = 2.7552 * albedo + 0.6903;
	return max(ao, ((ao * a + b) * ao + c) * ao);
}

public float approximate_cone_cone_intersection(float arc0, float arc1, float angle_between)
{
	float diff = abs(arc0 - arc1);
	return smoothstep(0.0, 1.0, 1.0 - saturate((angle_between - diff) / max(arc0 + arc1 - diff, 1e-5)));
}

public float calculate_specular_occlusion(float3 N, float roughness, float ao, float3 V, float3 bent_normal_occlusion)
{
	float reflection_angle = max(roughness, 0.1) * PI;
	float unoccluded_angle = ao * PI;
	float angle_between = acos(clamp(dot(bent_normal_occlusion, reflect(-V, N)) / max(ao, 0.001), -1.0, 1.0));
	return approximate_cone_cone_intersection(reflection_angle, unoccluded_angle, angle_between) * saturate((unoccluded_angle - 0.1) / 0.2);
}

public struct YutrelSkyParams
{
	public float intensity;
	public float sin_rot;
	public float cos_rot;
};

// std430 layouts shared with lumen_types.h.
public struct LumenDispatchIndirectArgs
{
	public uint x;
	public uint y;
	public uint z;
};

public struct LumenPageTableEntry
{
	public uint packed[2];
};

public struct LumenCardData
{
	public float3 world_origin;
	public uint flags;
	public float4 world_to_card_x;
	public float4 world_to_card_y;
	public float4 world_to_card_z;
	public float3 world_extent;
	public uint axis_aligned_dir;
	public float3 mesh_cards_origin;
	public uint page_table_offset;
	public float3 mesh_cards_extent;
	public uint hi_res_page_table_offset;
	public uint2 size_in_pages;
	public uint2 hi_res_size_in_pages;
	public uint2 res_level_xy_bias;
	public uint2 padding;
};

public struct LumenMeshCardsData
{
	public float3 world_origin;
	public uint first_card;
	public float4 world_to_local_rotation[3];
	public uint card_lookup[6];
	public uint card_count;
	public uint flags;
};

public struct LumenCardPageData
{
	public uint card_index;
	public uint res_level_page_table_offset;
	public float2 size_in_texels;
	public float4 card_uv_rect;
	public float4 physical_atlas_uv_rect;
	public float2 card_uv_texel_scale;
	public uint2 res_level_size_in_tiles;
};

public struct LumenPageLightingState
{
	public uint last_direct_lighting_update_frame_index;
	public uint last_indirect_lighting_update_frame_index;
	public uint indirect_lighting_temporal_index;
	public uint direct_lighting_temporal_index;
};

public struct LumenSceneUniforms
{
	public uint num_cards;
	public uint num_mesh_cards;
	public uint num_card_pages;
	public uint num_scene_instances;
	public float2 physical_atlas_size;
	public float2 inv_physical_atlas_size;
	public float diffuse_color_boost;
	public uint update_frame_index;
	public uint2 padding;
};

public struct LumenSurfaceCacheFeedback
{
	public uint card_index_and_res;
	public uint local_page_coord;
};

public float lumen_combine_reflections_alpha(float roughness, float max_roughness, float fade_length)
{
	return saturate((max_roughness - roughness) / max(fade_length, 1e-4));
}

public float lumen_rough_reflections_diffuse_lerp(float roughness)
{
	// Screen probe gather uses a 0.2-wide transition ending at the threshold.
	return saturate((roughness - SPG_ROUGH_DIFFUSE_LERP_THRESHOLD + 0.2) / 0.2);
}

public uint2 lumen_screen_tile_jitter(uint temporal_index, uint downsample_factor)
{
	// UE6 (59b50e1c9211) rank-1 lattice (i, 3i mod 8) indexed by bit-reversed temporal index mod 8.
	uint i = reversebits(temporal_index & 7u) >> 29u;
	return uint2((i * downsample_factor) / 8u, (((3u * i) & 7u) * downsample_factor) / 8u);
}

public struct LumenReflectionLobe
{
	public float roughness;
	public float3 normal;
	public bool traced;
	public bool is_top_coat;
};

// Shared classification between Lumen Reflections passes and Lumen Composite so
// composite never reads untraced zero pixels for dual-lobe or clear-coat layers.
public float lumen_resolve_reflection_roughness(uint shading_model_id, float primary_roughness, float4 custom_data,
		float max_roughness, float fade_length, out bool traced, out bool is_top_coat)
{
	traced = false;
	is_top_coat = false;
	if (!is_lit_shading_model(shading_model_id) || shading_model_id == SHADING_HAIR)
		return primary_roughness;

	if (shading_model_id == SHADING_CLEAR_COAT)
	{
		ClearCoatData cc = unpack_clear_coat(custom_data);
		if (cc.clear_coat > 0.0 && lumen_combine_reflections_alpha(cc.clear_coat_roughness, max_roughness, fade_length) > 0.0)
		{
			traced = true;
			is_top_coat = true;
			return cc.clear_coat_roughness;
		}
		traced = lumen_combine_reflections_alpha(primary_roughness, max_roughness, fade_length) > 0.0;
		return primary_roughness;
	}

	if (shading_model_id == SHADING_SUBSURFACE_PROFILE)
	{
		SubsurfaceProfileData sss = unpack_subsurface_lobes(custom_data, primary_roughness);
		float primary_alpha = lumen_combine_reflections_alpha(primary_roughness, max_roughness, fade_length);
		if (sss.dual_lobe_weight > 0.0)
		{
			float sec_alpha = lumen_combine_reflections_alpha(sss.secondary_roughness, max_roughness, fade_length);
			if (primary_alpha <= 0.0)
			{
				traced = sec_alpha > 0.0;
				return sss.secondary_roughness;
			}
			if (sec_alpha > 0.0)
			{
				traced = true;
				return lerp(primary_roughness, sss.secondary_roughness, sss.dual_lobe_weight);
			}
		}
		traced = primary_alpha > 0.0;
		return primary_roughness;
	}

	traced = lumen_combine_reflections_alpha(primary_roughness, max_roughness, fade_length) > 0.0;
	return primary_roughness;
}

public LumenReflectionLobe lumen_resolve_reflection_lobe(uint shading_model_id, float primary_roughness, float3 base_normal,
		float4 custom_data, float max_roughness, float fade_length)
{
	LumenReflectionLobe lobe;
	lobe.roughness = lumen_resolve_reflection_roughness(shading_model_id, primary_roughness, custom_data,
			max_roughness, fade_length, lobe.traced, lobe.is_top_coat);
	lobe.normal = base_normal;
	if (lobe.is_top_coat)
	{
		ClearCoatData cc = unpack_clear_coat(custom_data);
		lobe.normal = normalize_or(cc.clear_coat_normal_ws, base_normal);
	}
	return lobe;
}

public uint2 octahedral_map_wrap_border(uint2 coord, uint res, uint border)
{
	if (coord.x < border || coord.x >= res - border)
	{
		coord.x = (coord.x < border ? 2 * border : 2 * (res - border)) - 1 - coord.x;
		coord.y = res - 1 - coord.y;
	}
	if (coord.y < border || coord.y >= res - border)
	{
		coord.y = (coord.y < border ? 2 * border : 2 * (res - border)) - 1 - coord.y;
		coord.x = res - 1 - coord.x;
	}
	return coord - border;
}

// Equal-area octahedral parameterization used by UE's MonteCarlo.ush.
public float3 equi_area_spherical_mapping(float2 uv)
{
	float2 p = 2.0 * uv - 1.0;
	float d = 1.0 - abs(p.x) - abs(p.y);
	float r = 1.0 - abs(d);
	float phi = r == 0.0 ? 0.0 : 0.7853981633974483 * (1.0 + (abs(p.y) - abs(p.x)) / r);
	float2 xy = r * sqrt(2.0 - r * r) * abs(float2(cos(phi), sin(phi)));
	return float3(sign(p) * xy, sign(d) * (1.0 - r * r));
}

public float2 inverse_equi_area_spherical_mapping(float3 direction)
{
	float3 n = normalize(direction);
	float3 a = abs(n);
	float r = sqrt(1.0 - a.z);
	float x = min(a.x, a.y) / (max(a.x, a.y) + 5.42101086243e-20);
	// Minimax approximation of 2 * atan(x) / pi on [0, 1].
	float phi = 0.04190388180291657 - 0.02513909723434835 * x;
	phi = 0.08817706647753163 + phi * x;
	phi = -0.24733373328126894 + phi * x;
	phi = 0.006157201789828021 + phi * x;
	phi = 0.6362265452740161 + phi * x;
	phi = 0.000004067585662467885 + phi * x;
	phi = a.x < a.y ? 1.0 - phi : phi;
	float2 uv = float2(r - phi * r, phi * r);
	uv = n.z < 0.0 ? 1.0 - uv.yx : uv;
	return 0.5 + 0.5 * asfloat(asuint(uv) ^ (asuint(n.xy) & 0x80000000u));
}
