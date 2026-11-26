#ifndef SPG_IS_GROUP_SIZE
#define SPG_IS_GROUP_SIZE 8
#endif
#include "lumen_screen_probe_common.slang"
[[vk::binding(13)]] StructuredBuffer<float> brdf_pdf_sh;
[[vk::binding(14)]] Texture2D<float> lighting_pdf;
[[vk::binding(15)]] [[vk::image_format("r16ui")]] RWTexture2D<uint> out_infos;
groupshared float pdf_keys[SPG_IS_GROUP_SIZE * SPG_IS_GROUP_SIZE];
groupshared uint sorted_indices[SPG_IS_GROUP_SIZE * SPG_IS_GROUP_SIZE];
groupshared uint num_subdivide;

[shader("compute")]
[numthreads(SPG_IS_GROUP_SIZE, SPG_IS_GROUP_SIZE, 1)]
void ScreenProbeGenerateRaysCS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	uint2 atlas = group.xy;
	if (!active_probe(atlas) || get_screen_probe_depth(atlas, probe_depth) <= 0)
		return;
	const uint res = SPG_IS_GROUP_SIZE;
	uint count = res * res;
	uint index = lane.y * res + lane.x;

	const float min_pdf = 0.1;
	float pdf = 0;
	{
		uint base = probe_index(atlas) * 9u;
		SH3 brdf;
		[unroll] for (uint i = 0; i < 4; ++i)
		{
			brdf.v0[i] = brdf_pdf_sh[base + i];
			brdf.v1[i] = brdf_pdf_sh[base + 4 + i];
		}
		brdf.v2 = brdf_pdf_sh[base + 8];
		float3 dir = equi_area_spherical_mapping((lane.xy + 0.5) / res);
		float brdf_pdf = max(dot_sh3(brdf, sh_basis_function3(dir)), 0.0);
		pdf = brdf_pdf * (lighting_pdf.Load(int3(atlas * res + lane.xy, 0)) * count);
		if (brdf_pdf >= min_pdf)
			pdf = max(pdf, min_pdf);
		pdf_keys[index] = pdf;
	}
	if (all(lane == 0))
		num_subdivide = 0;
	GroupMemoryBarrierWithGroupSync();
	{
		uint rank = 0;
		for (uint j = 0; j < count; ++j)
			rank += uint(pdf_keys[j] < pdf || (pdf_keys[j] == pdf && j > index));
		sorted_indices[rank] = index;
	}
	GroupMemoryBarrierWithGroupSync();

	uint2 source = 0;
	uint level = 1;
	{
		uint original = sorted_indices[index];
		uint merge = index / 3u;
		uint highest = count - 1u - merge;
		uint third = merge * 3u + 2u;
		source = uint2(original % res, original / res);
		if (third < highest && pdf_keys[sorted_indices[min(third, count - 1u)]] < min_pdf)
		{
			uint parent = sorted_indices[highest];
			uint child = index % 3u + 1u;
			source = uint2(parent % res, parent / res) * 2u + uint2(child & 1u, child >> 1);
			level = 0;
			if (child == 1)
				InterlockedAdd(num_subdivide, 1);
		}
	}
	GroupMemoryBarrierWithGroupSync();
	if (index >= count - num_subdivide)
	{
		source *= 2u;
		level = 0;
	}
	out_infos[atlas * res + lane.xy] = pack_ray_info(source, level);
}
