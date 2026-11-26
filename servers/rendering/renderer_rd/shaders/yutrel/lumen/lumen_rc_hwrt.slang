#include "lumen_rc_update_common.slang"
#define YUTREL_RT_SCENE_SET 1
#include "rt_scene.slang"
import ibl_common;
import lumen_lighting_common;
import lumen_surface_cache;
#ifndef LIGHTING_FORMAT
#define LIGHTING_FORMAT "r11g11b10f"
#endif

[[vk::binding(1)]] StructuredBuffer<uint> tile_allocator;
[[vk::binding(2)]] StructuredBuffer<uint2> tile_data;
[[vk::binding(3)]] StructuredBuffer<float4> trace_data;
[[vk::binding(4)]] StructuredBuffer<float4> world_offset;
[[vk::binding(5)]] ConstantBuffer<LumenSceneUniforms> scene;
[[vk::binding(6)]] StructuredBuffer<LumenMeshCardsData> meshes;
[[vk::binding(7)]] StructuredBuffer<LumenCardData> cards;
[[vk::binding(8)]] StructuredBuffer<LumenCardPageData> pages;
[[vk::binding(9)]] StructuredBuffer<uint2> page_table;
[[vk::binding(10)]] StructuredBuffer<uint> instance_mapping;
[[vk::binding(11)]] Texture2D<float4> albedo_atlas;
[[vk::binding(12)]] Texture2D<float2> normals;
[[vk::binding(13)]] Texture2D<float3> emissive_atlas;
[[vk::binding(14)]] Texture2D<float> depths;
[[vk::binding(15)]] Texture2D<float3> direct_atlas;
[[vk::binding(16)]] Texture2D<float3> final_atlas;
[[vk::binding(17)]] Texture2D<float3> indirect_atlas;
[[vk::binding(18)]] TextureCube<float4> sky_cube;
[[vk::binding(19)]] SamplerState point_sampler;
[[vk::binding(20)]] SamplerState sky_sampler;
[[vk::binding(21)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> radiance_probe_atlas;
[[vk::binding(22)]] [[vk::image_format("r16ui")]] RWTexture2D<uint> depth_probe_atlas;

float3 trace_probe_ray(RayDesc ray, out ProbeDepth depth)
{
	RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
	query.TraceRayInline(rt_tlas, RAY_FLAG_NONE, MASK_SURFACE, ray);
	while (query.Proceed())
	{
		if (accept_candidate(query.CandidateInstanceID(), query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
				query.CandidateTriangleBarycentrics(), ray.Direction, false, true))
			query.CommitNonOpaqueTriangleHit();
	}
	depth = {};
	depth.hit = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
	float3 sky_dir = inverse_sky_rotation(ray.Direction, rc.sky_params.y, rc.sky_params.z);
	float3 radiance = 0;
	if (depth.hit)
	{
		uint instance_id = query.CommittedInstanceID();
		RTInstance inst = rt_instances[instance_id];
		RTSurface surface = rt_surfaces[inst.first_surface + query.CommittedGeometryIndex()];
		uint flags = rt_materials[surface.material_id].flags;
		Triangle tri = load_triangle(surface, query.CommittedPrimitiveIndex(), query.CommittedTriangleBarycentrics());
		float area;
		float3 face = tri.face_normal(inst, area);
		if ((flags & CULL_FRONT) != 0)
			face = -face;
		depth.hit_distance = query.CommittedRayT();
		depth.frontface = dot(face, ray.Direction) < 0;
		depth.two_sided = (flags & DOUBLE_SIDED) != 0;
		if (depth.frontface || depth.two_sided)
		{
			LumenSurfaceCacheResources cache = { scene, meshes, cards, pages, page_table, instance_mapping,
				albedo_atlas, normals, emissive_atlas, depths, direct_atlas, final_atlas, indirect_atlas, point_sampler };
			float3 position = ray.Origin + ray.Direction * depth.hit_distance;
			LumenSurfaceCacheHit hit = evaluate_surface_cache_hit(cache, instance_id, position, depth.frontface ? face : -face, 0.10, false);
			radiance = hit.valid ? hit.final_lighting : float3(0);
		}
	}
	else
	{
		depth.hit_distance = ray.TMax;
		radiance = sky_cube.SampleLevel(sky_sampler, sky_dir, 0).rgb * rc.sky_params.x;
	}
	if (depth.hit && rc.sky_light_leaking > 0)
		radiance += sky_cube.SampleLevel(sky_sampler, sky_dir, 4).rgb * rc.sky_params.x * rc.sky_light_leaking * saturate(depth.hit_distance / 20.0);
	return radiance;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void LumenRadianceCacheHardwareRayTracingCS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	uint tile_index = linear_group(group);
	if (tile_index >= tile_allocator[0])
		return;
	uint2 tile;
	uint level, trace_index;
	unpack_trace_tile_info(tile_data[tile_index], tile, level, trace_index);
	ProbeTrace probe = unpack_probe_trace(trace_data[trace_index]);
	uint resolution = (RC_PROBE_RESOLUTION / 2) << level;
	uint2 texel = tile * 8 + lane.xy;
	float3 direction = equi_area_spherical_mapping((texel + 0.5) / float(resolution));
	float tmin = rc.probe_tmin[probe.clipmap];
	RayDesc ray = { rc.camera_position + (probe.center + world_offset[probe.probe_index].xyz), tmin, direction, max(rc.max_trace_distance, tmin) };
	ProbeDepth depth;
	float3 radiance = trace_probe_ray(ray, depth);
	uint scale = RC_PROBE_RESOLUTION / resolution;
	uint2 base = probe_atlas_coord(probe.probe_index) * RC_PROBE_RESOLUTION + texel * scale;
	float3 lighting = quantize_for_float_render_target(radiance, uint3(base / scale, rc.frame_index_mod8), rc.quantization_error);
	uint encoded_depth = encode_probe_depth(depth);
	for (uint y = 0; y < scale; ++y)
		for (uint x = 0; x < scale; ++x)
		{
			radiance_probe_atlas[base + uint2(x, y)] = float4(lighting, 0);
			depth_probe_atlas[base + uint2(x, y)] = encoded_depth;
		}
}
