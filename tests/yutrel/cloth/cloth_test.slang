import yutrel_material;

public struct MaterialParams
{
	public float3 albedo = float3(0.02, 0.02, 0.04);
	public float roughness = 0.55;
	public float metallic = 0.0;
	public float specular = 0.5;
	public float3 fuzz_color = float3(0.9, 0.25, 0.15);
	public float cloth_weight = 1.0;
	public float fuzz_roughness = -1.0;
	public float alpha_value = 1.0;
};

public ClothSurface evaluate_material(SurfaceInput input, ParameterBlock<MaterialParams> params)
{
	ClothSurface s = default_cloth(input);
	s.base_color = params.albedo;
	s.roughness = params.roughness;
	s.metallic = params.metallic;
	s.specular = params.specular;
	s.fuzz_color = params.fuzz_color;
	s.cloth_weight = params.cloth_weight;
	s.fuzz_roughness = params.fuzz_roughness;
	s.alpha = params.alpha_value;
	return s;
}
