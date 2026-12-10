import common;
import sky_atmosphere_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] ConstantBuffer<SkyAtmosphereParams> atmo;
[[vk::binding(2, 0)]] Texture2D<float> scene_depth;
[[vk::binding(3, 0)]] Texture3D<float4> ap_volume;
[[vk::binding(4, 0)]] SamplerState linear_clamp;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target0
{
	float depth = scene_depth.Load(int3(int2(position.xy), 0));
	// Reversed-Z: depth == 0.0 is the sky far plane (already has full atmosphere scattering).
	if (depth <= 0.0)
	{
		discard;
	}

	float3 world_pos = reconstruct_world_position(position.xy, depth, frame);
	float view_dist_km = length(world_pos - frame.camera_position.xyz) * SKY_M_TO_KM;
	float2 vp_uv = (position.xy - frame.viewport_origin) * frame.inv_viewport_size;

	float4 ap = sample_aerial_perspective(vp_uv, view_dist_km, atmo, ap_volume, linear_clamp);
	// Blend state is ONE + SRC_ALPHA * DST -> dst = ap.rgb + dst * ap.a.
	return float4(clamp(sanitize_finite(ap.rgb), 0.0, 65504.0), saturate(ap.a));
}
