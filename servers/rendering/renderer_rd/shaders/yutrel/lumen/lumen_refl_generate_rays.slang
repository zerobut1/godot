#include "lumen_refl_common.slang"

#define LUMEN_RC_UNIFORM_BINDING 30
#include "lumen_radiance_cache_common.slang"
[[vk::binding(8)]] [[vk::image_format("r32f")]] RWTexture2D<float> out_ray_depth;
[[vk::binding(9)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> out_ray_buffer;
[[vk::binding(10)]] [[vk::image_format("r16ui")]] RWTexture2D<uint> out_ray_trace_distance;
[[vk::binding(11)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> out_trace_radiance;
[[vk::binding(12)]] [[vk::image_format("r32f")]] RWTexture2D<float> out_trace_hit;

[shader("compute")]
[numthreads(8, 8, 1)]
void generate_rays(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	uint2 px = tile_origin(group) + lane.xy;
	if (any(px >= rf.viewport_size))
		return;
	out_trace_radiance[px] = 0;
	out_trace_hit[px] = encode_ray_distance(0, false);
	if (!reflective(px))
	{
		out_ray_depth[px] = -1;
		return;
	}
	float3 world = world_at(px), n = normal_at(px), v = view_dir(world);
	float roughness = gbuffer_c[rf.viewport_origin + px].r;
	float3 h = n;
	float cone = 1e-5;
	uint3 seed = rand3d_pcg16(uint3(px, rf.state_frame_index));
	if (roughness >= 0.001)
	{
		float3 tangent = normalize(cross(abs(n.z) < 0.999 ? float3(0,0,1) : float3(1,0,0), n));
		float3 bitangent = cross(n, tangent);
		float2 e = seed.xy / 65536.0;
		e.y *= 1.0 - REFLECTION_GGX_SAMPLING_BIAS;
		float4 sample = importance_sample_visible_ggx_pdf(e, roughness * roughness, float3(dot(v,tangent), dot(v,bitangent), dot(v,n)));
		h = tangent * sample.x + bitangent * sample.y + n * sample.z;
		cone = max(rcp(max(sample.w, 1e-4)), 1e-5);
	}
	float dist = rf.max_trace_distance;
	bool use_rc = false;
	float rc_roughness = roughness + seed.z / 65536.0 * REFLECTION_RC_ROUGHNESS_FADE_LENGTH;
	if (rf.rc_enabled != 0 && rc_roughness > REFLECTION_RC_MIN_ROUGHNESS)
	{
		RadianceCacheCoverage coverage = get_radiance_cache_coverage(world, seed.z / 65536.0);
		use_rc = coverage.valid;
		if (use_rc)
		{
			float t = saturate((rc_roughness - REFLECTION_RC_MIN_ROUGHNESS) / (REFLECTION_RC_MAX_ROUGHNESS - REFLECTION_RC_MIN_ROUGHNESS));
			dist = min(dist, max(lerp(REFLECTION_RC_MAX_DIST_M, REFLECTION_RC_MIN_DIST_M, t), coverage.min_trace_distance_before_interpolation));
		}
	}
	out_ray_depth[px] = view_depth(world);
	out_ray_buffer[px] = float4(reflect(-v, h), cone);
	out_ray_trace_distance[px] = pack_ray_trace_distance(dist, use_rc);
}
