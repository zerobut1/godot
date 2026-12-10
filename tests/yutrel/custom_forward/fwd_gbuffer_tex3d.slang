// @domain(forward)
// @queue(pre_transparent)
// @prepass(enabled=false)
// @forward(depth_test=less_equal, depth_write=false, blend=opaque, cull=off)
// @cast_shadow(false)
import yutrel_forward;

public struct MaterialParams
{
	public int mode = 0;
	public float slice_z = 0.125;
	public Tex3D volume_tex;
};

public float4 evaluate_forward(ForwardInput input, MaterialParams p)
{
	int2 px = int2(input.frag_coord.xy);
	if (p.mode == 0)
	{
		SurfaceData bg = yutrel_load_gbuffer_surface(px);
		return float4(bg.base_color, 1.0);
	}
	if (p.mode == 1)
	{
		SurfaceData bg = yutrel_load_gbuffer_surface(px);
		return float4(bg.normal_ws * 0.5 + 0.5, 1.0);
	}
	if (p.mode == 2)
	{
		SurfaceData bg = yutrel_load_gbuffer_surface(px);
		return float4(bg.roughness, bg.metallic, bg.specular, 1.0);
	}
	if (p.mode == 3)
	{
		float sh = yutrel_load_shadow_mask(px);
		return float4(sh, sh, sh, 1.0);
	}
	if (p.mode == 4)
	{
		float3 c = p.volume_tex.Sample(input.sampler, float3(0.5, 0.5, p.slice_z)).rgb;
		return float4(c, 1.0);
	}
	uint w, h, d;
	p.volume_tex.GetDimensions(w, h, d);
	float bound = p.volume_tex.is_bound() ? 1.0 : 0.0;
	return float4(bound, float(d) / 16.0, p.volume_tex.SampleLevel(input.sampler, float3(0.5, 0.5, p.slice_z), 0.0).r, 1.0);
}
