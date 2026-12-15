import yutrel_forward;

public bool yutrel_rt_has_scene()
{
	return false;
}

public bool yutrel_rt_trace_shadow(float3 origin, float3 dir, float t_min, float t_max, float avoid_self_dist = 0.0)
{
	return false;
}

public float yutrel_rt_local_light_visibility(ForwardInput input, LocalLightData light, float3 normal_ws, float3 L, float dist)
{
	return 1.0;
}

public bool yutrel_rt_trace_reflection(ForwardInput fin, float3 origin, float3 dir, float t_min, float t_max,
		out float3 out_radiance, out float out_hit_t)
{
	out_radiance = float3(0.0);
	out_hit_t = t_max;
	return false;
}
