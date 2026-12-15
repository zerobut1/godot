import brdf;
import ddgi_common;
import ibl_common;

public typealias WorldGIUniformData = DDGIVolumeData;

public struct WorldGIResources
{
	public DDGIResources ddgi;
};

public WorldGIResources world_gi_resources(Texture2DArray<float4> irradiance, Texture2DArray<float2> distance_atlas,
		Texture2DArray<float4> probe_data, SamplerState linear_clamp)
{
	DDGIResources probes = { irradiance, distance_atlas, probe_data, linear_clamp };
	WorldGIResources res = { probes };
	return res;
}

// Evaluate diffuse incident light and the visibility of the specular sky at the same point.
public float3 sample_world_indirect(float3 world, float3 bias_normal, float3 shading_normal, float3 incident, float max_view_bias,
		IBLParams sky, StructuredBuffer<float4> sh, WorldGIUniformData gi_data, WorldGIResources gi_res,
		out float sky_visibility, out float3 gi_diffuse, bool need_sky_visibility = true)
{
	float blend = gi_data.active != 0 ? ddgi_volume_blend_weight(world, gi_data) : 0;
	if (blend > 0)
	{
		float3 bias = bias_normal * gi_data.normal_bias - incident * min(gi_data.view_bias, max_view_bias);
		float3 E = ddgi_get_volume_irradiance(world, bias, shading_normal, gi_data, gi_res.ddgi) * (gi_data.intensity / PI);
		gi_diffuse = E * blend;
		if (sky.indirect_only != 0 || (blend >= 1.0 && !need_sky_visibility))
		{
			sky_visibility = 1;
			return E;
		}
		float3 sky_diffuse = evaluate_sh3(sh, inverse_sky_rotation(shading_normal, sky.sin_rot, sky.cos_rot)) * sky.intensity;
		float sky_lum = ddgi_luminance(sky_diffuse);
		float visibility = sky_lum > 1e-4 ? saturate(ddgi_luminance(E) / sky_lum) : 1;
		sky_visibility = lerp(1.0, visibility, blend);
		return lerp(sky_diffuse, E, blend);
	}
	sky_visibility = 1;
	gi_diffuse = 0;
	return sky.indirect_only != 0 ? float3(0) : evaluate_sh3(sh, inverse_sky_rotation(shading_normal, sky.sin_rot, sky.cos_rot)) * sky.intensity;
}
