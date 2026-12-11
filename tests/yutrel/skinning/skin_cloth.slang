import yutrel_material;

public struct MaterialParams
{
	public float3 albedo = float3(0.15, 0.2, 0.75);
	public float3 fuzz_color = float3(0.9, 0.4, 0.25);
};

public ClothSurface evaluate_material(SurfaceInput input, MaterialParams p)
{
	ClothSurface s = default_cloth(input);
	s.base_color = p.albedo;
	s.fuzz_color = p.fuzz_color;
	s.cloth_weight = 1.0;
	return s;
}
