import yutrel_material;

public struct MaterialParams
{
	public float3 albedo = float3(0.5, 0.4, 0.3);
	public float roughness = 0.06;
	public float specular = 0.25860856;
	public float iris_mask = 0.0;
	public float iris_distance = 0.0;
	public float3 cornea_normal_dir = float3(0.0, 0.0, 1.0);
	public float3 iris_normal_dir = float3(0.0, 0.0, 1.0);
	public bool light_step = false;
	public bool limbus_ramp = false;
	public bool split_iris_sclera = false;
	public bool split_profile_test = false;
	public uint alt_profile_id = 0;
	public bool split_iris_normal = false;
};

public EyeSurface evaluate_material(SurfaceInput input, MaterialParams params)
{
	EyeSurface s = default_eye(input);
	bool left = input.world_pos.x < 0.0;
	float3 base_n = normalize_or(params.cornea_normal_dir, input.normal_ws);
	float3 nc = params.light_step && left ? normalize(float3(0.8, 0.0, -0.6)) : base_n;
	s.normal_ws = nc;
	s.base_color = params.albedo;
	s.roughness = params.roughness;
	s.specular = params.specular;
	if (params.limbus_ramp)
	{
		s.iris_mask = saturate((input.world_pos.x + 0.15) / 0.30);
		s.iris_normal_ws = nc;
		s.iris_distance = 0.0;
	}
	else if (params.split_iris_sclera)
	{
		s.iris_mask = left ? params.iris_mask : 1.0 - params.iris_mask;
		s.iris_normal_ws = nc;
		s.iris_distance = 0.0;
	}
	else
	{
		s.iris_mask = params.iris_mask;
		s.iris_distance = params.iris_distance;
		if (params.split_iris_normal)
		{
			s.iris_normal_ws = normalize(left ? float3(-0.75, 0.0, 0.66) : float3(0.75, 0.0, 0.66));
		}
		else if (params.light_step)
		{
			s.iris_normal_ws = nc;
		}
		else
		{
			s.iris_normal_ws = normalize_or(params.iris_normal_dir, nc);
		}
	}
	if (params.split_profile_test && left)
	{
		s.subsurface_profile_id = params.alt_profile_id;
	}
	return s;
}
