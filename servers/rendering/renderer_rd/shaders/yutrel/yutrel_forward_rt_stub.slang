import yutrel_forward;

public bool yutrel_rt_has_scene()
{
	return false;
}

public bool yutrel_rt_trace_shadow(float3 origin, float3 dir, float t_min, float t_max, float avoid_self_dist = 0.0)
{
	return false;
}

public bool yutrel_rt_trace_reflection(ForwardInput fin, float3 origin, float3 dir, float t_min, float t_max,
		out float3 out_radiance, out float out_hit_t)
{
	out_radiance = float3(0.0);
	out_hit_t = t_max;
	return false;
}
