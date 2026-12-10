// @domain(forward)
// @queue(opaque)
// @prepass(color_write=false, depth_test=less_equal, depth_write=false, stencil_ref=64, stencil_comp=always, stencil_pass=replace)
// @forward(enabled=false)
// @cast_shadow(false)
import yutrel_forward;

public struct MaterialParams
{
	public float dummy = 1.0;
};
