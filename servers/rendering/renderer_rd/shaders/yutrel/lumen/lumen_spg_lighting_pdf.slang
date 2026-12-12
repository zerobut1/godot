import lumen_spg_trace_common;

[[vk::binding(13)]] [[vk::image_format("r16f")]] RWTexture2D<float> lighting_pdf;
[[vk::binding(14)]] Texture2D<uint> history_depth;
[[vk::binding(15)]] Texture2D<float4> history_position;
[[vk::binding(16)]] Texture2D<float3> history_radiance;
[[vk::binding(0, 3)]] ParameterBlock<LumenRadianceCacheRead> rc_read;

[[vk::binding(17)]] RWStructuredBuffer<uint4> out_trace_data;
groupshared uint4 group_trace_data;

interface ISPGReductionScratch
{
	static void store(uint index, float value);
	static float load(uint index);
}

groupshared float reductions_4[2 * 16];
groupshared float reductions_8[2 * 64];
groupshared float reductions_16[2 * 256];

struct Reduction4 : ISPGReductionScratch
{
	static void store(uint index, float value) { reductions_4[index] = value; }
	static float load(uint index) { return reductions_4[index]; }
};

struct Reduction8 : ISPGReductionScratch
{
	static void store(uint index, float value) { reductions_8[index] = value; }
	static float load(uint index) { return reductions_8[index]; }
};

struct Reduction16 : ISPGReductionScratch
{
	static void store(uint index, float value) { reductions_16[index] = value; }
	static float load(uint index) { return reductions_16[index]; }
};

float3 lighting_from_history(uint2 atlas, uint2 texel, float depth, out float transparency)
{
	float3 lighting = 0;
	float weight = 0;
	if (sp.probe_history_valid != 0)
	{
		float2 uv = probe_screen_uv(probe_index(atlas));
		int2 pixel = int2(uv * sp.viewport_size) + int2(sp.viewport_origin);
		float2 history_uv = previous_uv(uv, velocity.Load(int3(pixel, 0)).xyz);
		if (all(history_uv >= 0) && all(history_uv <= 1))
		{
			uint history_temporal_index = (sp.frame_index_mod8 + 7u) & 7u;
			float2 history_coord = (history_uv * sp.viewport_size - get_screen_tile_jitter(history_temporal_index) - 0.5) / sp.downsample_factor;
			uint2 history_probe_texel_coord = texel * sp.gather_oct_res / sp.tracing_oct_res;
			float3 world = probe_position.Load(int3(atlas, 0)).xyz;
			float3 normal = get_screen_probe_normal(atlas);
			float plane_scale = decode_screen_probe_is_foliage(probe_speed.Load(int3(atlas, 0))) ? -2500.0 : -10000.0;
			[unroll] for (uint i = 0; i < 4; ++i)
			{
				uint2 neighbor = uint2(clamp(floor(history_coord) + float2(i & 1u, i >> 1), 0.0, float2(sp.view_size - 1u)));
				if (get_screen_probe_depth(neighbor, history_depth) > 0)
				{
					float relative = dot(history_position.Load(int3(neighbor, 0)).xyz - world, normal) / depth;
					if (exp2(plane_scale * relative * relative) > 0.1)
					{
						lighting += history_radiance.Load(int3(neighbor * sp.gather_oct_res + history_probe_texel_coord, 0));
						weight += 1.0;
					}
				}
			}
		}
	}
	transparency = 1.0 - saturate(weight * 0.25);
	return lighting * (frame.exposure / max(frame.prev_exposure, 1e-6)) / max(weight, 1.0);
}

void compute_lighting_pdf<let N : int, S : ISPGReductionScratch>(uint3 group, uint3 lane)
{
	uint2 atlas = group.xy;
	float depth = get_screen_probe_depth(atlas, probe_depth);
	if (!active_probe(atlas) || depth <= 0)
		return;
	const uint res = uint(N);
	uint index = lane.y * res + lane.x;

	// One workgroup per active probe, after update_after_mark has finalized indirection.
	if (index == 0)
	{
		uint2 packed = uint2(RC_NUM_CLIPMAPS, 0);
		if (sp.rc_enabled != 0)
		{
			float3 world = probe_position.Load(int3(atlas, 0)).xyz;
			RadianceCacheCoverage coverage = rc_read.coverage(world, 0);
			if (coverage.valid)
			{
				bool allocated = radiance_cache_corners_valid(rc_read.rc, rc_read.indirection, world, coverage.clipmap);
				packed = uint2(coverage.clipmap | (allocated ? PROBE_CORNERS_VALID : 0u), asuint(coverage.min_trace_distance_before_interpolation));
			}
		}
		uint probe = probe_index(atlas);
		uint2 tile = screen_tile(probe_pixel(probe));
		packed.x |= probe_speed.Load(int3(atlas, 0)) << 8u;
		uint4 data = uint4(packed, asuint(get_probe_texel_center(tile, blue_noise)));
		group_trace_data = data;
		out_trace_data[probe] = data;
	}

	float pdf = 0;
	{
		float transparency;
		float3 lighting = lighting_from_history(atlas, lane.xy, depth, transparency);
		GroupMemoryBarrierWithGroupSync();
		if (transparency > 0)
		{
			float3 world = probe_position.Load(int3(atlas, 0)).xyz;
			RadianceCacheCoverage coverage = unpack_probe_coverage(group_trace_data.xy, true);
			if (coverage.valid)
			{
				float3 direction = equi_area_spherical_mapping((lane.xy + asfloat(group_trace_data.zw)) / res);
				lighting += rc_read.sample_interpolated(coverage, world, direction).radiance * (frame.exposure * transparency);
			}
			else
				lighting = 1;
		}
		pdf = dot(lighting, float3(0.2126390059, 0.7151686788, 0.0721923154));
		S::store(index, pdf);
	}
	GroupMemoryBarrierWithGroupSync();
	uint offset = 0;
	for (uint count = res * res; count > 1; count /= 4)
	{
		if (index < count / 4)
		{
			uint src = offset + index * 4;
			S::store(offset + count + index, S::load(src) + S::load(src + 1) + S::load(src + 2) + S::load(src + 3));
		}
		offset += count;
		GroupMemoryBarrierWithGroupSync();
	}
	lighting_pdf[atlas * res + lane.xy] = pdf / max(S::load(offset), 0.0001);
}

[shader("compute")]
[numthreads(4, 4, 1)]
void ScreenProbeComputeLightingPDF4CS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	compute_lighting_pdf<4, Reduction4>(group, lane);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeComputeLightingPDF8CS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	compute_lighting_pdf<8, Reduction8>(group, lane);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void ScreenProbeComputeLightingPDF16CS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	compute_lighting_pdf<16, Reduction16>(group, lane);
}
