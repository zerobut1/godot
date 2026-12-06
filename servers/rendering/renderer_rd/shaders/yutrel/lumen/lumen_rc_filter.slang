import lumen_rc_update_common;
import lumen_lighting_common;
[[vk::binding(1)]] Texture3D<uint> indirection;
[[vk::binding(2)]] StructuredBuffer<float4> trace_data;
[[vk::binding(3)]] StructuredBuffer<float4> world_offset;
[[vk::binding(4)]] Texture2D<float3> radiance_probe_atlas;
[[vk::binding(5)]] [[vk::image_format("r16ui")]] Texture2D<uint> depth_probe_atlas;
[[vk::binding(6)]] RWTexture2D<float4> temp_radiance_atlas;
[[vk::binding(7)]] StructuredBuffer<uint> last_traced;
[[vk::binding(48)]] Texture2D<float4> blue_noise;

bool can_see_ray_origin(uint2 base, float3 delta)
{
	uint2 coord = depth_texel(inverse_equi_area_spherical_mapping(delta));
	float depth = decode_probe_depth(depth_probe_atlas.Load(int3(base + coord, 0))).hit_distance;
	return depth * depth >= dot(delta, delta);
}

float acos_fast(float cosine)
{
	float x = min(abs(cosine), 1.0);
	float angle = (-0.156583 * x + 1.57079632679) * sqrt(1.0 - x);
	return cosine >= 0 ? angle : 3.14159265359 - angle;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void FilterProbeRadianceWithGatherCS(uint3 id : SV_DispatchThreadID)
{
	uint trace_index = id.z;
	ProbeTrace probe = unpack_probe_trace(trace_data[trace_index]);
	uint2 base = probe_atlas_coord(probe.probe_index) * RC_PROBE_RESOLUTION;
	uint2 pixel = base + id.xy;
	float3 lighting = radiance_probe_atlas.Load(int3(pixel, 0));
	float hit_dist = decode_probe_depth(depth_probe_atlas.Load(int3(pixel, 0))).hit_distance;
	float weight_sum = 1.0;
	float3 direction = equi_area_spherical_mapping((id.xy + 0.5) / float(RC_PROBE_RESOLUTION));
	float3 offset = direction * (2.0 * rc.probe_tmin[probe.clipmap]);
	int3 coord = int3(floor(probe_coord_float(rc, probe.center, probe.clipmap)));
	float3 position = probe.center + world_offset[probe.probe_index].xyz;
	static const int3 offsets[6] = { int3(-1,0,0), int3(1,0,0), int3(0,-1,0), int3(0,1,0), int3(0,0,-1), int3(0,0,1) };
	for (uint i = 0; i < 6; ++i)
	{
		int3 neighbor = coord + offsets[i];
		if (!in_clipmap(neighbor))
			continue;
		uint index = decode_probe_indirection_allocated(indirection.Load(int4(indirection_coord(neighbor, probe.clipmap), 0))).probe_index;
		if (index == INVALID_PROBE_INDEX || last_traced[index] == PROBE_FRAME_INDEX_NEVER_TRACED)
			continue;
		uint2 neighbor_base = probe_atlas_coord(index) * RC_PROBE_RESOLUTION;
		ProbeDepth depth = decode_probe_depth(depth_probe_atlas.Load(int3(neighbor_base + id.xy, 0)));
		float3 neighbor_position = probe_center(rc, neighbor, probe.clipmap) + world_offset[index].xyz;
		if ((!depth.frontface && !depth.two_sided) || !can_see_ray_origin(base, neighbor_position + offset - position)
				|| !can_see_ray_origin(neighbor_base, position + offset - neighbor_position))
			continue;
		if (depth.hit)
			depth.hit_distance = min(depth.hit_distance, hit_dist);
		float3 to_hit = (neighbor_position + direction * depth.hit_distance) - position;
		float angle = acos_fast(dot(to_hit, direction) / max(length(to_hit), 1e-5));
		float weight = 1.0 - saturate(angle / rc.spatial_filter_max_angle);
		lighting += radiance_probe_atlas.Load(int3(neighbor_base + id.xy, 0)) * weight;
		weight_sum += weight;
	}
	uint2 temp_pixel = temp_probe_coord(rc, trace_index) * RC_PROBE_RESOLUTION + id.xy;
	float noise = sample_blue_noise_scalar(blue_noise, pixel, rc.frame_index_mod8);
	temp_radiance_atlas[temp_pixel] = float4(quantize_for_float_render_target(lighting / weight_sum, noise, rc.quantization_error), 0);
}
