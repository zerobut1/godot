import common;
import brdf;
import pbr;
import rt_scene_core;
import yutrel_forward;

[[vk::binding(0, 2)]] public ParameterBlock<RTScene> yutrel_rt_scene;

public bool yutrel_rt_has_scene()
{
	return true;
}

public bool yutrel_rt_trace_shadow(float3 origin, float3 dir, float t_min, float t_max, float avoid_self_dist = 0.0)
{
	return yutrel_rt_scene.trace_shadow_ray(origin, dir, t_min, t_max, avoid_self_dist);
}

public bool yutrel_rt_trace_reflection(ForwardInput fin, float3 origin, float3 dir, float t_min, float t_max,
		out float3 out_radiance, out float out_hit_t)
{
	out_radiance = float3(0.0);
	out_hit_t = t_max;

	float dist_to_cam = length(yutrel_frame.camera_position.xyz - origin);
	float2 ray_cone = float2(max(0.002, dist_to_cam * 0.0015), 0.004);
	RTHit hit;
	if (!yutrel_rt_scene.trace_surface(origin, dir, t_min, t_max, hit, true, false, ray_cone, false))
	{
		return false;
	}
	out_hit_t = min(hit.t, t_max);
	if (!hit.is_front_face && !hit.is_double_sided)
	{
		out_radiance = float3(0.0);
		return true;
	}

	// Hybrid Screen-Space Cache: evaluate reprojection BEFORE analytical RT hit shading so hits
	// fully covered by scene_color_copy (screen_w == 1.0) skip secondary RT shadow rays and IBL.
	float screen_w = 0.0;
	float3 screen_rad = float3(0.0);
	float4 clip = mul_4x4(yutrel_frame.view_projection, float4(hit.world_pos, 1.0));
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
				float world_err = length(scene_w - hit.world_pos);
				float tol = max(0.30, hit.t * 0.04);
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
	float3 analytical = hit.surface.self_illumination();
	if (hit.surface.shading_model_id != SHADING_UNLIT)
	{
		float3 N = dot(hit.surface.normal_ws, -dir) > MIN_N_DOT_V ? hit.surface.normal_ws : hit.geometric_normal;
		float3 f0 = standard_f0(hit.surface.base_color, hit.surface.metallic, hit.surface.specular);
		float3 diffuse = hit.surface.base_color * (1.0 - hit.surface.metallic);
		bool two_sided_foliage = hit.surface.shading_model_id == SHADING_TWO_SIDED_FOLIAGE;
		float3 hit_origin = offset_ray_origin(hit.world_pos, hit.geometric_normal);
		float hit_t_min = max(0.004, hit.t * 0.001);

		for (uint i = 0; i < fin.light_count; ++i)
		{
			ForwardDirectionalLight dl = yutrel_directional_lights[i];
			float3 L = dl.direction;
			float ndl = dot(N, L);
			float geom_ndl = dot(hit.geometric_normal, L);
			if (ndl > 0.0 && geom_ndl > 0.0)
			{
				if (!yutrel_rt_scene.trace_shadow_ray(hit_origin, L, hit_t_min, 1e20))
				{
					analytical += (diffuse * Fd_Lambert()) * dl.radiance * ndl;
				}
			}
			else if (two_sided_foliage && ndl < 0.0)
			{
				float3 back_origin = offset_ray_origin(hit.world_pos, -hit.geometric_normal);
				if (!yutrel_rt_scene.trace_shadow_ray(back_origin, L, hit_t_min, 1e20))
				{
					float wrap = saturate((-ndl + 0.5) / 2.25) * 0.75;
					float3 sss_col = hit.surface.custom_data.a > 0.0 ? (hit.surface.custom_data.rgb * hit.surface.custom_data.a) : (diffuse * 0.5);
					analytical += (sss_col * Fd_Lambert()) * dl.radiance * wrap;
				}
			}
		}

		if (fin.has_ibl && fin.sky_intensity > 0.0)
		{
			float3 sky_amb = yutrel_evaluate_ambient_sh(N, fin.sky_sin_rot, fin.sky_cos_rot, fin.sky_intensity);
			// Modulate ambient sky modestly by upward visibility so shaded overhangs aren't over-bright.
			float hemi = 0.35 + 0.65 * saturate(N.y * 0.5 + 0.5);
			analytical += diffuse * sky_amb * (hemi * hit.surface.material_ao);
			if (hit.surface.metallic > 0.01)
			{
				float3 R = reflect(dir, N);
				float mip = fin.prefilter_max_mip * hit.surface.roughness * (2.0 - hit.surface.roughness);
				analytical += yutrel_sample_ibl_prefilter(R, mip, fin.sky_sin_rot, fin.sky_cos_rot, fin.sky_intensity) * f0;
			}
		}
	}

	out_radiance = screen_w > 0.0 ? lerp(analytical, screen_rad, screen_w) : analytical;
	return true;
}
