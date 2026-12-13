// @domain(forward)
// @queue(opaque)
// @prepass(depth_test=less_equal, depth_write=true)
// @forward(depth_test=equal, depth_write=false, blend=opaque, cull=back)
// @use_rt_scene(true)
import yutrel_forward;
import yutrel_forward_rt;

public struct MaterialParams
{
	public int mode = 0;
};

public float4 evaluate_forward(ForwardInput input, MaterialParams params)
{
	ForwardLocalLightRange range = yutrel_local_light_range(input.world_pos, input.frag_coord.xy);
	if (params.mode == 1)
		return float4(0.5 * yutrel_local_light_count(), 0.5 * range.count, range.has_shadowed ? 1.0 : 0.0, 1.0);
	float3 n = input.normal_ws;
	if (params.mode == 2)
	{
		float3 radiance;
		float distance;
		bool hit = yutrel_rt_trace_reflection(input, input.world_pos + n * 0.01, n, 0.002, 10.0, radiance, distance);
		return float4(hit ? radiance : float3(0.0), 1.0);
	}
	float3 irradiance = 0.0;
	for (uint i = 0u; i < range.count; ++i)
	{
		LocalLightData light = yutrel_local_light(range, i);
		float3 L;
		float dist;
		float3 E = yutrel_local_light_irradiance(light, input.world_pos, n, L, dist);
		irradiance += E * yutrel_rt_local_light_visibility(input, light, n, L, dist);
	}
	return float4(irradiance / 3.14159265359, 1.0);
}
