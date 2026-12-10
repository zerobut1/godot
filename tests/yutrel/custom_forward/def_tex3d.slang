import yutrel_material;

public struct MaterialParams
{
	public float slice_z = 0.125;
	public Tex3D volume_tex;
};

public UnlitSurface evaluate_material(SurfaceInput input, MaterialParams p)
{
	UnlitSurface s = default_unlit(input);
	s.color = p.volume_tex.Sample(input.sampler, float3(0.5, 0.5, p.slice_z)).rgb;
	return s;
}
