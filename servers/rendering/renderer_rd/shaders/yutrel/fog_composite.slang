import common;
import fog_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] ConstantBuffer<FogUniforms> fog;
[[vk::binding(2, 0)]] Texture2D<float> scene_depth;
[[vk::binding(3, 0)]] Texture3D<float4> inscatter_3d;
[[vk::binding(4, 0)]] Texture3D<float4> transmittance_3d;
[[vk::binding(5, 0)]] Texture3D<float4> ap_volume;
[[vk::binding(6, 0)]] SamplerState linear_clamp;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target0
{
	float depth = scene_depth.Load(int3(int2(position.xy), 0));
	bool is_sky = depth <= 0.0;
	if (is_sky && (fog.grid_size_flags.w & FOG_FLAG_AFFECTS_SKY) == 0u)
	{
		discard;
	}

	float2 vp_uv = (position.xy - frame.viewport_origin) * frame.inv_viewport_size;
	float3 world_pos = float3(0.0);
	float3 sky_ray_dir = -frame.camera_forward.xyz;
	if (is_sky)
	{
		if (frame.camera_forward.w == 0.0)
		{
			float3 p = reconstruct_world_position(position.xy, 0.5, frame);
			sky_ray_dir = normalize_or(p - frame.camera_position.xyz, sky_ray_dir);
		}
	}
	else
	{
		world_pos = reconstruct_world_position(position.xy, depth, frame);
	}

	FogResult res = evaluate_fog_at_world_pos(world_pos, vp_uv, is_sky, sky_ray_dir, frame, fog, inscatter_3d, transmittance_3d, ap_volume, linear_clamp);
	// Blend state is ONE + SRC_ALPHA * DST -> dst = res.inscatter + dst * T_scalar.
	float scalar_t = saturate(dot(res.transmittance, float3(0.333333)));
	return float4(res.inscatter, scalar_t);
}
