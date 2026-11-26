// UE 5.8.4 LumenRadianceCacheInterpolation, MarkCommon and TracingCommon.
// Clipmap geometry is relative to the current camera, including last-frame corners.
#ifndef LUMEN_RADIANCE_CACHE_COMMON_SLANG
#define LUMEN_RADIANCE_CACHE_COMMON_SLANG
import lumen_common;

static const uint INVALID_PROBE_INDEX = 0xffffffffu;
static const uint USED_PROBE_INDEX = 0xfffffffeu;
static const uint PROBE_FRAME_INDEX_NEVER_TRACED = 0u;
static const uint MAX_NUM_PROBES = RC_ATLAS_PROBES_X * RC_ATLAS_PROBES_Y;

struct LumenRadianceCacheUniforms
{
	float4 clipmap_corner_and_cell_size[RC_NUM_CLIPMAPS];
	float4 last_frame_clipmap_corner_and_cell_size[RC_NUM_CLIPMAPS];
	float4 probe_tmin;
	float3 camera_position;
	float reprojection_radius_scale;
	float inv_clipmap_fade_size, downsample_distance_sq, supersample_distance_sq;
	uint frame_number;
	uint num_frames_to_keep, num_probes_to_trace_budget, max_probes_to_trace;
	float max_trace_distance;
	float spatial_filter_max_angle, sky_light_leaking;
	uint frame_index_mod8, padding0;
	float3 sky_params; // intensity, sin(rotation), cos(rotation)
	float padding1;
	float3 quantization_error;
	float padding2;
};

#ifndef LUMEN_RC_UNIFORM_BINDING
#define LUMEN_RC_UNIFORM_BINDING 0
#endif
[[vk::binding(LUMEN_RC_UNIFORM_BINDING)]] ConstantBuffer<LumenRadianceCacheUniforms> rc;

struct ProbeIndirection
{
	uint probe_index, num_adaptive_probes;
};

uint encode_probe_indirection(ProbeIndirection probe)
{
	return probe.probe_index == INVALID_PROBE_INDEX ? INVALID_PROBE_INDEX :
			(probe.probe_index & 0xffffu) | (probe.num_adaptive_probes << 16);
}

ProbeIndirection decode_probe_indirection(uint encoded)
{
	ProbeIndirection probe = { encoded == INVALID_PROBE_INDEX ? INVALID_PROBE_INDEX : (encoded & 0xffffu), (encoded >> 16) & 7 };
	return probe;
}

struct ProbeDepth
{
	float hit_distance;
	bool hit, frontface, two_sided;
};

uint encode_probe_depth(ProbeDepth depth)
{
	uint encoded = f32tof16(clamp(depth.hit_distance, 0.0, 65503.0)) & 0x7ffeu;
	return depth.hit ? encoded | (depth.frontface ? 0x8000u : 0u) | uint(depth.two_sided) : 0xffffu;
}

ProbeDepth decode_probe_depth(uint encoded)
{
	ProbeDepth depth = { encoded != 0xffffu ? f16tof32(encoded & 0x7ffeu) : 65503.0,
		encoded != 0xffffu, (encoded & 0x8000u) != 0, (encoded & 1u) != 0 };
	return depth;
}

uint2 octahedral_map_wrap_border(uint2 coord, uint res, uint border)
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

float2 ray_intersect_sphere(float3 origin, float3 dir, float4 sphere)
{
	float3 local = origin - sphere.xyz;
	float a = dot(dir, dir), b = 2 * dot(dir, local), c = dot(local, local) - sphere.w * sphere.w;
	float discriminant = b * b - 4 * a * c;
	return discriminant >= 0 ? (-b + float2(-1, 1) * sqrt(discriminant)) / (2 * a) : float2(-1);
}

uint3 indirection_coord(int3 coord, uint clipmap)
{
	return uint3(coord.x + clipmap * RC_CLIPMAP_GRID_RES, coord.yz);
}

bool in_clipmap(int3 coord)
{
	return all(coord >= 0) && all(coord < int(RC_CLIPMAP_GRID_RES));
}

float3 probe_coord_float(float3 translated_position, uint clipmap)
{
	float4 level = rc.clipmap_corner_and_cell_size[clipmap];
	return (translated_position - level.xyz) / level.w;
}

float3 probe_center(int3 coord, uint clipmap)
{
	float4 level = rc.clipmap_corner_and_cell_size[clipmap];
	return level.xyz + (float3(coord) + 0.5) * level.w;
}

float clipmap_edge_fade(float3 coord)
{
	float3 fade = saturate(min(coord - 0.5, RC_CLIPMAP_GRID_RES - 0.5 - coord) * rc.inv_clipmap_fade_size);
	return min(fade.x, min(fade.y, fade.z));
}

uint get_radiance_probe_clipmap(float3 world_pos, float dither)
{
	for (uint clipmap = 0; clipmap < RC_NUM_CLIPMAPS; ++clipmap)
	{
		if (clipmap_edge_fade(probe_coord_float(world_pos - rc.camera_position, clipmap)) > dither)
			return clipmap;
	}
	return RC_NUM_CLIPMAPS;
}

#ifdef LUMEN_RC_MARK_BINDING
[[vk::binding(LUMEN_RC_MARK_BINDING)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> mark_indirection;

void mark_probe_indirection_coord(int3 coord, uint clipmap)
{
	if (in_clipmap(coord) && clipmap < RC_NUM_CLIPMAPS)
		mark_indirection[indirection_coord(coord, clipmap)] = USED_PROBE_INDEX;
}

void mark_position_used_in_indirection(float3 world_pos, uint clipmap)
{
	if (clipmap >= RC_NUM_CLIPMAPS)
		return;
	int3 corner = int3(floor(probe_coord_float(world_pos - rc.camera_position, clipmap) - 0.5));
	[unroll] for (uint i = 0; i < 8; ++i)
		mark_probe_indirection_coord(corner + int3(i & 1, (i >> 1) & 1, i >> 2), clipmap);
}
#endif

struct RadianceCacheCoverage
{
	uint clipmap;
	float min_trace_distance_before_interpolation;
	bool valid;
};

RadianceCacheCoverage get_radiance_cache_coverage(float3 world_pos, float dither)
{
	uint clipmap = get_radiance_probe_clipmap(world_pos, dither);
	RadianceCacheCoverage coverage = { clipmap, 100000.0, clipmap < RC_NUM_CLIPMAPS };
	if (coverage.valid)
		coverage.min_trace_distance_before_interpolation = rc.probe_tmin[clipmap] + rc.clipmap_corner_and_cell_size[clipmap].w * sqrt(3.0);
	return coverage;
}

uint2 probe_atlas_coord(uint index) { return uint2(index & 127, index >> 7); }
uint2 temp_probe_coord(uint index) { return uint2(index & 31, index >> 5); }

uint2 depth_texel(float2 uv)
{
	return uint2(clamp(uv * RC_PROBE_RESOLUTION, 0.0, float(RC_PROBE_RESOLUTION - 1)));
}

struct RadianceCacheSample
{
	float3 radiance;
	float sky_visibility, trace_hit_distance;
	bool backface;
};

struct RadianceCacheTextures
{
	Texture2D<float3> final_radiance_atlas;
	[[vk::image_format("r16ui")]] Texture2D<uint> depth_probe_atlas;
	SamplerState linear_clamp;
};

RadianceCacheSample sample_radiance_cache_probe(uint probe_index, float3 world_dir, RadianceCacheTextures textures)
{
	RadianceCacheSample result = {};
	if (probe_index != INVALID_PROBE_INDEX)
	{
		float2 uv = inverse_equi_area_spherical_mapping(world_dir);
		uint2 base = probe_atlas_coord(probe_index);
		float2 final_uv = (base * RC_FINAL_PROBE_RESOLUTION + uv * RC_PROBE_RESOLUTION + RC_FINAL_PROBE_BORDER)
				/ float(RC_FINAL_PROBE_RESOLUTION * RC_ATLAS_PROBES_X);
		result.radiance = textures.final_radiance_atlas.SampleLevel(textures.linear_clamp, final_uv, 0);
		ProbeDepth depth = decode_probe_depth(textures.depth_probe_atlas.Load(int3(base * RC_PROBE_RESOLUTION + depth_texel(uv), 0)));
		// L6 stores physical hit distances in meters. Convert UE's MaxHalfFloat miss distance before interpolation.
		result.trace_hit_distance = depth.hit ? depth.hit_distance : 655.04;
		result.backface = !depth.frontface && !depth.two_sided;
	}
	return result;
}

struct RadianceCacheInterpolation
{
	Texture3D<uint> indirection;
	StructuredBuffer<float4> world_offset;
	RadianceCacheTextures textures;
};

RadianceCacheSample sample_radiance_cache_probe_with_parallax(int3 coord, uint clipmap, float3 world_pos,
		float3 world_dir, RadianceCacheInterpolation cache)
{
	uint index = decode_probe_indirection(cache.indirection.Load(int4(indirection_coord(coord, clipmap), 0))).probe_index;
	if (index == INVALID_PROBE_INDEX)
		return sample_radiance_cache_probe(index, world_dir, cache.textures);

	float3 center = probe_center(coord, clipmap) + cache.world_offset[index].xyz;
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

RadianceCacheSample lerp_probe_samples(RadianceCacheSample a, RadianceCacheSample b, float alpha)
{
	RadianceCacheSample result = {};
	result.radiance = lerp(a.radiance, b.radiance, alpha);
	result.sky_visibility = lerp(a.sky_visibility, b.sky_visibility, alpha);
	result.trace_hit_distance = lerp(a.trace_hit_distance, b.trace_hit_distance, alpha);
	return result;
}

RadianceCacheSample sample_radiance_cache_interpolated(RadianceCacheCoverage coverage, float3 world_pos,
		float3 world_dir, RadianceCacheInterpolation cache)
{
	if (!coverage.valid)
		return (RadianceCacheSample)0;
	float3 coord = probe_coord_float(world_pos - rc.camera_position, coverage.clipmap) - 0.5;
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
					sample_radiance_cache_probe_with_parallax(bottom, coverage.clipmap, world_pos, world_dir, cache),
					sample_radiance_cache_probe_with_parallax(bottom + int3(0, 0, 1), coverage.clipmap, world_pos, world_dir, cache), alpha.z);
		}
		along_x[x] = lerp_probe_samples(along_y[0], along_y[1], alpha.y);
	}
	return lerp_probe_samples(along_x[0], along_x[1], alpha.x);
}

#endif
