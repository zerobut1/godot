import common;
import lumen_common;
import lumen_tv_sh;

#ifndef LIGHTING_FORMAT
#define LIGHTING_FORMAT "r11g11b10f"
#endif

struct LumenTranslucencyVolumeUniforms
{
	uint3 grid_size;
	uint rc_clipmap_bias;
	float3 grid_z_params;
	float history_weight;
	float3 frame_jitter_offset;
	uint history_valid;
	float4 unjittered_inv_view_projection[4];
	float4 depth_params;
	float2 hzb_uv_factor;
	float hzb_mip_level, hzb_max_mip;
	float3 prev_camera_forward;
	uint hzb_enabled;
	float3 sky_params;
	float sky_prefilter_max_mip;
	float3 quantization_error;
	float sky_light_leaking;
	float max_trace_distance;
	uint direction_frame, frame_index_mod8, padding;
};
[[vk::binding(0)]] ConstantBuffer<LumenTranslucencyVolumeUniforms> tv;
[[vk::binding(1)]] ConstantBuffer<FrameData> frame;
[[vk::binding(2)]] Texture2D<float> furthest_hzb;
[[vk::binding(3)]] SamplerState point_clamp;

float compute_depth_from_z_slice(float z_slice)
{
	return (exp2(z_slice / tv.grid_z_params.z) - tv.grid_z_params.y) / tv.grid_z_params.x;
}

float compute_z_slice_from_depth(float depth)
{
	return log2(max(depth * tv.grid_z_params.x + tv.grid_z_params.y, 1.0)) * tv.grid_z_params.z;
}

float linear_depth_to_device_z(float d)
{
	return (-tv.depth_params.x * d + tv.depth_params.y) / max(-tv.depth_params.z * d + tv.depth_params.w, 1e-20);
}

float device_z_to_linear_depth(float z)
{
	return (tv.depth_params.y - z * tv.depth_params.w) / max(tv.depth_params.x - z * tv.depth_params.z, 1e-20);
}

float3 compute_froxel_world_position(uint3 cell, float3 offset, out float scene_depth)
{
	float2 uv = (float2(cell.xy) + offset.xy) / float2(tv.grid_size.xy);
	scene_depth = max(compute_depth_from_z_slice(float(cell.z) + offset.z), 0.005);
	float4 world = mul_4x4(tv.unjittered_inv_view_projection, float4(uv * 2.0 - 1.0, linear_depth_to_device_z(scene_depth), 1.0));
	return world.xyz / world.w;
}

bool is_froxel_visible(uint3 cell)
{
	if (tv.hzb_enabled == 0)
		return true;
	float2 uv = ((float2(cell.xy) + 0.5) / float2(tv.grid_size.xy)) * tv.hzb_uv_factor;
	float device_z = furthest_hzb.SampleLevel(point_clamp, uv, min(tv.hzb_mip_level + 1.0, tv.hzb_max_mip));
	return compute_depth_from_z_slice(max(float(cell.z) - 1.0, 0.0)) < device_z_to_linear_depth(device_z);
}

void apply_depth_constraints_to_offset(uint3 cell, inout float3 offset, Texture2D<float> scene_depth)
{
	float d;
	float3 world = compute_froxel_world_position(cell, offset, d);
	float4 clip = mul_4x4(frame.view_projection, float4(world, 1));
	float2 uv = clip.xy / clip.w * 0.5 + 0.5;
	int2 size = int2(round(1.0 / frame.inv_viewport_size));
	int2 px = int2(frame.viewport_origin) + clamp(int2(uv * size), int2(0), size - 1);
	float opaque_depth = device_z_to_linear_depth(scene_depth.Load(int3(px, 0)));
	float delta = compute_z_slice_from_depth(opaque_depth) - TV_DEPTH_BUFFER_OFFSET - (float(cell.z) + offset.z);
	if (delta < 0 && delta > -TV_DEPTH_BUFFER_OFFSET_THRESHOLD)
		offset.z += delta;
}

uint3 volume_noise_seed(uint3 tid, uint slice)
{
	return uint3(tid.xy, slice * 8 + tv.frame_index_mod8);
}
