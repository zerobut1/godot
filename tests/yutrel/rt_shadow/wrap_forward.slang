// @domain(forward)
// @queue(opaque)
// @prepass(depth_test=less_equal, depth_write=true)
// @forward(depth_test=equal, depth_write=false, blend=opaque, cull=back)
// @cast_shadow(true)
import yutrel_forward;

public struct MaterialParams
{
	public float wrap = 0.5;
};

public ForwardPrepassOutput evaluate_prepass(SurfaceInput input, MaterialParams p)
{
	ForwardPrepassOutput o = default_forward_prepass(input);
	o.shadow_wrap = p.wrap;
	return o;
}

public float4 evaluate_forward(ForwardInput input, MaterialParams p)
{
	float3 n = normalize_or(input.normal_ws, float3(0.0, 0.0, 1.0));
	float wrap_lit = saturate((dot(n, input.main_light.direction) + p.wrap) / (1.0 + p.wrap));
	return float4(float3(wrap_lit * input.main_light_shadow), 1.0);
}
