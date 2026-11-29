// Included by each opaque lighting entry point so the fragment outputs match its framebuffer.
import common;
import pbr;

struct LightingTargets
{
	float4 scene_color : SV_Target0;
#ifdef YUTREL_SSS_SPLIT
	float4 sss_diffuse : SV_Target1;
#endif
};

ShadingData prepare_opaque_shading(SurfaceData surface, FrameData frame, float3 world, Texture2D<float2> dfg_lut, SamplerState dfg_sampler)
{
#ifdef YUTREL_SSS_SPLIT
	ShadingData p = prepare_shading(surface, frame, world, dfg_lut, dfg_sampler);
	if (p.is_subsurface)
		p.diffuse = sqrt(max(p.diffuse, 0.0));
	return p;
#else
	return prepare_shading(surface, frame, world, dfg_lut, dfg_sampler, false);
#endif
}

LightingTargets lighting_targets(LightingContribution value, float minimum)
{
	LightingTargets result;
	result.scene_color = float4(clamp(sanitize_finite(value.scene_color), minimum, 65504.0), 0.0);
#ifdef YUTREL_SSS_SPLIT
	result.sss_diffuse = float4(clamp(sanitize_finite(value.sss_diffuse), minimum, 65504.0), 0.0);
#endif
	return result;
}
