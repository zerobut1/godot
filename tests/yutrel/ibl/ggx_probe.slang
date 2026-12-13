import yutrel_material;

public struct MaterialParams
{
	public float3 albedo = float3(0);
	public float roughness = 0.1171875;
	public float NoV = 0.0078125;
};

public StandardSurface evaluate_material(SurfaceInput input, MaterialParams p)
{
	StandardSurface s = default_standard(input);
	s.normal_ws = float3(sqrt(1.0 - p.NoV * p.NoV), 0, p.NoV);
	s.base_color = p.albedo;
	s.roughness = p.roughness;
	return s;
}
