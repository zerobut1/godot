import common;
import fog_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> vf_frame;
[[vk::binding(1, 0)]] ConstantBuffer<FogUniforms> vf_fog;
[[vk::binding(2, 0)]] Texture2D<float4> vf_stbn;
[[vk::binding(3, 0)]] Texture2D<float4> vf_heightmap;
[[vk::binding(4, 0)]] StructuredBuffer<FogVolumeGPU> vf_volumes;
[[vk::binding(5, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> vf_vbuffer_a;
[[vk::binding(6, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> vf_vbuffer_b;
[[vk::binding(7, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> vf_vbuffer_c;
[[vk::binding(8, 0)]] RWTexture3D<float4> vf_vbuffer_emissive;
[[vk::binding(9, 0)]] SamplerState vf_linear_repeat;
[[vk::binding(10, 0)]] SamplerState vf_linear_clamp;
[[vk::binding(11, 0)]] Texture2D<float> vf_furthest_hzb;

[shader("compute")]
[numthreads(4, 4, 4)]
void compute_main(uint3 cell : SV_DispatchThreadID)
{
	if (any(cell >= vf_fog.grid_size_flags.xyz))
		return;
	if (fog_froxel_is_occluded(cell, vf_frame, vf_fog, vf_furthest_hzb))
		return;

	// Match UE 5.8.4 VolumetricFog MaterialSetupCS: evaluate medium density/volumes at
	// unjittered froxel cell centers so steep heightmaps and fog volume edges stay temporally
	// rock-solid; STBN sub-froxel jitter is applied only in the lighting/shadow injection pass.
	float linear_depth, d_front, d_back;
	float3 world_pos = fog_froxel_world_pos(cell, float3(0.5, 0.5, 0.5), vf_fog, linear_depth);
	float3 p_front = fog_froxel_world_pos(cell, float3(0.5, 0.5, 0.0), vf_fog, d_front);
	float3 p_back = fog_froxel_world_pos(cell, float3(0.5, 0.5, 1.0), vf_fog, d_back);
	float view_dist = length(world_pos - vf_frame.camera_position.xyz);

	VolumetricFogSample s = evaluate_builtin_volumetric_medium(world_pos, p_front, p_back, view_dist, vf_fog, vf_heightmap, vf_linear_clamp, vf_volumes);

	float3 mie = clamp(sanitize_finite(s.mie_scattering), 0.0, 65504.0);
	float3 ray = clamp(sanitize_finite(s.rayleigh_scattering), 0.0, 65504.0);
	float3 abs_c = clamp(sanitize_finite(s.absorption), 0.0, 65504.0);
	float3 em = clamp(sanitize_finite(s.emissive), 0.0, 65504.0);
	float phase_g = clamp(isfinite(s.phase_g) ? s.phase_g : 0.0, -0.95, 0.95);
	float lf_weight = saturate(isfinite(s.light_function_weight) ? s.light_function_weight : 1.0);
	float main_scale = clamp(isfinite(s.main_light_scale) ? s.main_light_scale : 1.0, 0.0, 65504.0);

	vf_vbuffer_a[cell] = float4(mie, phase_g);
	vf_vbuffer_b[cell] = float4(ray, lf_weight);
	vf_vbuffer_c[cell] = float4(abs_c, main_scale);
	vf_vbuffer_emissive[cell] = float4(em, 0.0);
}
