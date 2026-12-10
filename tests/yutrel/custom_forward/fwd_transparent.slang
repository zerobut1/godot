// @domain(forward)
// @queue(transparent)
// @prepass(enabled=false)
// @forward(depth_test=less_equal, depth_write=false, blend=alpha, cull=off)
// @cast_shadow(false)
import yutrel_forward;

public struct MaterialParams
{
	public float3 color = float3(0.0, 1.0, 0.0);
	public float alpha = 0.5;
};

public float4 evaluate_forward(ForwardInput input, MaterialParams p)
{
	return float4(p.color, p.alpha);
}
