#include "lumen_screen_probe_common.slang"

[[vk::binding(13)]] Texture2D<float4> probe_radiance;
[[vk::binding(14)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> out_sh_ambient;
[[vk::binding(15)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> out_sh_directional;
groupshared SH3 coefficients[3][64];

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeConvertToIrradianceCS(uint3 group : SV_GroupID, uint2 lane : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	uint2 atlas = group.xy;
	if (!active_probe(atlas))
		return;
	uint2 band0 = atlas + uint2(index * 2u * sp.atlas_size.x, 0);
	uint2 band1 = band0 + uint2(sp.atlas_size.x, 0);
	if (get_screen_probe_depth(atlas, probe_depth) <= 0.0)
	{
		if (index == 0)
			out_sh_ambient[atlas] = 0;
		if (index < 3)
		{
			out_sh_directional[band0] = 0;
			out_sh_directional[band1] = 0;
		}
		return;
	}
	uint res = sp.gather_oct_res;
	SH3 sums[3];
	[unroll] for (uint c = 0; c < 3; ++c)
		sums[c] = (SH3)0;
	for (uint y = lane.y; y < res; y += 8)
	{
		for (uint x = lane.x; x < res; x += 8)
		{
			uint2 texel = uint2(x, y);
			SH3 basis = sh_basis_function3(equi_area_spherical_mapping((float2(texel) + 0.5) / float(res)));
			float3 rad = probe_radiance.Load(int3(atlas * res + texel, 0)).rgb;
			[unroll] for (uint c = 0; c < 3; ++c)
				sums[c] = add_sh3(sums[c], scale_sh3(basis, rad[c]));
		}
	}
	[unroll] for (uint c = 0; c < 3; ++c)
		coefficients[c][index] = sums[c];
	GroupMemoryBarrierWithGroupSync();
	for (uint stride = 32; stride > 0; stride >>= 1)
	{
		if (index < stride)
		{
			[unroll] for (uint c = 0; c < 3; ++c)
				coefficients[c][index] = add_sh3(coefficients[c][index], coefficients[c][index + stride]);
		}
		GroupMemoryBarrierWithGroupSync();
	}
	float inv_count = 1.0 / float(res * res);
	if (index == 0)
	{
		float3 ambient = float3(coefficients[0][0].v0.x, coefficients[1][0].v0.x, coefficients[2][0].v0.x) * inv_count;
		out_sh_ambient[atlas] = float4(quantize_for_float_render_target(ambient, uint3(atlas, sp.frame_index_mod8), sp.quantization_error), 0);
	}
	if (index < 3)
	{
		SH3 sh = scale_sh3(coefficients[index][0], inv_count);
		out_sh_directional[band0] = float4(sh.v0.yzw, sh.v1.x);
		out_sh_directional[band1] = float4(sh.v1.yzw, sh.v2);
	}
}
