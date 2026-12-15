__exported import yutrel_material;

// Input passed to user-defined `evaluate_light_function(LightFunctionInput input, MaterialParams params)`.
// Note: Light functions execute in compute passes, so sample Tex2D / Tex2DArray / Tex3D with SampleGrad(), SampleLevel(), or Load().
public struct LightFunctionInput
{
	public float3 world_pos;
	public float3 world_ddx; // World-space derivative across one screen texel or cache cell in X (for mipmapped SampleGrad).
	public float3 world_ddy; // World-space derivative across one screen texel or cache cell in Y (for mipmapped SampleGrad).
	public float3 light_dir; // Unit vector pointing toward the light.
	public float3 camera_pos;
	public float camera_distance;
	public float2 screen_uv; // Viewport UV in camera passes; (0.5, 0.5) in world-space passes (e.g. Lumen).
	public uint frame_index;
	public float time;
	public bool is_world_pass; // True when evaluating world-space lighting (e.g. Lumen World Cache).
	public SamplerState sampler; // Linear repeat sampler.
	public SamplerState linear_clamp; // Linear clamp-to-edge sampler.
};

public float light_function_to_scalar(float value)
{
	return saturate(value);
}

public float light_function_to_scalar(float3 value)
{
	return saturate(dot(value, float3(0.2126, 0.7152, 0.0722)));
}
