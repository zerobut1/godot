// @domain(forward)
// @queue(opaque)
// @prepass(stencil_ref=36, stencil_comp=always, stencil_pass=replace)
// @forward(depth_test=equal, depth_write=false, blend=opaque, cull=back)
// @cast_shadow(true)
import yutrel_forward;

public struct MaterialParams
{
	public float3 albedo = float3(1.0, 1.0, 1.0);
	public float unlit_mode = 0.0;
	public float ambient_scale = 0.0;
};

public float4 evaluate_forward(ForwardInput input, MaterialParams p)
{
	if (p.unlit_mode > 0.5)
	{
		return float4(p.albedo, 1.0);
	}
	float3 n = normalize_or(input.normal_ws, float3(0.0, 0.0, 1.0));
	float3 direct = float3(0.0);
	if (input.light_count > 0)
	{
		float ndotl = saturate(dot(n, input.main_light.direction));
		direct = p.albedo * input.main_light.radiance * ndotl * input.main_light_shadow;
	}
	float3 ambient = float3(0.0);
	if (input.has_ibl && p.ambient_scale > 0.0)
	{
		ambient = p.albedo * yutrel_evaluate_ambient_sh(n, input.sky_sin_rot, input.sky_cos_rot, input.sky_intensity) * p.ambient_scale;
	}
	return float4(direct + ambient, 1.0);
}
