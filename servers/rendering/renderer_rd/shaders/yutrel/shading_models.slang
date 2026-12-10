__exported import common;

// Model-specific payloads for the RGBA8_UNORM GBuffer_D attachment.
public struct SubsurfaceProfileData
{
	public uint profile_id;
	public float secondary_roughness;
	public float dual_lobe_weight;
	public float opacity;
};

public float4 pack_subsurface_profile(SubsurfaceProfileData data)
{
	return float4(float(min(data.profile_id, 255u)) / 255.0, saturate(data.secondary_roughness),
			saturate(data.dual_lobe_weight), saturate(data.opacity));
}

public SubsurfaceProfileData unpack_subsurface_profile(float4 raw)
{
	return { uint(round(raw.r * 255.0)), raw.g, raw.b, raw.a };
}

public struct EyeData
{
	public float3 iris_normal_ws;
	public float iris_mask;
	public float iris_distance;
};

public float4 pack_eye(EyeData data)
{
	float2 normal = pack_octahedral_normal(normalize_or(data.iris_normal_ws, float3(0, 0, 1)));
	return float4(normal, saturate(data.iris_mask), saturate(data.iris_distance));
}

public EyeData unpack_eye(float4 raw)
{
	return { unpack_octahedral_normal(raw.rg), raw.b, raw.a };
}

public float pack_eye_profile_id(uint profile_id)
{
	return float(min(profile_id, 255u)) / 255.0;
}

public uint unpack_eye_profile_id(float encoded)
{
	return uint(round(saturate(encoded) * 255.0));
}

public struct HairData
{
	public float3 tangent_ws;
	public float scatter;
	public float backlit;
};

public float4 pack_hair(HairData data)
{
	float2 tangent = pack_octahedral_normal(normalize_or(data.tangent_ws, float3(0, 1, 0)));
	return float4(tangent, saturate(data.scatter), saturate(data.backlit));
}

public HairData unpack_hair(float4 raw)
{
	return { unpack_octahedral_normal(raw.rg), raw.b, raw.a };
}

public struct ClothData
{
	public float3 fuzz_color;
	public float cloth_weight;
};

public float4 pack_cloth(ClothData data)
{
	return float4(sqrt(saturate(data.fuzz_color)), saturate(data.cloth_weight));
}

public ClothData unpack_cloth(float4 raw)
{
	return { raw.rgb * raw.rgb, raw.a };
}

public struct ClearCoatData
{
	public float clear_coat;
	public float clear_coat_roughness;
	public float3 clear_coat_normal_ws;
};

public float4 pack_clear_coat(ClearCoatData data)
{
	float2 normal = pack_octahedral_normal(normalize_or(data.clear_coat_normal_ws, float3(0, 0, 1)));
	return float4(saturate(data.clear_coat), saturate(data.clear_coat_roughness), normal);
}

public ClearCoatData unpack_clear_coat(float4 raw)
{
	return { raw.r, raw.g, unpack_octahedral_normal(raw.ba) };
}

public struct TwoSidedFoliageData
{
	public float3 subsurface_color;
	public float opacity;
};

public float4 pack_two_sided_foliage(TwoSidedFoliageData data)
{
	return float4(sqrt(saturate(data.subsurface_color)), saturate(data.opacity));
}

public TwoSidedFoliageData unpack_two_sided_foliage(float4 raw)
{
	return { raw.rgb * raw.rgb, raw.a };
}
