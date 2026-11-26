#include "lumen_tv_common.slang"
#define LUMEN_RC_UNIFORM_BINDING 30
#include "lumen_radiance_cache_common.slang"
#define YUTREL_RT_SCENE_SET 1
#include "rt_scene.slang"
import ibl_common;
import lumen_surface_cache;

[[vk::binding(4)]] Texture2D<float> scene_depth;
[[vk::binding(5)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture3D<float4> out_trace_radiance;
[[vk::binding(26)]] TextureCube<float4> prefilter_cubemap;
[[vk::binding(27)]] SamplerState sky_sampler;
[[vk::binding(31)]] Texture3D<uint> rc_indirection;
[[vk::binding(32)]] StructuredBuffer<float4> rc_offsets;
[[vk::binding(33)]] Texture2D<float3> rc_radiance;
[[vk::binding(34)]] [[vk::image_format("r16ui")]] Texture2D<uint> rc_depth;
[[vk::binding(35)]] SamplerState linear_clamp;
[[vk::binding(40)]] ConstantBuffer<LumenSceneUniforms> scene;
[[vk::binding(41)]] StructuredBuffer<LumenMeshCardsData> meshes;
[[vk::binding(42)]] StructuredBuffer<LumenCardData> cards;
[[vk::binding(43)]] StructuredBuffer<LumenCardPageData> pages;
[[vk::binding(44)]] StructuredBuffer<uint2> page_table;
[[vk::binding(45)]] StructuredBuffer<uint> instance_mapping;
[[vk::binding(46)]] Texture2D<float> cache_depth;
[[vk::binding(47)]] Texture2D<float3> final_lighting;

struct TraceParams { uint rc_enabled; };
[[vk::push_constant]] ConstantBuffer<TraceParams> trace_params;

float3 sample_card_lighting(uint instance, float3 world, float3 normal, float radius)
{
	if (instance >= scene.num_scene_instances || instance_mapping[instance] >= scene.num_mesh_cards)
		return 0;
	LumenMeshCardsData mesh = meshes[instance_mapping[instance]];
	LumenCardLookupResources lookup = { scene, cards, pages, page_table, cache_depth, point_clamp };
	float3 mesh_pos, axis_weights;
	uint mask = mesh_card_mask(mesh, world, normal, mesh_pos, axis_weights);
	float bias = min(radius, 0.10) + ((mesh.flags & 1u) != 0 ? 0.50 : 0.0);
	float3 sum = 0;
	float total = 0;
	LumenCardData card;
	LumenCardSample sample;
	float4 w;
	float weight;
	while (next_card_sample(lookup, mesh, world, mesh_pos, axis_weights, bias, false, mask, card, sample, w, weight))
	{
		sum += weight * gather_lighting(final_lighting, point_clamp, sample.atlas_uv, w);
		total += weight;
	}
	return total > 0 ? sum / total : float3(0);
}

float3 trace_volume_ray(float3 world, float3 dir, float cone_half_angle)
{
	RadianceCacheCoverage coverage = {};
	if (trace_params.rc_enabled != 0)
	{
		uint finest = get_radiance_probe_clipmap(world, 0.5);
		if (finest < RC_NUM_CLIPMAPS)
		{
			uint c = min(finest + tv.rc_clipmap_bias, RC_NUM_CLIPMAPS - 1);
			coverage.clipmap = c;
			coverage.valid = true;
			coverage.min_trace_distance_before_interpolation = rc.probe_tmin[c] + rc.clipmap_corner_and_cell_size[c].w * sqrt(3.0);
		}
	}
	float limit = coverage.valid ? min(tv.max_trace_distance, coverage.min_trace_distance_before_interpolation) : tv.max_trace_distance;
	RayDesc ray = { world, 0.0, dir, limit };
	RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
	query.TraceRayInline(rt_tlas, RAY_FLAG_NONE, MASK_SURFACE, ray);
	while (query.Proceed())
	{
		if (accept_candidate(query.CandidateInstanceID(), query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
				query.CandidateTriangleBarycentrics(), dir, false, true))
			query.CommitNonOpaqueTriangleHit();
	}
	float3 sky_dir = inverse_sky_rotation(dir, tv.sky_params.y, tv.sky_params.z);
	float hit_dist;
	float3 radiance = 0;
	if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
	{
		hit_dist = query.CommittedRayT();
		uint instance = query.CommittedInstanceID();
		RTInstance inst = rt_instances[instance];
		RTSurface surface = rt_surfaces[inst.first_surface + query.CommittedGeometryIndex()];
		Triangle tri = load_triangle(surface, query.CommittedPrimitiveIndex(), query.CommittedTriangleBarycentrics());
		float area;
		float3 normal = tri.face_normal(inst, area);
		uint flags = rt_materials[surface.material_id].flags;
		if ((flags & CULL_FRONT) != 0)
			normal = -normal;
		bool front = dot(normal, dir) < 0;
		if (front || (flags & DOUBLE_SIDED) != 0)
			radiance = sample_card_lighting(instance, world + dir * hit_dist, front ? normal : -normal, max(hit_dist * tan(cone_half_angle), 0.005));
	}
	else if (coverage.valid)
	{
		RadianceCacheTextures textures = { rc_radiance, rc_depth, linear_clamp };
		RadianceCacheInterpolation cache = { rc_indirection, rc_offsets, textures };
		RadianceCacheSample sample = sample_radiance_cache_interpolated(coverage, world, dir, cache);
		hit_dist = sample.trace_hit_distance;
		radiance = sample.radiance;
	}
	else
		return prefilter_cubemap.SampleLevel(sky_sampler, sky_dir, 0).rgb * tv.sky_params.x;

	if (tv.sky_light_leaking > 0)
	{
		float mip = tv.sky_prefilter_max_mip * 0.3 * (2.0 - 0.3);
		float full_distance = clamp(tv.max_trace_distance, 0.001, 10.0);
		radiance += prefilter_cubemap.SampleLevel(sky_sampler, sky_dir, mip).rgb * tv.sky_params.x * tv.sky_light_leaking * saturate(hit_dist / full_distance);
	}
	return radiance;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void TraceTranslucencyVolumeCS(uint3 tid : SV_DispatchThreadID)
{
	uint3 cell = uint3(tid.xy / TV_OCT_RESOLUTION, tid.z);
	if (any(cell >= tv.grid_size))
		return;
	float3 radiance = 0;
	if (is_froxel_visible(cell))
	{
		float3 offset = tv.frame_jitter_offset;
		apply_depth_constraints_to_offset(cell, offset, scene_depth);
		float depth;
		float3 world = compute_froxel_world_position(cell, offset, depth);
		float2 jitter = float2(rand3d_pcg16(uint3(cell.xy, tv.direction_frame)).xy) / 65536.0;
		float3 dir = equi_area_spherical_mapping((tid.xy % TV_OCT_RESOLUTION + jitter) / TV_OCT_RESOLUTION);
		float cone = acos(1.0 - 1.0 / (TV_OCT_RESOLUTION * TV_OCT_RESOLUTION));
		radiance = trace_volume_ray(world, dir, cone) * frame.pre_exposure;
		radiance *= TV_MAX_RAY_INTENSITY / max(TV_MAX_RAY_INTENSITY, max(radiance.x, max(radiance.y, radiance.z)));
	}
	out_trace_radiance[tid] = float4(quantize_for_float_render_target(radiance, volume_noise_seed(tid, tid.z), tv.quantization_error), 0);
}
