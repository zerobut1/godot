__exported import lumen_screen_probe_common;

[[vk::binding(13)]] public Texture2D<float4> sh_ambient;
[[vk::binding(14)]] public Texture2D<float4> sh_directional;

public bool normalize_probe_weights(inout ProbeSample probes)
{
	if (dot(probes.weights, float4(1)) < 0.01)
		probes.weights = probes.fallback;
	float sum = dot(probes.weights, float4(1));
	probes.weights = sum >= 0.01 ? probes.weights / sum : float4(0);
	return sum >= 0.01;
}

public struct ProbeLightingSH { public SH3 channel[3]; };

public ProbeLightingSH get_screen_probe_sh(uint2 atlas, float weight)
{
	float3 ambient = sh_ambient.Load(int3(atlas, 0)).rgb;
	ProbeLightingSH sh;
	[unroll] for (uint c = 0; c < 3; ++c)
	{
		uint2 p = atlas + uint2(2u * c * sp.atlas_size.x, 0);
		float4 lo = sh_directional.Load(int3(p, 0));
		float4 hi = sh_directional.Load(int3(p + uint2(sp.atlas_size.x, 0), 0));
		sh.channel[c].v0 = float4(ambient[c], lo.xyz) * weight;
		sh.channel[c].v1 = float4(lo.w, hi.xyz) * weight;
		sh.channel[c].v2 = hi.w * weight;
	}
	return sh;
}

public ProbeLightingSH interpolate_probe_sh(ProbeSample probes)
{
	ProbeLightingSH sh = {};
	[unroll] for (uint i = 0; i < 4; ++i)
	{
		if (probes.weights[i] > 0.0)
		{
			ProbeLightingSH next = get_screen_probe_sh(probes.coords[i], probes.weights[i]);
			[unroll] for (uint c = 0; c < 3; ++c)
				sh.channel[c] = add_sh3(sh.channel[c], next.channel[c]);
		}
	}
	return sh;
}

public SH3 build_ao_diffuse_transfer_sh3(float3 dir, float ao)
{
	SH3 transfer = calc_diffuse_transfer_sh3(dir);
	if (ao < 0.9999)
	{
		float cos_a = sqrt(saturate(1.0 - ao));
		float z0 = saturate(1.0 - cos_a * cos_a);
		float z1 = 1.0 - cos_a * cos_a * cos_a;
		float z2 = z0 * (1.0 + 3.0 * cos_a * cos_a);
		transfer.v0 *= float4(z0, z1, z1, z1);
		transfer.v1 *= z2;
		transfer.v2 *= z2;
	}
	return transfer;
}

public float3 evaluate_sh_irradiance(float3 dir, float ao, ProbeLightingSH sh)
{
	SH3 transfer = build_ao_diffuse_transfer_sh3(dir, ao);
	return max(float3(dot_sh3(sh.channel[0], transfer), dot_sh3(sh.channel[1], transfer), dot_sh3(sh.channel[2], transfer)), 0.0);
}

// Streams each non-zero probe directly into the transfer dot product (3 regs instead of 27).
public float3 evaluate_probes_sh_irradiance(float3 dir, float ao, ProbeSample probes)
{
	SH3 transfer = build_ao_diffuse_transfer_sh3(dir, ao);
	float3 sum = 0;
	[unroll] for (uint i = 0; i < 4; ++i)
	{
		float w = probes.weights[i];
		if (w <= 0.0)
			continue;
		uint2 atlas = probes.coords[i];
		float3 ambient = sh_ambient.Load(int3(atlas, 0)).rgb;
		float3 irr;
		[unroll] for (uint c = 0; c < 3; ++c)
		{
			uint2 p = atlas + uint2(2u * c * sp.atlas_size.x, 0);
			float4 lo = sh_directional.Load(int3(p, 0));
			float4 hi = sh_directional.Load(int3(p + uint2(sp.atlas_size.x, 0), 0));
			SH3 ch = { float4(ambient[c], lo.xyz), float4(lo.w, hi.xyz), hi.w };
			irr[c] = dot_sh3(ch, transfer);
		}
		sum += irr * w;
	}
	return max(sum, 0.0);
}

public float3 evaluate_probes_ambient(ProbeSample probes)
{
	float3 sum = 0;
	[unroll] for (uint i = 0; i < 4; ++i)
	{
		float w = probes.weights[i];
		if (w > 0.0)
			sum += sh_ambient.Load(int3(probes.coords[i], 0)).rgb * w;
	}
	return max(sum, 0.0);
}
