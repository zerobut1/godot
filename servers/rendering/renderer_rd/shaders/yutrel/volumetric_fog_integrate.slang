import common;
import fog_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] ConstantBuffer<FogUniforms> fog;
[[vk::binding(2, 0)]] Texture3D<float4> scatter_in;
[[vk::binding(3, 0)]] Texture3D<float4> vbuffer_a;
[[vk::binding(4, 0)]] Texture3D<float4> vbuffer_b;
[[vk::binding(5, 0)]] Texture3D<float4> vbuffer_c;
[[vk::binding(6, 0)]] Texture3D<float4> vbuffer_emissive;
[[vk::binding(7, 0)]] RWTexture3D<float4> integrated_inscatter;
[[vk::binding(8, 0)]] [[vk::image_format("rgba8")]] RWTexture3D<float4> integrated_transmittance;
[[vk::binding(9, 0)]] Texture2D<float> furthest_hzb;

void accumulate_step(float3 scatter, float3 sigma_t, float dt, inout float3 acc_inscatter, inout float3 acc_transmittance)
{
	if (dt <= 0.0)
	{
		return;
	}
	float3 trans = exp(-sigma_t * dt);
	float3 safe_sigma = max(sigma_t, float3(1e-6));
	float3 integ = select(sigma_t > float3(1e-5), (1.0 - trans) / safe_sigma, float3(dt) * (1.0 - 0.5 * sigma_t * dt));
	acc_inscatter += acc_transmittance * scatter * integ;
	acc_transmittance *= trans;
}

void store_integrated_fog(uint3 coord, bool colored, float3 inscatter, float3 transmittance)
{
	float3 out_insc = clamp(sanitize_finite(inscatter), 0.0, 65504.0);
	float3 out_trans = saturate(sanitize_finite(transmittance));
	if (colored)
	{
		integrated_inscatter[coord] = float4(out_insc, 1.0);
		float lum_t = dot(out_trans, float3(0.2126, 0.7152, 0.0722));
		integrated_transmittance[coord] = float4(out_trans, saturate(lum_t));
	}
	else
	{
		integrated_inscatter[coord] = float4(out_insc, out_trans.x);
	}
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	uint3 grid_size = fog.grid_size_flags.xyz;
	if (tid.x >= grid_size.x || tid.y >= grid_size.y)
		return;

	bool colored = (fog.grid_size_flags.w & FOG_FLAG_COLORED_TRANSMITTANCE) != 0u;
	float inv_d = fog.inv_grid_size_dist_scale.z;
	float max_opaque_depth = fog_froxel_max_opaque_depth(tid.xy, frame, fog, furthest_hzb);

	// Compute Euclidean ray-length factor (1 / cos(theta)) once per XY column.
	float inv_cos = 1.0;
	if (frame.camera_forward.w == 0.0)
	{
		float dummy_d;
		float3 far_p = fog_froxel_world_pos(uint3(tid.xy, grid_size.z - 1u), float3(0.5, 0.5, 0.5), fog, dummy_d);
		float3 ray_dir = normalize_or(far_p - frame.camera_position.xyz, -frame.camera_forward.xyz);
		inv_cos = 1.0 / max(dot(ray_dir, -frame.camera_forward.xyz), 1e-4);
	}

	float3 acc_inscatter = float3(0.0);
	float3 acc_transmittance = float3(1.0);
	float d_front = fog_slice_to_depth(0.0, fog.froxel_depth_params);

	uint z = 0u;
	for (; z < grid_size.z; ++z)
	{
		// Setup leaves these cells unwritten. Test the same plane before any loads.
		if (fog_slice_is_occluded(z, max_opaque_depth, fog))
			break;

		uint3 coord = uint3(tid.xy, z);
		float3 mie = max(vbuffer_a.Load(int4(coord, 0)).rgb, 0.0);
		float3 rayleigh = max(vbuffer_b.Load(int4(coord, 0)).rgb, 0.0);
		float3 absorption = max(vbuffer_c.Load(int4(coord, 0)).rgb, 0.0);
		float3 emissive = max(vbuffer_emissive.Load(int4(coord, 0)).rgb, 0.0);
		float3 lit_rad = max(scatter_in.Load(int4(coord, 0)).rgb, 0.0);

		float3 scatter = emissive + lit_rad * (mie + rayleigh);
		float3 ext_rgb = mie + rayleigh + absorption;
		float3 sigma_t = colored ? ext_rgb : float3(dot(ext_rgb, float3(0.333333)));

		float d_mid = fog_slice_to_depth((float(z) + 0.5) * inv_d, fog.froxel_depth_params);
		float d_back = fog_slice_to_depth(float(z + 1u) * inv_d, fog.froxel_depth_params);

		// First half-slice: integrate up to texel center (z + 0.5) / D and store.
		accumulate_step(scatter, sigma_t, (d_mid - d_front) * inv_cos, acc_inscatter, acc_transmittance);

		store_integrated_fog(coord, colored, acc_inscatter, acc_transmittance);

		// Second half-slice: advance to slice back boundary for slice z + 1.
		accumulate_step(scatter, sigma_t, (d_back - d_mid) * inv_cos, acc_inscatter, acc_transmittance);
		d_front = d_back;

		// Small positive T still transmits HDR emission and is representable in
		// scalar FP16. Only freeze if no later step can change either stored value.
		if (all(acc_transmittance < float3(1e-4)) &&
				(all(acc_transmittance == 0.0) || (colored && all(acc_inscatter >= 65504.0))))
		{
			acc_transmittance = float3(0.0);
			++z;
			break;
		}
	}

	// Forward shaders can sample the volume before the next frame's fog pass.
	// Extend the boundary value without fetching skipped medium or lighting.
	for (; z < grid_size.z; ++z)
	{
		store_integrated_fog(uint3(tid.xy, z), colored, acc_inscatter, acc_transmittance);
	}
}
