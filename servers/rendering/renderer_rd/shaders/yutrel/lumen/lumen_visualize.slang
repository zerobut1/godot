/**************************************************************************/
/*  lumen_visualize.slang                                                 */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

import common;
import lumen_common;
import lumen_surface_cache;

// Share the RT scene's alpha-mask, material override and face-culling rules.
// Including the module exposes the same candidate filter used by trace_surface.
#include "rt_scene.slang"

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] ConstantBuffer<LumenSceneUniforms> scene;
[[vk::binding(2, 0)]] StructuredBuffer<LumenMeshCardsData> meshes;
[[vk::binding(3, 0)]] StructuredBuffer<LumenCardData> cards;
[[vk::binding(4, 0)]] StructuredBuffer<LumenCardPageData> pages;
[[vk::binding(5, 0)]] StructuredBuffer<uint2> page_table;
[[vk::binding(6, 0)]] StructuredBuffer<uint> instance_mapping;
[[vk::binding(7, 0)]] Texture2D<float4> albedo_atlas;
[[vk::binding(8, 0)]] Texture2D<float2> normal_atlas;
[[vk::binding(9, 0)]] Texture2D<float3> emissive_atlas;
[[vk::binding(10, 0)]] Texture2D<float> depth_atlas;
[[vk::binding(11, 0)]] SamplerState point_sampler;
[[vk::binding(12, 0)]] Texture2D<float3> direct_lighting_atlas;
[[vk::binding(13, 0)]] RWStructuredBuffer<uint> feedback_allocator;
[[vk::binding(14, 0)]] RWStructuredBuffer<uint2> feedback_buffer;
[[vk::binding(15, 0)]] RWStructuredBuffer<uint> card_page_last_used;
[[vk::binding(16, 0)]] RWStructuredBuffer<uint> card_page_hi_res_last_used;
[[vk::binding(17, 0)]] Texture2D<float3> final_lighting_atlas;
[[vk::binding(18, 0)]] Texture2D<float3> indirect_lighting_atlas;

struct CacheViewParams
{
	int2 render_origin, render_size, output_origin, output_size;
	uint mode, output_linear, hi_res;
	LumenFeedbackParams feedback;
};
[[vk::push_constant]] ConstantBuffer<CacheViewParams> params;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

float3 display_radiance(float3 radiance)
{
	float3 c = max(sanitize_finite(radiance), 0.0);
	return linear_to_srgb(c / (1.0 + c));
}

float3 visualize_hit(float2 pixel, uint2 dither_coord, uint mode)
{
	float3 origin = reconstruct_world_position(pixel, 1.0, frame);
	float3 far_point = reconstruct_world_position(pixel, 0.0, frame);
	float3 direction = frame.camera_forward.w != 0 ? -frame.camera_forward.xyz : normalize(origin - frame.camera_position.xyz);
	RayDesc ray = { origin, 0.0, direction, length(far_point - origin) };
	// Force callbacks so an opaque BLAS cannot commit a culled back face.
	RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
	query.TraceRayInline(rt_tlas, RAY_FLAG_NONE, MASK_SURFACE, ray);
	while (query.Proceed())
	{
		if (accept_candidate(query.CandidateInstanceID(), query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
				query.CandidateTriangleBarycentrics(), direction, false))
			query.CommitNonOpaqueTriangleHit();
	}
	if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
		return 0;

	uint instance_id = query.CommittedInstanceID();
	RTInstance instance = rt_instances[instance_id];
	RTSurface surface = rt_surfaces[instance.first_surface + query.CommittedGeometryIndex()];
	Triangle tri = load_triangle(surface, query.CommittedPrimitiveIndex(), query.CommittedTriangleBarycentrics());
	float area;
	float3 n = tri.face_normal(instance, area);
	n = dot(n, direction) > 0 ? -n : n;
	float3 pos = origin + direction * query.CommittedRayT();
	LumenSurfaceCacheResources cache = { scene, meshes, cards, pages, page_table, instance_mapping,
		albedo_atlas, normal_atlas, emissive_atlas, depth_atlas, direct_lighting_atlas, final_lighting_atlas, indirect_lighting_atlas, point_sampler };
	LumenSurfaceCacheHit hit = evaluate_surface_cache_hit(cache, instance_id, pos, n, 0.10, params.hi_res != 0);
	if (!hit.valid)
		return hit.valid_mesh ? float3(1, 0, 1) : float3(1, 1, 0);
	// One vertical pixel at the ray hit distance (a constant width for an orthographic view).
	float pixel_width = 2.0 * frame.inv_viewport_size.y / length(frame.unjittered_view_projection[1].xyz);
	float pixel_world_footprint = frame.camera_forward.w != 0 ? pixel_width : pixel_width * query.CommittedRayT();
	write_surface_cache_feedback(params.feedback, dither_coord, hit, cards[hit.winning_card.card_index], pixel_world_footprint,
			params.hi_res != 0, feedback_allocator, feedback_buffer, card_page_last_used, card_page_hi_res_last_used);
	if (mode == 24)
		return linear_to_srgb(hit.albedo);
	if (mode == 25)
		return hit.normal * 0.5 + 0.5;
	if (mode == 26)
		return display_radiance(hit.emissive);
	if (mode == 27)
		return display_radiance(hit.direct_lighting);
	if (mode == 28)
		return display_radiance(hit.indirect_lighting);
	if (mode == 29)
		return display_radiance(hit.final_lighting);
	uint index = hit.winning_card.card_index;
	float2 rg = float2(index % 4, (index / 4) % 4) / 3.0;
	float2 grid = frac(hit.winning_card.atlas_uv * scene.physical_atlas_size / CARD_TILE_SIZE);
	float2 line = smoothstep(abs(grid - 0.5), 0.0, 0.01);
	return float3(rg, saturate(1.0 - rg.x - rg.y)) * lerp(0.25, 1.0, line.x * line.y);
}

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target0
{
	float2 uv = (position.xy - params.output_origin) / float2(params.output_size);
	uint mode = params.mode;
	if (mode == 23)
	{
		// Albedo and normal above mesh cards and final lighting.
		mode = uv.y < 0.5 ? (uv.x < 0.5 ? 24 : 25) : (uv.x < 0.5 ? 30 : 29);
		uv = frac(uv * 2.0);
	}
	int2 local = min(int2(uv * params.render_size), params.render_size - 1);
	float3 color = visualize_hit(float2(params.render_origin + local) + 0.5, uint2(position.xy), mode);
	return float4(params.output_linear != 0 ? srgb_to_linear(color) : color, 1);
}
