// UE 5.8.4 LumenRadianceCacheInterpolation, MarkCommon and TracingCommon.
// Clipmap geometry is relative to the current camera, including last-frame corners.
__exported import lumen_common;

public static const uint INVALID_PROBE_INDEX = 0xffffffffu;
public static const uint USED_PROBE_INDEX = 0xfffffffeu;
public static const uint PROBE_READY_BIT = 1u << 24;
public static const uint PROBE_FRAME_INDEX_NEVER_TRACED = 0u;
public static const uint MAX_NUM_PROBES = RC_ATLAS_PROBES_X * RC_ATLAS_PROBES_Y;

public struct LumenRadianceCacheUniforms
{
	public float4 clipmap_corner_and_cell_size[RC_NUM_CLIPMAPS];
	public float4 last_frame_clipmap_corner_and_cell_size[RC_NUM_CLIPMAPS];
	public float4 probe_tmin;
	public float3 camera_position;
	public float reprojection_radius_scale;
	public float inv_clipmap_fade_size, downsample_distance_sq, supersample_distance_sq;
	public uint frame_number;
	public uint num_frames_to_keep, num_probes_to_trace_budget, max_probes_to_trace;
	public float max_trace_distance;
	public float spatial_filter_max_angle, sky_light_leaking;
	public uint frame_index_mod8, temp_atlas_modulo_mask;
	public float3 sky_params; // intensity, sin(rotation), cos(rotation)
	public uint temp_atlas_divide_shift;
	public float3 quantization_error;
	public float padding2;
};

public struct ProbeIndirection
{
	public uint probe_index, num_adaptive_probes;
	public bool ready;
};

public uint encode_probe_indirection(ProbeIndirection probe)
{
	return probe.probe_index == INVALID_PROBE_INDEX ? INVALID_PROBE_INDEX :
			(probe.probe_index & 0xffffu) | ((probe.num_adaptive_probes & 7u) << 16) | (probe.ready ? PROBE_READY_BIT : 0u);
}

// Internal RC update passes inspect allocated probes even before their first trace finishes.
public ProbeIndirection decode_probe_indirection_allocated(uint encoded)
{
	bool valid = encoded != INVALID_PROBE_INDEX && encoded != USED_PROBE_INDEX;
	ProbeIndirection probe = {
		valid ? (encoded & 0xffffu) : INVALID_PROBE_INDEX,
		valid ? ((encoded >> 16) & 7u) : 0u,
		valid && ((encoded & PROBE_READY_BIT) != 0u)
	};
	return probe;
}

// Consumers only see probes whose trace and border fixup have published valid radiance for this cell.
public ProbeIndirection decode_probe_indirection(uint encoded)
{
	ProbeIndirection probe = decode_probe_indirection_allocated(encoded);
	if (!probe.ready)
		probe.probe_index = INVALID_PROBE_INDEX;
	return probe;
}

public struct ProbeDepth
{
	public float hit_distance;
	public bool hit, frontface, two_sided;
};

public uint encode_probe_depth(ProbeDepth depth)
{
	uint encoded = f32tof16(clamp(depth.hit_distance * METERS_TO_UE, 0.0, 65503.0)) & 0x7ffeu;
	return depth.hit ? encoded | (depth.frontface ? 0x8000u : 0u) | uint(depth.two_sided) : 0xffffu;
}

public ProbeDepth decode_probe_depth(uint encoded)
{
	ProbeDepth depth = { (encoded != 0xffffu ? f16tof32(encoded & 0x7ffeu) : 65503.0) * UE_TO_METERS,
		encoded != 0xffffu, (encoded & 0x8000u) != 0, (encoded & 1u) != 0 };
	return depth;
}

public float2 ray_intersect_sphere(float3 origin, float3 dir, float4 sphere)
{
	float3 local = origin - sphere.xyz;
	float a = dot(dir, dir), b = 2 * dot(dir, local), c = dot(local, local) - sphere.w * sphere.w;
	float discriminant = b * b - 4 * a * c;
	return discriminant >= 0 ? (-b + float2(-1, 1) * sqrt(discriminant)) / (2 * a) : float2(-1);
}

public uint3 indirection_coord(int3 coord, uint clipmap)
{
	return uint3(coord.x + clipmap * RC_CLIPMAP_GRID_RES, coord.yz);
}

public bool in_clipmap(int3 coord)
{
	return all(coord >= 0) && all(coord < int(RC_CLIPMAP_GRID_RES));
}

public float3 probe_coord_float(LumenRadianceCacheUniforms rc, float3 translated_position, uint clipmap)
{
	float4 level = rc.clipmap_corner_and_cell_size[clipmap];
	return (translated_position - level.xyz) / level.w;
}

public float3 probe_center(LumenRadianceCacheUniforms rc, int3 coord, uint clipmap)
{
	float4 level = rc.clipmap_corner_and_cell_size[clipmap];
	return level.xyz + (float3(coord) + 0.5) * level.w;
}

public float clipmap_edge_fade(LumenRadianceCacheUniforms rc, float3 coord)
{
	float3 fade = saturate(min(coord - 0.5, RC_CLIPMAP_GRID_RES - 0.5 - coord) * rc.inv_clipmap_fade_size);
	return min(fade.x, min(fade.y, fade.z));
}

public uint get_radiance_probe_clipmap(LumenRadianceCacheUniforms rc, float3 world_pos, float dither)
{
	for (uint clipmap = 0; clipmap < RC_NUM_CLIPMAPS; ++clipmap)
	{
		if (clipmap_edge_fade(rc, probe_coord_float(rc, world_pos - rc.camera_position, clipmap)) > dither)
			return clipmap;
	}
	return RC_NUM_CLIPMAPS;
}

public void mark_probe_indirection_coord(RWTexture3D<uint> mark_indirection, int3 coord, uint clipmap)
{
	if (in_clipmap(coord) && clipmap < RC_NUM_CLIPMAPS)
	{
		// Match UE5 LumenRadianceCacheMarkCommon.ush: every writer stores the same constant.
		mark_indirection[indirection_coord(coord, clipmap)] = USED_PROBE_INDEX;
	}
}

public void mark_corner_used_in_indirection(RWTexture3D<uint> mark_indirection, int3 corner, uint clipmap)
{
	if (clipmap >= RC_NUM_CLIPMAPS)
		return;
	[unroll] for (uint i = 0; i < 8; ++i)
		mark_probe_indirection_coord(mark_indirection, corner + int3(i & 1, (i >> 1) & 1, i >> 2), clipmap);
}

public void mark_position_used_in_indirection(LumenRadianceCacheUniforms rc, RWTexture3D<uint> mark_indirection, float3 world_pos, uint clipmap)
{
	if (clipmap >= RC_NUM_CLIPMAPS)
		return;
	int3 corner = int3(floor(probe_coord_float(rc, world_pos - rc.camera_position, clipmap) - 0.5));
	mark_corner_used_in_indirection(mark_indirection, corner, clipmap);
}

public struct RadianceCacheCoverage
{
	public uint clipmap;
	public float min_trace_distance_before_interpolation;
	public bool valid;
};

public RadianceCacheCoverage get_radiance_cache_coverage(LumenRadianceCacheUniforms rc, float3 world_pos, float dither)
{
	uint clipmap = get_radiance_probe_clipmap(rc, world_pos, dither);
	RadianceCacheCoverage coverage = { clipmap, 100000.0, clipmap < RC_NUM_CLIPMAPS };
	if (coverage.valid)
		coverage.min_trace_distance_before_interpolation = rc.probe_tmin[clipmap] + rc.clipmap_corner_and_cell_size[clipmap].w * sqrt(3.0);
	return coverage;
}

public bool radiance_cache_corners_valid(LumenRadianceCacheUniforms rc, Texture3D<uint> indirection, float3 world_pos, uint clipmap)
{
	bool valid = true;
	int3 corner = int3(floor(probe_coord_float(rc, world_pos - rc.camera_position, clipmap) - 0.5));
	[unroll] for (int z = 0; z < 2; ++z)
	{
		[unroll] for (int y = 0; y < 2; ++y)
		{
			[unroll] for (int x = 0; x < 2; ++x)
			{
				int3 probe = corner + int3(x, y, z);
				if (!in_clipmap(probe) || decode_probe_indirection(indirection.Load(int4(indirection_coord(probe, clipmap), 0))).probe_index == INVALID_PROBE_INDEX)
					valid = false;
			}
		}
	}
	return valid;
}

// Match UE 5.8.4 GetRadianceCacheCoverageWithUncertainCoverage (LumenRadianceCacheCommon.ush:11-51):
// verify all 8 trilinear probe corners are allocated before shortening reflection traces.
public RadianceCacheCoverage get_radiance_cache_coverage_with_indirection(LumenRadianceCacheUniforms rc,
		Texture3D<uint> indirection, float3 world_pos, float dither)
{
	RadianceCacheCoverage coverage = get_radiance_cache_coverage(rc, world_pos, dither);
	if (coverage.valid)
		coverage.valid = radiance_cache_corners_valid(rc, indirection, world_pos, coverage.clipmap);
	return coverage;
}

public uint2 probe_atlas_coord(uint index) { return uint2(index & 127, index >> 7); }
public uint2 temp_probe_coord(LumenRadianceCacheUniforms rc, uint index) { return uint2(index & rc.temp_atlas_modulo_mask, index >> rc.temp_atlas_divide_shift); }

public uint2 depth_texel(float2 uv)
{
	return uint2(clamp(uv * RC_PROBE_RESOLUTION, 0.0, float(RC_PROBE_RESOLUTION - 1)));
}

public struct RadianceCacheSample
{
	public float3 radiance;
	public float sky_visibility, trace_hit_distance;
	public bool backface;
};

public struct RadianceCacheTextures
{
	public Texture2D<float3> final_radiance_atlas;
	[[vk::image_format("r16ui")]] public Texture2D<uint> depth_probe_atlas;
	public SamplerState linear_clamp;
};

public RadianceCacheSample sample_radiance_cache_probe(uint probe_index, float3 world_dir, RadianceCacheTextures textures)
{
	RadianceCacheSample result = {};
	if (probe_index != INVALID_PROBE_INDEX)
	{
		float2 uv = inverse_equi_area_spherical_mapping(world_dir);
		uint2 base = probe_atlas_coord(probe_index);
		float2 final_uv = (base * RC_FINAL_PROBE_RESOLUTION + uv * RC_PROBE_RESOLUTION + RC_FINAL_PROBE_BORDER)
				/ float(RC_FINAL_PROBE_RESOLUTION * RC_ATLAS_PROBES_X);
		result.radiance = textures.final_radiance_atlas.SampleLevel(textures.linear_clamp, final_uv, 0) * INV_SURFACE_CACHE_EXPOSURE;
		ProbeDepth depth = decode_probe_depth(textures.depth_probe_atlas.Load(int3(base * RC_PROBE_RESOLUTION + depth_texel(uv), 0)));
		result.trace_hit_distance = depth.hit_distance;
		result.backface = !depth.frontface && !depth.two_sided;
	}
	return result;
}

public struct RadianceCacheInterpolation
{
	public Texture3D<uint> indirection;
	public StructuredBuffer<float4> world_offset;
	public RadianceCacheTextures textures;
};

public RadianceCacheSample sample_radiance_cache_probe_with_parallax(LumenRadianceCacheUniforms rc, int3 coord, uint clipmap, float3 world_pos,
		float3 world_dir, RadianceCacheInterpolation cache)
{
	uint index = decode_probe_indirection(cache.indirection.Load(int4(indirection_coord(coord, clipmap), 0))).probe_index;
	if (index == INVALID_PROBE_INDEX)
		return sample_radiance_cache_probe(index, world_dir, cache.textures);

	float3 center = probe_center(rc, coord, clipmap) + cache.world_offset[index].xyz;
	float3 origin = world_pos - rc.camera_position;
	float radius = rc.reprojection_radius_scale * (rc.probe_tmin[clipmap] == 0 ? 10.0 : rc.probe_tmin[clipmap]);
	float t = ray_intersect_sphere(origin, world_dir, float4(center, radius)).y;
	float3 direction = world_dir;
	float correction = 1.0;
	if (t > 0)
	{
		direction = origin + world_dir * t - center;
		correction = t * t / max(radius * dot(direction, world_dir), 1e-5);
	}
	RadianceCacheSample result = sample_radiance_cache_probe(index, direction, cache.textures);
	result.radiance *= correction;
	return result;
}

public RadianceCacheSample lerp_probe_samples(RadianceCacheSample a, RadianceCacheSample b, float alpha)
{
	RadianceCacheSample result = {};
	result.radiance = lerp(a.radiance, b.radiance, alpha);
	result.sky_visibility = lerp(a.sky_visibility, b.sky_visibility, alpha);
	result.trace_hit_distance = lerp(a.trace_hit_distance, b.trace_hit_distance, alpha);
	return result;
}

public RadianceCacheSample sample_radiance_cache_interpolated(LumenRadianceCacheUniforms rc, RadianceCacheCoverage coverage, float3 world_pos,
		float3 world_dir, RadianceCacheInterpolation cache)
{
	if (!coverage.valid)
		return (RadianceCacheSample)0;
	float3 coord = probe_coord_float(rc, world_pos - rc.camera_position, coverage.clipmap) - 0.5;
	int3 corner = int3(floor(coord));
	float3 alpha = frac(coord);
	RadianceCacheSample along_x[2];
	[unroll] for (int x = 0; x < 2; ++x)
	{
		RadianceCacheSample along_y[2];
		[unroll] for (int y = 0; y < 2; ++y)
		{
			int3 bottom = corner + int3(x, y, 0);
			along_y[y] = lerp_probe_samples(
					sample_radiance_cache_probe_with_parallax(rc, bottom, coverage.clipmap, world_pos, world_dir, cache),
					sample_radiance_cache_probe_with_parallax(rc, bottom + int3(0, 0, 1), coverage.clipmap, world_pos, world_dir, cache), alpha.z);
		}
		along_x[x] = lerp_probe_samples(along_y[0], along_y[1], alpha.y);
	}
	return lerp_probe_samples(along_x[0], along_x[1], alpha.x);
}

public struct LumenRadianceCacheRead
{
	public ConstantBuffer<LumenRadianceCacheUniforms> rc;
	public Texture3D<uint> indirection;
	public StructuredBuffer<float4> offsets;
	public Texture2D<float3> radiance;
	[[vk::image_format("r16ui")]] public Texture2D<uint> depth;
	public SamplerState linear_clamp;

	public RadianceCacheCoverage coverage(float3 world_pos, float dither)
	{
		return get_radiance_cache_coverage(rc, world_pos, dither);
	}

	public RadianceCacheCoverage coverage_checked(float3 world_pos, float dither)
	{
		return get_radiance_cache_coverage_with_indirection(rc, indirection, world_pos, dither);
	}

	public RadianceCacheSample sample_probe(uint probe_index, float3 world_dir)
	{
		RadianceCacheTextures textures = { radiance, depth, linear_clamp };
		return sample_radiance_cache_probe(probe_index, world_dir, textures);
	}

	public RadianceCacheSample sample_interpolated(RadianceCacheCoverage cov, float3 world_pos, float3 world_dir)
	{
		RadianceCacheTextures textures = { radiance, depth, linear_clamp };
		RadianceCacheInterpolation cache = { indirection, offsets, textures };
		return sample_radiance_cache_interpolated(rc, cov, world_pos, world_dir, cache);
	}
};

// Forward translucency needs radiance and parallax only. Fine probes come from
// opaque depth, while the volume marks the biased clipmap throughout visible space.
public float3 sample_radiance_cache_for_translucency(LumenRadianceCacheUniforms rc, float3 world, float3 dir, float dither, uint clipmap_bias,
		Texture3D<uint> indirection, StructuredBuffer<float4> offsets, Texture2D<float3> radiance, SamplerState linear_clamp, out bool valid)
{
	valid = false;
	uint finest = get_radiance_probe_clipmap(rc, world, dither);
	if (finest >= RC_NUM_CLIPMAPS)
		return 0;
	for (uint level = 0; level < 2; ++level)
	{
		uint clipmap = level == 0 ? finest : min(finest + clipmap_bias, RC_NUM_CLIPMAPS - 1);
		float3 origin = world - rc.camera_position;
		float radius = rc.reprojection_radius_scale * (rc.probe_tmin[clipmap] == 0 ? 10.0 : rc.probe_tmin[clipmap]);
		float3 coord = probe_coord_float(rc, origin, clipmap) - 0.5;
		int3 corner = int3(floor(coord));
		float3 alpha = frac(coord);
		float3 sum = 0;
		float weight_sum = 0;
		bool complete = true;
		for (uint i = 0; i < 8; ++i)
		{
			int3 bit = int3(i & 1, (i >> 1) & 1, i >> 2);
			int3 probe = corner + bit;
			uint index = in_clipmap(probe) ? decode_probe_indirection(indirection.Load(int4(indirection_coord(probe, clipmap), 0))).probe_index : INVALID_PROBE_INDEX;
			if (index == INVALID_PROBE_INDEX)
			{
				complete = false;
				if (level == 0)
					break;
				continue;
			}
			float3 weights = lerp(1.0 - alpha, alpha, float3(bit));
			float weight = weights.x * weights.y * weights.z;
			float3 center = probe_center(rc, probe, clipmap) + offsets[index].xyz;
			float t = ray_intersect_sphere(origin, dir, float4(center, radius)).y;
			float3 corrected_dir = t > 0 ? origin + dir * t - center : dir;
			float correction = t > 0 ? t * t / max(radius * dot(corrected_dir, dir), 1e-5) : 1.0;
			float2 oct_uv = inverse_equi_area_spherical_mapping(corrected_dir);
			float2 uv = (probe_atlas_coord(index) * RC_FINAL_PROBE_RESOLUTION + oct_uv * RC_PROBE_RESOLUTION + RC_FINAL_PROBE_BORDER)
					/ float(RC_FINAL_PROBE_RESOLUTION * RC_ATLAS_PROBES_X);
			sum += weight * correction * radiance.SampleLevel(linear_clamp, uv, 0);
			weight_sum += weight;
		}
		if ((complete || level == 1) && weight_sum > 1e-4)
		{
			valid = true;
			return (sum / weight_sum) * INV_SURFACE_CACHE_EXPOSURE;
		}
	}
	return 0;
}
