__exported import lumen_screen_probe_common;

[[vk::binding(15)]] public Texture2D<float> closest_hzb;
[[vk::binding(19)]] public SamplerState point_clamp;

public float interleaved_gradient_noise(float2 pixel, uint temporal_index)
{
	pixel += temporal_index * (float2(47, 17) * 0.695);
	return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}
public float compute_hit_vignette_from_screen_pos(float2 ndc)
{
	float2 v = saturate(abs(ndc) * 5.0 - 4.0);
	return all(isfinite(ndc)) ? saturate(1.0 - dot(v, v)) : 0.0;
}
public float2 line_box_intersect(float3 start, float3 end, float3 box_max)
{
	float3 dir = end - start;
	float3 inv = 1.0 / select(dir != 0, dir, float3(1));
	float3 a = -start * inv, b = (box_max - start) * inv;
	float3 near_t = select(dir != 0, min(a, b), float3(0));
	float3 far_t = select(dir != 0, max(a, b), float3(1));
	return saturate(float2(max(near_t.x, max(near_t.y, near_t.z)), min(far_t.x, min(far_t.y, far_t.z))));
}
public float3 apply_screen_space_ray_bias(float3 world, float3 normal, float2 uv, float z)
{
	float3 corner = world_from_uv(uv + 0.5 / sp.viewport_size, z);
	return world + normal * (2.0 * abs(dot(corner - world, normal)));
}
public float3 hzb_uvz(float4 clip)
{
	float3 ndc = clip.xyz / clip.w;
	return float3((ndc.xy * 0.5 + 0.5) * sp.hzb_uv_factor, ndc.z);
}
public uint2 pixel_from_uv(float2 uv)
{
	return uint2(clamp(uv * sp.viewport_size, 0.0, float2(sp.viewport_size - 1u)));
}
public float full_res_z(float2 hzb_uv)
{
	return scene_depth.Load(int3(sp.viewport_origin + pixel_from_uv(hzb_uv * sp.hzb_inv_uv_factor), 0));
}
public float linear_depth(float2 uv, float device_z)
{
	float4 clip = float4(uv * 2.0 - 1.0, device_z, 1);
	return dot(depth_plane_coeffs(frame), clip) / max(dot(frame.inv_view_projection[3], clip), 1e-20);
}
public struct ScreenTraceHit
{
	public bool hit, uncertain;
	public float3 uvz, last_visible_uvz;
};
public ScreenTraceHit trace_hzb(float3 origin, float3 direction, float max_distance, uint certainty_steps)
{
	float3 start = hzb_uvz(mul_4x4(frame.view_projection, float4(origin, 1)));
	float view_ray_z = -dot(direction, frame.camera_forward.xyz);
	float ray_end_dist = max_distance;
	if (frame.camera_forward.w == 0 && view_ray_z < 0)
		ray_end_dist = min(-0.99 * max(view_depth(origin), 0.0) / view_ray_z, max_distance);
	float3 end = hzb_uvz(mul_4x4(frame.view_projection, float4(origin + direction * ray_end_dist, 1)));
	end = lerp(start, end, line_box_intersect(start, end, float3(sp.hzb_uv_factor, 1)).y);

	float3 dir = end - start;
	float3 inv_dir = 1.0 / select(dir != 0, dir, float3(1));
	float2 floor_offset = select(dir.xy < 0, float2(-0.005), float2(1.005));
	int mip = -1;
	float2 texel_size = 0.5 * sp.hzb_base_texel_size;
	float2 plane = (floor(start.xy / texel_size) + floor_offset) * texel_size;
	// A parallel ray never crosses this axis' boundary.
	float2 times = select(dir.xy != 0, (plane - start.xy) * inv_dir.xy, float2(3.402823466e38));
	float current_t = min(times.x, times.y);
	float last_above_t = 0;
	float3 ray_uv = start + min(current_t, 1.0) * dir;
	uint num_iterations = 0;
	while (mip >= -1 && num_iterations < SPG_SCREEN_TRACE_ITERATIONS && current_t < 1.0)
	{
		texel_size = exp2(float(mip)) * sp.hzb_base_texel_size;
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
		float2 uv = ray_uv.xy * sp.hzb_inv_uv_factor;
		float surface_z = linear_depth(uv, full_res_z(ray_uv.xy));
		float ray_z = linear_depth(uv, ray_uv.z);
		result.hit = ray_z - surface_z < SPG_SCREEN_TRACE_DEPTH_THICKNESS * sp.depth_thickness_scale * max(surface_z, 1e-7);
		if (!result.hit)
			ray_uv = start + last_above_t * dir;
	}
	if (result.hit && certainty_steps > 0)
	{
		float dir_len = length(dir.xy);
		float rem_len = length(end.xy - ray_uv.xy);
		if (dir_len > 1e-20 && rem_len > 1e-20)
		{
			// Normalize dir.xy so certainty_steps always marches certainty_steps HZB mip-0 texels
			// along the screen ray regardless of how short max_distance is (e.g. Radiance Cache limit).
			float2 unit_dir_xy = dir.xy / dir_len;
			float t = min(length(unit_dir_xy * sp.hzb_base_texel_size * float(certainty_steps)) / rem_len, 1.0);
			for (uint i = 0; i < certainty_steps; ++i)
			{
				float3 sample_uv = lerp(ray_uv, end, (float(i) / float(certainty_steps)) * t);
				if (all(sample_uv.xy > 0) && all(sample_uv.xy < sp.hzb_uv_factor))
					result.uncertain = result.uncertain || sample_uv.z > closest_hzb.SampleLevel(point_clamp, sample_uv.xy, 0);
			}
		}
	}
	result.uvz = float3(ray_uv.xy * sp.hzb_inv_uv_factor, ray_uv.z);
	float3 last_visible = start + last_above_t * dir;
	result.last_visible_uvz = float3(last_visible.xy * sp.hzb_inv_uv_factor, last_visible.z);
	return result;
}
