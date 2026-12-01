// @domain(forward)
// @queue(opaque)
// @prepass(depth_test=less_equal, depth_write=true)
// @forward(depth_test=equal, depth_write=false, blend=opaque, cull=back)
// @cast_shadow(false)
import yutrel_forward;

public struct MaterialParams
{
	public float3 aux_values = float3(0.333333, 0.666667, 0.25);
};

public ForwardPrepassOutput evaluate_prepass(SurfaceInput input, MaterialParams p)
{
	ForwardPrepassOutput o = default_forward_prepass(input);
	o.aux = float4(p.aux_values, 1.0);
	return o;
}

public float4 evaluate_forward(ForwardInput input, MaterialParams p)
{
	int2 px = int2(input.frag_coord.xy);
	float4 aux = yutrel_load_prepass_aux(px);
	float d_here = yutrel_load_scene_depth(px);
	float d_bg = yutrel_load_scene_depth(px + int2(65, 0));
	float depth_ok = (d_here > 0.05 && d_bg < 0.0001) ? 1.0 : 0.0;
	return float4(aux.r, aux.g, depth_ok, 1.0);
}
