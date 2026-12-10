import lumen_radiosity_common;

[[vk::binding(8)]] Texture2D<float3> filtered_trace_radiance_atlas;
[[vk::binding(9)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> probe_sh_red_atlas;
[[vk::binding(10)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> probe_sh_green_atlas;
[[vk::binding(11)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> probe_sh_blue_atlas;
[[vk::binding(48)]] Texture2D<float4> blue_noise;

[shader("compute")]
[numthreads(64, 1, 1)]
void LumenRadiosityConvertToSH(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	uint probe = linear_group(group) * 64 + lane;
	if (probe >= work_count[0])
		return;
	LumenCardPageData page;
	RadiosityTexel texel = load_probe(work_items[probe], page);
	uint2 pixel = texel.pixel >> PROBE_SHIFT;
	float4 red = 0, green = 0, blue = 0;
	if (texel.valid)
	{
		for (uint y = 0; y < RADIOSITY_HEMISPHERE_RESOLUTION; ++y)
		{
			for (uint x = 0; x < RADIOSITY_HEMISPHERE_RESOLUTION; ++x)
			{
				uint2 coord = uint2(x, y);
				float4 ray = radiosity_ray(texel, coord, blue_noise);
				float3 radiance = filtered_trace_radiance_atlas.Load(int3(pixel * RADIOSITY_HEMISPHERE_RESOLUTION + coord, 0)) / ray.w;
				float4 basis = two_band_sh_basis(ray.xyz);
				red += basis * radiance.r;
				green += basis * radiance.g;
				blue += basis * radiance.b;
			}
		}
	}
	probe_sh_red_atlas[pixel] = red / TRACES_PER_PROBE;
	probe_sh_green_atlas[pixel] = green / TRACES_PER_PROBE;
	probe_sh_blue_atlas[pixel] = blue / TRACES_PER_PROBE;
}
