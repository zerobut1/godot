import common;
import ibl_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] TextureCube<float4> source_cubemap;
[[vk::binding(2, 0)]] SamplerState cube_sampler;

struct SkyboxParams
{
	float intensity;
	float sin_rot;
	float cos_rot;
};
[[vk::push_constant]] ConstantBuffer<SkyboxParams> params;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

struct SkyTargets
{
	float4 color : SV_Target0;
	float4 velocity : SV_Target1;
};

[shader("fragment")]
[earlydepthstencil]
SkyTargets fragment_main(float4 position : SV_Position)
{
	SkyTargets result;
	result.velocity = float4(0.0);
	float3 ray = -frame.camera_forward.xyz;
	if (frame.camera_forward.w == 0.0)
	{
		float3 world = reconstruct_world_position(position.xy, 0.5, frame);
		ray = normalize_or(world - frame.camera_position.xyz, ray);
		result.velocity = float4(motion_vector(mul_4x4(frame.unjittered_view_projection, float4(ray, 0)),
				mul_4x4(frame.prev_unjittered_view_projection, float4(ray, 0))), 0.0, 0.0);
	}
	ray = inverse_sky_rotation(ray, params.sin_rot, params.cos_rot);
	float3 color = source_cubemap.SampleLevel(cube_sampler, ray, 0.0).rgb * params.intensity;
	result.color = float4(clamp(sanitize_finite(color), 0.0, 65504.0), 0.0);
	return result;
}
