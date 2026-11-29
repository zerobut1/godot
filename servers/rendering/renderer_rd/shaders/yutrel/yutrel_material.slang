__exported import common;

public struct SurfaceInput
{
	public float3 world_pos;
	public float3 view_dir_ws;
	public float3 normal_ws;
	public float3 tangent_ws;
	public float3 binormal_ws;
	public float2 uv0;
	public float2 uv1;
	public float4 vertex_color;
	public float2 screen_pos;
	public uint frame_index;
	public bool is_front_face;
	public SamplerState sampler;
};

public SurfaceData default_surface(SurfaceInput input)
{
	SurfaceData s = {};
	s.base_color = 1;
	s.normal_ws = input.normal_ws;
	s.roughness = 0.5;
	s.specular = 0.5;
	s.material_ao = 1;
	s.alpha = 1;
	s.shading_model_id = SHADING_STANDARD;
	return s;
}

public float3 apply_normal_map(SurfaceInput input, float2 normal_rg, float scale = 1.0)
{
	float2 xy = normal_rg * 2.0 - 1.0;
	float z = sqrt(saturate(1.0 - dot(xy, xy)));
	return normalize_or(input.tangent_ws * (xy.x * scale) + input.binormal_ws * (xy.y * scale) + input.normal_ws * z, input.normal_ws);
}

public float3 blend_rnm_normals(float3 n1, float3 n2)
{
	float3 t = n1 + float3(0, 0, 1);
	float3 u = n2 * float3(-1, -1, 1);
	return normalize_or(t * dot(t, u) - u * t.z, n1);
}

public float interleaved_gradient_noise(float2 screen_pos, uint frame_index = 0)
{
	screen_pos += frame_index * (float2(47, 17) * 0.695);
	return frac(52.9829189 * frac(dot(screen_pos, float2(0.06711056, 0.00583715))));
}
