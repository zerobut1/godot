#include "lumen_screen_probe_common.slang"

[[vk::binding(13)]] Texture2D<float4> trace_radiance;
[[vk::binding(14)]] Texture2D<uint> trace_hit;
[[vk::binding(15)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> out_radiance;
[[vk::binding(16)]] [[vk::image_format(FRAMES_FORMAT)]] RWTexture2D<float> out_hit_distance;
[[vk::binding(17)]] [[vk::image_format(FRAMES_FORMAT)]] RWTexture2D<float> out_trace_moving;

groupshared uint shared_acc[16 * 16][6];

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeCompositeTracesWithScatterCS(uint3 group : SV_GroupID, uint2 lane : SV_GroupThreadID)
{
	uint2 atlas = group.xy;
	if (!active_probe(atlas))
		return;
	uint res = sp.gather_oct_res;
	if (get_screen_probe_depth(atlas, probe_depth) <= 0.0)
	{
		for (uint y = lane.y; y < res; y += 8)
		{
			for (uint x = lane.x; x < res; x += 8)
			{
				uint2 p = atlas * res + uint2(x, y);
				out_radiance[p] = 0;
				out_hit_distance[p] = encode_probe_hit_distance_for_filtering(SPG_PROBE_MAX_HIT_DISTANCE_M);
				out_trace_moving[p] = 0;
			}
		}
		return;
	}
	for (uint y = lane.y; y < res; y += 8)
	{
		for (uint x = lane.x; x < res; x += 8)
		{
			uint index = y * res + x;
			[unroll] for (uint c = 0; c < 5; ++c)
				shared_acc[index][c] = 0;
			shared_acc[index][5] = asuint(SPG_PROBE_MAX_HIT_DISTANCE_M);
		}
	}
	GroupMemoryBarrierWithGroupSync();

	// Largest float below 2^32. Even if every ray lands in one texel, the
	// quantized contributions still fit in the shared integer accumulator.
	float max_value_per_thread = float(0xFFFFFF00u) / float(sp.tracing_oct_res * sp.tracing_oct_res);
	uint2 tile = screen_tile(probe_pixel(probe_index(atlas)));
	float2 center = get_probe_texel_center(tile);
	float2 random_offset = float2(rand3d_pcg16(uint3(tile, sp.ray_dir_frame_index + 32u)).xy) / 65536.0;
	for (uint y = lane.y; y < sp.tracing_oct_res; y += 8)
	{
		for (uint x = lane.x; x < sp.tracing_oct_res; x += 8)
		{
			int3 p = int3(atlas * sp.tracing_oct_res + uint2(x, y), 0);
			uint2 ray_texel;
			uint level;
			unpack_ray_info(ray_infos.Load(p), ray_texel, level);
			uint mip_size = (2u * sp.tracing_oct_res) >> level;
			float scale = float(res) / float(mip_size);
			float sample_weight = scale * scale;
			float3 lighting = max(sanitize_finite(trace_radiance.Load(p).rgb * sample_weight), 0.0);
			float peak = max(lighting.r, max(lighting.g, lighting.b));
			if (peak > SPG_MAX_RAY_INTENSITY)
				lighting *= SPG_MAX_RAY_INTENSITY / peak;

			float2 coord = (float2(ray_texel) + center) * scale - 0.5;
			int2 q = int2(floor(coord)) + select(frac(coord) < random_offset, int2(0), int2(1));
			uint2 wrapped = octahedral_map_wrap_border(uint2(q + 1), res + 2u, 1u);
			uint index = wrapped.y * res + wrapped.x;
			uint3 rgb = uint3(min(lighting * (max_value_per_thread / SPG_MAX_RAY_INTENSITY), max_value_per_thread));
			InterlockedAdd(shared_acc[index][0], rgb.r);
			InterlockedAdd(shared_acc[index][1], rgb.g);
			InterlockedAdd(shared_acc[index][2], rgb.b);
			InterlockedOr(shared_acc[index][3], 1u);
			ProbeRayDistance hit = decode_probe_ray_distance(trace_hit.Load(p));
			InterlockedAdd(shared_acc[index][4], uint((hit.moving ? sample_weight : 0.0) * max_value_per_thread));
			InterlockedMin(shared_acc[index][5], asuint(clamp(hit.distance, 0.0, SPG_PROBE_MAX_HIT_DISTANCE_M)));
		}
	}
	GroupMemoryBarrierWithGroupSync();

	for (uint y = lane.y; y < res; y += 8)
	{
		for (uint x = lane.x; x < res; x += 8)
		{
			uint index = y * res + x;
			uint2 p = atlas * res + uint2(x, y);
			float3 lighting = float3(shared_acc[index][0], shared_acc[index][1], shared_acc[index][2]) * (SPG_MAX_RAY_INTENSITY / max_value_per_thread);
			float distance = shared_acc[index][3] == 0 ? -1.0 : asfloat(shared_acc[index][5]);
			out_radiance[p] = float4(quantize_for_float_render_target(lighting, uint3(p, sp.frame_index_mod8), sp.quantization_error), 0);
			out_hit_distance[p] = encode_probe_hit_distance_for_filtering(distance);
			out_trace_moving[p] = saturate(float(shared_acc[index][4]) / max_value_per_thread);
		}
	}
}
