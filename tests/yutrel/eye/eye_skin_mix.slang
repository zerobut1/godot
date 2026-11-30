import yutrel_material;

public struct MaterialParams
{
	public bool eye_on_left = true;
};

public SurfaceData evaluate_material(SurfaceInput input, ParameterBlock<MaterialParams> params)
{
	bool left = input.world_pos.x < 0.0;
	float3 normal = left ? normalize(float3(0.8, 0.0, -0.6)) : input.normal_ws;
	float3 albedo = float3(0.5, 0.4, 0.3);
	bool is_eye = params.eye_on_left ? left : !left;
	if (is_eye)
	{
		EyeSurface s = default_eye(input);
		s.normal_ws = normal;
		s.iris_normal_ws = normal;
		s.base_color = albedo;
		s.roughness = 0.35;
		s.specular = 0.0;
		s.iris_mask = 0.0;
		s.iris_distance = 0.0;
		return s.to_surface_data();
	}
	SubsurfaceProfileSurface s = default_subsurface_profile(input);
	s.normal_ws = normal;
	s.base_color = albedo;
	s.roughness = 0.35;
	s.specular = 0.0;
	s.subsurface_opacity = 1.0;
	return s.to_surface_data();
}
