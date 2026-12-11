// @domain(forward)
// @queue(opaque)
// @prepass(depth_test=less_equal, depth_write=true)
// @forward(depth_test=equal, depth_write=false, blend=opaque, cull=back)
// @cast_shadow(true)
import yutrel_forward;

public struct MaterialParams
{
	public float3 prepass_base_color = float3(0.4, 0.6, 0.8);
	public float prepass_roughness = 0.25;
	public float prepass_metallic = 0.75;
	public float prepass_specular = 0.6;
	public float prepass_ao = 0.85;
	public float receive_indirect = 1.0;
	public float sample_roughness = 0.1;
	public int mode = 0;
};

public ForwardPrepassOutput evaluate_prepass(SurfaceInput input, MaterialParams p)
{
	ForwardPrepassOutput o = default_forward_prepass(input);
	o.base_color = p.prepass_base_color;
	o.roughness = p.prepass_roughness;
	o.metallic = p.prepass_metallic;
	o.specular = p.prepass_specular;
	o.material_ao = p.prepass_ao;
	o.receive_indirect = p.receive_indirect > 0.5;
	return o;
}

public float4 evaluate_forward(ForwardInput input, MaterialParams p)
{
	float3 n = normalize_or(input.normal_ws, float3(0.0, 0.0, 1.0));
	if (p.mode == 0)
	{
		return float4(yutrel_sample_indirect_diffuse(input, n), 1.0);
	}
	if (p.mode == 1)
	{
		return float4(yutrel_sample_indirect_specular(input, n, p.sample_roughness), 1.0);
	}
	if (p.mode == 2)
	{
		float3 bent_n;
		float ao = yutrel_load_ambient_occlusion(input.frag_coord.xy, n, bent_n);
		return float4(ao, yutrel_has_ambient_occlusion() ? 1.0 : 0.0, saturate(dot(bent_n, n)), 1.0);
	}
	if (p.mode == 3)
	{
		// Also exercises sparse descriptor set layout (Set 0, Set 1, Set 3 without Set 2).
		return float4(
				yutrel_has_indirect_diffuse() ? 1.0 : 0.0,
				yutrel_has_indirect_specular() ? 1.0 : 0.0,
				float(yutrel_local_light_count()) / 4.0,
				1.0);
	}
	SurfaceData s = yutrel_load_gbuffer_surface(int2(input.frag_coord.xy));
	return float4(s.material_ao, float(s.shading_model_id) / 16.0, s.roughness, 1.0);
}
