import common;
import ibl_common;
import pbr;
import world_gi;

public float3 evaluate_ibl(ShadingData p, float material_ao, IBLParams sky, TextureCube<float4> prefilter_cubemap,
		SamplerState cube_sampler, StructuredBuffer<float4> sh, float3 world, WorldGIUniformData gi_data, WorldGIResources gi_res, float4 rt_sample)
{
	float rt_blend = rt_sample.a * (1 - smoothstep(sky.fade_start, sky.max_roughness, p.perceptual_roughness));
	bool need_fallback = sky.indirect_only == 0 && rt_blend < 1.0 && sky.intensity > 0.0;
	float visibility;
	float3 gi_diffuse;
	float3 indirect = sample_world_indirect(world, p.N, p.N, -p.V, 1e20, sky, sh, gi_data, gi_res, visibility, gi_diffuse, need_fallback);
	if (sky.indirect_only != 0)
		return gi_diffuse * p.diffuse * material_ao;
	float3 specular_dfg = lerp(p.dfg.xxx, p.dfg.yyy, p.f0);
	float3 specular_response = specular_dfg * p.compensation;
	float3 diffuse = indirect * p.diffuse * saturate(1 - specular_response) * material_ao;
	float3 fallback = float3(0);
	if (need_fallback)
	{
		float3 R_dom = normalize_or(lerp(reflect(-p.V, p.N), p.N, p.roughness * p.roughness), p.N);
		float3 R_rot = inverse_sky_rotation(R_dom, sky.sin_rot, sky.cos_rot);
		float specular_ao = saturate(pow(p.NoV + material_ao, exp2(-16.0 * p.roughness - 1.0)) - 1.0 + material_ao);
		float mip = sky.max_mip * p.perceptual_roughness * (2.0 - p.perceptual_roughness);
		fallback = prefilter_cubemap.SampleLevel(cube_sampler, R_rot, mip).rgb * sky.intensity * specular_ao * visibility;
	}
	return diffuse + lerp(fallback, rt_sample.rgb, rt_blend) * specular_response;
}
