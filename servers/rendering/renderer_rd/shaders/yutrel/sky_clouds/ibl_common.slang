import common;

// Inverse of Vulkan's cube lookup. Texel rows run from -1 to +1 in face V.
public float3 cube_direction(uint face, float2 uv)
{
	switch (face)
	{
		case 0: return float3( 1.0, -uv.y, -uv.x);
		case 1: return float3(-1.0, -uv.y,  uv.x);
		case 2: return float3( uv.x,  1.0,  uv.y);
		case 3: return float3( uv.x, -1.0, -uv.y);
		case 4: return float3( uv.x, -uv.y,  1.0);
		default: return float3(-uv.x, -uv.y, -1.0);
	}
}

public float3 inverse_sky_rotation(float3 v, float sin_rot, float cos_rot)
{
	return float3(cos_rot * v.x - sin_rot * v.z, v.y, sin_rot * v.x + cos_rot * v.z);
}

// Filament SH3 order. Projection and evaluation use the same real polynomial basis.
public void sh3_basis(float3 n, out float basis[9])
{
	basis[0] = 1.0;
	basis[1] = n.y;
	basis[2] = n.z;
	basis[3] = n.x;
	basis[4] = n.y * n.x;
	basis[5] = n.y * n.z;
	basis[6] = 3.0 * n.z * n.z - 1.0;
	basis[7] = n.z * n.x;
	basis[8] = n.x * n.x - n.y * n.y;
}

public struct IBLParams
{
	public float intensity;
	public float sin_rot;
	public float cos_rot;
	public float max_mip;
	public uint indirect_only;
	public float fade_start, max_roughness;
};

public float3 evaluate_sh3(StructuredBuffer<float4> sh, float3 N)
{
	float basis[9];
	sh3_basis(N, basis);
	float3 irradiance = float3(0.0);
	for (uint i = 0; i < 9; ++i)
	{
		irradiance += sh[i].rgb * basis[i];
	}
	return max(irradiance, 0.0);
}

public float3 sample_prefiltered_specular(TextureCube<float4> cubemap, SamplerState cube_sampler, float3 N, float3 V,
		float perceptual_roughness, float sin_rot, float cos_rot, float max_mip)
{
	float roughness = perceptual_roughness * perceptual_roughness;
	float3 R = normalize_or(lerp(reflect(-V, N), N, roughness * roughness), N);
	float mip = max_mip * perceptual_roughness * (2.0 - perceptual_roughness);
	return cubemap.SampleLevel(cube_sampler, inverse_sky_rotation(R, sin_rot, cos_rot), mip).rgb;
}
