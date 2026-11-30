import yutrel_material;

public struct MaterialParams
{
	public float3 albedo = float3(0.5, 0.3, 0.2);
	public float roughness = 0.35;
	public float specular = 0.5;
	public float scatter = 0.5;
	public float backlit = 0.5;
	public float3 tangent_dir = float3(0.0, 1.0, 0.0);
	public float alpha_value = 1.0;
	public float dither_strength = 0.0;
};

public HairSurface evaluate_material(SurfaceInput input, ParameterBlock<MaterialParams> params)
{
	HairSurface s = default_hair(input);
	s.normal_ws = input.normal_ws;
	s.tangent_ws = normalize_or(params.tangent_dir, float3(0.0, 1.0, 0.0));
	s.base_color = params.albedo;
	s.roughness = params.roughness;
	s.specular = params.specular;
	s.scatter = params.scatter;
	s.backlit = params.backlit;
	s.alpha = dither_alpha_mask(input, params.alpha_value, 0.35, params.dither_strength);
	return s;
}
