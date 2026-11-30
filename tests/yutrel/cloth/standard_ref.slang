import yutrel_material;

public struct MaterialParams
{
	public float3 albedo = float3(0.5, 0.3, 0.2);
	public float roughness = 0.45;
	public float metallic = 0.0;
	public float specular = 0.5;
};

public StandardSurface evaluate_material(SurfaceInput input, ParameterBlock<MaterialParams> params)
{
	StandardSurface s = default_standard(input);
	s.base_color = params.albedo;
	s.roughness = params.roughness;
	s.metallic = params.metallic;
	s.specular = params.specular;
	return s;
}
