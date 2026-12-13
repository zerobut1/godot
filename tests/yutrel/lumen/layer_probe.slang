import yutrel_material;

public struct MaterialParams
{
	public int mode = 0;
};

public SurfaceData evaluate_material(SurfaceInput input, MaterialParams p)
{
	uint column = uint(input.screen_pos.x);
	if (p.mode == 0)
	{
		SubsurfaceProfileSurface s = default_subsurface_profile(input);
		s.metallic = 1.0;
		s.roughness = 1.0;
		s.secondary_roughness = 0.2;
		s.dual_lobe_weight = 0.5 * float(column % 3);
		return s.to_surface_data();
	}
	if (p.mode == 1)
	{
		if ((column & 2) == 0)
		{
			StandardSurface s = default_standard(input);
			s.specular = 0.0;
			s.metallic = float(column & 1);
			s.roughness = 1.0;
			return s.to_surface_data();
		}
		ClearCoatSurface coat = default_clear_coat(input);
		coat.base_color = 0.0;
		coat.specular = 0.0;
		coat.normal_ws = (column & 1) != 0 ? -input.normal_ws : input.normal_ws;
		coat.clear_coat_normal_ws = input.normal_ws;
		coat.clear_coat_roughness = 1.0;
		return coat.to_surface_data();
	}
	TwoSidedFoliageSurface leaf = default_two_sided_foliage(input);
	leaf.specular = 0.0;
	leaf.subsurface_color = 0.0;
	return leaf.to_surface_data();
}
