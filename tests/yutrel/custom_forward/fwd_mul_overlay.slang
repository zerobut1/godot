// @domain(forward)
// @queue(opaque)
// @prepass(enabled=false)
// @forward(depth_test=always, depth_write=false, blend=multiply, cull=off, stencil_ref=4, stencil_read_mask=20, stencil_comp=equal, stencil_pass=keep)
// @cast_shadow(false)
import yutrel_forward;

public struct MaterialParams
{
	public float3 tint = float3(0.25, 0.25, 0.25);
};

public float4 evaluate_forward(ForwardInput input, MaterialParams p)
{
	return float4(p.tint, 1.0);
}
