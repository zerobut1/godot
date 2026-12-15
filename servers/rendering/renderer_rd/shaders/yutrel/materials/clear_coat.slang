import yutrel_material;

public struct MaterialParams
{
	// @group("Shading")
	public bool vertex_color_use_as_albedo = false;
	public bool vertex_color_is_srgb = false;

	// @group("Base Color")
	// @color
	public float4 base_color = float4(1.0, 1.0, 1.0, 1.0);
	// @srgb
	public Tex2D base_color_texture;

	// @group("Metallic")
	// @range(0, 1, 0.01)
	public float metallic = 0.0;
	public Tex2D metallic_texture;
	// @enum("Red,Green,Blue,Alpha")
	public int metallic_channel = 2;

	// @group("Roughness")
	// @range(0, 1, 0.01)
	public float roughness = 1.0;
	public Tex2D roughness_texture;
	// @enum("Red,Green,Blue,Alpha,Gray")
	public int roughness_channel = 1;

	// @group("Specular")
	// @range(0, 1, 0.01)
	public float specular = 0.5;

	// @group("Normal")
	// @normal
	public Tex2D normal_texture;
	// @range(-16, 16, 0.01, or_less, or_greater)
	public float normal_scale = 1.0;

	// @group("Occlusion")
	public Tex2D occlusion_texture;
	// @range(0, 1, 0.01)
	public float occlusion_strength = 1.0;
	// @enum("Red,Green,Blue,Alpha")
	public int occlusion_channel = 0;

	// @group("Clear Coat")
	// @range(0, 1, 0.01)
	public float clear_coat = 1.0;
	public Tex2D clear_coat_texture;
	// @enum("Red,Green,Blue,Alpha")
	public int clear_coat_channel = 0;
	// @range(0, 1, 0.01)
	public float clear_coat_roughness = 0.1;
	public Tex2D clear_coat_roughness_texture;
	// @enum("Red,Green,Blue,Alpha,Gray")
	public int clear_coat_roughness_channel = 1;
	// @normal
	public Tex2D clear_coat_normal_texture;
	// @range(-16, 16, 0.01, or_less, or_greater)
	public float clear_coat_normal_scale = 1.0;
	public bool clear_coat_inherit_base_normal = false;

	// @group("Emissive")
	// @color
	public float3 emissive_color = float3(0.0, 0.0, 0.0);
	// @range(0, 16, 0.01, or_greater)
	public float emissive_strength = 1.0;
	// @srgb
	public Tex2D emissive_texture;
	// @enum("Multiply,Add")
	public int emission_operator = 0;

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

public ClearCoatSurface evaluate_material(SurfaceInput input, MaterialParams p)
{
	float2 uv = input.uv0 * p.uv_scale + p.uv_offset;

	float4 albedo = p.base_color_texture.is_bound() ? p.base_color_texture.Sample(input.sampler, uv) : float4(1.0);
	float4 base = p.base_color * albedo;
	if (p.vertex_color_use_as_albedo)
	{
		float4 vc = input.vertex_color * input.instance_color;
		if (p.vertex_color_is_srgb)
			vc.rgb = srgb_to_linear(vc.rgb);
		base *= vc;
	}

	float3 geom_normal_ws = normalize_or(input.normal_ws, float3(0, 0, 1));
	float3 normal_ws = geom_normal_ws;
	if (p.normal_texture.is_bound() && dot(input.tangent_ws, input.tangent_ws) > 1e-12)
	{
		normal_ws = normalize_or(apply_normal_map(input, p.normal_texture.Sample(input.sampler, uv).rg, p.normal_scale), geom_normal_ws);
	}

	bool has_roughness_tex = p.roughness_texture.is_bound();
	bool need_metallic_tex = p.metallic_texture.is_bound() && p.metallic > 0.0;
	bool need_ao_tex = p.occlusion_texture.is_bound() && p.occlusion_strength > 0.0;
	bool metallic_shares_r = has_roughness_tex && p.metallic_texture.slot() == p.roughness_texture.slot();
	bool ao_shares_r = has_roughness_tex && p.occlusion_texture.slot() == p.roughness_texture.slot();

	float4 roughness_sample = float4(1.0);
	if (has_roughness_tex && (p.roughness > 0.0 || (need_metallic_tex && metallic_shares_r) || (need_ao_tex && ao_shares_r)))
	{
		roughness_sample = p.roughness_texture.Sample(input.sampler, uv);
	}
	float4 metallic_sample = need_metallic_tex ? (metallic_shares_r ? roughness_sample : p.metallic_texture.Sample(input.sampler, uv)) : float4(1.0);
	float4 ao_sample = need_ao_tex ? (ao_shares_r ? roughness_sample : p.occlusion_texture.Sample(input.sampler, uv)) : float4(1.0);

	float cc_tex = p.clear_coat_texture.is_bound()
			? select_channel(p.clear_coat_texture.Sample(input.sampler, uv), p.clear_coat_channel)
			: 1.0;
	float ccr_tex = p.clear_coat_roughness_texture.is_bound()
			? select_channel(p.clear_coat_roughness_texture.Sample(input.sampler, uv), p.clear_coat_roughness_channel)
			: 1.0;
	float3 coat_normal_ws = p.clear_coat_inherit_base_normal ? normal_ws : geom_normal_ws;
	if (p.clear_coat_normal_texture.is_bound() && dot(input.tangent_ws, input.tangent_ws) > 1e-12)
	{
		coat_normal_ws = normalize_or(apply_normal_map(input, p.clear_coat_normal_texture.Sample(input.sampler, uv).rg, p.clear_coat_normal_scale), geom_normal_ws);
	}

	float3 emissive = p.emissive_color;
	if (p.emissive_texture.is_bound())
	{
		float3 texel = p.emissive_texture.Sample(input.sampler, uv).rgb;
		emissive = (p.emission_operator == 0) ? (emissive * texel) : (emissive + texel);
	}
	emissive *= p.emissive_strength;

	ClearCoatSurface s = default_clear_coat(input);
	s.base_color = saturate(base.rgb);
	s.normal_ws = normal_ws;
	s.roughness = saturate(p.roughness * select_channel(roughness_sample, p.roughness_channel));
	s.metallic = saturate(p.metallic * select_channel(metallic_sample, p.metallic_channel));
	s.specular = saturate(p.specular);
	s.material_ao = lerp(1.0, saturate(select_channel(ao_sample, p.occlusion_channel)), p.occlusion_strength);
	s.clear_coat = saturate(p.clear_coat * cc_tex);
	s.clear_coat_roughness = saturate(p.clear_coat_roughness * ccr_tex);
	s.clear_coat_normal_ws = coat_normal_ws;
	s.emissive = emissive;
	s.alpha = saturate(base.a);
	return s;
}
