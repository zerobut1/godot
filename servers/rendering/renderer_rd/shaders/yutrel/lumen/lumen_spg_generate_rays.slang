import lumen_screen_probe_common;
[[vk::binding(13)]] StructuredBuffer<float> brdf_pdf_sh;
[[vk::binding(14)]] Texture2D<float> lighting_pdf;
[[vk::binding(15)]] [[vk::image_format("r16ui")]] RWTexture2D<uint> out_infos;

interface ISPGGenerateScratch
{
	static void set_pdf(uint index, float value);
	static float get_pdf(uint index);
	static void set_sorted(uint index, uint value);
	static uint get_sorted(uint index);
}

groupshared float pdf_keys_4[16];
groupshared uint sorted_indices_4[16];
groupshared float pdf_keys_8[64];
groupshared uint sorted_indices_8[64];
groupshared float pdf_keys_16[256];
groupshared uint sorted_indices_16[256];
groupshared uint num_subdivide;

struct Scratch4 : ISPGGenerateScratch
{
	static void set_pdf(uint index, float value) { pdf_keys_4[index] = value; }
	static float get_pdf(uint index) { return pdf_keys_4[index]; }
	static void set_sorted(uint index, uint value) { sorted_indices_4[index] = value; }
	static uint get_sorted(uint index) { return sorted_indices_4[index]; }
};

struct Scratch8 : ISPGGenerateScratch
{
	static void set_pdf(uint index, float value) { pdf_keys_8[index] = value; }
	static float get_pdf(uint index) { return pdf_keys_8[index]; }
	static void set_sorted(uint index, uint value) { sorted_indices_8[index] = value; }
	static uint get_sorted(uint index) { return sorted_indices_8[index]; }
};

struct Scratch16 : ISPGGenerateScratch
{
	static void set_pdf(uint index, float value) { pdf_keys_16[index] = value; }
	static float get_pdf(uint index) { return pdf_keys_16[index]; }
	static void set_sorted(uint index, uint value) { sorted_indices_16[index] = value; }
	static uint get_sorted(uint index) { return sorted_indices_16[index]; }
};

void generate_rays<let N : int, S : ISPGGenerateScratch>(uint3 group, uint3 lane)
{
	uint2 atlas = group.xy;
	if (!active_probe(atlas) || get_screen_probe_depth(atlas, probe_depth) <= 0)
		return;
	const uint res = uint(N);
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
		S::set_pdf(index, pdf);
	}
	if (all(lane == 0))
		num_subdivide = 0;
	GroupMemoryBarrierWithGroupSync();
	{
		uint rank = 0;
		for (uint j = 0; j < count; ++j)
		{
			float other = S::get_pdf(j);
			rank += uint(other < pdf || (other == pdf && j > index));
		}
		S::set_sorted(rank, index);
	}
	GroupMemoryBarrierWithGroupSync();

	uint2 source = 0;
	uint level = 1;
	{
		uint original = S::get_sorted(index);
		uint merge = index / 3u;
		uint highest = count - 1u - merge;
		uint third = merge * 3u + 2u;
		source = uint2(original % res, original / res);
		if (third < highest && S::get_pdf(S::get_sorted(min(third, count - 1u))) < min_pdf)
		{
			uint parent = S::get_sorted(highest);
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

[shader("compute")]
[numthreads(4, 4, 1)]
void ScreenProbeGenerateRays4CS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	generate_rays<4, Scratch4>(group, lane);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeGenerateRays8CS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	generate_rays<8, Scratch8>(group, lane);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void ScreenProbeGenerateRays16CS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	generate_rays<16, Scratch16>(group, lane);
}
