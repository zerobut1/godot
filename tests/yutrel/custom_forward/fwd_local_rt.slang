// @domain(forward)
// @queue(opaque)
// @prepass(depth_test=less_equal, depth_write=true)
// @forward(depth_test=equal, depth_write=false, blend=opaque, cull=back)
// @use_rt_scene(true)
// @cast_shadow(true)
import yutrel_forward;
import yutrel_forward_rt;

public struct MaterialParams
{
	public float3 albedo = float3(1.0, 1.0, 1.0);
	public int mode = 0;
};

public float4 evaluate_forward(ForwardInput input, MaterialParams p)
{
	float3 n = normalize_or(input.normal_ws, float3(0.0, 0.0, 1.0));
	ForwardLocalLightRange range = yutrel_local_light_range(input.world_pos, input.frag_coord.xy);
	if (p.mode == 1)
	{
		return float4(float(yutrel_local_light_count()) / 8.0, float(range.count) / 8.0, range.has_shadowed ? 1.0 : 0.0, 1.0);
	}
	if (p.mode == 2)
	{
		float3 rad = float3(0.0);
		float hit_t = 0.0;
		bool hit = yutrel_rt_trace_reflection(input, input.world_pos + n * 0.01, n, 0.002, 5.0, rad, hit_t);
		return float4(hit ? rad : float3(0.0), 1.0);
	}
	float3 accum = float3(0.0);
	float3 origin = input.world_pos + n * 0.004;
	for (uint i = 0u; i < range.count; ++i)
	{
		LocalLightData light = yutrel_local_light(range, i);
		float3 L;
		float dist;
		float atten = evaluate_local_light_attenuation(light, input.world_pos, L, dist);
		if (atten <= 0.0)
		{
			continue;
		}
		float ndotl = saturate(dot(n, L));
		if (ndotl <= 0.0)
		{
			continue;
		}
		float vis = 1.0;
		if ((light.flags & HAS_SHADOW) != 0u && light.shadow_opacity > 0.0)
		{
			if (yutrel_rt_trace_shadow(origin, L, 0.002, max(0.002, dist - 0.01)))
			{
				vis = 1.0 - light.shadow_opacity;
			}
		}
		accum += p.albedo * light.radiance * (ndotl * atten * vis * 0.318309886);
	}
	return float4(accum, 1.0);
}
