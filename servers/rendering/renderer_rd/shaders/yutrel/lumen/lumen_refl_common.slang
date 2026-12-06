__exported import common;
__exported import lumen_common;

public struct LumenReflectionUniforms
{
	public uint2 viewport_origin, viewport_size;
	public uint2 tile_grid_size;
	public uint state_frame_index, frame_index_mod8;
	public float max_roughness_to_trace, inv_roughness_fade_length, max_trace_distance, depth_thickness_scale;
	public float2 hzb_uv_factor, hzb_inv_uv_factor;
	public float2 hzb_base_texel_size;
	public uint rc_enabled, history_valid;
	public float3 sky_params;
	public float sky_prefilter_max_mip;
	public float3 quantization_error;
	public float one_over_tonemap_range;
	public float3 prev_camera_forward;
	public uint max_hwrt_groups_x;
	public uint write_feedback, screen_traces_enabled;
	public uint directional_light_count, local_light_count;
	public uint max_reflection_bounces;
	public float sky_light_leaking;
	public uint has_sky_sh, bypass_denoiser;
};
[[vk::binding(0)]] public ConstantBuffer<LumenReflectionUniforms> rf;
[[vk::binding(1)]] public ConstantBuffer<FrameData> frame;
[[vk::binding(2)]] public Texture2D<float> scene_depth;
[[vk::binding(3)]] public Texture2D<float4> gbuffer_d;
[[vk::binding(4)]] public Texture2D<float4> gbuffer_b;
[[vk::binding(5)]] public StructuredBuffer<uint> tile_list;
// Word 0 counts compacted rays. Word 1 retains the unpadded active tile count.
[[vk::binding(6)]] public RWStructuredBuffer<uint> compact_count;
[[vk::binding(7)]] public Texture2D<float4> gbuffer_c;

public uint pack_coord(uint2 p) { return (p.y << 16) | p.x; }
public uint2 unpack_coord(uint p) { return uint2(p & 65535u, p >> 16); }
public uint linear_group(uint3 group) { return group.y * rf.max_hwrt_groups_x + group.x; }
public uint2 tile_origin(uint3 group, bool active = true)
{
	uint index = linear_group(group);
	uint count = compact_count[1];
	if (!active)
		count = rf.tile_grid_size.x * rf.tile_grid_size.y - count;
	if (index >= count)
		return rf.viewport_size + 8u;
	return unpack_coord(tile_list[index]) * REFLECTION_TILE_SIZE;
}
public float encode_ray_distance(float dist, bool hit)
{
	return asfloat(asuint(max(dist, 0.0)) | (hit ? 0x80000000u : 0u));
}
public float decode_ray_distance(float value, out bool hit)
{
	hit = (asuint(value) & 0x80000000u) != 0;
	return abs(value);
}
public uint pack_ray_trace_distance(float dist, bool use_rc)
{
	return (f32tof16(min(dist, 65504.0)) & 0x7fffu) | (use_rc ? 0x8000u : 0u);
}
public float unpack_ray_trace_distance(uint value, out bool use_rc)
{
	use_rc = (value & 0x8000u) != 0;
	return f16tof32(value & 0x7fffu);
}
public float2 pixel_uv(int2 px) { return (float2(px) + 0.5) / float2(rf.viewport_size); }
public float3 world_from_uv(float2 uv, float z)
{
	return reconstruct_world_position(rf.viewport_origin + uv * rf.viewport_size, z, frame);
}
public float3 world_at(int2 px) { return world_from_uv(pixel_uv(px), scene_depth[px + rf.viewport_origin]); }
public float3 normal_at(int2 px)
{
	return normalize_or(gbuffer_b[px + rf.viewport_origin].xyz * 2.0 - 1.0, float3(0, 1, 0));
}
public float view_depth(float3 world) { return dot(frame.camera_position.xyz - world, frame.camera_forward.xyz); }
public float3 view_dir(float3 world)
{
	return frame.camera_forward.w != 0 ? frame.camera_forward.xyz : normalize_or(frame.camera_position.xyz - world, frame.camera_forward.xyz);
}
public float2 previous_uv(float2 uv, float3 motion) { return uv + motion.xy + frame.prev_jitter_uv - frame.jitter_uv; }
public bool reflective(uint2 px, out float roughness)
{
	uint2 pos = rf.viewport_origin + px;
	if (scene_depth[pos] <= 0.0)
	{
		roughness = 1.0;
		return false;
	}
	float4 c = gbuffer_c[pos];
	uint shading_model_id = decode_shading_model_id(c.a);
	float4 gd = (shading_model_id == SHADING_CLEAR_COAT || shading_model_id == SHADING_SUBSURFACE_PROFILE)
			? gbuffer_d[pos]
			: float4(0.0);
	bool traced, is_top_coat;
	roughness = lumen_resolve_reflection_roughness(shading_model_id, c.r, gd,
			rf.max_roughness_to_trace, rcp(rf.inv_roughness_fade_length), traced, is_top_coat);
	return traced;
}
public LumenReflectionLobe reflection_lobe_at(uint2 px)
{
	uint2 pos = rf.viewport_origin + px;
	float4 c = gbuffer_c[pos];
	uint shading_model_id = decode_shading_model_id(c.a);
	float3 base_n = normalize_or(gbuffer_b[pos].xyz * 2.0 - 1.0, float3(0, 1, 0));
	float4 gd = (shading_model_id == SHADING_CLEAR_COAT || shading_model_id == SHADING_SUBSURFACE_PROFILE)
			? gbuffer_d[pos]
			: float4(0.0);
	return lumen_resolve_reflection_lobe(shading_model_id, c.r, base_n, gd,
			rf.max_roughness_to_trace, rcp(rf.inv_roughness_fade_length));
}
public static const float3 INVALID_LIGHTING = float3(65024.0, 65024.0, 64512.0);
public bool is_lighting_valid(float3 color) { return all(color < 64000.0); }
public float luma(float3 color) { return dot(color, float3(0.2126, 0.7152, 0.0722)); }
public float3 rgb_to_denoiser_space(float3 c) { return c / (1.0 + luma(c) * rf.one_over_tonemap_range); }
public float3 denoiser_space_to_rgb(float3 c) { return max(c, 0.0) / max(1.0 - luma(c) * rf.one_over_tonemap_range, 1e-5); }
public float3 rgb_to_ycocg(float3 c) { return float3(dot(c, float3(0.25, 0.5, 0.25)), (c.r - c.b) * 0.5, (2*c.g - c.r - c.b) * 0.25); }
public float3 ycocg_to_rgb(float3 c) { return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z); }
public float get_specular_lobe_half_angle(float r) { return atan(3.0 * r * r); }
public float get_specular_dominant_dir_factor(float r) { float s = saturate(1.0 - r); return s * (sqrt(s) + r); }
public float get_max_frames_accumulated(float frames, float r) { return lerp(2.0, frames, saturate(r / 0.05)); }
public float pack_num_frames(float x) { return x / 32.0; }
public float unpack_num_frames(float x) { return x * 32.0; }
public float2 hammersley16(uint i, uint count, uint2 seed)
{
	return float2(frac(float(i) / count + seed.x / 65536.0), ((reversebits(i) >> 16) ^ seed.y) / 65536.0);
}
public float2 uniform_sample_disk_concentric(float2 e)
{
	float2 p = 2.0 * e - 1.0;
	if (all(p == 0))
		return 0;
	bool horizontal = abs(p.x) > abs(p.y);
	float r = horizontal ? p.x : p.y;
	float theta = horizontal ? 0.78539816 * p.y / r : 1.57079633 - 0.78539816 * p.x / r;
	return r * float2(cos(theta), sin(theta));
}
public float d_ggx(float a2, float NoH)
{
	float h2 = min(NoH * NoH, 1.0);
	float d = (1.0 - h2) + a2 * h2;
	return a2 / max(3.14159265 * d * d, 1e-35);
}
public float4 importance_sample_visible_ggx_pdf(float2 e, float alpha, float3 tangent_v)
{
	float NoV = max(tangent_v.z, 1e-4);
	float3 stretched = normalize_or(float3(alpha * tangent_v.xy, NoV), float3(0, 0, 1));
	// Bounded VNDF spherical cap (Dupuy & Benyoub 2023 / UE 5.8.4 MonteCarlo.ush:451-472)
	// keeps reflected directions in the upper hemisphere and outputs half-vector PDF for Resolve.
	float a = saturate(alpha);
	float s = 1.0 + length(tangent_v.xy);
	float ka2 = a * a;
	float s2 = s * s;
	float k = (s2 - ka2 * s2) / max(s2 + ka2 * NoV * NoV, 1e-12);
	float z = lerp(1.0, -k * stretched.z, e.y);
	float phi = 6.2831853 * e.x;
	float sin_phi, cos_phi;
	sincos(phi, sin_phi, cos_phi);
	float3 cap = float3(sqrt(saturate(1.0 - z * z)) * float2(cos_phi, sin_phi), z);
	float3 h = cap + stretched;
	h = normalize_or(float3(alpha * h.xy, max(0.0, h.z)), float3(0, 0, 1));
	float a2 = alpha * alpha;
	float VoH = max(dot(tangent_v, h), 1e-5);
	float len_v = length(float3(alpha * tangent_v.xy, NoV));
	float pdf = (2.0 * d_ggx(a2, h.z) * VoH) / max(k * NoV + len_v, 1e-12);
	return float4(h, pdf);
}
public float3 sample_reflection_direction(float3 n, float3 v, float roughness, float2 e, out float cone)
{
	float3 h = n;
	cone = 1e-5;
	if (roughness >= 0.001)
	{
		float3 tangent = normalize(cross(abs(n.z) < 0.999 ? float3(0,0,1) : float3(1,0,0), n));
		float3 bitangent = cross(n, tangent);
		e.y *= 1.0 - REFLECTION_GGX_SAMPLING_BIAS;
		float4 sample = importance_sample_visible_ggx_pdf(e, roughness * roughness, float3(dot(v,tangent), dot(v,bitangent), dot(v,n)));
		h = tangent * sample.x + bitangent * sample.y + n * sample.z;
		cone = max(rcp(max(sample.w, 1e-4)), 1e-5);
	}
	return reflect(-v, h);
}
public float3 sample_reflection_direction(float3 n, float3 v, float roughness, uint2 seed, out float cone)
{
	return sample_reflection_direction(n, v, roughness, float2(seed) / 65536.0, cone);
}
public float3 clamp_ray_intensity(float3 radiance)
{
	radiance = max(sanitize_finite(radiance), 0.0);
	return radiance * (REFLECTION_MAX_RAY_INTENSITY / max(REFLECTION_MAX_RAY_INTENSITY, max(radiance.x, max(radiance.y, radiance.z))));
}
