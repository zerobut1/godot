import common;
import fog_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] ConstantBuffer<FogUniforms> fog;
[[vk::binding(2, 0)]] Texture2D<float> scene_depth;
[[vk::binding(3, 0)]] Texture3D<float4> inscatter_3d;
[[vk::binding(4, 0)]] Texture3D<float4> transmittance_3d;
[[vk::binding(5, 0)]] Texture3D<float4> ap_volume;
[[vk::binding(6, 0)]] SamplerState linear_clamp;
[[vk::binding(7, 0)]] Texture2D<float4> cloud_color;
[[vk::binding(8, 0)]] Texture2D<float> cloud_depth;

struct FogCompositePush { uint has_clouds; uint pad0; uint pad1; uint pad2; };
[[vk::push_constant]] ConstantBuffer<FogCompositePush> push;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

struct FogDualSrcTargets
{
	[[vk::location(0), vk::index(0)]] float4 inscatter : SV_Target0;
	[[vk::location(0), vk::index(1)]] float4 transmittance : SV_Target1;
};

[shader("fragment")]
FogDualSrcTargets fragment_main(float4 position : SV_Position)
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
	if (!is_sky && push.has_clouds != 0u)
	{
		int2 local_px = int2(position.xy - frame.viewport_origin);
		if (depth <= cloud_depth.Load(int3(local_px, 0)) + 1e-7)
		{
			float cloud_t = saturate(cloud_color.Load(int3(local_px, 0)).a);
			if (cloud_t < 0.999)
			{
				if ((fog.grid_size_flags.w & FOG_FLAG_AFFECTS_SKY) != 0u)
				{
					float3 dir = frame.camera_forward.w == 0.0 ? normalize_or(world_pos - frame.camera_position.xyz, sky_ray_dir) : sky_ray_dir;
					FogResult sky_res = evaluate_fog_at_world_pos(float3(0.0), vp_uv, true, dir, frame, fog, inscatter_3d, transmittance_3d, ap_volume, linear_clamp);
					res.inscatter = lerp(sky_res.inscatter, res.inscatter, cloud_t);
					res.transmittance = lerp(sky_res.transmittance, res.transmittance, cloud_t);
				}
				else
				{
					res.inscatter *= cloud_t;
					res.transmittance = lerp(float3(1.0), res.transmittance, cloud_t);
				}
			}
		}
	}
	// Blend state is ONE + SRC1_COLOR * DST (alpha: ZERO + SRC1_ALPHA * DST) -> dst.rgb = inscatter.rgb + dst.rgb * transmittance.rgb, dst.a *= scalar_t.
	float scalar_t = saturate(dot(res.transmittance, float3(0.333333)));
	FogDualSrcTargets out_t;
	out_t.inscatter = float4(res.inscatter, 0.0);
	out_t.transmittance = float4(res.transmittance, scalar_t);
	return out_t;
}
