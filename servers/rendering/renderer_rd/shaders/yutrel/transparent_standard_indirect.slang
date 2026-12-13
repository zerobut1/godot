import common;
import ibl_common;
import ibl_lighting;
import rt_reflection_common;
import world_gi;
import pbr;
import transparent_lighting;

[[vk::binding(12, 0)]] ConstantBuffer<WorldGIUniformData> gi_data;
[[vk::binding(13, 0)]] Texture2DArray<float4> probe_irradiance;
[[vk::binding(14, 0)]] Texture2DArray<float2> probe_distance;
[[vk::binding(15, 0)]] Texture2DArray<float4> probe_data;

public struct StandardTransparentIndirect : ITransparentIndirect
{
	public float3 evaluate(ShadingData p, float material_ao, float3 world, float2 pixel)
	{
		if (draw.has_ibl == 0)
			return 0;
		IBLParams sky = { draw.sky_intensity, draw.sky_sin_rot, draw.sky_cos_rot, draw.prefilter_max_mip, 0, 0, 1 };
		WorldGIResources gi_res = world_gi_resources(probe_irradiance, probe_distance, probe_data, linear_clamp);
		ReflectionLobe no_trace = {};
		return evaluate_ibl(p, material_ao, sky, prefilter_cubemap, cube_sampler, sh, no_trace, world, gi_data, gi_res, float4(0)).scene_color;
	}
};
