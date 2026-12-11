import yutrel_material;

public struct MaterialParams
{
	public float3 albedo = float3(0.3, 0.65, 0.85);
	public float roughness = 0.08;
};

public EyeSurface evaluate_material(SurfaceInput input, MaterialParams p)
{
	EyeSurface s = default_eye(input);
	s.base_color = p.albedo;
	s.roughness = p.roughness;
	s.iris_mask = 0.8;
	return s;
}
