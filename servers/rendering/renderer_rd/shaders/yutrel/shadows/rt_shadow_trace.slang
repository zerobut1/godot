import common;
import rt_scene;
import rt_shadow_common;
import shading_models;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<uint2> work_surface;
[[vk::binding(2, 0)]] Texture2D<float4> stbn;
[[vk::binding(3, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> raw_shadow;
[[vk::binding(4, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(5, 0)]] Texture2D<float4> gbuffer_b;
[[vk::binding(6, 0)]] Texture2D<float4> gbuffer_d;

struct TraceParams
{
	float4 direction;
	ShadowGrid grid;
	uint samples;
	uint frame_index, has_tlas;
	float fade_start, max_distance;
};
[[vk::push_constant]] ConstantBuffer<TraceParams> params;

// Vec2 STBN, 64 stacked 128x128 slices. Address the working grid even at
// half resolution and move to another part of the tile after each cycle.
float2 disk_sample(uint2 texel, uint index)
{
	uint2 p = (texel + (index >> 6) * uint2(59, 17)) & 127u;
	p.y += (index & 63u) << 7;
	return (stbn.Load(int3(p, 0)).rg * 255.0 + 0.5) / 256.0;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	int2 size = params.grid.work_size();
	if (any(tid.xy >= uint2(size)))
		return;
	int2 pixel = params.grid.frame_pixel(int2(tid.xy), frame);
	float3 Ng;
	float depth;
	unpack_surface(work_surface.Load(int3(tid.xy, 0)), Ng, depth);
	if (depth <= 0 || params.has_tlas == 0)
	{
		raw_shadow[tid.xy] = float2(1, SHADOW_MISS);
		return;
	}
	float3 world = reconstruct_world_position(pixel + 0.5, depth, frame);
	float view_dist = dot(frame.camera_position.xyz - world, frame.camera_forward.xyz);
	if (params.max_distance > 0.0 && view_dist >= params.max_distance)
	{
		raw_shadow[tid.xy] = float2(1, SHADOW_MISS);
		return;
	}
	float fade = params.max_distance > 0.0
			? smoothstep(0.0, 1.0, (params.max_distance - view_dist) / max(params.max_distance - params.fade_start, 1e-5))
			: 1.0;
	float4 b = gbuffer_b.Load(int3(pixel, 0));
	float3 N = normalize_or(b.rgb * 2 - 1, Ng);
	uint model = decode_shading_model_id(gbuffer_c.Load(int3(pixel, 0)).a);
	// The iris can face the light behind the cornea terminator. Trace visibility
	// on either side without applying a second diffusion disk to the eye.
	bool is_two_sided = model == SHADING_HAIR || model == SHADING_TWO_SIDED_FOLIAGE || model == SHADING_EYE;
	float shadow_wrap = 0.0;
	if (model == SHADING_FORWARD_LIT || model == SHADING_UNLIT)
		shadow_wrap = b.a;
	float3 L = params.direction.xyz;
	float radius = params.direction.w;
	// Direct lighting already applies the material NoL. A back-facing normal
	// map must not inject black into the visibility of a lit geometric plane.
	// Retain the smooth and coat horizons at low-poly terminators.
	float3 coat_N = N;
	if (model == SHADING_CLEAR_COAT)
	{
		ClearCoatData coat = unpack_clear_coat(gbuffer_d.Load(int3(pixel, 0)));
		if (coat.clear_coat > 0.0)
			coat_N = coat.clear_coat_normal_ws;
	}
	float NoL = dot(N, L);
	float coat_NoL = dot(coat_N, L);
	float NgL = dot(Ng, L);
	if (!is_two_sided && max(NgL, max(NoL, coat_NoL)) <= -shadow_wrap - sin(radius))
	{
		raw_shadow[tid.xy] = float2(1.0 - fade, SHADOW_MISS);
		return;
	}
	float cam_dist = length(frame.camera_position.xyz - world);
	float3 bias_normal = NgL > 0.0 ? Ng : (NoL <= 0.0 && coat_NoL > 0.0 ? coat_N : N);
	float3 origin = primary_shadow_origin(world, bias_normal, dot(bias_normal, L), cam_dist, frame);
	float t_min = 0.0;
	if (shadow_wrap > 0.0)
	{
		// Explicit forward wrap can extend beyond the geometric terminator.
		float grazing = 1.0 - saturate(NoL);
		float normal_bias = lerp(max(0.0005, cam_dist * 0.0001), max(0.004, cam_dist * 0.001), grazing * grazing * grazing);
		float wrap_t = saturate(-NoL / shadow_wrap);
		float scale = max(1.0, cam_dist * 0.4);
		normal_bias += 0.016 * scale * wrap_t;
		t_min = max(0.002, cam_dist * 0.0005) + 0.022 * scale * wrap_t;
		origin = offset_ray_origin(world + N * normal_bias, N);
	}
	float3 back_origin = is_two_sided ? offset_ray_origin(world, -Ng) : origin;
	float avoid_dist = clamp(cam_dist * 0.01, 0.015, 0.04);
	if (radius <= 0)
	{
		float3 ray_origin = (is_two_sided && dot(Ng, L) < 0.0) ? back_origin : origin;
		float vis = trace_shadow_ray(ray_origin, L, t_min, 1e20, avoid_dist) ? 0.0 : 1.0;
		raw_shadow[tid.xy] = float2(lerp(1.0, vis, fade), 0.0);
		return;
	}
	float tan_radius = tan(radius);
	// Only explicit forward shadow wrap uses this disk. Profile diffusion
	// operates on the diffuse buffer after shadowing, leaving specular sharp.
	float sss_radius = (!is_two_sided && shadow_wrap > 0.0) ? (0.008 * shadow_wrap) : 0.0;
	float3 sss_tangent = sss_radius > 0.0
			? normalize(cross(abs(N.z) < 0.99 ? float3(0, 0, 1) : float3(0, 1, 0), N))
			: float3(0);
	float3 sss_bitangent = sss_radius > 0.0 ? cross(N, sss_tangent) : float3(0);
	uint blocked = 0;
	float closest = 1e20;
	for (uint i = 0; i < params.samples; ++i)
	{
		uint index = params.frame_index * params.samples + i;
		float2 u = disk_sample(tid.xy, index);
		float3 dir = sample_sun_disk(L, tan_radius, u);
		if (!is_two_sided && max(dot(dir, Ng), max(dot(dir, N), dot(dir, coat_N))) <= -shadow_wrap)
			++blocked;
		else
		{
			float3 sample_origin = (is_two_sided && dot(dir, Ng) < 0.0) ? back_origin : origin;
			if (sss_radius > 0.0)
			{
				float2 us = disk_sample(tid.xy + uint2(37, 91), index);
				float r = sss_radius * sqrt(us.x);
				float phi = 6.2831853 * us.y;
				sample_origin += (cos(phi) * sss_tangent + sin(phi) * sss_bitangent) * r;
			}
			float hit_t;
			if (trace_shadow_ray_distance(sample_origin, dir, t_min, 1e20, hit_t, avoid_dist))
			{
				++blocked;
				closest = min(closest, hit_t);
			}
		}
	}
	float vis = 1.0 - float(blocked) / params.samples;
	// UE RayTracingOcclusionRGS keeps the closest *hit* independent of
	// visibility. Neither horizon rejection nor a miss represents a blocker.
	float support = closest < 1e20 ? min(24.0, max(sss_radius, closest * tan_radius) / params.grid.footprint(world, frame)) : SHADOW_MISS;
	raw_shadow[tid.xy] = float2(lerp(1.0, vis, fade), support);
}
