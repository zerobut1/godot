import common;
import brdf;
import gbuffer;
import lumen_common;

struct SraoUniforms
{
	uint2 viewport_origin, viewport_size;
	uint2 srao_size;
	uint downsample_factor, is_ortho;
	float2 inv_viewport_size, max_screen_fraction;
	float2 uv_to_view_scale, uv_to_view_bias;
	float2 device_z_to_view_z, hzb_uv_factor;
	float3 cam_right;
	float foreground_reject_dist_fraction;
	float3 cam_screen_up;
	float foreground_reject_power;
	float3 cam_into;
	float slice_count;
	uint steps_per_slice, state_frame_index, use_hzb, padding;
};

[[vk::binding(0)]] ConstantBuffer<SraoUniforms> srao;
[[vk::binding(1)]] ConstantBuffer<FrameData> frame;
[[vk::binding(2)]] Texture2D<float4> gbuffer_c;
[[vk::binding(3)]] Texture2D<float4> gbuffer_b;
[[vk::binding(4)]] Texture2D<float> scene_depth;
[[vk::binding(5)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> out_short_range_ao;
[[vk::binding(6)]] Texture2D<float> furthest_hzb;
[[vk::binding(7)]] SamplerState point_clamp;
[[vk::binding(48)]] Texture2D<float4> blue_noise;

float3 to_view_basis(float3 direction)
{
	return float3(dot(direction, srao.cam_right), dot(direction, srao.cam_screen_up), dot(direction, srao.cam_into));
}

float3 view_position_from_uv(float2 uv, float device_z)
{
	float2 xy = uv * srao.uv_to_view_scale + srao.uv_to_view_bias;
	if (srao.is_ortho != 0)
		return float3(xy, srao.device_z_to_view_z.x * device_z + srao.device_z_to_view_z.y);
	float z = rcp(srao.device_z_to_view_z.x * device_z + srao.device_z_to_view_z.y);
	return float3(xy * z, z);
}

float3x3 build_rotation_matrix(float3 from_dir, float3 to_dir)
{
	float e = dot(from_dir, to_dir);
	if (abs(e) >= 1.0 - 0.0003)
		return float3x3(1, 0, 0, 0, 1, 0, 0, 0, 1);
	float3 v = cross(from_dir, to_dir);
	float3 hv = v / (1.0 + e);
	float xy = hv.x * v.y, xz = hv.x * v.z, yz = hv.z * v.y;
	return float3x3(e + hv.x * v.x, xy - v.z, xz + v.y,
			xy + v.z, e + hv.y * v.y, yz - v.x,
			xz - v.y, yz + v.x, e + hv.z * v.z);
}

void update_horizon(float2 sample_uv, float3 view_pos, float3 view_vector, float inv_foreground_distance,
		float low_horizon_cos, inout float horizon_cos)
{
	if (any(sample_uv <= 0.0) || any(sample_uv >= 1.0))
		return;
	float device_z;
	float2 recon_uv = sample_uv;
	if (srao.use_hzb != 0)
	{
		device_z = furthest_hzb.SampleLevel(point_clamp, sample_uv * srao.hzb_uv_factor, 0.0);
	}
	else
	{
		int2 sample_px = clamp(int2(floor(sample_uv * srao.viewport_size)), int2(0), int2(srao.viewport_size) - 1);
		device_z = scene_depth.Load(int3(uint2(sample_px) + srao.viewport_origin, 0));
		recon_uv = (float2(sample_px) + 0.5) * srao.inv_viewport_size;
	}
	if (device_z <= 0.0)
		return;
	float3 delta = view_position_from_uv(recon_uv, device_z) - view_pos;
	float dist_sq = dot(delta, delta);
	if (dist_sq > 1e-10)
	{
		float new_cos = dot(delta, view_vector) * rsqrt(dist_sq);
		float dz = abs(delta.z) * inv_foreground_distance;
		float reject = saturate(srao.foreground_reject_power == 1.0 ? dz : pow(dz, srao.foreground_reject_power));
		horizon_cos = max(horizon_cos, lerp(new_cos, low_horizon_cos, reject));
	}
}

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenSpaceShortRangeAOCS(uint3 tid : SV_DispatchThreadID)
{
	uint2 ds_coord = tid.xy;
	if (any(ds_coord >= srao.srao_size))
		return;
	uint2 jitter = srao.downsample_factor > 1u ? get_srao_downsample_jitter(ds_coord, srao.state_frame_index) : uint2(0);
	uint2 pixel = min(ds_coord * srao.downsample_factor + jitter, srao.viewport_size - 1u);
	uint2 target_px = pixel + srao.viewport_origin;
	float device_z = scene_depth.Load(int3(target_px, 0));
	float4 c = gbuffer_c.Load(int3(target_px, 0));
	if (device_z <= 0.0 || c.a == 0.0)
	{
		out_short_range_ao[ds_coord] = pack_screen_bent_normal(float3(0, 1, 0));
		return;
	}
	float3 world_normal = decode_gbuffer(float4(0), gbuffer_b.Load(int3(target_px, 0)), c).normal_ws;
	float2 uv = (float2(pixel) + 0.5) * srao.inv_viewport_size;
	float3 view_pos = view_position_from_uv(uv, device_z);
	float scene_depth_m = max(view_pos.z, 1e-4);
	float inv_foreground_distance = rcp(max(scene_depth_m * srao.foreground_reject_dist_fraction, 1e-4));
	float3 view_vector = srao.is_ortho != 0 ? float3(0, 0, -1) : normalize_or(-view_pos, float3(0, 0, -1));
	float3 view_normal = normalize_or(to_view_basis(world_normal), float3(0, 0, -1));
	float3x3 rotation = build_rotation_matrix(float3(0, 0, -1), view_vector);
	float2 uniform_random = sample_blue_noise_vec2(blue_noise, ds_coord, srao.state_frame_index);
	float visibility = 0, correction = 0;
	float3 view_bent_normal = 0;
	float inv_slice_count = rcp(srao.slice_count);
	float inv_steps = rcp(float(srao.steps_per_slice));

	for (uint slice_index = 0; slice_index < uint(srao.slice_count); ++slice_index)
	{
		float phi = (float(slice_index) + uniform_random.x) * inv_slice_count * PI;
		float sin_phi, cos_phi;
		sincos(phi, sin_phi, cos_phi);
		float3 slice_dir = float3(cos_phi, sin_phi, 0);
		float3 ortho_slice = slice_dir - dot(slice_dir, view_vector) * view_vector;
		float3 axis = normalize_or(cross(ortho_slice, view_vector), float3(0, 1, 0));
		float3 proj_normal = view_normal - axis * dot(view_normal, axis);
		float proj_len = max(length(proj_normal), 1e-5);
		float sign_norm = dot(ortho_slice, proj_normal) >= 0.0 ? 1.0 : -1.0;
		float cos_normal = saturate(dot(proj_normal, view_vector) / proj_len);
		float normal_angle = sign_norm * acos_fast(cos_normal);
		float sin_normal = sign_norm * sqrt(max(1.0 - cos_normal * cos_normal, 0.0));
		float low_horizon_cos0 = -sin_normal;
		float low_horizon_cos1 = sin_normal;
		float horizon_cos0 = low_horizon_cos0, horizon_cos1 = low_horizon_cos1;
		for (uint step_index = 0; step_index < srao.steps_per_slice; ++step_index)
		{
			float step_fraction = (float(step_index) + uniform_random.y) * inv_steps;
			float2 step_radius = (step_fraction * step_fraction) * srao.max_screen_fraction;
			// screen_up follows decreasing UV.y. Radii and the one-texel bias are already in UV units.
			float2 sample_offset_uv = (step_radius + srao.inv_viewport_size) * float2(cos_phi, -sin_phi);
			update_horizon(uv + sample_offset_uv, view_pos, view_vector, inv_foreground_distance, low_horizon_cos0, horizon_cos0);
			update_horizon(uv - sample_offset_uv, view_pos, view_vector, inv_foreground_distance, low_horizon_cos1, horizon_cos1);
		}

		float c0 = clamp(horizon_cos1, -1.0, 1.0);
		float c1 = clamp(horizon_cos0, -1.0, 1.0);
		float s0 = -sqrt(max(1.0 - c0 * c0, 0.0));
		float s1 = sqrt(max(1.0 - c1 * c1, 0.0));
		float h0 = -acos_fast(c0);
		float h1 = acos_fast(c1);
		float cos_2h0_n = (2.0 * c0 * c0 - 1.0) * cos_normal + (2.0 * s0 * c0) * sin_normal;
		float cos_2h1_n = (2.0 * c1 * c1 - 1.0) * cos_normal + (2.0 * s1 * c1) * sin_normal;
		float arc0 = (cos_normal + 2.0 * h0 * sin_normal - cos_2h0_n) * 0.25;
		float arc1 = (cos_normal + 2.0 * h1 * sin_normal - cos_2h1_n) * 0.25;
		visibility += proj_len * (arc0 + arc1);
		correction += proj_len * (normal_angle * sin_normal + cos_normal);

		float s3_sum = s0 * (4.0 * c0 * c0 - 1.0) + s1 * (4.0 * c1 * c1 - 1.0);
		float c3_sum = c0 * (4.0 * c0 * c0 - 3.0) + c1 * (4.0 * c1 * c1 - 3.0);
		float s_sum = s0 + s1;
		float c_sum = c0 + c1;
		float s_term = 3.0 * s_sum - s3_sum;
		float t0 = (s_term * cos_normal + (c3_sum - 9.0 * c_sum + 16.0) * sin_normal) * (1.0 / 12.0);
		float t1 = ((-c3_sum - 3.0 * c_sum + 8.0) * cos_normal + s_term * sin_normal) * (1.0 / 12.0);
		view_bent_normal += mul(rotation, float3(slice_dir.xy * t0, -t1)) * proj_len;
	}
	visibility = clamp(visibility / max(correction, 1e-4), SRAO_MIN_VISIBILITY, 1.0);
	float3 world_bent = view_bent_normal.x * srao.cam_right + view_bent_normal.y * srao.cam_screen_up + view_bent_normal.z * srao.cam_into;
	out_short_range_ao[ds_coord] = pack_screen_bent_normal(normalize_or(world_bent, world_normal) * visibility);
}
