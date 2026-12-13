import shading_models;

public struct SubsurfaceProfileGPU
{
	public float3 mean_free_path_color;
	public float mean_free_path_distance;
	public float3 scatter_tint;
	public float world_unit_scale;
	public float3 transmission_tint;
	public float transmission_strength;
};

// Christensen-Burley Method 3 (SearchLight). Both passes use diffuse MFP in meters.
public float3 burley_diffusion_length(SubsurfaceProfileGPU profile, float3 diffuse_albedo)
{
	float3 v = saturate(diffuse_albedo) - 0.33;
	float3 s = 3.5 + 100.0 * v * v * v * v;
	float3 dmfp = profile.mean_free_path_color * (0.01 * profile.mean_free_path_distance * profile.world_unit_scale);
	return dmfp / s;
}

// UE fades back to default lit over the last tenth above its 0.1 opacity cutoff.
public float burley_opacity_blend(float opacity)
{
	return saturate((opacity - 0.1) * 10.0);
}

public SubsurfaceProfileData unpack_subsurface_lobes(float4 raw, float primary_roughness)
{
	SubsurfaceProfileData sss = unpack_subsurface_profile(raw);
	sss.secondary_roughness = lerp(primary_roughness, sss.secondary_roughness, burley_opacity_blend(sss.opacity));
	return sss;
}
