// @domain(deferred)
import yutrel_material;

public struct MaterialParams
{
	public float4 base_color; // @color
	public float4 offset_curr;
	public float4 offset_prev;
	public float time_amp;
	public float tex_disp_scale;
	public float use_alpha_mask;
	public float alpha_val;
	public Tex2D disp_tex;
	public Tex2D alpha_tex;
};

public MaterialVertexOutput evaluate_vertex(MaterialVertexInput input, MaterialParams params)
{
	MaterialVertexOutput o = default_material_vertex(input);
	float tex_disp = 0.0;
	if (params.disp_tex.is_bound() && params.tex_disp_scale != 0.0)
	{
		tex_disp = params.disp_tex.SampleLevel(input.sampler, input.uv0, 0.0).r * params.tex_disp_scale;
	}
	float3 curr_time_disp = float3(0.0);
	float3 prev_time_disp = float3(0.0);
	if (params.time_amp != 0.0)
	{
		float w = 6.0;
		curr_time_disp = float3(sin(input.frame.time * w), cos(input.frame.time * w), 0.0) * params.time_amp;
		prev_time_disp = float3(sin(input.frame.prev_time * w), cos(input.frame.prev_time * w), 0.0) * params.time_amp;
	}
	o.world_pos += params.offset_curr.xyz + float3(tex_disp, 0.0, 0.0) + curr_time_disp;
	o.prev_world_pos += params.offset_prev.xyz + float3(tex_disp, 0.0, 0.0) + prev_time_disp;
	return o;
}

public StandardSurface evaluate_material(SurfaceInput input, MaterialParams params)
{
	StandardSurface s = default_standard(input);
	s.base_color = params.base_color.rgb;
	s.roughness = 0.85;
	s.metallic = 0.0;
	float a = params.alpha_val;
	if (params.use_alpha_mask > 0.5 && params.alpha_tex.is_bound())
	{
		a = params.alpha_tex.Sample(input.sampler, input.uv0).r;
	}
	s.alpha = a;
	return s;
}
