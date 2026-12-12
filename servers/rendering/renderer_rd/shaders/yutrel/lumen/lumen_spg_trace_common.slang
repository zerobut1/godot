__exported import lumen_screen_probe_common;
__exported import lumen_radiance_cache_common;
import ibl_common;

[[vk::binding(26)]] public TextureCube<float4> sky_cube;
[[vk::binding(27)]] public SamplerState sky_sampler;
[[vk::binding(28)]] public TextureCube<float4> filtered_sky;
[[vk::binding(30)]] public StructuredBuffer<uint4> trace_data;
[[vk::binding(48)]] public Texture2D<float4> blue_noise;

// A trace can stop at a clipmap even when its eight interpolation corners
// aren't all allocated. Cache both decisions and the full FP32 distance.
// Word 0 holds the clipmap (bits 0-7), speed/flags (8-23) and corner validity (31).
public static const uint PROBE_CORNERS_VALID = 0x80000000u;

public RadianceCacheCoverage unpack_probe_coverage(uint2 packed, bool check_corners)
{
	RadianceCacheCoverage coverage;
	coverage.clipmap = packed.x & 255u;
	coverage.valid = check_corners ? (packed.x & PROBE_CORNERS_VALID) != 0 : coverage.clipmap < RC_NUM_CLIPMAPS;
	coverage.min_trace_distance_before_interpolation = asfloat(packed.y);
	return coverage;
}
public float3 sample_sky(float3 direction, float mip)
{
	float3 rotated = inverse_sky_rotation(direction, sp.sky_params.y, sp.sky_params.z);
	return sky_cube.SampleLevel(sky_sampler, rotated, mip).rgb * sp.sky_params.x;
}
public float3 skylight_leaking(float3 direction, float distance)
{
	if (sp.sky_light_leaking <= 0)
		return 0;
	// UE's 0.3 perceptual roughness in Yutrel's prefiltered GGX mip chain.
	const float roughness = 0.3;
	float mip = sp.sky_prefilter_max_mip * roughness * (2.0 - roughness);
	float3 rotated = inverse_sky_rotation(direction, sp.sky_params.y, sp.sky_params.z);
	float full_distance = clamp(10.0, 0.001, max(0.001, sp.max_trace_distance));
	return filtered_sky.SampleLevel(sky_sampler, rotated, mip).rgb * sp.sky_params.x * sp.sky_light_leaking * saturate(distance / full_distance);
}

[[vk::binding(20)]] public StructuredBuffer<uint> compact_count;
[[vk::binding(21)]] public StructuredBuffer<uint> compact_data;
public struct ProbeRay
{
	public uint2 atlas, texel, buffer_coord;
	public float3 world, direction;
	public float2 texel_center;
	public float depth;
	public uint speed;
	public uint2 coverage;
	public float cone_half_angle;
	public uint trace_resolution;
};
public ProbeRay get_probe_ray(uint index, uint2 texel)
{
	ProbeRay ray;
	ray.atlas = atlas_coord(index);
	ray.texel = texel;
	ray.buffer_coord = ray.atlas * sp.tracing_oct_res + texel;
	uint4 data = trace_data[index];
	ray.coverage = data.xy;
	ray.speed = (data.x >> 8u) & 0xffffu;
	ray.texel_center = asfloat(data.zw);
	float2 uv = get_probe_tracing_uv(ray_infos.Load(int3(ray.buffer_coord, 0)), ray.texel_center, ray.cone_half_angle, ray.trace_resolution);
	ray.direction = equi_area_spherical_mapping(uv);
	float4 position = probe_position.Load(int3(ray.atlas, 0));
	ray.world = position.xyz;
	ray.depth = position.w;
	return ray;
}
public ProbeRay get_compacted_ray(uint lane)
{
	uint index;
	uint2 texel;
	decode_screen_probe_trace_texel(compact_data[lane], index, texel);
	return get_probe_ray(index, texel);
}
