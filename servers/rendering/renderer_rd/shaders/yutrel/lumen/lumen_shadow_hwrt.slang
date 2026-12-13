import lumen_lighting_surface;
import rt_scene;
[[vk::binding(8)]] StructuredBuffer<uint> trace_count;
[[vk::binding(9)]] StructuredBuffer<uint> traces;
[[vk::binding(10)]] StructuredBuffer<uint2> compact_tiles;
[[vk::binding(11)]] RWStructuredBuffer<uint> shadow_masks;
struct Params { float max_trace_distance; };
[[vk::push_constant]] ConstantBuffer<Params> params;

// Adjacent trace records update independent bytes in the same word.
float read_factor(uint tile, uint2 coord)
{
	uint i = coord.x + 8 * coord.y;
	uint word;
	InterlockedOr(shadow_masks[16 * tile + i / 4], 0u, word);
	return float((word >> (8 * (i % 4))) & 127) / 127.0;
}

void complete_ray(uint tile, uint2 coord, float factor)
{
	uint i = coord.x + 8 * coord.y;
	uint word = 16 * tile + i / 4, shift = 8 * (i % 4);
	InterlockedAnd(shadow_masks[word], ~(255u << shift));
	InterlockedOr(shadow_masks[word], (128u | uint(saturate(factor) * 127.0)) << shift);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void LumenSceneDirectLightingHardwareRayTracingCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	uint i = linear_group(group) * 64 + lane;
	if (i >= trace_count[0])
		return;
	uint trace = traces[i];
	uint index = trace & 0xffffff;
	uint2 coord = uint2(trace >> 24, trace >> 27) & 7;
	uint2 tile = compact_tiles[index];
	LumenPackedLight light = lights[tile.x];
	uint2 pixel;
	SurfaceCacheData surface = load_surface(tile.y, coord, pixel);
	float3 L = light.light.direction;
	float dist = params.max_trace_distance;
	bool rect = (light.light.flags & IS_RECT) != 0;
	if (rect)
	{
		float2 xi = (float2(rand3d_pcg16(uint3(pixel, scene.update_frame_index + tile.x)).xy) + 0.5) / 65536.0;
		FSphericalRectSample ray = sample_spherical_rect(xi, build_spherical_rect(build_rect(light.light, surface.world_position)));
		L = ray.Direction;
		dist = ray.Distance;
	}
	else if (light.light_type != 0)
	{
		float3 to_light = light.light.position - surface.world_position;
		dist = length(to_light);
		L = dist > 1e-5 ? to_light / dist : surface.world_normal;
	}
	float ndl = dot(L, surface.world_normal);
	float bias = (surface.two_sided_foliage && ndl < 0.0)
			? (0.04 + 0.04 * saturate(1.0 + ndl))
			: (0.01 + 0.02 * saturate(1.0 - ndl));
	float t_max = light.light_type != 0 ? min(params.max_trace_distance, max(dist - bias - 0.01, 0.0)) : params.max_trace_distance;
	bool valid_ray = !rect || surface.two_sided_foliage || ndl > 0.0;
	bool occluded = valid_ray && t_max > 0.0 && trace_card_shadow_ray(surface.world_position + L * bias, L, 0.0, t_max);
	// Share the traced occlusion across the quad. Each receiver keeps its own
	// attenuation mask and applies the same Godot shadow opacity.
	float visibility = occluded ? 1.0 - light.light.shadow_opacity : 1.0;
	complete_ray(index, coord, read_factor(index, coord) * visibility);
	if ((trace >> 30) != 0)
	{
		uint2 base = coord & ~1u;
		uint subquad = (coord.x & 1) + 2 * (coord.y & 1);
		float neighbors[3];
		uint neighbor = 0;
		for (uint j = 0; j < 4; ++j)
		{
			if (j != subquad)
				neighbors[neighbor++] = read_factor(index, base + uint2(j % 2, j / 2));
		}
		neighbor = 0;
		for (uint j = 0; j < 4; ++j)
		{
			if (j != subquad)
				complete_ray(index, base + uint2(j % 2, j / 2), neighbors[neighbor++] * visibility);
		}
	}
}
