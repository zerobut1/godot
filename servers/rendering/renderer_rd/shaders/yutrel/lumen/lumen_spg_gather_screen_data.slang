import lumen_screen_probe_common;
[[vk::binding(13)]] RWStructuredBuffer<float> brdf_pdf_sh;
[[vk::binding(14)]] RWTexture2D<float> out_probe_disocclusion;
[[vk::binding(15)]] Texture2D<float> prev_scene_depth;
[[vk::binding(16)]] Texture2D<float> history_fast_update_num_frames;
[[vk::binding(17)]] Texture2D<float4> history_normal;
groupshared SH3 samples[64];
groupshared uint sample_count;
groupshared uint disocc_count;

SH3 calc_probe_brdf_pdf_sh(ProbeMaterial m)
{
	if (m.is_hair || m.is_foliage)
	{
		// Match UE 5.8.4 LumenScreenProbeGatherScreenData.usf:135-146:
		// Hair and two-sided foliage integrate over the full sphere (+N and -N hemispheres),
		// so keep isotropic full-sphere PDF (dot_sh3({1, 0, 0, 0}, sh_basis(dir)) = Y00 = 0.282095 >= 0.1).
		SH3 sphere_sh = { float4(1.0, 0.0, 0.0, 0.0), float4(0.0), 0.0 };
		return sphere_sh;
	}
	return calc_diffuse_transfer_sh3(m.normal);
}

// Match UE6 (6daa8064c995) LumenScreenProbeGatherScreenData.usf:
// Flag pixel as disoccluded when temporal history is unavailable, rejected by depth/normal,
// or has fewer than 4 accumulated frames (DisocclusionMaxFrames = 4).
bool is_pixel_disoccluded(uint2 pixel, ProbeMaterial m)
{
	if (sp.temporal_history_valid == 0u)
		return true;
	float2 inv_size = 1.0 / float2(sp.viewport_size);
	float2 uv = (float2(pixel) + 0.5) * inv_size;
	float3 motion = velocity.Load(int3(pixel + sp.viewport_origin, 0)).xyz;
	LumenHistoryReprojection reproj = lumen_reproject_history_uvz(uv, m.device_z, m.device_z, motion,
			float2(sp.viewport_origin), float2(sp.viewport_size), frame);
	if (!reproj.valid || any(reproj.uv < 0.0) || any(reproj.uv > 1.0) || reproj.device_z <= 0.0)
		return true;
	int2 hist_px = clamp(int2(floor(reproj.uv * float2(sp.viewport_size))), int2(0), int2(sp.viewport_size) - 1);
	float prev_dz = prev_scene_depth.Load(int3(hist_px, 0));
	if (prev_dz <= 0.0)
		return true;
	float3 fwd = sp.prev_camera_forward;
	float4 depth_plane = dot(frame.prev_camera_position.xyz, fwd) * frame.prev_inv_view_projection[3]
			- fwd.x * frame.prev_inv_view_projection[0]
			- fwd.y * frame.prev_inv_view_projection[1]
			- fwd.z * frame.prev_inv_view_projection[2];
	float4 curr_clip = float4(reproj.uv * 2.0 - 1.0, reproj.device_z, 1.0);
	float curr_prev_z = dot(depth_plane, curr_clip) / dot(frame.prev_inv_view_projection[3], curr_clip);
	float2 hist_uv = (float2(hist_px) + 0.5) * inv_size;
	float4 hist_clip = float4(hist_uv * 2.0 - 1.0, prev_dz, 1.0);
	float hist_z = dot(depth_plane, hist_clip) / dot(frame.prev_inv_view_projection[3], hist_clip);
	float3 v = frame.camera_forward.w != 0.0 ? frame.camera_forward.xyz : normalize_or(frame.camera_position.xyz - m.position, m.normal);
	float threshold = SPG_TEMPORAL_DISTANCE_THRESHOLD * max(abs(curr_prev_z), 0.01) / lerp(0.1, 1.0, saturate(dot(m.normal, v)));
	if (abs(hist_z - curr_prev_z) >= threshold)
		return true;
	float4 hn = history_normal.Load(int3(hist_px, 0));
	if (hn.a <= 0.5 || dot(normalize_or(hn.xyz * 2.0 - 1.0, float3(0.0)), m.normal) < SPG_TEMPORAL_NORMAL_COS_THRESHOLD)
		return true;
	uint bits = uint(round(history_fast_update_num_frames.Load(int3(hist_px, 0)) * 255.0));
	uint raw_count = bits & 15u;
	float capped_max = min(sp.max_frames_accumulated, 15.0);
	float hist_count = raw_count == 15u ? sp.max_frames_accumulated : float(raw_count) * (capped_max / 15.0);
	float num_frames = min(hist_count + 1.0, sp.max_frames_accumulated);
	return num_frames < 4.0;
}

void accumulate_probe_sample(float2 uv, float4 probe_pos_depth, uint2 sample_lane, inout SH3 acc_sh, inout uint acc_count, inout uint acc_disocc)
{
	float2 offset = ((float2(sample_lane) + 0.5) * (2.0 / 8.0) - 1.0) * float(sp.downsample_factor);
	bool center = all(sample_lane == 4u);
	float2 pixel_center = clamp(uv * float2(sp.viewport_size) + (center ? float2(0.0) : offset), 0.0, float2(sp.viewport_size - 1u));
	uint2 px = uint2(pixel_center);
	ProbeMaterial m = read_probe_material(px);
	float relative = dot(probe_pos_depth.xyz - m.position, m.normal) * rcp(probe_pos_depth.w);
	// exp2(-10000 * r^2) > 0.01 <=> r^2 < 6.64385619e-4; foliage uses -2500 <=> 2.65754248e-3.
	float max_r2 = m.is_foliage ? 2.65754248e-3 : 6.64385619e-4;
	if (m.valid && (relative * relative < max_r2 || center))
	{
		acc_sh = add_sh3(acc_sh, calc_probe_brdf_pdf_sh(m));
		acc_count += 1u;
		acc_disocc += is_pixel_disoccluded(px, m) ? 1u : 0u;
	}
}

// Single-wave (32-thread) reduction: 0 B groupshared, 0 barriers, 0 atomics.
[shader("compute")]
[numthreads(8, 4, 1)]
void ScreenProbeGatherScreenDataWave32CS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	if (!active_probe(group.xy))
		return;
	float4 probe_pos_depth = probe_position.Load(int3(group.xy, 0));
	if (probe_pos_depth.w <= 0.0)
	{
		if (index == 0u)
			out_probe_disocclusion[group.xy] = 0.0;
		return;
	}
	uint pidx = probe_index(group.xy);
	float2 uv = probe_screen_uv(pidx);
	SH3 acc = { float4(0.0), float4(0.0), 0.0 };
	uint acc_count = 0u;
	uint acc_disocc = 0u;
	accumulate_probe_sample(uv, probe_pos_depth, lane.xy, acc, acc_count, acc_disocc);
	accumulate_probe_sample(uv, probe_pos_depth, lane.xy + uint2(0u, 4u), acc, acc_count, acc_disocc);

	uint count = WaveActiveSum(acc_count);
	uint disocc = WaveActiveSum(acc_disocc);
	float4 sum_v0 = WaveActiveSum(acc.v0);
	float4 sum_v1 = WaveActiveSum(acc.v1);
	float sum_v2 = WaveActiveSum(acc.v2);
	if (index < 9u)
	{
		float coefficient = index < 4u ? sum_v0[index & 3u] : (index < 8u ? sum_v1[index & 3u] : sum_v2);
		brdf_pdf_sh[pidx * 9u + index] = count > 0u ? coefficient * rcp(float(count)) : 0.0;
	}
	if (index == 0u)
		out_probe_disocclusion[group.xy] = (count > 0u && float(disocc) >= float(count) * 0.4) ? 1.0 : 0.0;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeGatherScreenDataCS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	if (!active_probe(group.xy))
		return;
	float4 probe_pos_depth = probe_position.Load(int3(group.xy, 0));
	if (probe_pos_depth.w <= 0.0)
	{
		if (index == 0u)
			out_probe_disocclusion[group.xy] = 0.0;
		return;
	}
	if (index == 0)
	{
		sample_count = 0;
		disocc_count = 0;
	}
	GroupMemoryBarrierWithGroupSync();
	uint pidx = probe_index(group.xy);
	float2 uv = probe_screen_uv(pidx);
	float2 offset = ((lane.xy + 0.5) / 8.0 * 2.0 - 1.0) * sp.downsample_factor;
	bool center = all(lane.xy == 4u);
	float2 pixel_center = clamp(uv * sp.viewport_size + (center ? float2(0) : offset), 0.0, float2(sp.viewport_size - 1u));
	uint2 px = uint2(pixel_center);
	ProbeMaterial m = read_probe_material(px);
	float relative = dot(probe_pos_depth.xyz - m.position, m.normal) / probe_pos_depth.w;
	float max_r2 = m.is_foliage ? 2.65754248e-3 : 6.64385619e-4;
	if (m.valid && (relative * relative < max_r2 || center))
	{
		uint dst;
		InterlockedAdd(sample_count, 1, dst);
		samples[dst] = calc_probe_brdf_pdf_sh(m);
		if (is_pixel_disoccluded(px, m))
			InterlockedAdd(disocc_count, 1);
	}
	GroupMemoryBarrierWithGroupSync();
	uint count = sample_count;
	for (uint stride = 32; stride > 0; stride >>= 1)
	{
		if (index < stride && index + stride < count)
			samples[index] = add_sh3(samples[index], samples[index + stride]);
		GroupMemoryBarrierWithGroupSync();
	}
	if (index < 9)
	{
		SH3 sum = samples[0];
		float coefficient = index < 4 ? sum.v0[index & 3u] : (index < 8 ? sum.v1[index & 3u] : sum.v2);
		brdf_pdf_sh[pidx * 9u + index] = count > 0 ? coefficient / count : 0;
	}
	if (index == 0u)
		out_probe_disocclusion[group.xy] = (count > 0u && float(disocc_count) >= float(count) * 0.4) ? 1.0 : 0.0;
}
