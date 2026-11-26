import brdf;

public float4 sh2_basis(float3 dir)
{
	return float4(0.282095, -0.488603 * dir.y, 0.488603 * dir.z, -0.488603 * dir.x);
}

public float4 calc_diffuse_transfer_sh2(float3 normal)
{
	return sh2_basis(normal) * float4(PI, float3(2.0 * PI / 3.0));
}

public static const float3 TV_LUMINANCE = float3(0.212639, 0.715169, 0.072192);

public struct VolumeSH
{
	public float4 r, g, b;
};

public VolumeSH decompress_volume_sh(float3 ambient, float3 directional)
{
	float3 tint = ambient / (dot(ambient, TV_LUMINANCE) + 1e-5);
	VolumeSH sh = { float4(ambient.r, directional * tint.r), float4(ambient.g, directional * tint.g),
			float4(ambient.b, directional * tint.b) };
	return sh;
}
