import yutrel_material;

public struct MaterialParams
{
	public int mode = 0;
};

public SurfaceData evaluate_material(SurfaceInput input, MaterialParams p)
{
	if (p.mode == 0)
	{
		SubsurfaceProfileSurface s = default_subsurface_profile(input);
		s.secondary_roughness = 0.25;
		s.dual_lobe_weight = 0.5;
		return s.to_surface_data();
	}
	if (p.mode == 1)
	{
		ClearCoatSurface s = default_clear_coat(input);
		s.clear_coat = 1.0;
		s.clear_coat_roughness = 0.15;
		s.base_color = 0.0;
		s.specular = 0.0;
		return s.to_surface_data();
	}
	if (p.mode == 2)
	{
		EyeSurface s = default_eye(input);
		s.iris_mask = 0.5;
		s.iris_normal_ws = input.normal_ws;
		return s.to_surface_data();
	}
	if (p.mode == 3)
	{
		ClothSurface s = default_cloth(input);
		s.cloth_weight = 1.0;
		s.fuzz_color = float3(1, 0, 0);
		s.fuzz_roughness = 0.65;
		s.base_color = 0.0;
		s.specular = 0.0;
		return s.to_surface_data();
	}
	if (p.mode == 4)
	{
		HairSurface s = default_hair(input);
		s.tangent_ws = float3(0, 1, 0);
		s.scatter = 0.5;
		return s.to_surface_data();
	}
	TwoSidedFoliageSurface s = default_two_sided_foliage(input);
	s.normal_ws = -input.normal_ws;
	s.subsurface_color = 1;
	return s.to_surface_data();
}
