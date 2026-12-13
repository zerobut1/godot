// Match CloudShadowProjection in volumetric_cloud_pass.h. Project parallel to
// the sun direction onto a plane with a world-space, texel-snapped XZ grid.
public struct CloudShadowProjection
{
	public float4 footprint;
	public float4 slope_layer;
};

public float sample_cloud_shadow(float3 world_m, CloudShadowProjection projection,
		Texture2D<float2> shadow_map, SamplerState linear_clamp)
{
	if (projection.footprint.w <= 0.0)
		return 1.0;

	float reference_y = min(0.0, projection.slope_layer.z);
	float2 receiver = world_m.xz - (world_m.y - reference_y) * projection.slope_layer.xy;
	float2 offset = (receiver - projection.footprint.xy) * projection.footprint.z;
	float radial = 1.0 - smoothstep(0.85, 1.0, 2.0 * length(offset));
	float above_base = saturate((world_m.y - projection.slope_layer.z) * projection.slope_layer.w);
	if (radial <= 0.0 || above_base >= 1.0)
		return 1.0;

	float2 uv = offset + 0.5;
	const float2 d = float2(1.5 / 512.0, 1.5 / 512.0);
	float2 sample_value = shadow_map.SampleLevel(linear_clamp, uv, 0.0) * 0.40
			+ shadow_map.SampleLevel(linear_clamp, uv + float2(d.x, d.y), 0.0) * 0.15
			+ shadow_map.SampleLevel(linear_clamp, uv + float2(-d.x, d.y), 0.0) * 0.15
			+ shadow_map.SampleLevel(linear_clamp, uv + float2(d.x, -d.y), 0.0) * 0.15
			+ shadow_map.SampleLevel(linear_clamp, uv + float2(-d.x, -d.y), 0.0) * 0.15;
	// For receivers within the layer estimate only the remaining optical depth.
	float transmission = above_base > 0.0 ? exp(-sample_value.g * (1.0 - above_base)) : sample_value.r;
	return lerp(1.0, saturate(transmission), radial * projection.footprint.w);
}
