import common;
import brdf;
import ibl_common;
import pbr;
import rt_scene_core;
import yutrel_forward;

[[vk::binding(0, 2)]] public ParameterBlock<RTScene> yutrel_rt_scene;

public bool yutrel_rt_has_scene()
{
	return true;
}

struct ForwardHitShadows : IShadowRayTracer
{
	static bool trace_shadow(float3 origin, float3 dir, float t_min, float t_max)
	{
		return yutrel_rt_scene.trace_shadow_ray(origin, dir, t_min, t_max);
	}
};

float2 forward_rect_jitter(ForwardInput input, uint offset)
{
	uint t = (input.has_temporal_aa ? input.frame_index : 0u) + offset;
	float2 px = floor(input.frag_coord.xy);
	return float2(interleaved_gradient_noise(px, t), interleaved_gradient_noise(px.yx + 17.0, t));
}

bool trace_reflection_ray(ForwardInput fin, float3 origin, float3 dir, float t_min, float t_max,
		out float3 out_radiance, out float out_hit_t)
{
	out_radiance = float3(0.0);
	out_hit_t = t_max;

	RTGeometryHit geom;
	if (!yutrel_rt_scene.trace_surface_geometry(origin, dir, t_min, t_max, geom, true))
	{
		return false;
	}
	out_hit_t = min(geom.t, t_max);
	if (!geom.is_front_face && !geom.is_double_sided)
		return true;

	// Fully covered hits need neither the material nor any secondary lighting queries.
	float screen_w = 0.0;
	float3 screen_rad = float3(0.0);
	float4 clip = mul_4x4(yutrel_frame.view_projection, float4(geom.world_pos, 1.0));
	if (clip.w > 0.0)
	{
		float2 ndc = clip.xy / clip.w;
		float2 vp_uv = ndc * 0.5 + 0.5;
		if (all(vp_uv > float2(0.002)) && all(vp_uv < float2(0.998)))
		{
			float2 proj_px = yutrel_frame.viewport_origin + vp_uv / max(yutrel_frame.inv_viewport_size, float2(1e-6));
			float scene_d = yutrel_load_scene_depth(int2(proj_px));
			if (scene_d > 0.0)
			{
				float3 scene_w = reconstruct_world_position(proj_px, scene_d, yutrel_frame);
				float world_err = length(scene_w - geom.world_pos);
				float tol = max(0.30, geom.t * 0.04);
				if (world_err < tol)
				{
					float2 edge = min(vp_uv, 1.0 - vp_uv);
					float edge_w = smoothstep(0.002, 0.06, min(edge.x, edge.y));
					float err_w = 1.0 - smoothstep(tol * 0.5, tol, world_err);
					screen_w = edge_w * err_w;
					if (screen_w > 0.0)
					{
						float2 tex_uv = yutrel_pixel_to_scene_uv(proj_px);
						screen_rad = yutrel_sample_scene_color(tex_uv);
						if (screen_w >= 0.9999)
						{
							out_radiance = screen_rad;
							return true;
						}
					}
				}
			}
		}
	}

	// Analytical hardware RT hit shading (used only for off-screen / occluded hits and border blending).
	float dist_to_cam = length(yutrel_frame.camera_position.xyz - origin);
	float2 ray_cone = float2(max(0.002, dist_to_cam * 0.0015), 0.004);
	RTHit hit = yutrel_rt_scene.evaluate_surface_hit(geom, dir, ray_cone);
	float3 analytical = hit.surface.self_illumination();
	if (hit.surface.shading_model_id != SHADING_UNLIT)
	{
		float3 N = dot(hit.surface.normal_ws, -dir) > MIN_N_DOT_V ? hit.surface.normal_ws : hit.geometric_normal;
		// RTScene exposes the Standard/Unlit proxy at secondary hits. Evaluate
		// the same compensated GGX response as the deferred reflection pass.
		float NoV = max(dot(N, -dir), MIN_N_DOT_V);
		float r = max(hit.surface.roughness, MIN_PERCEPTUAL_ROUGHNESS);
		float3 f0 = standard_f0(hit.surface.base_color, hit.surface.metallic, hit.surface.specular);
		float2 dfg = yutrel_dfg_lut.SampleLevel(yutrel_linear_clamp, float2(NoV, r), 0);
		float3 compensation = energy_compensation(f0, dfg.y);
		float3 response = specular_response(dfg, f0, standard_f90(f0), compensation);
		float3 diffuse = hit.surface.base_color * (1.0 - hit.surface.metallic) * saturate(1.0 - response);
		float3 hit_origin = offset_ray_origin(hit.world_pos, hit.geometric_normal);
		float hit_t_min = max(0.004, hit.t * 0.001);

		for (uint i = 0; i < fin.light_count; ++i)
		{
			ForwardDirectionalLight dl = yutrel_directional_lights[i];
			float3 L = dl.direction;
			float NoL = dot(N, L);
			if (NoL <= 0.0 || dot(hit.geometric_normal, L) <= 0.0)
				continue;
			float vis = 1.0;
			if (dl.shadow_index != 0xffffffffu && dl.shadow_opacity > 0.0 && yutrel_rt_scene.trace_shadow_ray(hit_origin, L, hit_t_min, 1e20))
				vis -= dl.shadow_opacity;
			float3 H = normalize_or(L - dir, N);
			analytical += evaluate_brdf(diffuse, f0, r * r, NoV, NoL, saturate(dot(N, H)), saturate(dot(L, H)), compensation)
					* dl.radiance * (NoL * vis);
		}

		// An off-screen hit has no valid camera cluster.
		LocalLightShadowRay<ForwardHitShadows> shadow = { hit_origin, hit.geometric_normal, hit_t_min };
		for (uint i = 0; i < yutrel_local_light_count(); ++i)
		{
			float3 L;
			float NoL;
			LocalLightData light = yutrel_clustered_lights.lights[i];
			float3 incident;
			if ((light.flags & IS_RECT) != 0u)
				incident = shadow.incident_rect_light(light, hit.world_pos, N, yutrel_area_light_atlas,
						yutrel_linear_clamp, L, NoL, forward_rect_jitter(fin, i + 1u));
			else
				incident = shadow.incident_light(light, hit.world_pos, N, L, NoL);
			if (any(incident != 0))
			{
				float3 H = normalize_or(L - dir, N);
				analytical += incident * evaluate_brdf(diffuse, f0, r * r, NoV, NoL, saturate(dot(N, H)), saturate(dot(L, H)), compensation);
			}
		}

		if (fin.has_ibl && fin.sky_intensity > 0.0)
		{
			float3 sky_amb = yutrel_evaluate_ambient_sh(N, fin.sky_sin_rot, fin.sky_cos_rot, fin.sky_intensity);
			float3 specular = hit.surface.metallic > 0.01
					? sample_prefiltered_specular(yutrel_prefilter_cubemap, yutrel_cube_sampler, N, -dir, r,
							fin.sky_sin_rot, fin.sky_cos_rot, fin.prefilter_max_mip) * fin.sky_intensity
					: sky_amb;
			float ao = hit.surface.material_ao;
			float specular_ao = saturate(pow(NoV + ao, exp2(-16.0 * r * r - 1.0)) - 1.0 + ao);
			analytical += diffuse * sky_amb * ao + specular * response * specular_ao;
		}
	}

	out_radiance = screen_w > 0.0 ? lerp(analytical, screen_rad, screen_w) : analytical;
	return true;
}

// Fragment quads occupy four consecutive subgroup lanes. A material can call either
// helper from divergent control flow, so only elect leaders among current participants.
uint forward_rt_leader(uint lane, uint rate)
{
	uint base = lane & ~3u;
	uint4 active = WaveActiveBallot(true);
	uint4 real = WaveActiveBallot(!IsHelperLane());
	uint mask = (active[base >> 5u] >> (base & 31u)) & 15u;
	uint covered = (real[base >> 5u] >> (base & 31u)) & 15u;
	// Only rotate the elected lane per frame when a temporal upscaler/AA is active;
	// keep native un-jittered output temporally stable on static cameras.
	uint frame = yutrel_frame.camera_position.w > 0.5 ? yutrel_frame.frame_index : 0u;
	if (rate == 2u && mask == 15u && covered != 0u)
	{
		uint pref = frame & 3u;
		return base + (((covered >> pref) & 1u) != 0u ? pref : uint(firstbitlow(covered)));
	}

	// Incomplete quads can still share across a fully covered horizontal pair.
	uint row = lane & 2u;
	if (((covered >> row) & 3u) == 3u)
		return base + row + ((frame ^ (row >> 1u)) & 1u);
	return lane;
}

// Recheck after the divergent ray query. A subgroup shuffle accepts a per-lane
// source, including self if the elected lane did not reconverge with this invocation.
uint forward_rt_source(uint lane, uint leader)
{
	uint4 traced = WaveActiveBallot(lane == leader);
	return ((traced[leader >> 5u] >> (leader & 31u)) & 1u) != 0u ? leader : lane;
}

public bool yutrel_rt_trace_shadow(float3 origin, float3 dir, float t_min, float t_max, float avoid_self_dist = 0.0)
{
	uint rate = yutrel_indirect_params.forward_rt_reflection_rate;
	uint lane = WaveGetLaneIndex();
	uint leader = rate == 0u ? lane : forward_rt_leader(lane, rate);
	for (;;)
	{
		bool blocked = false;
		if (lane == leader)
			blocked = yutrel_rt_scene.trace_shadow_ray(origin, dir, t_min, t_max, avoid_self_dist);
		if (rate == 0u)
			return blocked;
		uint source = forward_rt_source(lane, leader);
		uint shared_blocked = WaveReadLaneAt(uint(blocked), source);
		if (source == leader)
			return shared_blocked != 0u;
		// Only a follower separated from its leader needs a second pass.
		leader = lane;
		rate = 0u;
	}
}

public float yutrel_rt_local_light_visibility(ForwardInput input, LocalLightData light, float3 normal_ws, float3 L, float dist)
{
	if ((light.flags & HAS_SHADOW) == 0u || light.shadow_opacity <= 0.0 || dist <= 0.0)
		return 1.0;
	if ((light.flags & IS_RECT) != 0u)
	{
		FRect rect = build_rect(light, input.world_pos);
		FSphericalRectSample ray = sample_spherical_rect(forward_rect_jitter(input, 0u), build_spherical_rect(rect));
		L = ray.Direction;
		dist = ray.Distance;
		if (dot(normal_ws, L) <= 0.0)
			return 1.0;
	}
	float3 origin = offset_ray_origin(input.world_pos, normal_ws);
	return yutrel_rt_trace_shadow(origin, L, 0.002, max(0.002, dist - 0.01)) ? 1.0 - light.shadow_opacity : 1.0;
}

public bool yutrel_rt_trace_reflection(ForwardInput fin, float3 origin, float3 dir, float t_min, float t_max,
		out float3 out_radiance, out float out_hit_t)
{
	uint rate = yutrel_indirect_params.forward_rt_reflection_rate;
	uint lane = WaveGetLaneIndex();
	uint leader = rate == 0u ? lane : forward_rt_leader(lane, rate);
	for (;;)
	{
		out_radiance = float3(0.0);
		out_hit_t = t_max;
		bool hit = false;
		if (lane == leader)
			hit = trace_reflection_ray(fin, origin, dir, t_min, t_max, out_radiance, out_hit_t);
		if (rate == 0u)
			return hit;
		uint source = forward_rt_source(lane, leader);
		float4 result = WaveReadLaneAt(float4(out_radiance, out_hit_t), source);
		uint shared_hit = WaveReadLaneAt(uint(hit), source);
		if (source == leader)
		{
			out_radiance = result.xyz;
			out_hit_t = result.w;
			return shared_hit != 0u;
		}
		leader = lane;
		rate = 0u;
	}
}
