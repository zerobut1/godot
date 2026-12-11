import yutrel_material;

public struct MaterialParams
{
	public float3 albedo = float3(0.85, 0.45, 0.35);
	public float roughness = 0.4;
};

public SubsurfaceProfileSurface evaluate_material(SurfaceInput input, MaterialParams p)
{
	SubsurfaceProfileSurface s = default_subsurface_profile(input);
	s.base_color = p.albedo;
	s.roughness = p.roughness;
	return s;
}
