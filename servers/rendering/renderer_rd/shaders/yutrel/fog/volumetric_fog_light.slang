import volumetric_fog_light_core;

struct VolFogNoRTShadow : IVolFogShadowTracer
{
	bool trace_shadow(float3 origin, float3 dir, float t_min, float t_max)
	{
		return false;
	}
};

[shader("compute")]
[numthreads(4, 4, 4)]
void compute_main(uint3 cell : SV_DispatchThreadID)
{
	VolFogNoRTShadow tracer;
	run_volumetric_fog_light(cell, tracer);
}
