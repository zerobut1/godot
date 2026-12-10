import gbuffer;
import yutrel_material;

struct SubsurfaceProfileGPU
{
	float3 mean_free_path_color;
	float mean_free_path_distance;
	float3 scatter_tint;
	float world_unit_scale;
	float3 transmission_tint;
	float transmission_strength;
};

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float4> gbuffer_a;
[[vk::binding(2, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(3, 0)]] Texture2D<float4> gbuffer_d;
[[vk::binding(4, 0)]] Texture2D<float> scene_depth;
[[vk::binding(5, 0)]] Texture2D<float4> sss_diffuse;
[[vk::binding(6, 0)]] StructuredBuffer<uint2> tile_list;
[[vk::binding(7, 0)]] StructuredBuffer<SubsurfaceProfileGPU> profiles;
[[vk::binding(8, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> scene_color;
[[vk::binding(9, 0)]] Texture2D<float4> gbuffer_b;

struct BurleyParams
{
	int2 origin;
	int2 size;
	uint temporal_jitter;
};
[[vk::push_constant]] ConstantBuffer<BurleyParams> params;

// Integrated disk probability at radius r/d for Christensen-Burley diffusion.
float3 disk_cdf(float3 x)
{
	float3 e = exp(-x / 3.0);
	return select(x < 0.001, x * (0.5 - x / 6.0), 1.0 - e * (0.75 + 0.25 * e * e));
}

// Writing e = exp(-r/(3d)) turns F(r) = u into e^3 + 3e = 4(1-u).
// Newton on this monotone cubic also gives the PDF exponent without another exp.
float invert_disk_cdf(float u)
{
	float q = 1.0 - u;
	float e = q * (4.0 - q * q) / 3.0;
	[unroll]
	for (uint i = 0; i < 3; ++i)
		e -= (e * (e * e + 3.0) - 4.0 * q) / (3.0 * (e * e + 1.0));
	return e;
}

void recombine(int2 px, float3 blurred, float3 post_albedo)
{
	float4 scene = scene_color[px];
	scene.rgb = min(scene.rgb + clamp(sanitize_finite(blurred * post_albedo), 0.0, 65504.0), 65504.0);
	scene_color[px] = scene;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
	uint2 local_px = tile_list[group.x] * 8 + local.xy;
	if (any(local_px >= uint2(params.size)))
		return;
	int2 px = params.origin + int2(local_px);
	int3 coord = int3(px, 0);
	float depth = scene_depth.Load(coord);
	float4 c = gbuffer_c.Load(coord);
	uint model = decode_shading_model_id(c.a);
	if (depth <= 0.0 || (model != SHADING_SUBSURFACE_PROFILE && model != SHADING_EYE))
		return;

	bool is_eye = model == SHADING_EYE;
	float4 b = is_eye ? gbuffer_b.Load(coord) : float4(0.0);
	SurfaceData surface = decode_gbuffer(gbuffer_a.Load(coord), b, c, gbuffer_d.Load(coord));
	uint profile_id;
	float sss_opacity;
	float center_sclera = 1.0;
	if (is_eye)
	{
		EyeData eye = unpack_eye(surface.custom_data);
		center_sclera = 1.0 - saturate(eye.iris_mask);
		if (center_sclera <= 0.0)
			return;
		profile_id = unpack_eye_profile_id(surface.gbuffer_b_aux);
		sss_opacity = 1.0;
	}
	else
	{
		SubsurfaceProfileData sss = unpack_subsurface_profile(surface.custom_data);
		profile_id = sss.profile_id;
		sss_opacity = sss.opacity;
	}

	SubsurfaceProfileGPU profile = profiles[min(profile_id, 255u)];
	float3 diffuse_albedo = is_eye ? surface.base_color : surface.base_color * (1.0 - surface.metallic);
	float3 post_albedo = sqrt(max(diffuse_albedo, 0.0)) * profile.scatter_tint;
	float3 center = sss_diffuse.Load(coord).rgb;
	float3 A = clamp(diffuse_albedo, 0.001, 0.999);
	float3 s = max(1.9 - A + 3.5 * (A - 0.8) * (A - 0.8), 0.1);
	float3 mfp = max(profile.mean_free_path_color * profile.mean_free_path_distance * 0.01 * profile.world_unit_scale, 1e-6);
	float3 d = (mfp / s) * saturate(sss_opacity);
	float d_max = max(d.r, max(d.g, d.b));
	if (sss_opacity <= 0.001 || d_max <= 1e-6)
	{
		recombine(px, center, post_albedo);
		return;
	}

	float2 pixel_center = float2(px) + 0.5;
	float3 world = reconstruct_world_position(pixel_center, depth, frame);
	float2 pixel_size = max(float2(
			length(reconstruct_world_position(pixel_center + float2(1, 0), depth, frame) - world),
			length(reconstruct_world_position(pixel_center + float2(0, 1), depth, frame) - world)), 1e-6);
	float center_radius = 0.5 * sqrt(pixel_size.x * pixel_size.y);
	float max_radius = min(5.0 * d_max, 64.0 * min(pixel_size.x, pixel_size.y));
	if (max_radius <= center_radius)
	{
		recombine(px, center, post_albedo);
		return;
	}

	static const uint SAMPLE_COUNT = 24;
	float u_min = disk_cdf(center_radius / d_max).x;
	float u_max = disk_cdf(max_radius / d_max).x;
	float mass_per_sample = (u_max - u_min) / float(SAMPLE_COUNT);
	float angle_offset = 6.28318531 * interleaved_gradient_noise(px, params.temporal_jitter != 0 ? frame.frame_index : 0u);
	float3 center_unit = is_eye ? center / center_sclera : center;
	float3 weight_sum = disk_cdf(center_radius / d) * center_sclera;
	// Center-relative accumulation reproduces constant incident light exactly, including
	// across a varying sclera mask at the iris limbus where q_j = s_j * sqrt(A) * I_s.
	float3 delta_sum = 0;
	for (uint i = 0; i < SAMPLE_COUNT; ++i)
	{
		float e = invert_disk_cdf(u_min + (float(i) + 0.5) * mass_per_sample);
		float r_2d = -3.0 * d_max * log(e);
		float theta = float(i) * 2.39996323 + angle_offset;
		int2 neighbor = px + int2(round(r_2d * float2(cos(theta), sin(theta)) / pixel_size));
		if (all(neighbor == px) || any(neighbor < params.origin) || any(neighbor >= params.origin + params.size))
			continue;
		int3 nc = int3(neighbor, 0);
		float neighbor_depth = scene_depth.Load(nc);
		if (neighbor_depth <= 0.0 || decode_shading_model_id(gbuffer_c.Load(nc).a) != model)
			continue;
		float neighbor_sclera = 1.0;
		if (is_eye)
		{
			if (unpack_eye_profile_id(gbuffer_b.Load(nc).a) != profile_id)
				continue;
			neighbor_sclera = 1.0 - saturate(gbuffer_d.Load(nc).b);
			if (neighbor_sclera <= 0.0)
				continue;
		}
		else if (unpack_subsurface_profile(gbuffer_d.Load(nc)).profile_id != profile_id)
		{
			continue;
		}

		float3 neighbor_world = reconstruct_world_position(float2(neighbor) + 0.5, neighbor_depth, frame);
		float r_3d = max(length(neighbor_world - world), center_radius);
		float3 kernel_e = exp(-r_3d / (3.0 * d));
		// R_rgb(r_3d) / p(r_2d); the common 1/(8*pi) cancels.
		float3 weight = mass_per_sample * (d_max / d) * (r_2d / r_3d)
				* kernel_e * (1.0 + kernel_e * kernel_e) / (e * (1.0 + e * e));
		weight_sum += weight * neighbor_sclera;
		delta_sum += weight * (sss_diffuse.Load(nc).rgb - neighbor_sclera * center_unit);
	}
	recombine(px, center + center_sclera * (delta_sum / max(weight_sum, 1e-6)), post_albedo);
}
