#include "lumen_refl_common.slang"

#define LUMEN_RC_UNIFORM_BINDING 30
#include "lumen_radiance_cache_common.slang"
#define YUTREL_RT_SCENE_SET 1
#include "rt_scene.slang"
import lumen_surface_cache;
import ibl_common;

[[vk::binding(8)]] StructuredBuffer<uint> compact_data;
[[vk::binding(9)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> ray_buffer;
[[vk::binding(10)]] [[vk::image_format("r16ui")]] RWTexture2D<uint> ray_trace_distance;
[[vk::binding(11)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> out_trace_radiance;
[[vk::binding(12)]] [[vk::image_format("r32f")]] RWTexture2D<float> out_trace_hit;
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
[[vk::binding(48)]] SamplerState cache_sampler;
[[vk::binding(49)]] RWStructuredBuffer<uint> feedback_allocator;
[[vk::binding(50)]] RWStructuredBuffer<uint2> feedback_data;
[[vk::binding(51)]] RWStructuredBuffer<uint> last_used;
[[vk::binding(52)]] RWStructuredBuffer<uint> last_used_hi_res;
[[vk::push_constant]] ConstantBuffer<LumenFeedbackParams> feedback_params;

float3 sample_final_lighting(uint instance, float3 world, float3 normal, uint2 tile, float radius)
{
	if (instance >= scene.num_scene_instances || instance_mapping[instance] >= scene.num_mesh_cards)
		return 0;
	LumenMeshCardsData mesh = meshes[instance_mapping[instance]];
	LumenCardLookupResources lookup = { scene, cards, pages, page_table, cache_depth, cache_sampler };
	float3 mesh_pos, axis_weights;
	uint mask = mesh_card_mask(mesh, world, normal, mesh_pos, axis_weights);
	float bias = 0.10 + ((mesh.flags & 1u) != 0 ? 0.50 : 0.0);
	LumenSurfaceCacheHit hit = {};
	LumenCardData card;
	LumenCardSample sample;
	float4 w;
	float weight, best = 0;
	while (next_card_sample(lookup, mesh, world, mesh_pos, axis_weights, bias, true, mask, card, sample, w, weight))
	{
		hit.final_lighting += weight * gather_lighting(final_lighting, cache_sampler, sample.atlas_uv, w);
		hit.weight_sum += weight;
		if (weight > best)
		{
			best = weight;
			hit.winning_card = sample;
		}
	}
	if (hit.weight_sum <= 0)
		return 0;
	if (rf.write_feedback != 0)
		write_surface_cache_feedback(feedback_params, tile, hit, cards[hit.winning_card.card_index], radius, true,
			feedback_allocator, feedback_data, last_used, last_used_hi_res);
	return hit.final_lighting / hit.weight_sum;
}

bool accept_refl_candidate(uint instance, uint geometry, uint primitive, float2 bary, float3 direction, float t)
{
	if (!accept_candidate(instance, geometry, primitive, bary, direction, false, true))
		return false;
	if (t >= 0.05)
		return true;
	RTInstance inst = rt_instances[instance];
	RTSurface surface = rt_surfaces[inst.first_surface + geometry];
	uint flags = rt_materials[surface.material_id].flags;
	if ((flags & DOUBLE_SIDED) != 0)
		return t >= 0.01;
	Triangle tri = load_triangle(surface, primitive, bary);
	float area;
	bool front = dot(tri.face_normal(inst, area), direction) < 0;
	return front != ((flags & CULL_FRONT) != 0);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void trace_hardware(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	uint index = linear_group(group) * 64u + lane;
	if (index >= compact_count[0])
		return;
	uint2 px = unpack_coord(compact_data[index]);
	float3 world = world_at(px), normal = normal_at(px);
	float4 ray_sample = ray_buffer[px];
	bool use_rc;
	float dist = unpack_ray_trace_distance(ray_trace_distance[px], use_rc);
	float tmin = max(out_trace_hit[px], 0.002);
	float tmax = max(dist, 0.002);
	if (tmin < tmax)
		tmin = max(tmin - 0.08, 0.002);
	RayDesc ray = { world + 0.002 * normal, tmin, normalize(ray_sample.xyz), tmax };
	bool hit = false;
	float3 lighting = 0;
	if (ray.TMin < ray.TMax)
	{
		RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
		query.TraceRayInline(rt_tlas, RAY_FLAG_NONE, MASK_SURFACE, ray);
		while (query.Proceed())
		{
			if (accept_refl_candidate(query.CandidateInstanceID(), query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
					query.CandidateTriangleBarycentrics(), ray.Direction, query.CandidateTriangleRayT()))
				query.CommitNonOpaqueTriangleHit();
		}
		hit = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
		if (hit)
		{
			dist = query.CommittedRayT();
			uint instance = query.CommittedInstanceID();
			RTInstance inst = rt_instances[instance];
			RTSurface surface = rt_surfaces[inst.first_surface + query.CommittedGeometryIndex()];
			Triangle tri = load_triangle(surface, query.CommittedPrimitiveIndex(), query.CommittedTriangleBarycentrics());
			float area;
			float3 n = tri.face_normal(inst, area);
			uint flags = rt_materials[surface.material_id].flags;
			if ((flags & CULL_FRONT) != 0)
				n = -n;
			bool front = dot(n, ray.Direction) < 0;
			if (!front)
				n = -n;
			if (front || (flags & DOUBLE_SIDED) != 0)
			{
				float radius = max(dist * sqrt(ray_sample.w / 3.14159265), 0.005);
				lighting = sample_final_lighting(instance, ray.Origin + ray.Direction * dist, n, px, radius);
			}
		}
	}
	if (!hit)
	{
		if (use_rc && rf.rc_enabled != 0)
		{
			float dither = rand3d_pcg16(uint3(px, rf.state_frame_index)).z / 65536.0;
			RadianceCacheCoverage coverage = get_radiance_cache_coverage(world, dither);
			RadianceCacheTextures textures = { rc_radiance, rc_depth, linear_clamp };
			RadianceCacheInterpolation cache = { rc_indirection, rc_offsets, textures };
			RadianceCacheSample sample = sample_radiance_cache_interpolated(coverage, world, ray.Direction, cache);
			lighting = sample.radiance;
			dist = min(sample.trace_hit_distance, rf.max_trace_distance);
		}
		else
		{
			float3 dir = inverse_sky_rotation(ray.Direction, rf.sky_params.y, rf.sky_params.z);
			lighting = prefilter_cubemap.SampleLevel(sky_sampler, dir, 0).rgb * rf.sky_params.x;
		}
	}
	out_trace_radiance[px] = float4(clamp_ray_intensity(lighting * frame.pre_exposure), 0);
	out_trace_hit[px] = encode_ray_distance(dist, hit);
}
