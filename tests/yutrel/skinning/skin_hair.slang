import yutrel_material;

public struct MaterialParams
{
	public float3 albedo = float3(0.6, 0.35, 0.15);
	public float roughness = 0.35;
};

public HairSurface evaluate_material(SurfaceInput input, MaterialParams p)
{
	HairSurface s = default_hair(input);
	s.base_color = p.albedo;
	s.roughness = p.roughness;
	s.tangent_ws = normalize_or(input.tangent_ws, float3(0.0, 1.0, 0.0));
	return s;
}
