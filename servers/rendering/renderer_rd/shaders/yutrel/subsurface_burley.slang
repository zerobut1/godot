import gbuffer;
import subsurface_common;
import yutrel_material;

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
[[vk::binding(10, 0)]] [[vk::image_format("r16f")]] RWTexture2D<float> sss_guide;

struct BurleyParams
{
	int2 origin;
	int2 size;
	uint temporal_jitter;
	uint use_coverage;
	uint neutral_albedo;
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
	scene.rgb = clamp(scene.rgb + sanitize_finite(blurred * post_albedo), -65504.0, 65504.0);
	scene_color[px] = scene;
}

void diffuse<let WriteGuide : bool>(uint3 group, uint3 local)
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
	SurfaceData surface = decode_gbuffer(gbuffer_a.Load(coord), gbuffer_b.Load(coord), c, gbuffer_d.Load(coord));
	uint profile_id;
	float sss_opacity;
	// A provider that traces camera transparency has already premultiplied
	// the diffuse light by the fraction of samples reaching the GBuffer.
	float4 center_sample = sss_diffuse.Load(coord);
	float center_mask = params.use_coverage != 0 ? center_sample.a : 1.0;
	if (is_eye)
	{
		EyeData eye = unpack_eye(surface.custom_data);
		center_mask *= 1.0 - saturate(eye.iris_mask);
		profile_id = unpack_eye_profile_id(surface.gbuffer_b_aux);
		sss_opacity = 1.0;
	}
	else
	{
		SubsurfaceProfileData sss = unpack_subsurface_profile(surface.custom_data);
		profile_id = sss.profile_id;
		sss_opacity = sss.opacity;
	}
	if (center_mask <= 0.0)
		return;

	SubsurfaceProfileGPU profile = profiles[min(profile_id, 255u)];
	float3 diffuse_albedo = is_eye ? surface.base_color : surface.base_color * (1.0 - surface.metallic);
	if (params.neutral_albedo != 0)
		diffuse_albedo = 0.5;
	float3 post_albedo = sqrt(max(diffuse_albedo, 0.0));
	float3 center = center_sample.rgb;
	float3 d = burley_diffusion_length(profile, diffuse_albedo) * saturate(sss_opacity);
	float3 blend = profile.scatter_tint * burley_opacity_blend(sss_opacity);
	float d_max = max(d.r, max(d.g, d.b));
	if (!any(blend > 0.0) || d_max <= 0.0)
	{
		recombine(px, center, post_albedo);
		return;
	}

	// Measure the inscribed disk without subtracting nearly equal world positions.
	float2 ndc = pixel_center_to_ndc(float2(px) + 0.5, frame);
	float clip_w = rcp(dot(frame.inv_view_projection[3], float4(ndc, depth, 1.0)));
	float2 pixel_size = abs(2.0 * clip_w * frame.inv_viewport_size / float2(frame.projection[0].x, frame.projection[1].y));
	float center_radius = 0.5 * min(pixel_size.x, pixel_size.y);
	float max_radius = 64.0 * min(pixel_size.x, pixel_size.y);
	float u_min = disk_cdf(center_radius / d_max).x;
	float u_max = disk_cdf(max_radius / d_max).x;
	// Below this mass the last midpoint may round to 1, making log(e) singular.
	if (u_max - u_min <= 1e-5)
	{
		recombine(px, center, post_albedo);
		return;
	}

	static const uint SAMPLE_COUNT = 24;
	d = max(d, 1e-9);
	float mass_per_sample = (u_max - u_min) / float(SAMPLE_COUNT);
	uint phase = params.temporal_jitter != 0 ? (frame.frame_index & 63u) : 0u;
	float angle_offset = 6.28318531 * interleaved_gradient_noise(px, phase);
	float3 center_unit = center / center_mask;
	float3 weight_sum = disk_cdf(center_radius / d) * center_mask;
	// Center-relative accumulation reproduces constant incident light exactly, including
	// across a varying sclera mask at the iris limbus where q_j = s_j * sqrt(A) * I_s.
	float3 delta_sum = 0;
	for (uint i = 0; i < SAMPLE_COUNT; ++i)
	{
		float e = invert_disk_cdf(u_min + (float(i) + 0.5) * mass_per_sample);
		float r_2d = -3.0 * d_max * log(e);
		float theta = float(i) * 2.39996323 + angle_offset;
		int2 neighbor = px + int2(round(r_2d * float2(cos(theta), sin(theta)) / pixel_size));
		if (any(neighbor < params.origin) || any(neighbor >= params.origin + params.size))
			continue;
		int3 nc = int3(neighbor, 0);
		float neighbor_depth = scene_depth.Load(nc);
		if (neighbor_depth <= 0.0 || decode_shading_model_id(gbuffer_c.Load(nc).a) != model)
			continue;
		float4 neighbor_b = gbuffer_b.Load(nc);
		float4 neighbor_d = gbuffer_d.Load(nc);
		float neighbor_sclera = 1.0;
		if (is_eye)
		{
			if (unpack_eye_profile_id(neighbor_b.a) != profile_id)
				continue;
			neighbor_sclera = 1.0 - saturate(neighbor_d.b);
			if (neighbor_sclera <= 0.0)
				continue;
		}
		else
		{
			SubsurfaceProfileData other = unpack_subsurface_profile(neighbor_d);
			if (other.profile_id != profile_id || burley_opacity_blend(other.opacity) <= 0.0)
				continue;
		}

		// Keep the continuous proposal radius even when a tap rounds to the center pixel.
		// Inverting z_clip/w_clip as a difference works for perspective and orthographic views.
		float dz = (neighbor_depth - depth) * clip_w / (frame.projection[2].z - neighbor_depth * frame.projection[3].z);
		float r_3d = sqrt(r_2d * r_2d + dz * dz);
		float3 neighbor_normal = normalize_or(neighbor_b.rgb * 2.0 - 1.0, surface.normal_ws);
		float normal_weight = sqrt(saturate(0.5 + 0.5 * dot(surface.normal_ws, neighbor_normal)));
		float3 kernel_e = exp(-r_3d / (3.0 * d));
		// R_rgb(r_3d) / p(r_2d); the common 1/(8*pi) cancels.
		float3 weight = mass_per_sample * normal_weight * (d_max / d) * (r_2d / r_3d)
				* kernel_e * (1.0 + kernel_e * kernel_e) / (e * (1.0 + e * e));
		float4 neighbor_sample = sss_diffuse.Load(nc);
		float neighbor_mask = neighbor_sclera * (params.use_coverage != 0 ? neighbor_sample.a : 1.0);
		weight_sum += weight * neighbor_mask;
		delta_sum += weight * (neighbor_sample.rgb - neighbor_mask * center_unit);
	}
	// Tint controls the per-channel mix with unfiltered lighting, never its DC gain.
	float3 delta = blend * center_mask * (delta_sum / max(weight_sum, 1e-6));
	recombine(px, center + delta, post_albedo);
	if (WriteGuide)
	{
		// Signed luminance change in scene-linear color. Unfiltered pixels
		// retain the clear value, and the specular and iris terms cancel.
		float3 change = sanitize_finite(delta * post_albedo);
		sss_guide[px] = clamp(dot(change, float3(0.25, 0.5, 0.25)), -65504.0, 65504.0);
	}
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
	diffuse<false>(group, local);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main_guide(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
	diffuse<true>(group, local);
}
