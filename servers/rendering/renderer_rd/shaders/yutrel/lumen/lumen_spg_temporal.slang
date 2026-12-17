import lumen_screen_probe_common;

[[vk::binding(13)]] Texture2D<float3> in_diffuse;
[[vk::binding(14)]] Texture2D<float3> in_rough_specular;
[[vk::binding(15)]] Texture2D<float> in_light_is_moving;
[[vk::binding(16)]] Texture2D<float> prev_scene_depth;
[[vk::binding(17)]] Texture2D<float3> history_diffuse;
[[vk::binding(18)]] Texture2D<float3> history_rough_specular;
[[vk::binding(19)]] Texture2D<float> history_fast_update_num_frames;
[[vk::binding(20)]] [[vk::image_format("r11f_g11f_b10f")]] RWTexture2D<float3> out_diffuse;
[[vk::binding(21)]] [[vk::image_format("r11f_g11f_b10f")]] RWTexture2D<float3> out_rough_specular;
[[vk::binding(22)]] RWTexture2D<float> out_fast_update_num_frames;
[[vk::binding(23)]] Texture2D<uint> in_short_range_ao;
[[vk::binding(24)]] Texture2D<uint> history_short_range_ao;
[[vk::binding(25)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> out_short_range_ao;
[[vk::binding(26)]] Texture2D<float4> history_normal;
[[vk::binding(27)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> out_normal_history;
[[vk::binding(28)]] SamplerState point_clamp;
[[vk::binding(29)]] SamplerState linear_clamp;
[[vk::binding(30)]] Texture2D<float3> in_backface_diffuse;
[[vk::binding(31)]] Texture2D<float3> history_backface_diffuse;
[[vk::binding(32)]] [[vk::image_format("r11f_g11f_b10f")]] RWTexture2D<float3> out_backface_diffuse;
[[vk::binding(48)]] Texture2D<float4> blue_noise;

float4 clamp_srao_history(float4 history, int2 center)
{
	float2 inv_srao_size = 1.0 / float2(sp.srao_size);
	int2 max_coord = int2(sp.srao_size) - 1;
	// 3x3 clamped neighborhood via 3 GatherRed + 1 Load (4 texture ops, 0 B shared memory).
	uint4 g00 = in_short_range_ao.GatherRed(point_clamp, float2(center) * inv_srao_size).wzxy;
	uint4 g10 = in_short_range_ao.GatherRed(point_clamp, float2(center + int2(1, 0)) * inv_srao_size).wzxy;
	uint4 g01 = in_short_range_ao.GatherRed(point_clamp, float2(center + int2(0, 1)) * inv_srao_size).wzxy;
	uint c11 = in_short_range_ao.Load(int3(min(center + int2(1, 1), max_coord), 0));

	float4 s0 = unpack_shared_short_range_ao(g00.x);
	float4 s1 = unpack_shared_short_range_ao(g00.y);
	float4 s2 = unpack_shared_short_range_ao(g10.y);
	float4 s3 = unpack_shared_short_range_ao(g00.z);
	float4 s4 = unpack_shared_short_range_ao(g00.w);
	float4 s5 = unpack_shared_short_range_ao(g10.w);
	float4 s6 = unpack_shared_short_range_ao(g01.z);
	float4 s7 = unpack_shared_short_range_ao(g01.w);
	float4 s8 = unpack_shared_short_range_ao(c11);

	float4 m1 = (s0 + s1 + s2 + s3 + s4 + s5 + s6 + s7 + s8) * (1.0 / 9.0);
	float4 m2 = (s0 * s0 + s1 * s1 + s2 * s2 + s3 * s3 + s4 * s4 + s5 * s5 + s6 * s6 + s7 * s7 + s8 * s8) * (1.0 / 9.0);
	float4 extent = sp.srao_neighborhood_clamp_scale * sqrt(max(m2 - m1 * m1, 0.0));
	return clamp(history, m1 - extent, m1 + extent);
}

// An 8x8 output group touches a 4x4 half-resolution tile plus a one-texel
// border. Reconstruct each jittered tap once, including clamped edge taps.
groupshared float4 srao_geometry[36];
groupshared uint2 srao_pixel[36];

void cache_srao_geometry(uint2 group, uint lane)
{
	if (lane >= 36)
		return;
	int2 ds = int2(group * 4u + uint2(lane % 6u, lane / 6u)) - 1;
	uint2 tap = uint2(clamp(ds, int2(0), int2(sp.srao_size) - 1));
	uint2 full_p = min(tap * 2u + get_srao_downsample_jitter(tap, sp.state_frame_index), sp.viewport_size - 1u);
	int3 p = int3(full_p + sp.viewport_origin, 0);
	float dz = scene_depth.Load(p);
	float4 sc = gbuffer_c.Load(p);
	float4 geom = float4(0.0);
	if (dz > 0.0 && sc.a != 0.0)
	{
		float2 uv = (float2(full_p) + 0.5) * (1.0 / float2(sp.viewport_size));
		float4 clip = float4(uv * 2.0 - 1.0, dz, 1.0);
		float z = dot(depth_plane_coeffs(frame), clip) / dot(frame.inv_view_projection[3], clip);
		float3 n = decode_gbuffer(float4(0), gbuffer_b.Load(p), sc).normal_ws;
		geom = float4(n, z);
	}
	srao_geometry[lane] = geom;
	srao_pixel[lane] = full_p;
}

float4 upsample_half_res_srao(uint2 pixel, float scene_z, float3 normal)
{
	int2 base_ds = (int2(pixel) - 1) >> 1;
	float2 inv_srao_size = 1.0 / float2(sp.srao_size);
	uint4 srao_packed4 = in_short_range_ao.GatherRed(point_clamp, (float2(base_ds) + 1.0) * inv_srao_size).wzxy;
	float inv_z = rcp(max(abs(scene_z), 0.01));
	uint2 local = ((pixel & 7u) + 1u) >> 1u;
	float4 sum = 0;
	float w_sum = 0;
	[unroll] for (uint oy = 0; oy < 2; ++oy)
	{
		[unroll] for (uint ox = 0; ox < 2; ++ox)
		{
			uint tap = (local.y + oy) * 6u + local.x + ox;
			uint2 full_p = srao_pixel[tap];
			// Match UE5 StochasticLightingTileClassification.usf:315-332 triangle filter using true jittered sample offset.
			float2 d = abs(float2(full_p) - float2(pixel));
			float sw = max(2.0 - d.x, 0.0) * max(2.0 - d.y, 0.0);
			if (sw <= 0.0)
				continue;
			float4 geometry = srao_geometry[tap];
			if (geometry.w > 0.0)
			{
				float rel_z = abs(geometry.w - scene_z) * inv_z;
				float dw = exp2(-100.0 * rel_z * rel_z);
				if (dw > 1e-4)
				{
					float nd = saturate(dot(geometry.xyz, normal));
					float nd2 = nd * nd;
					float nd4 = nd2 * nd2;
					float nw = nd4 * nd4;
					float w = sw * dw * nw;
					sum += unpack_shared_short_range_ao(srao_packed4[oy * 2u + ox]) * w;
					w_sum += w;
				}
			}
		}
	}
	if (w_sum > 1e-4)
		return sum * rcp(w_sum);
	uint center_idx = (1u - (pixel.x & 1u)) + 2u * (1u - (pixel.y & 1u));
	return unpack_shared_short_range_ao(srao_packed4[center_idx]);
}

// High nibble rounds motion upward so that only a stationary sample encodes zero.
float pack_fast_update_and_num_frames(float fast_update, float num_frames)
{
	float fast = ceil(fast_update * 15.0);
	float count = round(saturate(num_frames / min(sp.max_frames_accumulated, 15.0)) * 15.0);
	return (fast * 16.0 + count) / 255.0;
}

float4 prev_depth_plane_coeffs()
{
	float3 fwd = sp.prev_camera_forward;
	return dot(frame.prev_camera_position.xyz, fwd) * frame.prev_inv_view_projection[3]
			- fwd.x * frame.prev_inv_view_projection[0]
			- fwd.y * frame.prev_inv_view_projection[1]
			- fwd.z * frame.prev_inv_view_projection[2];
}

float previous_view_depth(float2 uv, float device_z, float4 depth_plane)
{
	float4 clip = float4(uv * 2.0 - 1.0, device_z, 1.0);
	return dot(depth_plane, clip) / dot(frame.prev_inv_view_projection[3], clip);
}

int2 clamped_history_tap(int2 base, uint corner, int2 max_coord)
{
	return clamp(base + int2(corner & 1u, corner >> 1), int2(0), max_coord);
}

bool validate_history_taps(uint2 pixel, ProbeMaterial m, float random_scalar, float history_tag,
		out float2 reproj_uv, out int2 base, out float2 gather_uv, out bool4 valid, out float4 nw4)
{
	reproj_uv = 0;
	base = 0;
	gather_uv = 0;
	valid = false;
	nw4 = 0;
	float2 inv_size = 1.0 / float2(sp.viewport_size);
	float2 uv = (float2(pixel) + 0.5) * inv_size;
	float3 motion = velocity.Load(int3(pixel + sp.viewport_origin, 0)).xyz;
	LumenHistoryReprojection reproj = lumen_reproject_history_uvz(uv, m.device_z, m.device_z, motion,
			float2(sp.viewport_origin), float2(sp.viewport_size), frame);
	if (!reproj.valid || any(reproj.uv < 0.0) || any(reproj.uv > 1.0) || reproj.device_z <= 0.0)
		return false;

	reproj_uv = reproj.uv;
	float2 coord = reproj_uv * float2(sp.viewport_size) - 0.5;
	base = int2(floor(coord));
	float2 f = coord - float2(base);
	float4 weights = float4(1.0 - f.x, f.x, 1.0 - f.x, f.x) * float4(1.0 - f.y, 1.0 - f.y, f.y, f.y);
	float4 depth_plane = prev_depth_plane_coeffs();
	float depth = previous_view_depth(reproj_uv, reproj.device_z, depth_plane);
	float3 v = frame.camera_forward.w != 0.0 ? frame.camera_forward.xyz : normalize_or(frame.camera_position.xyz - m.position, m.normal);
	float threshold = SPG_TEMPORAL_DISTANCE_THRESHOLD * lerp(0.5, 1.5, random_scalar);
	threshold *= max(abs(depth), 0.01) / lerp(0.1, 1.0, saturate(dot(m.normal, v)));

	int2 max_coord = int2(sp.viewport_size) - 1;
	// All history textures match sp.viewport_size and point_clamp uses CLAMP_TO_EDGE,
	// so GatherRed at (base + 1.0) * inv_size matches clamped 2x2 Loads on interior and border texels.
	gather_uv = (float2(base) + 1.0) * inv_size;
	float4 z4 = prev_scene_depth.GatherRed(point_clamp, gather_uv).wzxy;

	bool4 depth_ok = bool4(
			z4.x > 0.0 && abs(previous_view_depth((float2(clamped_history_tap(base, 0, max_coord)) + 0.5) * inv_size, z4.x, depth_plane) - depth) < threshold,
			z4.y > 0.0 && abs(previous_view_depth((float2(clamped_history_tap(base, 1, max_coord)) + 0.5) * inv_size, z4.y, depth_plane) - depth) < threshold,
			z4.z > 0.0 && abs(previous_view_depth((float2(clamped_history_tap(base, 2, max_coord)) + 0.5) * inv_size, z4.z, depth_plane) - depth) < threshold,
			z4.w > 0.0 && abs(previous_view_depth((float2(clamped_history_tap(base, 3, max_coord)) + 0.5) * inv_size, z4.w, depth_plane) - depth) < threshold);
	if (!any(depth_ok))
		return false;

	// Issue normal history loads together instead of serializing per-tap.
	float4 n0 = depth_ok.x ? history_normal.Load(int3(clamped_history_tap(base, 0, max_coord), 0)) : float4(0.0);
	float4 n1 = depth_ok.y ? history_normal.Load(int3(clamped_history_tap(base, 1, max_coord), 0)) : float4(0.0);
	float4 n2 = depth_ok.z ? history_normal.Load(int3(clamped_history_tap(base, 2, max_coord), 0)) : float4(0.0);
	float4 n3 = depth_ok.w ? history_normal.Load(int3(clamped_history_tap(base, 3, max_coord), 0)) : float4(0.0);
	bool4 compatible = abs(float4(n0.a, n1.a, n2.a, n3.a) - history_tag) < (0.5 / 32.0);
	valid = bool4(
			compatible.x && dot(normalize_or(n0.xyz * 2.0 - 1.0, float3(0.0)), m.normal) >= SPG_TEMPORAL_NORMAL_COS_THRESHOLD,
			compatible.y && dot(normalize_or(n1.xyz * 2.0 - 1.0, float3(0.0)), m.normal) >= SPG_TEMPORAL_NORMAL_COS_THRESHOLD,
			compatible.z && dot(normalize_or(n2.xyz * 2.0 - 1.0, float3(0.0)), m.normal) >= SPG_TEMPORAL_NORMAL_COS_THRESHOLD,
			compatible.w && dot(normalize_or(n3.xyz * 2.0 - 1.0, float3(0.0)), m.normal) >= SPG_TEMPORAL_NORMAL_COS_THRESHOLD);

	float4 w4 = select(valid, weights, float4(0.0));
	float weight_sum = dot(w4, float4(1.0));
	if (weight_sum <= 1e-5)
		return false;
	nw4 = w4 * rcp(weight_sum);
	return true;
}

groupshared uint has_two_sided_foliage;

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeTemporalReprojectionCS(uint3 tid : SV_DispatchThreadID, uint lane : SV_GroupIndex)
{
	uint2 pixel = tid.xy;
	bool in_bounds = all(pixel < sp.viewport_size);
	int3 p = int3(min(pixel, sp.viewport_size - 1u) + sp.viewport_origin, 0);
	float device_z = scene_depth.Load(p);
	float4 gb = gbuffer_b.Load(p);
	float4 gc = gbuffer_c.Load(p);
	bool srao_half = sp.srao_enabled != 0 && sp.srao_downsample_factor > 1u;
	if (lane == 0u)
		has_two_sided_foliage = 0u;
	if (srao_half)
		cache_srao_geometry(pixel >> 3u, lane);
	GroupMemoryBarrierWithGroupSync();

	uint shading_model_id = decode_shading_model_id(gc.a);
	bool lit_pixel = in_bounds && device_z > 0.0 && is_lit_shading_model(shading_model_id);
	bool is_eye = shading_model_id == SHADING_EYE;
	bool uses_backface = lit_pixel && (shading_model_id == SHADING_TWO_SIDED_FOLIAGE || is_eye || shading_model_id == SHADING_SUBSURFACE_PROFILE || shading_model_id == SHADING_CLEAR_COAT);
	if (uses_backface)
		has_two_sided_foliage = 1u;
	GroupMemoryBarrierWithGroupSync();
	bool tile_has_backface = has_two_sided_foliage != 0u;
	if (!in_bounds)
		return;
	if (!lit_pixel)
	{
		out_fast_update_num_frames[pixel] = 0;
		out_normal_history[pixel] = 0;
		if (device_z > 0.0 && sp.srao_enabled != 0)
			out_short_range_ao[pixel] = pack_shared_short_range_ao(float4(0, 1, 0, 1));
		return;
	}
	SurfaceData surface = decode_gbuffer(float4(0), gb, gc);
	ProbeMaterial m = make_probe_material((float2(pixel) + 0.5) / float2(sp.viewport_size), device_z, surface);
	// Reject history from different lobes. All lit model tags (IDs 1..8)
	// survive RGBA8 quantization and stay above the probe's 0.5 threshold.
	float history_tag = 1.0 - float(surface.shading_model_id) / 32.0;
	out_normal_history[pixel] = float4(saturate(m.normal * 0.5 + 0.5), history_tag);
	uint raw_srao_packed = 0;
	if (sp.srao_enabled != 0)
	{
		raw_srao_packed = srao_half
				? pack_shared_short_range_ao(upsample_half_res_srao(pixel, m.scene_z, m.normal))
				: in_short_range_ao.Load(int3(pixel, 0));
	}
	float random_scalar = sample_blue_noise_scalar(blue_noise, pixel, sp.state_frame_index);

	// Phase 1: Validate previous-frame taps before loading current lighting buffers
	// to keep live register count low and avoid thread-private local-memory spills.
	float2 reproj_uv = 0;
	int2 base = 0;
	float2 gather_uv = 0;
	bool4 valid = false;
	float4 nw4 = 0;
	bool has_history = sp.temporal_history_valid != 0 &&
			validate_history_taps(pixel, m, random_scalar, history_tag, reproj_uv, base, gather_uv, valid, nw4);

	// Phase 2: Fast-update / frame-count blend factor and write-out.
	float alpha = 1.0;
	if (has_history)
	{
		float4 packed_fn4 = history_fast_update_num_frames.GatherRed(point_clamp, gather_uv).wzxy;
		uint4 bits = uint4(round(packed_fn4 * 255.0));
		float4 fast4 = float4(bits >> 4) * (1.0 / 15.0);
		uint4 raw_count4 = bits & 15u;
		float capped_max = min(sp.max_frames_accumulated, 15.0);
		float4 count4 = select(raw_count4 == 15u, float4(sp.max_frames_accumulated), float4(raw_count4) * (capped_max / 15.0));
		float hist_fast = dot(fast4, nw4);
		float hist_count = dot(count4 + 1.0, nw4);

		float encoded_moving = in_light_is_moving.Load(int3(pixel, 0));
		float num_frames = min(hist_count, sp.max_frames_accumulated);
		float fast = saturate(abs(encoded_moving) * sp.inv_fraction_moving);
		float out_fast = saturate(min((fast - 0.2) / 0.8, sp.max_fast_update_amount));
		fast = max(out_fast, min(hist_fast, sp.max_fast_update_amount));
		float new_frames = min(num_frames, (1.0 - fast) * sp.max_frames_accumulated);
		alpha = encoded_moving <= 0.0 && new_frames >= 1.0 ? 1.0 / (1.0 + 4.0 * new_frames) : 1.0 / (1.0 + new_frames);
		out_fast_update_num_frames[pixel] = pack_fast_update_and_num_frames(out_fast, new_frames);
	}
	else
	{
		out_fast_update_num_frames[pixel] = 0.0;
	}

	// Phase 3: Diffuse, rough specular and optional second irradiance or GGX lobe.
	float3 diffuse = in_diffuse.Load(int3(pixel, 0));
	float3 specular = in_rough_specular.Load(int3(pixel, 0));
	float exposure_corr = frame.exposure / max(frame.prev_exposure, 1e-6);
	if (has_history)
	{
		float3 hist_diffuse = 0, hist_specular = 0;
		if (all(valid))
		{
			// Fast path (~85-95% of pixels): single hardware bilinear fetch per RGB history buffer.
			hist_diffuse = history_diffuse.SampleLevel(linear_clamp, reproj_uv, 0);
			hist_specular = history_rough_specular.SampleLevel(linear_clamp, reproj_uv, 0);
		}
		else
		{
			int2 max_coord = int2(sp.viewport_size) - 1;
			[unroll] for (uint i = 0; i < 4; ++i)
			{
				if (valid[i])
				{
					int2 tap = clamped_history_tap(base, i, max_coord);
					hist_diffuse += history_diffuse.Load(int3(tap, 0)) * nw4[i];
					hist_specular += history_rough_specular.Load(int3(tap, 0)) * nw4[i];
				}
			}
		}
		diffuse = lerp(hist_diffuse * exposure_corr, diffuse, alpha);
		specular = lerp(hist_specular * exposure_corr, specular, alpha);
	}
	out_diffuse[pixel] = quantize_for_float_render_target(diffuse, random_scalar, sp.quantization_error);
	out_rough_specular[pixel] = quantize_for_float_render_target(specular, random_scalar, sp.quantization_error);
	if (tile_has_backface && uses_backface)
	{
		float3 backface = in_backface_diffuse.Load(int3(pixel, 0));
		if (has_history)
		{
			float3 hist_backface = 0;
			if (all(valid))
			{
				hist_backface = history_backface_diffuse.SampleLevel(linear_clamp, reproj_uv, 0);
			}
			else
			{
				int2 max_coord = int2(sp.viewport_size) - 1;
				[unroll] for (uint i = 0; i < 4; ++i)
				{
					if (valid[i])
					{
						int2 tap = clamped_history_tap(base, i, max_coord);
						hist_backface += history_backface_diffuse.Load(int3(tap, 0)) * nw4[i];
					}
				}
			}
			backface = lerp(hist_backface * exposure_corr, backface, alpha);
		}
		out_backface_diffuse[pixel] = quantize_for_float_render_target(backface, random_scalar, sp.quantization_error);
	}

	// Phase 4: Short-range AO blend and write-out.
	if (sp.srao_enabled != 0)
	{
		if (has_history && sp.srao_history_valid != 0)
		{
			float4 srao = unpack_shared_short_range_ao(raw_srao_packed);
			uint4 srao4 = history_short_range_ao.GatherRed(point_clamp, gather_uv).wzxy;
			float4 hist_srao = unpack_shared_short_range_ao(srao4.x) * nw4.x;
			hist_srao += unpack_shared_short_range_ao(srao4.y) * nw4.y;
			hist_srao += unpack_shared_short_range_ao(srao4.z) * nw4.z;
			hist_srao += unpack_shared_short_range_ao(srao4.w) * nw4.w;
			if (sp.srao_neighborhood_clamp_scale > 0.0)
				hist_srao = clamp_srao_history(hist_srao, srao_half ? int2(pixel >> 1) : int2(pixel));
			srao = lerp(hist_srao, srao, alpha);
			out_short_range_ao[pixel] = pack_shared_short_range_ao(srao);
		}
		else
		{
			out_short_range_ao[pixel] = raw_srao_packed;
		}
	}
}
