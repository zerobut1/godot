import yutrel_material;

public struct MaterialParams
{
	public Tex2D albedo_tex;
	public Tex3D volume_tex;
	public float use_volume = 0.0;
};

public UnlitSurface evaluate_material(SurfaceInput input, MaterialParams p)
{
	UnlitSurface s = default_unlit(input);
	if (p.use_volume > 0.5)
	{
		s.color = p.volume_tex.Sample(input.sampler, float3(0.5, 0.5, 0.5)).rgb;
	}
	else
	{
		s.color = p.albedo_tex.Sample(input.sampler, input.uv0).rgb;
	}
	return s;
}
