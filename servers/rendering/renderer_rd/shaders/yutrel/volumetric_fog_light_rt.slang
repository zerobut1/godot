import rt_scene_core;
import volumetric_fog_light_core;

[[vk::binding(0, 2)]] ParameterBlock<RTScene> rt_scene;

struct VolFogRTShadow : IVolFogShadowTracer
{
	bool trace_shadow(float3 origin, float3 dir, float t_min, float t_max)
	{
		return rt_scene.trace_shadow_ray(origin, dir, t_min, t_max);
	}
};

[shader("compute")]
[numthreads(4, 4, 4)]
void compute_main(uint3 cell : SV_DispatchThreadID)
{
	VolFogRTShadow tracer;
	run_volumetric_fog_light(cell, tracer);
}
