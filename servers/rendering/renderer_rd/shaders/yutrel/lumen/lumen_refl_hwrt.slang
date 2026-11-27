#define YUTREL_RT_SCENE_SET 1
#include "rt_scene.slang"
#include "lumen_refl_hwrt_common.slang"

[[vk::binding(47)]] Texture2D<float3> final_lighting;

[shader("compute")]
[numthreads(64, 1, 1)]
void trace_hardware(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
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
			float radius = max(dist * sqrt(solid_angle / 3.14159265), 0.005);
			lighting = sample_card_lighting(final_lighting, hit.instance, ray.Origin + ray.Direction * dist, hit.geom_normal, px, radius, true);
			lighting += skylight_leaking_for_reflections(hit.geom_normal);
		}
	}
	else
		lighting = reflection_miss(world, ray.Direction, px, use_rc, dist);
	out_trace_radiance[px] = float4(clamp_ray_intensity(lighting * frame.pre_exposure), 0);
	out_trace_hit[px] = encode_ray_distance(dist, is_hit);
}
