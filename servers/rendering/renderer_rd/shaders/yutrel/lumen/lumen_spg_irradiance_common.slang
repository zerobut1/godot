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
	ProbeLightingSH sh = get_screen_probe_sh(probes.coords[0], probes.weights[0]);
	[unroll] for (uint i = 1; i < 4; ++i)
	{
		ProbeLightingSH next = get_screen_probe_sh(probes.coords[i], probes.weights[i]);
		[unroll] for (uint c = 0; c < 3; ++c)
			sh.channel[c] = add_sh3(sh.channel[c], next.channel[c]);
	}
	return sh;
}

public float3 evaluate_sh_irradiance(float3 dir, float ao, ProbeLightingSH sh)
{
	SH3 transfer = calc_diffuse_transfer_sh3(dir);
	float cos_a = sqrt(saturate(1.0 - ao));
	float sin_a = sqrt(saturate(1.0 - cos_a * cos_a));
	float z0 = sin_a * sin_a;
	float z1 = 1.0 - cos_a * cos_a * cos_a;
	float z2 = z0 * (1.0 + 3.0 * cos_a * cos_a);
	transfer.v0 *= float4(z0, z1, z1, z1);
	transfer.v1 *= z2;
	transfer.v2 *= z2;
	return max(float3(dot_sh3(sh.channel[0], transfer), dot_sh3(sh.channel[1], transfer), dot_sh3(sh.channel[2], transfer)), 0.0);
}
