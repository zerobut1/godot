import lumen_refl_hwrt_common;

[[vk::binding(49)]] RWStructuredBuffer<uint> feedback_allocator;
[[vk::binding(50)]] RWStructuredBuffer<uint2> feedback_data;
[[vk::binding(52)]] RWStructuredBuffer<uint> last_used_hi_res;
[[vk::push_constant]] ConstantBuffer<LumenFeedbackParams> feedback_params;

void trace_hardware<let UseWorldCache : bool>(uint3 group, uint lane)
{
	uint index = linear_group(group) * 64u + lane;
	if (index >= compact_count[0])
		return;
	uint2 px = unpack_coord(compact_data[index]);
	float3 world;
	float solid_angle, dist;
	bool use_rc;
	RayDesc ray = primary_reflection_ray(px, world, solid_angle, dist, use_rc);
	ReflectionHit hit;
	bool is_hit = trace_reflection_ray(ray, 0.01, false, 0, hit);
	float3 lighting = 0;
	if (is_hit)
	{
		dist = hit.t;
		if (hit.visible)
		{
			float3 position = ray.Origin + ray.Direction * dist;
			if (UseWorldCache)
			{
				float2 jitter = sample_blue_noise_vec2(blue_noise, px, rf.state_frame_index + BLUE_NOISE_DIM_Z / 2u);
				lighting = world_cache.sample_lighting(position, hit.geom_normal, jitter);
			}
			else
			{
				LumenSurfaceCacheHit sample = surface_cache.sample_lighting(hit.instance, position, hit.geom_normal, 0.10, true);
				if (sample.valid)
				{
					lighting = sample.final_lighting;
					if (rf.write_feedback != 0)
					{
						float radius = max(dist * sqrt(solid_angle / 3.14159265), 0.005);
						write_surface_cache_feedback(feedback_params, px, sample, surface_cache.cards[sample.winning_card.card_index], radius,
								feedback_allocator, feedback_data, last_used_hi_res);
					}
				}
			}
			lighting += skylight_leaking_for_reflections(hit.geom_normal);
		}
	}
	else
		lighting = reflection_miss(world, ray.Direction, px, use_rc, is_hit);
	out_trace_radiance[px] = float4(clamp_ray_intensity(lighting * frame.exposure), 0);
	out_trace_hit[px] = encode_ray_distance(dist, is_hit);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void trace_surface_cache(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	trace_hardware<false>(group, lane);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void trace_world_cache(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	trace_hardware<true>(group, lane);
}
