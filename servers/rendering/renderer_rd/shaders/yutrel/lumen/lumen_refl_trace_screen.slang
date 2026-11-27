#include "lumen_refl_common.slang"

[[vk::binding(15)]] Texture2D<float> closest_hzb;
[[vk::binding(19)]] SamplerState point_clamp;

float interleaved_gradient_noise(float2 pixel, uint temporal_index)
{
	pixel += temporal_index * (float2(47, 17) * 0.695);
	return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}
float compute_hit_vignette_from_screen_pos(float2 ndc)
{
	float2 v = saturate(abs(ndc) * 5.0 - 4.0);
	return all(isfinite(ndc)) ? saturate(1.0 - dot(v, v)) : 0.0;
}
float2 line_box_intersect(float3 start, float3 end, float3 box_max)
{
	float3 dir = end - start;
	float3 inv = 1.0 / select(dir != 0, dir, float3(1));
	float3 a = -start * inv, b = (box_max - start) * inv;
	float3 near_t = select(dir != 0, min(a, b), float3(0));
	float3 far_t = select(dir != 0, max(a, b), float3(1));
	return saturate(float2(max(near_t.x, max(near_t.y, near_t.z)), min(far_t.x, min(far_t.y, far_t.z))));
}
float3 apply_screen_space_ray_bias(float3 world, float3 normal, float2 uv, float z)
{
	float3 corner = world_from_uv(uv + 0.5 / rf.viewport_size, z);
	return world + normal * (2.0 * abs(dot(corner - world, normal)));
}
float3 hzb_uvz(float4 clip)
{
	float3 ndc = clip.xyz / clip.w;
	return float3((ndc.xy * 0.5 + 0.5) * rf.hzb_uv_factor, ndc.z);
}
uint2 pixel_from_uv(float2 uv)
{
	return uint2(clamp(uv * rf.viewport_size, 0.0, float2(rf.viewport_size - 1u)));
}
float full_res_z(float2 hzb_uv)
{
	return scene_depth.Load(int3(rf.viewport_origin + pixel_from_uv(hzb_uv * rf.hzb_inv_uv_factor), 0));
}
float linear_depth(float2 uv, float device_z)
{
	float4 clip = float4(uv * 2.0 - 1.0, device_z, 1);
	return dot(depth_plane_coeffs(frame), clip) / max(dot(frame.inv_view_projection[3], clip), 1e-20);
}
struct ScreenTraceHit
{
	bool hit;
	float3 uvz, last_visible_uvz;
};
ScreenTraceHit trace_hzb(float3 origin, float3 direction, float max_distance)
{
	float3 start = hzb_uvz(mul_4x4(frame.view_projection, float4(origin, 1)));
	float view_ray_z = -dot(direction, frame.camera_forward.xyz);
	float ray_end_dist = max_distance;
	if (frame.camera_forward.w == 0 && view_ray_z < 0)
		ray_end_dist = min(-0.99 * max(view_depth(origin), 0.0) / view_ray_z, max_distance);
	float3 end = hzb_uvz(mul_4x4(frame.view_projection, float4(origin + direction * ray_end_dist, 1)));
	end = lerp(start, end, line_box_intersect(start, end, float3(rf.hzb_uv_factor, 1)).y);

	float3 dir = end - start;
	float3 inv_dir = 1.0 / select(dir != 0, dir, float3(1));
	float2 floor_offset = select(dir.xy < 0, float2(-0.005), float2(1.005));
	int mip = -1;
	float2 texel_size = 0.5 * rf.hzb_base_texel_size;
	float2 plane = (floor(start.xy / texel_size) + floor_offset) * texel_size;
	// A parallel ray never crosses this axis' boundary.
	float2 times = select(dir.xy != 0, (plane - start.xy) * inv_dir.xy, float2(3.402823466e38));
	float current_t = min(times.x, times.y);
	float last_above_t = 0;
	float3 ray_uv = start + min(current_t, 1.0) * dir;
	uint num_iterations = 0;
	while (mip >= -1 && num_iterations < SPG_SCREEN_TRACE_ITERATIONS && current_t < 1.0)
	{
		texel_size = exp2(float(mip)) * rf.hzb_base_texel_size;
		plane = (floor(ray_uv.xy / texel_size) + floor_offset) * texel_size;
		float tile_z = mip < 0 ? full_res_z(ray_uv.xy) : closest_hzb.SampleLevel(point_clamp, ray_uv.xy, float(mip));
		times = select(dir.xy != 0, (plane - start.xy) * inv_dir.xy, float2(3.402823466e38));
		float t_z = dir.z < 0 ? (tile_z - start.z) * inv_dir.z : 1.0;
		float t = min(min(times.x, times.y), t_z);
		bool above = ray_uv.z > tile_z;
		bool skip = above && t != t_z;
		if (skip)
			last_above_t = t;
		if (above)
			current_t = t;
		ray_uv = start + min(current_t, 1.0) * dir;
		mip += skip ? 1 : -1;
		++num_iterations;
	}
	ray_uv = start + (num_iterations > 0 ? min(current_t, 1.0) : 0.0) * dir;
	ScreenTraceHit result = {};
	if (mip < -1 && current_t < 1.0)
	{
		float2 uv = ray_uv.xy * rf.hzb_inv_uv_factor;
		float surface_z = linear_depth(uv, full_res_z(ray_uv.xy));
		float ray_z = linear_depth(uv, ray_uv.z);
		result.hit = ray_z - surface_z < SPG_SCREEN_TRACE_DEPTH_THICKNESS * rf.depth_thickness_scale * max(surface_z, 1e-7);
		if (!result.hit)
			ray_uv = start + last_above_t * dir;
	}
	result.uvz = float3(ray_uv.xy * rf.hzb_inv_uv_factor, ray_uv.z);
	float3 last_visible = start + saturate(last_above_t) * dir;
	result.last_visible_uvz = float3(last_visible.xy * rf.hzb_inv_uv_factor, last_visible.z);
	return result;
}
[[vk::binding(8)]] Texture2D<float> ray_depth;
[[vk::binding(9)]] Texture2D<float4> ray_buffer;
[[vk::binding(10)]] [[vk::image_format("r16ui")]] Texture2D<uint> ray_trace_distance;
[[vk::binding(11)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> out_trace_radiance;
[[vk::binding(12)]] [[vk::image_format("r32f")]] RWTexture2D<float> out_trace_hit;
[[vk::binding(16)]] Texture2D<float4> prev_color;
[[vk::binding(17)]] Texture2D<float> prev_depth;
[[vk::binding(18)]] Texture2D<float4> velocity;

[shader("compute")]
[numthreads(8, 8, 1)]
void trace_screen(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	uint2 px = tile_origin(group) + lane.xy;
	if (rf.screen_traces_enabled == 0 || any(px >= rf.viewport_size) || ray_depth[px] <= 0)
		return;
	float2 uv = pixel_uv(px);
	float z = scene_depth[rf.viewport_origin + px];
	float3 world = world_from_uv(uv, z);
	float3 origin = apply_screen_space_ray_bias(world, normal_at(px), uv, z);
	float4 clip = mul_4x4(frame.view_projection, float4(origin,1));
	if (clip.w <= 0 || any(abs(clip.xy) > clip.w))
		return;
	bool use_rc;
	float limit = unpack_ray_trace_distance(ray_trace_distance[px], use_rc);
	ScreenTraceHit result = trace_hzb(origin, normalize(ray_buffer[px].xyz), limit);
	bool hit = result.hit;
	if (hit)
	{
		uint2 hit_px = rf.viewport_origin + pixel_from_uv(result.uvz.xy);
		float surface_z = scene_depth[hit_px];
		float3 motion = velocity[hit_px].xyz;
		LumenHistoryReprojection reproj = lumen_reproject_history_uvz(result.uvz.xy, surface_z, surface_z, motion,
				float2(rf.viewport_origin), float2(rf.viewport_size), frame);
		float noise = interleaved_gradient_noise(float2(px) + 0.5, rf.frame_index_mod8);
		float vignette = min(compute_hit_vignette_from_screen_pos(result.uvz.xy * 2 - 1), compute_hit_vignette_from_screen_pos(reproj.uv * 2 - 1));
		hit = reproj.valid && reproj.device_z > 0.0 && vignette >= noise && all(reproj.uv >= 0.0) && all(reproj.uv < 1.0);
		if (hit)
		{
			uint2 prev_px = pixel_from_uv(reproj.uv);
			float history_z = prev_depth[prev_px];
			hit = history_z > 0 && abs(history_z - reproj.device_z) < SPG_HISTORY_DEPTH_THICKNESS * rf.depth_thickness_scale * lerp(0.5, 2.0, noise);
			if (hit)
				out_trace_radiance[px] = float4(clamp_ray_intensity(prev_color[prev_px].rgb * (frame.pre_exposure / max(frame.prev_pre_exposure, 1e-6))), 0);
		}
	}
	float3 uvz = result.hit && !hit ? result.last_visible_uvz : result.uvz;
	float distance = length(world_from_uv(uvz.xy, uvz.z) - world) + (hit ? 0.0 : 2.0 * UE_TO_METERS);
	out_trace_hit[px] = encode_ray_distance(min(distance, limit), hit);
}
