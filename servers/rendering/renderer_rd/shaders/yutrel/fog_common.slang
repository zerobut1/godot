import common;
__exported import yutrel_volumetric_fog_types;

public static const uint FOG_FLAG_ENABLED = 1u << 0;
public static const uint FOG_FLAG_AFFECTS_SKY = 1u << 1;
public static const uint FOG_FLAG_VOLUMETRIC_ENABLED = 1u << 2;
public static const uint FOG_FLAG_COLORED_TRANSMITTANCE = 1u << 3;
public static const uint FOG_FLAG_AP_ENABLED = 1u << 4;
public static const uint FOG_FLAG_HAS_SUN = 1u << 5;
public static const uint FOG_FLAG_HAS_HEIGHTMAP = 1u << 6;
public static const uint FOG_FLAG_TEMPORAL_VALID = 1u << 7;
public static const uint FOG_FLAG_HAS_LIGHT_FUNCTION = 1u << 8;
public static const uint FOG_FLAG_HAS_LOCAL_LIGHTS = 1u << 9;
public static const uint FOG_FLAG_HAS_LUMEN_TV = 1u << 10;
public static const uint FOG_FLAG_HAS_DDGI = 1u << 11;
public static const uint FOG_FLAG_HAS_IBL = 1u << 12;
public static const uint FOG_FLAG_HAS_RT_SHADOWS = 1u << 13;
public static const uint FOG_FLAG_HAS_CSM = 1u << 14;
public static const uint FOG_FLAG_HAS_HZB = 1u << 15;

public static const uint FOG_VOLUME_SHAPE_BOX = 0u;
public static const uint FOG_VOLUME_SHAPE_SPHERE = 1u;
public static const uint FOG_VOLUME_SHAPE_CYLINDER = 2u;

public static const uint FOG_VOLUME_BLEND_ADD = 0u;
public static const uint FOG_VOLUME_BLEND_MIX = 1u;
public static const uint FOG_VOLUME_BLEND_MULTIPLY = 2u;

// Must match FogUniformsGPU in passes/fog_pass.h (512 bytes, 32 x 16B).
public struct FogUniforms
{
	public float4 unjittered_inv_view_projection[4];
	public float4 prev_unjittered_view_projection[4];
	public float4 depth_params; // (proj[2][2], proj[3][2], proj[2][3], proj[3][3])
	public float4 prev_camera_forward; // xyz = prev camera +Z, w = is_ortho
	public float4 prev_camera_position; // xyz = prev cam pos, w = prev_volumetric_view_distance

	public float4 layer0; // x = density, y = height_falloff, z = height_offset, w = start_distance
	public float4 layer1; // x = density, y = height_falloff, z = height_offset, w = cutoff_distance (0 = infinite)
	public float4 inscattering_color; // rgb = linear inscattering color, a = max_opacity
	public float4 directional_inscattering; // rgb = linear directional inscattering color, a = exponent
	public float4 sun_dir_and_dir_start; // xyz = toward primary sun, w = directional_inscattering_start_distance
	public float4 sun_radiance_and_sky; // xyz = primary sun linear radiance, w = sky_intensity

	public uint4 grid_size_flags; // xyz = froxel dims (W, H, D), w = FOG_FLAG_* bitmask
	public float4 inv_grid_size_dist_scale; // xyz = 1/dims, w = depth_distribution_scale
	public float4 froxel_depth_params; // x = z_near, y = view_distance, z = depth_exp_k, w = inv_exp_denom
	public float4 prev_froxel_depth_params; // x = prev_z_near, y = prev_view_distance, z = prev_depth_exp_k, w = prev_inv_exp_denom
	public float4 volumetric_albedo_ext; // rgb = linear albedo, a = extinction_scale
	public float4 volumetric_absorption_g; // rgb = linear absorption color, a = phase_g
	public float4 volumetric_emissive_hist; // rgb = linear emissive, a = temporal_history_weight
	public float4 volumetric_intensities; // x = directional, y = local_light, z = indirect, w = delta_time
	public float4 noise_params; // xyz = wind_velocity, w = noise_scale
	public float4 noise_and_sky_rot; // x = noise_intensity, y = sky_sin_rot, z = sky_cos_rot, w = time
	public float4 heightmap_bounds; // xy = world_min_xz, zw = inv_extent_xz
	public float4 heightmap_params; // x = scale, y = offset, z = ap_start_depth_km, w = ap_view_distance_scale
	public float4 ap_depth_params; // x = depth_res, y = depth_res_inv, z = slice_len_km, w = slice_len_inv
	public uint4 counts_and_ids; // x = fog_volume_count, y = primary_csm_index (0xFFFFFFFF=none), z = asuint(shadow_opacity), w = frame_index
	public uint4 hzb_params; // xy = HZB size, z = mip count, w = require full-depth medium for forward draws
};

// Must match FogVolumeGPU in passes/volumetric_fog_pass.h (128 bytes, 8 x 16B).
public struct FogVolumeGPU
{
	public float4 world_to_local[3];
	public float4 albedo_density; // rgb = linear_albedo, a = density
	public float4 absorption_ext_scale; // rgb = linear_absorption, a = extinction_scale
	public float4 emissive_phase_g; // rgb = linear_emissive, a = phase_g
	public float4 height_and_weights; // x = height_falloff, y = height_offset, z = main_light_scale, w = light_function_weight
	public uint4 shape_and_params; // x = shape, y = blend_mode, z = asuint(edge_fade), w = asuint(noise_strength)
};

public struct FogResult
{
	public float3 inscatter;
	public float3 transmittance;
};

public FogResult fog_identity()
{
	FogResult r;
	r.inscatter = float3(0.0);
	r.transmittance = float3(1.0);
	return r;
}

public float fog_hg_phase(float g, float cos_theta)
{
	float g2 = g * g;
	float denom = max(1.0 + g2 - 2.0 * g * cos_theta, 1e-4);
	return (1.0 - g2) / (4.0 * 3.14159265359 * denom * sqrt(denom));
}

public float fog_rayleigh_phase(float cos_theta)
{
	return (3.0 / (16.0 * 3.14159265359)) * (1.0 + cos_theta * cos_theta);
}

public float fog_slice_to_depth(float norm_slice, float4 froxel_depth_params)
{
	float z_near = froxel_depth_params.x;
	float view_dist = froxel_depth_params.y;
	float k = froxel_depth_params.z;
	float inv_denom = froxel_depth_params.w;
	float t = (exp2(saturate(norm_slice) * k) - 1.0) * inv_denom;
	return z_near + (view_dist - z_near) * t;
}

public float fog_depth_to_slice(float linear_depth, float4 froxel_depth_params)
{
	float z_near = froxel_depth_params.x;
	float view_dist = froxel_depth_params.y;
	float k = max(froxel_depth_params.z, 1e-5);
	float inv_denom = max(froxel_depth_params.w, 1e-5);
	float scale = 1.0 / inv_denom;
	float u = saturate((linear_depth - z_near) / max(view_dist - z_near, 1e-4));
	return log2(1.0 + u * scale) / k;
}

public float fog_linear_depth_to_device_z(float linear_depth, float4 depth_params)
{
	return (-depth_params.x * linear_depth + depth_params.y) / max(-depth_params.z * linear_depth + depth_params.w, 1e-20);
}

// The opaque HZB precedes pre-transparent depth writes, so water retains the depth of
// the submerged surface. Cover the entire bilinear footprint plus one pixel of jitter.
public float fog_froxel_max_opaque_depth(uint2 cell_xy, FrameData frame, FogUniforms fog, Texture2D<float> furthest_hzb)
{
	const float unbounded = asfloat(0x7f800000u);
	if ((fog.grid_size_flags.w & FOG_FLAG_HAS_HZB) == 0u || fog.hzb_params.z == 0u || fog.hzb_params.w != 0u)
		return unbounded;

	// Recover integer dimensions before truncation. A reciprocal just below an
	// odd width or height can otherwise exclude the last HZB texel.
	float2 view_sz = round(float2(1.0) / max(frame.inv_viewport_size, float2(1e-6)));
	float2 cell_min_uv = saturate((float2(cell_xy) - 0.5) * fog.inv_grid_size_dist_scale.xy);
	float2 cell_max_uv = saturate((float2(cell_xy) + 1.5) * fog.inv_grid_size_dist_scale.xy);
	float2 max_px_limit = max(view_sz - 1.0, float2(0.0, 0.0));
	uint2 min_px = uint2(clamp(floor(cell_min_uv * view_sz - 1.0), float2(0.0, 0.0), max_px_limit));
	uint2 max_px = uint2(clamp(ceil(cell_max_uv * view_sz + 1.0), float2(0.0, 0.0), max_px_limit));

	uint2 min_t0 = min_px >> 1u;
	uint2 max_t0 = max_px >> 1u;
	uint max_span = max(max_t0.x - min_t0.x, max_t0.y - min_t0.y);
	uint max_mip = fog.hzb_params.z - 1u;
	uint mip = min(max_span == 0u ? 0u : firstbithigh(max_span), max_mip);
	uint2 min_tm = min_t0 >> mip;
	uint2 max_tm = max_t0 >> mip;
	if (any((max_tm - min_tm) > 1u) && mip < max_mip)
	{
		mip += 1u;
		min_tm = min_t0 >> mip;
		max_tm = max_t0 >> mip;
	}
	uint2 mip_max = max(uint2(1u, 1u), fog.hzb_params.xy >> mip) - 1u;
	min_tm = min(min_tm, mip_max);
	max_tm = min(max_tm, mip_max);

	float d00 = furthest_hzb.Load(int3(min_tm.x, min_tm.y, mip));
	float d10 = furthest_hzb.Load(int3(max_tm.x, min_tm.y, mip));
	float d01 = furthest_hzb.Load(int3(min_tm.x, max_tm.y, mip));
	float d11 = furthest_hzb.Load(int3(max_tm.x, max_tm.y, mip));
	float min_raw_d = min(min(d00, d10), min(d01, d11));
	if (min_raw_d <= 0.0)
		return unbounded; // Sky anywhere in the support keeps the whole column.

	// Invert fog_linear_depth_to_device_z for both perspective and orthographic projections.
	float4 p = fog.depth_params;
	float denom = p.x - min_raw_d * p.z;
	return denom > 0.0 ? (p.y - min_raw_d * p.w) / denom : unbounded;
}

// Keep two slices for trilinear filtering. All readers of the sparse medium must
// make the same strict comparison, including when the surface is on a slice plane.
public bool fog_slice_is_occluded(uint z, float max_opaque_depth, FogUniforms fog)
{
	if (z < 2u)
		return false;
	float guard_z = float(z - 2u) * fog.inv_grid_size_dist_scale.z;
	return fog_slice_to_depth(guard_z, fog.froxel_depth_params) > max_opaque_depth;
}

public bool fog_froxel_is_occluded(uint3 cell, FrameData frame, FogUniforms fog, Texture2D<float> furthest_hzb)
{
	if (cell.z < 2u)
		return false;
	return fog_slice_is_occluded(cell.z, fog_froxel_max_opaque_depth(cell.xy, frame, fog, furthest_hzb), fog);
}

public float3 fog_froxel_jitter(uint3 cell, FogUniforms fog, Texture2D<float4> stbn)
{
	if (fog.volumetric_emissive_hist.a <= 0.0)
	{
		return float3(0.5, 0.5, 0.5);
	}
	uint t = (fog.counts_and_ids.w + cell.z * 7u) & 63u;
	uint2 p = cell.xy & 127u;
	float4 bn = stbn.Load(int3(int(p.x), int((t << 7u) | p.y), 0));
	return float3(0.05 + 0.90 * bn.rg, 0.05 + 0.90 * bn.b);
}

public float3 fog_froxel_world_pos(uint3 cell, float3 jitter, FogUniforms fog, out float out_linear_depth)
{
	float3 grid_size = float3(fog.grid_size_flags.xyz);
	float3 inv_grid = fog.inv_grid_size_dist_scale.xyz;
	float2 uv = (float2(cell.xy) + jitter.xy) * inv_grid.xy;
	float norm_z = (float(cell.z) + jitter.z) * inv_grid.z;
	out_linear_depth = fog_slice_to_depth(norm_z, fog.froxel_depth_params);
	float dev_z = fog_linear_depth_to_device_z(out_linear_depth, fog.depth_params);
	float2 ndc = uv * 2.0 - 1.0;
	float4 world = mul_4x4(fog.unjittered_inv_view_projection, float4(ndc, dev_z, 1.0));
	return world.xyz / world.w;
}

// Fast 3D hash-based value noise (2-octave fBm) for procedural volumetric fog variation.
float fog_hash31(float3 p)
{
	p = frac(p * float3(0.1031, 0.1030, 0.0973));
	p += dot(p, p.yxz + 33.33);
	return frac((p.x + p.y) * p.z);
}

float fog_value_noise_3d(float3 p)
{
	float3 i = floor(p);
	float3 f = frac(p);
	f = f * f * (3.0 - 2.0 * f);

	float n000 = fog_hash31(i + float3(0, 0, 0));
	float n100 = fog_hash31(i + float3(1, 0, 0));
	float n010 = fog_hash31(i + float3(0, 1, 0));
	float n110 = fog_hash31(i + float3(1, 1, 0));
	float n001 = fog_hash31(i + float3(0, 0, 1));
	float n101 = fog_hash31(i + float3(1, 0, 1));
	float n011 = fog_hash31(i + float3(0, 1, 1));
	float n111 = fog_hash31(i + float3(1, 1, 1));

	float nx00 = lerp(n000, n100, f.x);
	float nx10 = lerp(n010, n110, f.x);
	float nx01 = lerp(n001, n101, f.x);
	float nx11 = lerp(n011, n111, f.x);
	float nxy0 = lerp(nx00, nx10, f.y);
	float nxy1 = lerp(nx01, nx11, f.y);
	return lerp(nxy0, nxy1, f.z);
}

public float fog_fbm_noise_3d(float3 world_pos, FogUniforms fog)
{
	float3 p = world_pos * fog.noise_params.w + fog.noise_params.xyz * fog.noise_and_sky_rot.w;
	float n0 = fog_value_noise_3d(p);
	float n1 = fog_value_noise_3d(p * 2.03 + float3(17.1, 31.7, 11.3));
	return n0 * 0.65 + n1 * 0.35;
}

float evaluate_builtin_height_density(float effective_y, FogUniforms fog)
{
	float d0 = 0.0;
	if (fog.layer0.x > 0.0)
	{
		float e0 = clamp(-fog.layer0.y * (effective_y - fog.layer0.z), -80.0, 40.0);
		d0 = fog.layer0.x * exp(e0);
	}
	float d1 = 0.0;
	if (fog.layer1.x > 0.0)
	{
		float e1 = clamp(-fog.layer1.y * (effective_y - fog.layer1.z), -80.0, 40.0);
		d1 = fog.layer1.x * exp(e1);
	}
	return max(d0 + d1, 0.0);
}

// Evaluates built-in dual-layer exponential height density + optional heightmap (sub-slice
// integrated with footprint-aware mip LOD to prevent moving-camera cliff aliasing) +
// optional 3D procedural noise (global medium before local YutrelFogVolumes).
public VolumetricFogSample evaluate_builtin_volumetric_global(
	float3 world_pos,
	float3 p_front,
	float3 p_back,
	float view_distance,
	FogUniforms fog,
	Texture2D<float4> heightmap,
	SamplerState linear_clamp)
{
	VolumetricFogSample s = default_volumetric_fog_sample();
	s.phase_g = fog.volumetric_absorption_g.a;

	float start_dist = fog.layer0.w;
	float cutoff_dist = fog.layer1.w;
	float base_density = 0.0;
	if (view_distance >= start_dist && (cutoff_dist <= 0.0 || view_distance <= cutoff_dist))
	{
		if ((fog.grid_size_flags.w & FOG_FLAG_HAS_HEIGHTMAP) != 0u)
		{
			static const float GL4_U[4] = { 0.0694318442, 0.3300094782, 0.6699905218, 0.9305681558 };
			static const float GL4_W[4] = { 0.1739274226, 0.3260725774, 0.3260725774, 0.1739274226 };
			uint hm_w, hm_h, hm_mips;
			heightmap.GetDimensions(0, hm_w, hm_h, hm_mips);
			float slice_len = length(p_back - p_front);
			float footprint_m = max(view_distance * 0.008, slice_len * 0.25);
			float2 footprint_texels = footprint_m * abs(fog.heightmap_bounds.zw) * float2(float(hm_w), float(hm_h));
			float hm_lod = hm_mips > 1u ? clamp(log2(max(max(footprint_texels.x, footprint_texels.y), 1.0)), 0.0, float(hm_mips - 1u)) : 0.0;
			float d_sum = 0.0;
			[unroll]
			for (uint q = 0u; q < 4u; ++q)
			{
				float3 sp = lerp(p_front, p_back, GL4_U[q]);
				float2 hm_uv = (sp.xz - fog.heightmap_bounds.xy) * fog.heightmap_bounds.zw;
				float ground_y = heightmap.SampleLevel(linear_clamp, saturate(hm_uv), hm_lod).r * fog.heightmap_params.x + fog.heightmap_params.y;
				d_sum += GL4_W[q] * evaluate_builtin_height_density(sp.y - ground_y, fog);
			}
			base_density = d_sum * fog.volumetric_albedo_ext.a;
		}
		else
		{
			base_density = evaluate_builtin_height_density(world_pos.y, fog) * fog.volumetric_albedo_ext.a;
		}
	}

	if (fog.noise_and_sky_rot.x > 0.0 && base_density > 1e-7)
	{
		float noise_val = fog_fbm_noise_3d(world_pos, fog);
		base_density *= lerp(1.0, noise_val, fog.noise_and_sky_rot.x);
	}

	float3 base_albedo = saturate(fog.volumetric_albedo_ext.rgb);
	s.mie_scattering = base_density * base_albedo;
	s.absorption = base_density * max(1.0 - base_albedo, 0.0) + base_density * max(fog.volumetric_absorption_g.rgb, 0.0);
	s.emissive = max(fog.volumetric_emissive_hist.rgb, 0.0);
	return s;
}

float fog_volume_edge_mask(uint shape, float3 local_p, float edge_fade)
{
	if (shape == FOG_VOLUME_SHAPE_BOX)
	{
		float3 q = abs(local_p) * 2.0;
		if (all(q < 1.0))
		{
			float3 m = saturate((1.0 - q) / edge_fade);
			m = m * m * (3.0 - 2.0 * m);
			return m.x * m.y * m.z;
		}
		return 0.0;
	}
	if (shape == FOG_VOLUME_SHAPE_SPHERE)
	{
		float r = length(local_p * 2.0);
		if (r < 1.0)
		{
			float m = saturate((1.0 - r) / edge_fade);
			return m * m * (3.0 - 2.0 * m);
		}
		return 0.0;
	}
	// FOG_VOLUME_SHAPE_CYLINDER
	float ry = abs(local_p.y) * 2.0;
	float r_xz = length(local_p.xz * 2.0);
	if (ry < 1.0 && r_xz < 1.0)
	{
		float my = saturate((1.0 - ry) / edge_fade);
		float mr = saturate((1.0 - r_xz) / edge_fade);
		my = my * my * (3.0 - 2.0 * my);
		mr = mr * mr * (3.0 - 2.0 * mr);
		return my * mr;
	}
	return 0.0;
}

// Analytical intersection of a froxel Z-ray segment L(t) = lp0 + t * ld (t in [0, 1])
// against a unit local FogVolume primitive ([-0.5, +0.5] extent). Eliminates Z-slice
// phase rolling/aliasing when the camera moves across thin or sharp local fog volumes.
bool fog_volume_intersect_segment(uint shape, float3 lp0, float3 ld, out float out_t0, out float out_t1)
{
	float t0 = 0.0;
	float t1 = 1.0;

	if (shape == FOG_VOLUME_SHAPE_BOX)
	{
		[unroll]
		for (uint axis = 0u; axis < 3u; ++axis)
		{
			float d = ld[axis];
			float o = lp0[axis];
			if (abs(d) < 1e-7)
			{
				if (abs(o) >= 0.5)
				{
					out_t0 = 0.0;
					out_t1 = 0.0;
					return false;
				}
			}
			else
			{
				float inv_d = 1.0 / d;
				float ta = (-0.5 - o) * inv_d;
				float tb = (0.5 - o) * inv_d;
				t0 = max(t0, min(ta, tb));
				t1 = min(t1, max(ta, tb));
			}
		}
	}
	else if (shape == FOG_VOLUME_SHAPE_SPHERE)
	{
		float3 o = lp0 * 2.0;
		float3 d = ld * 2.0;
		float a = dot(d, d);
		if (a < 1e-10)
		{
			if (dot(o, o) >= 1.0)
			{
				out_t0 = 0.0;
				out_t1 = 0.0;
				return false;
			}
		}
		else
		{
			float b = dot(o, d);
			float c = dot(o, o) - 1.0;
			float disc = b * b - a * c;
			if (disc <= 0.0)
			{
				out_t0 = 0.0;
				out_t1 = 0.0;
				return false;
			}
			float s = sqrt(disc);
			float inv_a = 1.0 / a;
			t0 = max(t0, (-b - s) * inv_a);
			t1 = min(t1, (-b + s) * inv_a);
		}
	}
	else // FOG_VOLUME_SHAPE_CYLINDER
	{
		if (abs(ld.y) < 1e-7)
		{
			if (abs(lp0.y) >= 0.5)
			{
				out_t0 = 0.0;
				out_t1 = 0.0;
				return false;
			}
		}
		else
		{
			float inv_dy = 1.0 / ld.y;
			float ta = (-0.5 - lp0.y) * inv_dy;
			float tb = (0.5 - lp0.y) * inv_dy;
			t0 = max(t0, min(ta, tb));
			t1 = min(t1, max(ta, tb));
		}
		if (t1 <= t0 + 1e-5)
		{
			out_t0 = 0.0;
			out_t1 = 0.0;
			return false;
		}
		float2 o2 = lp0.xz * 2.0;
		float2 d2 = ld.xz * 2.0;
		float a = dot(d2, d2);
		if (a < 1e-10)
		{
			if (dot(o2, o2) >= 1.0)
			{
				out_t0 = 0.0;
				out_t1 = 0.0;
				return false;
			}
		}
		else
		{
			float b = dot(o2, d2);
			float c = dot(o2, o2) - 1.0;
			float disc = b * b - a * c;
			if (disc <= 0.0)
			{
				out_t0 = 0.0;
				out_t1 = 0.0;
				return false;
			}
			float s = sqrt(disc);
			float inv_a = 1.0 / a;
			t0 = max(t0, (-b - s) * inv_a);
			t1 = min(t1, (-b + s) * inv_a);
		}
	}

	out_t0 = t0;
	out_t1 = t1;
	return t1 > t0 + 1e-5;
}

// Composites local YutrelFogVolume SSBO array onto a VolumetricFogSample (ADD / MIX / MULTIPLY)
// using exact analytical ray-primitive slice overlap + 4-point Gauss-Legendre edge integration.
// Runs after custom `@domain(volumetric_fog)` evaluation so MIX and MULTIPLY volumes affect custom global media too.
public void apply_volumetric_fog_volumes(
	inout VolumetricFogSample s,
	float3 p_front,
	float3 p_back,
	FogUniforms fog,
	StructuredBuffer<FogVolumeGPU> volumes)
{
	static const float GL4_U[4] = { 0.0694318442, 0.3300094782, 0.6699905218, 0.9305681558 };
	static const float GL4_W[4] = { 0.1739274226, 0.3260725774, 0.3260725774, 0.1739274226 };

	float noise_val = 1.0;
	bool noise_evaluated = false;
	uint vol_count = fog.counts_and_ids.x;
	for (uint i = 0u; i < vol_count; ++i)
	{
		FogVolumeGPU vol = volumes[i];
		float3 lp0 = mul_3x4(vol.world_to_local, float4(p_front, 1.0));
		float3 lp1 = mul_3x4(vol.world_to_local, float4(p_back, 1.0));
		float3 ld = lp1 - lp0;
		uint shape = vol.shape_and_params.x;

		float t0, t1;
		if (!fog_volume_intersect_segment(shape, lp0, ld, t0, t1))
		{
			continue;
		}

		float coverage = t1 - t0;
		float edge_fade = max(asfloat(vol.shape_and_params.z), 1e-4);
		float height_falloff = vol.height_and_weights.x;
		float height_offset = vol.height_and_weights.y;

		float avg_edge = 0.0;
		float avg_hf = 0.0;
		[unroll]
		for (uint q = 0u; q < 4u; ++q)
		{
			float t = lerp(t0, t1, GL4_U[q]);
			float w = GL4_W[q];
			avg_edge += w * fog_volume_edge_mask(shape, lp0 + ld * t, edge_fade);
			if (height_falloff > 0.0)
			{
				float wy = lerp(p_front.y, p_back.y, t);
				float eh = clamp(-height_falloff * max(0.0, wy - height_offset), -80.0, 0.0);
				avg_hf += w * exp(eh);
			}
		}

		float mask = coverage * avg_edge;
		if (mask <= 1e-5)
		{
			continue;
		}

		uint blend_mode = vol.shape_and_params.y;
		float vol_density = max(vol.albedo_density.a, 0.0);
		if (height_falloff > 0.0)
		{
			vol_density *= avg_hf;
		}
		float vol_noise_strength = asfloat(vol.shape_and_params.w);
		if (vol_noise_strength > 0.0)
		{
			if (!noise_evaluated)
			{
				float3 world_mid = lerp(p_front, p_back, 0.5 * (t0 + t1));
				noise_val = fog_fbm_noise_3d(world_mid, fog);
				noise_evaluated = true;
			}
			vol_density *= lerp(1.0, noise_val, vol_noise_strength);
		}

		if (blend_mode == FOG_VOLUME_BLEND_MULTIPLY)
		{
			float mult = lerp(1.0, vol_density, mask);
			s.mie_scattering *= mult;
			s.rayleigh_scattering *= mult;
			s.absorption *= mult;
			s.emissive *= mult;
		}
		else
		{
			float eff_density = vol_density * max(vol.absorption_ext_scale.a, 0.0);
			float3 vol_albedo = saturate(vol.albedo_density.rgb);
			float3 vol_mie = eff_density * vol_albedo;
			float3 vol_abs = eff_density * max(1.0 - vol_albedo, 0.0) + eff_density * max(vol.absorption_ext_scale.rgb, 0.0);
			float3 vol_em = max(vol.emissive_phase_g.rgb, 0.0);
			float vol_g = clamp(vol.emissive_phase_g.a, -0.95, 0.95);
			float vol_main_scale = max(vol.height_and_weights.z, 0.0);
			float vol_lf_weight = saturate(vol.height_and_weights.w);

			if (blend_mode == FOG_VOLUME_BLEND_ADD)
			{
				float prev_s = max(dot(s.mie_scattering + s.rayleigh_scattering, float3(0.333333)), 0.0);
				float add_s = max(dot(vol_mie * mask, float3(0.333333)), 0.0);
				float w = add_s / max(prev_s + add_s, 1e-6);
				s.mie_scattering += vol_mie * mask;
				s.absorption += vol_abs * mask;
				s.emissive += vol_em * mask;
				s.phase_g = lerp(s.phase_g, vol_g, w);
				s.main_light_scale = lerp(s.main_light_scale, vol_main_scale, w);
				s.light_function_weight = lerp(s.light_function_weight, vol_lf_weight, w);
			}
			else // FOG_VOLUME_BLEND_MIX
			{
				s.mie_scattering = lerp(s.mie_scattering, vol_mie, mask);
				s.rayleigh_scattering = lerp(s.rayleigh_scattering, float3(0.0), mask);
				s.absorption = lerp(s.absorption, vol_abs, mask);
				s.emissive = lerp(s.emissive, vol_em, mask);
				s.phase_g = lerp(s.phase_g, vol_g, mask);
				s.main_light_scale = lerp(s.main_light_scale, vol_main_scale, mask);
				s.light_function_weight = lerp(s.light_function_weight, vol_lf_weight, mask);
			}
		}
	}
}

public VolumetricFogSample evaluate_builtin_volumetric_medium(
	float3 world_pos,
	float3 p_front,
	float3 p_back,
	float view_distance,
	FogUniforms fog,
	Texture2D<float4> heightmap,
	SamplerState linear_clamp,
	StructuredBuffer<FogVolumeGPU> volumes)
{
	VolumetricFogSample s = evaluate_builtin_volumetric_global(world_pos, p_front, p_back, view_distance, fog, heightmap, linear_clamp);
	apply_volumetric_fog_volumes(s, p_front, p_back, fog, volumes);
	return s;
}

// Numerically stable exact exponential height line integral over segment [y0, y1] of ray length L.
float fog_layer_optical_depth(float density, float falloff, float height_offset, float y0, float y1, float seg_len)
{
	if (density <= 0.0 || seg_len <= 0.0)
	{
		return 0.0;
	}
	float e0 = clamp(-falloff * (y0 - height_offset), -80.0, 40.0);
	float e1 = clamp(-falloff * (y1 - height_offset), -80.0, 40.0);
	float e_hi = max(e0, e1);
	float delta = abs(e0 - e1);
	float factor = delta > 1e-4 ? (1.0 - exp(-delta)) / delta : (1.0 - 0.5 * delta + (delta * delta) * (1.0 / 6.0));
	return density * exp(e_hi) * seg_len * factor;
}

// Dual-layer analytical Exponential Height Fog (UE 5.8.4 FExponentialHeightFogData[2]).
// Integrates along ray from `exclude_distance` to `ray_length`.
public float4 evaluate_height_fog(float3 cam_pos, float3 ray_dir, float ray_length, float exclude_distance, FogUniforms fog)
{
	float cutoff = fog.layer1.w;
	if (cutoff > 0.0 && ray_length > cutoff)
	{
		return float4(0.0, 0.0, 0.0, 1.0);
	}

	float start_dist = max(fog.layer0.w, exclude_distance);
	if (ray_length <= start_dist)
	{
		return float4(0.0, 0.0, 0.0, 1.0);
	}

	float seg_len = ray_length - start_dist;
	float y0 = cam_pos.y + ray_dir.y * start_dist;
	float y1 = cam_pos.y + ray_dir.y * ray_length;

	float tau = fog_layer_optical_depth(fog.layer0.x, fog.layer0.y, fog.layer0.z, y0, y1, seg_len);
	tau += fog_layer_optical_depth(fog.layer1.x, fog.layer1.y, fog.layer1.z, y0, y1, seg_len);

	float min_transmittance = saturate(1.0 - fog.inscattering_color.a);
	float transmittance = max(exp(-max(tau, 0.0)), min_transmittance);

	float3 inscatter = fog.inscattering_color.rgb * (1.0 - transmittance);

	if ((fog.grid_size_flags.w & FOG_FLAG_HAS_SUN) != 0u && any(fog.directional_inscattering.rgb > 0.0))
	{
		float dir_start = max(fog.sun_dir_and_dir_start.w, start_dist);
		if (ray_length > dir_start)
		{
			float dir_len = ray_length - dir_start;
			float dy0 = cam_pos.y + ray_dir.y * dir_start;
			float dir_tau = fog_layer_optical_depth(fog.layer0.x, fog.layer0.y, fog.layer0.z, dy0, y1, dir_len);
			dir_tau += fog_layer_optical_depth(fog.layer1.x, fog.layer1.y, fog.layer1.z, dy0, y1, dir_len);
			float dir_t = exp(-max(dir_tau, 0.0));
			float cos_sun = saturate(dot(ray_dir, fog.sun_dir_and_dir_start.xyz));
			float lobe = pow(cos_sun, max(fog.directional_inscattering.a, 1.0));
			inscatter += fog.directional_inscattering.rgb * (lobe * (1.0 - dir_t));
		}
	}

	return float4(max(inscatter, 0.0), saturate(transmittance));
}

// Aerial perspective sampling matching sky_atmosphere_common.slang without needing SkyAtmosphereParams UBO.
public float4 fog_sample_aerial_perspective(float2 viewport_uv, float view_dist_km, FogUniforms fog, Texture3D<float4> ap_volume, SamplerState linear_clamp)
{
	float start_depth_km = fog.heightmap_params.z;
	float t_depth = max(0.0, view_dist_km - start_depth_km);
	if (t_depth <= 0.0 || fog.heightmap_params.w <= 0.0)
	{
		return float4(0.0, 0.0, 0.0, 1.0);
	}

	float depth_res = fog.ap_depth_params.x;
	float depth_res_inv = fog.ap_depth_params.y;
	float slice_len_inv = fog.ap_depth_params.w;

	float linear_slice = t_depth * slice_len_inv;
	float linear_w = linear_slice * depth_res_inv;
	float non_lin_w = sqrt(saturate(linear_w));
	float non_lin_slice = non_lin_w * depth_res;

	const float half_slice_depth = 0.7071067811865475;
	float weight = 1.0;
	if (non_lin_slice < half_slice_depth)
	{
		weight = saturate(non_lin_slice * non_lin_slice * 2.0);
	}
	weight *= saturate(t_depth * 10000.0);

	float4 ap = ap_volume.SampleLevel(linear_clamp, float3(saturate(viewport_uv), non_lin_w), 0.0);
	ap.rgb *= weight;
	ap.a = 1.0 - weight * (1.0 - ap.a);
	return ap;
}

// Samples the integrated froxel volume at (viewport_uv, linear_depth).
public FogResult sample_volumetric_fog(
	float2 viewport_uv,
	float linear_depth,
	FogUniforms fog,
	Texture3D<float4> inscatter_3d,
	Texture3D<float4> transmittance_3d,
	SamplerState linear_clamp)
{
	float slice_norm = fog_depth_to_slice(linear_depth, fog.froxel_depth_params);
	float3 uvw = float3(saturate(viewport_uv), saturate(slice_norm));

	float4 insc = inscatter_3d.SampleLevel(linear_clamp, uvw, 0.0);
	float3 T;
	if ((fog.grid_size_flags.w & FOG_FLAG_COLORED_TRANSMITTANCE) != 0u)
	{
		T = saturate(transmittance_3d.SampleLevel(linear_clamp, uvw, 0.0).rgb);
	}
	else
	{
		T = float3(saturate(insc.a));
	}

	// Smooth near fade across the first half-slice so depth <= z_near has zero fog.
	float half_slice = 0.5 * fog.inv_grid_size_dist_scale.z;
	float near_weight = half_slice > 0.0 ? saturate(slice_norm / half_slice) : 1.0;

	FogResult r;
	r.inscatter = max(insc.rgb, 0.0) * near_weight;
	r.transmittance = lerp(float3(1.0), T, near_weight);
	return r;
}

// Unified front-to-back fog evaluator (Volumetric Froxel + Distant Height Fog + Aerial Perspective)
// shared by fullscreen FogPass, TransparentPass, and ForwardPass.
public FogResult evaluate_fog_at_world_pos(
	float3 world_pos,
	float2 viewport_uv,
	bool is_sky,
	float3 sky_ray_dir,
	FrameData frame,
	FogUniforms fog,
	Texture3D<float4> inscatter_3d,
	Texture3D<float4> transmittance_3d,
	Texture3D<float4> ap_volume,
	SamplerState linear_clamp)
{
	uint flags = fog.grid_size_flags.w;
	if ((flags & FOG_FLAG_ENABLED) == 0u)
	{
		return fog_identity();
	}
	if (is_sky && (flags & FOG_FLAG_AFFECTS_SKY) == 0u)
	{
		return fog_identity();
	}

	float3 cam_pos = frame.camera_position.xyz;
	float3 ray_dir = sky_ray_dir;
	float ray_length = 10000.0;
	float linear_depth = fog.froxel_depth_params.y;
	if (!is_sky)
	{
		float3 delta = world_pos - cam_pos;
		ray_length = length(delta);
		ray_dir = ray_length > 1e-6 ? (delta / ray_length) : -frame.camera_forward.xyz;
		linear_depth = dot(cam_pos - world_pos, frame.camera_forward.xyz);
	}

	FogResult total = fog_identity();
	float exclude_distance = 0.0;

	if ((flags & FOG_FLAG_VOLUMETRIC_ENABLED) != 0u)
	{
		float vol_end_depth = fog_slice_to_depth(1.0 - 0.5 * fog.inv_grid_size_dist_scale.z, fog.froxel_depth_params);
		float sample_depth = is_sky ? vol_end_depth : min(max(linear_depth, 0.0), vol_end_depth);
		total = sample_volumetric_fog(viewport_uv, sample_depth, fog, inscatter_3d, transmittance_3d, linear_clamp);

		// Convert froxel plane Z to ray length along view direction (UE 5.8.4 HeightFogCommon.ush).
		float cos_angle = dot(ray_dir, -frame.camera_forward.xyz);
		exclude_distance = cos_angle > 1e-4 ? (vol_end_depth / cos_angle) : vol_end_depth;
	}

	// Analytical dual-layer height fog covers [max(start_distance, exclude_distance), ray_length].
	float4 hf = evaluate_height_fog(cam_pos, ray_dir, ray_length, exclude_distance, fog);
	total.inscatter += total.transmittance * hf.rgb;
	total.transmittance *= hf.a;

	// Fold Aerial Perspective on finite geometry when SkyAtmosphere is active.
	if (!is_sky && (flags & FOG_FLAG_AP_ENABLED) != 0u)
	{
		float4 ap = fog_sample_aerial_perspective(viewport_uv, ray_length * 0.001, fog, ap_volume, linear_clamp);
		total.inscatter += total.transmittance * ap.rgb;
		total.transmittance *= ap.a;
	}

	total.inscatter = clamp(sanitize_finite(total.inscatter), 0.0, 65504.0);
	total.transmittance = saturate(sanitize_finite(total.transmittance));
	return total;
}
