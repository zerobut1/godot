// @domain(forward)
// @queue(opaque)
// @prepass(stencil_ref=16, stencil_comp=always, stencil_pass=replace)
// @forward(depth_test=equal, depth_write=false, blend=opaque, cull=back)
// @cast_shadow(true)
import yutrel_forward;

public struct MaterialParams
{
	public float3 albedo = float3(0.2, 0.85, 0.35);
	public float extrude = 0.0;
};

public VertexTransformOutput evaluate_vertex(VertexTransformInput input, MaterialParams p)
{
	VertexTransformInput mod_in = input;
	mod_in.position_os = input.position_os + input.normal_os * p.extrude;
	mod_in.prev_position_os = input.prev_position_os + input.normal_os * p.extrude;
	return default_vertex_transform(mod_in);
}

public float4 evaluate_forward(ForwardInput input, MaterialParams p)
{
	float3 n = normalize_or(input.normal_ws, float3(0.0, 0.0, 1.0));
	float ndotl = input.light_count > 0 ? saturate(dot(n, input.main_light.direction)) : 1.0;
	float3 lit = p.albedo * (0.25 + 0.75 * ndotl * input.main_light_shadow);
	return float4(lit, 1.0);
}
