__exported import lumen_screen_probe_common;
__exported import lumen_radiance_cache_common;
import ibl_common;

[[vk::binding(26)]] public TextureCube<float4> sky_cube;
[[vk::binding(27)]] public SamplerState sky_sampler;
[[vk::binding(28)]] public TextureCube<float4> filtered_sky;
[[vk::binding(30)]] public ConstantBuffer<LumenRadianceCacheUniforms> rc;
[[vk::binding(31)]] public Texture3D<uint> rc_indirection;
[[vk::binding(32)]] public StructuredBuffer<float4> rc_offsets;
[[vk::binding(33)]] public Texture2D<float3> rc_radiance;
[[vk::binding(34)]] [[vk::image_format("r16ui")]] public Texture2D<uint> rc_depth;
[[vk::binding(35)]] public SamplerState linear_clamp;

public RadianceCacheCoverage probe_cache_coverage(float3 world)
{
	RadianceCacheCoverage coverage = {};
	if (sp.rc_enabled != 0)
		coverage = get_radiance_cache_coverage(rc, world, 0);
	return coverage;
}
public RadianceCacheSample interpolate_cache(RadianceCacheCoverage coverage, float3 world, float3 direction)
{
	RadianceCacheTextures textures = { rc_radiance, rc_depth, linear_clamp };
	RadianceCacheInterpolation cache = { rc_indirection, rc_offsets, textures };
	return sample_radiance_cache_interpolated(rc, coverage, world, direction, cache);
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
	public uint2 atlas, texel, tile, buffer_coord;
	public float3 world, direction;
	public float2 texel_center;
	public float cone_half_angle;
};
public ProbeRay get_probe_ray(uint index, uint2 texel)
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
public ProbeRay get_compacted_ray(uint lane)
{
	uint index;
	uint2 texel;
	decode_screen_probe_trace_texel(compact_data[lane], index, texel);
	return get_probe_ray(index, texel);
}
