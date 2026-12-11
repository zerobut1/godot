import common;
import rtao_common;
import rt_scene;
import rt_shadow_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<uint2> work_surface;
[[vk::binding(2, 0)]] Texture2D<float> scene_depth;
[[vk::binding(3, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> raw_shadow;
[[vk::binding(4, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(5, 0)]] Texture2D<float4> gbuffer_b;

struct TraceParams
{
	float4 direction;
	ShadowGrid grid;
	uint samples;
	uint frame_index, has_tlas;
	float fade_start, max_distance;
};
[[vk::push_constant]] ConstantBuffer<TraceParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	int2 size = params.grid.work_size();
	if (any(tid.xy >= uint2(size)))
		return;
	int2 pixel = params.grid.frame_pixel(int2(tid.xy), frame);
	float3 N;
	float depth;
	unpack_surface(work_surface.Load(int3(tid.xy, 0)), N, depth);
	if (depth <= 0 || params.has_tlas == 0)
	{
		raw_shadow[tid.xy] = float2(1, 0);
		return;
	}
	float3 world = reconstruct_world_position(pixel + 0.5, depth, frame);
	float view_dist = dot(frame.camera_position.xyz - world, frame.camera_forward.xyz);
	if (params.max_distance > 0.0 && view_dist >= params.max_distance)
	{
		raw_shadow[tid.xy] = float2(1.0, 0.0);
		return;
	}
	float fade = params.max_distance > 0.0
			? smoothstep(0.0, 1.0, (params.max_distance - view_dist) / max(params.max_distance - params.fade_start, 1e-5))
			: 1.0;
	float3 Ng = geometric_normal(scene_depth, frame, pixel, params.grid.full_size, depth, world, N);
	uint model = decode_shading_model_id(gbuffer_c.Load(int3(pixel, 0)).a);
	bool is_two_sided = model == SHADING_HAIR || model == SHADING_TWO_SIDED_FOLIAGE;
	float shadow_wrap = 0.0;
	if (model == SHADING_FORWARD_LIT || model == SHADING_UNLIT)
		shadow_wrap = gbuffer_b.Load(int3(pixel, 0)).a;
	else if (model == SHADING_EYE)
		shadow_wrap = 0.35;
	float3 L = params.direction.xyz;
	float radius = params.direction.w;
	if (!is_two_sided && dot(N, L) <= -shadow_wrap - sin(radius))
	{
		raw_shadow[tid.xy] = float2(1.0 - fade, 0.0);
		return;
	}
	float cam_dist = length(frame.camera_position.xyz - world);
	float NoL = dot(N, L);
	// Purely smooth-N outward bias (never steps inward into opaque meshes, avoiding
	// skull/cavity self-intersections while eliminating flat-triangle Ng discontinuities).
	float grazing = 1.0 - saturate(NoL);
	float g3 = grazing * grazing * grazing;
	float normal_bias = lerp(max(0.0005, cam_dist * 0.0001), max(0.004, cam_dist * 0.001), g3);
	float t_min = max(0.002, cam_dist * 0.0005);
	if (!is_two_sided && shadow_wrap > 0.0 && NoL < 0.0)
	{
		// Subsurface wrapped-terminator offset: smoothly steps along outward N and forward along L
		// (t_min) toward the sunlit terminator where lateral subsurface light enters, staying strictly
		// outside the mesh (dot(offset, N) > 0) with zero peter-panning at NoL = 0.
		float wrap_t = saturate(-NoL / max(shadow_wrap, 1e-4));
		float scale = max(1.0, cam_dist * 0.4);
		normal_bias += 0.016 * scale * wrap_t;
		t_min += 0.022 * scale * wrap_t;
	}
	float3 origin = offset_ray_origin(world + N * normal_bias, N);
	float3 back_origin = is_two_sided ? offset_ray_origin(world, -Ng) : origin;
	float avoid_dist = clamp(cam_dist * 0.01, 0.015, 0.04);
	if (radius <= 0)
	{
		float3 ray_origin = (is_two_sided && dot(Ng, L) < 0.0) ? back_origin : origin;
		float vis = trace_shadow_ray(ray_origin, L, t_min, 1e20, avoid_dist) ? 0.0 : 1.0;
		raw_shadow[tid.xy] = float2(lerp(1.0, vis, fade), 0.0);
		return;
	}
	// A constant-depth neighbor measures the pixel footprint even at a silhouette.
	float footprint = length(reconstruct_world_position(pixel + float2(1.5, 0.5), depth, frame) - world);
	float tan_radius = tan(radius);
	float penumbra_scale = tan_radius / max(footprint * params.grid.pixel_scale, 1e-6);
	// Subsurface scatter disk sampling for wrapped materials (shadow_wrap > 0): physically softens
	// ultra-sharp contact edges and pore-normal jitter across the lateral skin scatter radius
	// using the existing temporal/denoise pipeline at zero extra ray cost.
	float sss_radius = (!is_two_sided && shadow_wrap > 0.0) ? (0.008 * shadow_wrap) : 0.0;
	float sss_penumbra = sss_radius > 0.0
			? min(14.0, (sss_radius * 1.5) / max(footprint * params.grid.pixel_scale, 1e-6))
			: 0.0;
	float3 sss_tangent = sss_radius > 0.0
			? normalize(cross(abs(N.z) < 0.99 ? float3(0, 0, 1) : float3(0, 1, 0), N))
			: float3(0);
	float3 sss_bitangent = sss_radius > 0.0 ? cross(N, sss_tangent) : float3(0);
	uint seed = hash_pixel(tid.x + uint(size.x) * tid.y);
	uint2 rotation = uint2(seed, hash_pixel(seed + 1));
	uint2 sss_rot = uint2(hash_pixel(seed + 2), hash_pixel(seed + 3));
	uint blocked = 0;
	float penumbra = 0;
	for (uint i = 0; i < params.samples; ++i)
	{
		uint index = params.frame_index * params.samples + i;
		float2 u = float2((rotation + index * uint2(0xc13fa9a9u, 0x91e10da5u)) >> 8) / 16777216.0;
		float3 dir = sample_sun_disk(L, tan_radius, u);
		if (!is_two_sided && dot(dir, N) <= -shadow_wrap)
			++blocked;
		else
		{
			float3 sample_origin = (is_two_sided && dot(dir, Ng) < 0.0) ? back_origin : origin;
			if (sss_radius > 0.0)
			{
				float2 us = float2((sss_rot + index * uint2(0x9e3779b9u, 0x7f4a7c15u)) >> 8) / 16777216.0;
				float r = sss_radius * sqrt(us.x);
				float phi = 6.2831853 * us.y;
				sample_origin += (cos(phi) * sss_tangent + sin(phi) * sss_bitangent) * r;
			}
			float hit_t;
			if (trace_shadow_ray_distance(sample_origin, dir, t_min, 1e20, hit_t, avoid_dist))
			{
				++blocked;
				penumbra += max(sss_penumbra, min(24.0, hit_t * penumbra_scale));
			}
		}
	}
	float vis = 1.0 - float(blocked) / params.samples;
	float out_penumbra = blocked > 0u ? (penumbra / float(blocked)) : sss_penumbra;
	raw_shadow[tid.xy] = float2(lerp(1.0, vis, fade), out_penumbra);
}
