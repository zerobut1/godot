#include "lumen_screen_probe_common.slang"
#define LUMEN_RC_UNIFORM_BINDING 30
#include "lumen_radiance_cache_common.slang"
import ibl_common;
import lumen_lighting_common;

[[vk::binding(26)]] TextureCube<float4> sky_cube;
[[vk::binding(27)]] SamplerState sky_sampler;
[[vk::binding(28)]] TextureCube<float4> filtered_sky;
[[vk::binding(31)]] Texture3D<uint> rc_indirection;
[[vk::binding(32)]] StructuredBuffer<float4> rc_offsets;
[[vk::binding(33)]] Texture2D<float3> rc_radiance;
[[vk::binding(34)]] [[vk::image_format("r16ui")]] Texture2D<uint> rc_depth;
[[vk::binding(35)]] SamplerState linear_clamp;

RadianceCacheCoverage probe_cache_coverage(float3 world)
{
	RadianceCacheCoverage coverage = {};
	if (sp.rc_enabled != 0)
		coverage = get_radiance_cache_coverage(world, 0);
	return coverage;
}
RadianceCacheSample interpolate_cache(RadianceCacheCoverage coverage, float3 world, float3 direction)
{
	RadianceCacheTextures textures = { rc_radiance, rc_depth, linear_clamp };
	RadianceCacheInterpolation cache = { rc_indirection, rc_offsets, textures };
	return sample_radiance_cache_interpolated(coverage, world, direction, cache);
}
float3 sample_sky(float3 direction, float mip)
{
	float3 rotated = inverse_sky_rotation(direction, sp.sky_params.y, sp.sky_params.z);
	return sky_cube.SampleLevel(sky_sampler, rotated, mip).rgb * sp.sky_params.x;
}
float3 skylight_leaking(float3 direction, float distance)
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

#ifdef SPG_WRITE_TRACE
#ifndef LIGHTING_FORMAT
#define LIGHTING_FORMAT "r11g11b10f"
#endif
[[vk::binding(13)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> out_radiance;
[[vk::binding(14)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> out_hit;
#endif

[[vk::binding(20)]] StructuredBuffer<uint> compact_count;
[[vk::binding(21)]] StructuredBuffer<uint> compact_data;
struct ProbeRay
{
	uint2 atlas, texel, tile, buffer_coord;
	float3 world, direction;
	float2 texel_center;
	float cone_half_angle;
};
ProbeRay get_probe_ray(uint index, uint2 texel)
{
	ProbeRay ray;
	ray.atlas = atlas_coord(index);
	ray.texel = texel;
	ray.buffer_coord = ray.atlas * sp.tracing_oct_res + texel;
	ray.tile = screen_tile(probe_pixel(index));
	ray.texel_center = get_probe_texel_center(ray.tile);
	float2 uv = get_probe_tracing_uv(ray_infos.Load(int3(ray.buffer_coord, 0)), ray.texel_center, ray.cone_half_angle);
	ray.direction = equi_area_spherical_mapping(uv);
	ray.world = probe_position.Load(int3(ray.atlas, 0)).xyz;
	return ray;
}
ProbeRay get_compacted_ray(uint lane)
{
	uint index;
	uint2 texel;
	decode_screen_probe_trace_texel(compact_data[lane], index, texel);
	return get_probe_ray(index, texel);
}
