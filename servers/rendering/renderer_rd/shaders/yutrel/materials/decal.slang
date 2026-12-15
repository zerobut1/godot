// @domain(decal)
// @decal(write_color=true, write_normal=true, write_rma=true, depth_bias=2.0, slope_bias=1.5)
import yutrel_decal;

public struct MaterialParams
{
	// @group("Base Color")
	// @color
	public float4 base_color = float4(1.0, 1.0, 1.0, 1.0);
	// @srgb
	public Tex2D base_color_texture;
	public bool use_clamp_sampler = true;
	// @range(0, 1, 0.001)
	public float alpha_discard_threshold = 0.003;

	// @group("Normal")
	public bool affect_normal = true;
	// @normal
	public Tex2D normal_texture;
	// @range(-16, 16, 0.01, or_less, or_greater)
	public float normal_scale = 1.0;
	// @range(0, 1, 0.01)
	public float normal_opacity = 1.0;

	// @group("Surface (RMA)")
	public bool affect_surface = true;
	// @range(0, 1, 0.01)
	public float roughness = 0.5;
	public Tex2D roughness_texture;
	// @enum("Red,Green,Blue,Alpha,Gray")
	public int roughness_channel = 1;
	// @range(0, 1, 0.01)
	public float metallic = 0.0;
	public Tex2D metallic_texture;
	// @enum("Red,Green,Blue,Alpha")
	public int metallic_channel = 2;
	// @range(0, 1, 0.01)
	public float specular = 0.5;
	// @range(0, 1, 0.01)
	public float surface_opacity = 1.0;

	// @group("Emission")
	// @color
	public float3 emissive_color = float3(1.0, 1.0, 1.0);
	// @range(0, 16, 0.01, or_greater)
	public float emissive_strength = 0.0;
	// @srgb
	public Tex2D emissive_texture;

	// @group("UV")
	public float2 uv_scale = float2(1.0, 1.0);
	public float2 uv_offset = float2(0.0, 0.0);
};

float select_channel(float4 s, int channel)
{
	if (channel == 0)
		return s.r;
	if (channel == 1)
		return s.g;
	if (channel == 2)
		return s.b;
	if (channel == 3)
		return s.a;
	return dot(s.rgb, float3(1.0 / 3.0));
}

public DecalOutput evaluate_decal(DecalInput input, MaterialParams p)
{
	SamplerState samp = p.use_clamp_sampler ? input.linear_clamp : input.sampler;
	float2 uv = input.uv0 * p.uv_scale + p.uv_offset;

	float4 albedo = p.base_color_texture.is_bound() ? p.base_color_texture.Sample(samp, uv) : float4(1.0);
	float4 base = p.base_color * albedo * input.vertex_color * input.instance_color;

	DecalOutput o = default_decal(input);
	o.base_color = saturate(base.rgb);
	o.alpha = saturate(base.a);
	if (o.alpha < p.alpha_discard_threshold && p.emissive_strength <= 0.0)
	{
		o.discard_pixel = true;
		return o;
	}

	if (p.affect_normal)
	{
		if (p.normal_texture.is_bound())
		{
			o.normal_ws = decal_normal_from_rg(input, p.normal_texture.Sample(samp, uv).rg, p.normal_scale);
		}
		else
		{
			o.normal_ws = input.normal_ws;
		}
		o.normal_alpha = saturate(o.alpha * p.normal_opacity);
	}
	else
	{
		o.normal_alpha = 0.0;
	}

	if (p.affect_surface)
	{
		bool has_rough_tex = p.roughness_texture.is_bound();
		bool need_metal_tex = p.metallic_texture.is_bound() && p.metallic > 0.0;
		bool metal_shares_r = has_rough_tex && p.metallic_texture.slot() == p.roughness_texture.slot();
		float4 rough_sample = has_rough_tex ? p.roughness_texture.Sample(samp, uv) : float4(1.0);
		float4 metal_sample = need_metal_tex ? (metal_shares_r ? rough_sample : p.metallic_texture.Sample(samp, uv)) : float4(1.0);
		o.roughness = saturate(p.roughness * select_channel(rough_sample, p.roughness_channel));
		o.metallic = saturate(p.metallic * select_channel(metal_sample, p.metallic_channel));
		o.specular = saturate(p.specular);
		o.rma_alpha = saturate(o.alpha * p.surface_opacity);
	}
	else
	{
		o.rma_alpha = 0.0;
	}

	if (p.emissive_strength > 0.0)
	{
		float3 em_tex = p.emissive_texture.is_bound() ? p.emissive_texture.Sample(samp, uv).rgb : float3(1.0);
		o.emissive = p.emissive_color * em_tex * p.emissive_strength;
		o.emissive_alpha = o.alpha;
	}
	else
	{
		o.emissive = float3(0.0);
		o.emissive_alpha = 0.0;
	}
	return o;
}
