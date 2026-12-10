__exported import yutrel_material;

// Input passed to user-defined `evaluate_sky(SkyInput input, MaterialParams params)`.
// Note: Custom sky shaders execute in both screen fragment and IBL cubemap compute passes,
// so sample Tex2D / Tex2DArray / Tex3D with SampleLevel(), SampleGrad(), or Load().
public struct SkyInput
{
	public float3 view_dir; // Normalized world-space ray direction.
	public float3 camera_pos; // Camera world-space position.
	public float3 sun_dir; // Unit vector pointing toward the primary directional light.
	public float3 sun_color; // Primary directional light linear radiance (color * energy, or 0 if none).
	public float sun_cos_half_angle; // Cosine of the primary sun angular half-angle.
	public float time; // Elapsed time in seconds.
	public uint frame_index; // Frame counter.
	public float2 screen_uv; // Viewport UV on screen; (0.5, 0.5) during IBL cubemap capture.
	public bool has_sun; // True when a scene DirectionalLight3D drives sun_dir / sun_color.
	public bool is_ibl_capture; // True when baking the IBL / Lumen / reflection cubemap.
	public SamplerState sampler; // Linear repeat sampler.
	public SamplerState linear_clamp; // Linear clamp-to-edge sampler.
};

public float3 sky_to_rgb(float3 color)
{
	return color;
}

public float3 sky_to_rgb(float4 color)
{
	return color.rgb;
}
