// @domain(forward)
// @queue(opaque)
// @prepass(depth_test=less_equal, depth_write=true)
// @forward(depth_test=equal, depth_write=false, blend=opaque, cull=off)
// @cast_shadow(false)
import yutrel_forward;

public struct MaterialParams
{
	public float3 tint = float3(1.0, 1.0, 1.0);
};

public float4 evaluate_forward(ForwardInput input, MaterialParams p)
{
	return float4(input.instance.instance_color.rgb * p.tint, 1.0);
}
