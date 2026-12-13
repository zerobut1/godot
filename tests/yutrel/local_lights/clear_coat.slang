import yutrel_material;

public struct MaterialParams
{
	public float3 base_normal = float3(0.0, 0.0, 1.0);
	public float3 coat_normal = float3(0.0, 0.0, 1.0);
	public float3 albedo = float3(0.0, 0.0, 0.0);
	public float specular = 0.0;
	public float coverage = 1.0;
};

public ClearCoatSurface evaluate_material(SurfaceInput input, MaterialParams params)
{
	ClearCoatSurface s = default_clear_coat(input);
	s.normal_ws = params.base_normal;
	s.clear_coat_normal_ws = params.coat_normal;
	s.base_color = params.albedo;
	s.specular = params.specular;
	s.clear_coat = params.coverage;
	s.clear_coat_roughness = 0.35;
	return s;
}
