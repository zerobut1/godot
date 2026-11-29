import yutrel_material;

public struct MaterialParams
{
	public int surface_mode = 1;
	public bool light_step = false;
	public float opacity = 1.0;
	public float highlight = 0.0;
	public float lobe_weight = 0.0;
};

public SurfaceData evaluate_material(SurfaceInput input, ParameterBlock<MaterialParams> params)
{
	bool left = input.world_pos.x < 0.0;
	// Flip the shading normal on half of a planar receiver to get an exact lighting step
	// with no albedo, depth, shadow-map filtering, or geometric discontinuity.
	float3 normal = params.light_step && left ? float3(0.8, 0, -0.6) : input.normal_ws;
	float specular = !left && input.world_pos.x < 0.025 ? params.highlight : 0.0;
	float3 albedo = float3(0.5, 0.4, 0.3);
	if (params.surface_mode == 0 || (params.surface_mode == 2 && !left) || (params.surface_mode == 3 && left))
	{
		StandardSurface s = default_standard(input);
		s.normal_ws = normal;
		s.base_color = albedo;
		s.specular = specular;
		s.roughness = 0.38;
		return s.to_surface_data();
	}
	SubsurfaceProfileSurface s = default_subsurface_profile(input);
	s.normal_ws = normal;
	s.base_color = albedo;
	s.specular = specular;
	s.roughness = 0.38;
	s.secondary_roughness = 0.75;
	s.dual_lobe_weight = params.lobe_weight;
	s.subsurface_opacity = params.opacity;
	return s.to_surface_data();
}
