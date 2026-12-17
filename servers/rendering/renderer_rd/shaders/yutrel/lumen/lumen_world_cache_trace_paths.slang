import brdf;
import common;
import gbuffer;
import ibl_common;
import local_lights;
import local_light_ray;
import lumen_common;
import lumen_world_cache;
import rt_scene;
import shading_models;

struct DirectionalLight
{
	float4 direction;
	float3 radiance;
	uint has_shadow;
};

[[vk::binding(0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1)]] Texture2D<float> scene_depth;
[[vk::binding(2)]] Texture2D<float4> gbuffer_a;
[[vk::binding(3)]] Texture2D<float4> gbuffer_b;
[[vk::binding(4)]] Texture2D<float4> gbuffer_c;
[[vk::binding(5)]] Texture2D<float4> gbuffer_d;
[[vk::binding(6)]] Texture2D<float4> blue_noise;
[[vk::binding(7)]] TextureCube<float4> sky_cube;
[[vk::binding(8)]] SamplerState sky_sampler;
[[vk::binding(9)]] StructuredBuffer<DirectionalLight> directional_lights;
[[vk::binding(10)]] StructuredBuffer<LocalLightData> local_lights;
[[vk::binding(11)]] Texture2D<float4> area_light_atlas;
[[vk::binding(12)]] StructuredBuffer<LumenLightGrid> light_grids;
[[vk::binding(13)]] RWStructuredBuffer<WorldCacheLightQueue> light_queue;
[[vk::binding(14)]] RWStructuredBuffer<WorldCacheLightSample> light_samples;
[[vk::binding(0, 2)]] ParameterBlock<LumenWorldCacheWrite> world_cache;

struct TraceParams
{
	uint2 viewport_origin, viewport_size;
	uint path_downsample_factor, max_bounces, directional_light_count, local_light_count;
	float3 sky_params;
	float max_trace_distance;
	uint max_local_light_candidate_samples;
	float max_roughness_to_trace, roughness_fade_length;
	uint russian_roulette;
};
[[vk::push_constant]] ConstantBuffer<TraceParams> params;

float luminance(float3 color)
{
	return dot(color, float3(0.2126, 0.7152, 0.0722));
}

float3 path_noise(uint2 tile, uint dimension)
{
	// Shift the tile pattern when STBN wraps so static views keep discovering
	// new paths. Center UNORM8 values in their strata to avoid the endpoints.
	uint sequence = world_cache.params.frame_index;
	uint2 offset = dimension * uint2(37, 91) + (sequence / BLUE_NOISE_DIM_Z) * uint2(59, 17);
	float3 noise = sample_blue_noise(blue_noise, tile + offset, sequence);
	return (255.0 * noise + 0.5) / 256.0;
}

float3 tangent_axis(float3 n)
{
	return normalize(cross(abs(n.z) < 0.99 ? float3(0, 0, 1) : float3(0, 1, 0), n));
}

float3 cosine_direction(float3 n, float2 u)
{
	float3 t = tangent_axis(n);
	float phi = 2.0 * PI * u.y;
	return sqrt(u.x) * (cos(phi) * t + sin(phi) * cross(n, t)) + sqrt(1.0 - u.x) * n;
}

float3 foliage_color(SurfaceData surface)
{
	TwoSidedFoliageData leaf = unpack_two_sided_foliage(surface.custom_data);
	return leaf.subsurface_color * leaf.opacity;
}

// Distribute the first vertices where the gather and reflection passes will query them.
// This only chooses which cells to update, so the seed lobe does not weight their lighting.
RayDesc seed_ray(SurfaceData surface, float3 world, float3 u)
{
	float3 n = surface.normal_ws;
	float3 v = reflection_view(world, frame);
	ReflectionLobe lobe = resolve_reflection_lobe(surface.shading_model_id, surface.roughness, n,
			surface.custom_data, params.max_roughness_to_trace);
	float3 f0 = standard_f0(surface.base_color, surface.metallic, surface.specular);
	float spec = luminance(F_Schlick(f0, standard_f90(f0), saturate(dot(lobe.normal, v))));
	float diffuse = luminance(surface.base_color) * (1.0 - surface.metallic) * saturate(1.0 - spec);
	float back = surface.shading_model_id == SHADING_TWO_SIDED_FOLIAGE ? luminance(foliage_color(surface)) : 0.0;
	float spec_ray = lobe.traced ? spec * lumen_combine_reflections_alpha(lobe.roughness,
			params.max_roughness_to_trace, params.roughness_fade_length) : 0.0;
	float choice = u.z * (spec + diffuse + back);
	float3 direction;
	if (choice < spec_ray)
	{
		n = lobe.normal;
		float3 t = tangent_axis(n), b = cross(n, t);
		float3 tangent_v = float3(dot(v, t), dot(v, b), max(dot(v, n), MIN_N_DOT_V));
		float3 h = sample_vndf(tangent_v, max(lobe.roughness * lobe.roughness, 0.0001), u.xy);
		direction = reflect(-v, t * h.x + b * h.y + n * h.z);
		if (dot(n, direction) <= 0.0)
			direction = cosine_direction(n, u.xy);
	}
	else
	{
		if (choice < spec_ray + back)
			n = -n;
		direction = cosine_direction(n, u.xy);
	}
	return { world + n * (0.0025 * (1.0 - saturate(dot(n, direction)))), 0.005, direction, params.max_trace_distance };
}

// The inline RT material records carry only the standard and unlit models. Recover
// a visible leaf's custom payload when the raster sample lies on the hit plane.
void recover_foliage(RTGeometryHit hit, inout SurfaceData surface)
{
	float4 clip = mul_4x4(frame.view_projection, float4(hit.world_pos, 1));
	if (clip.w <= 0.0 || any(abs(clip.xy) >= clip.w))
		return;
	uint2 px = params.viewport_origin + min(uint2((clip.xy / clip.w * 0.5 + 0.5) * params.viewport_size), params.viewport_size - 1u);
	float4 c = gbuffer_c[px];
	float z = scene_depth[px];
	if (decode_shading_model_id(c.a) != SHADING_TWO_SIDED_FOLIAGE || z <= 0.0)
		return;
	float3 world = reconstruct_world_position(px + 0.5, z, frame);
	float tolerance = max(0.001, length(hit.world_pos - frame.camera_position.xyz) * 1e-4);
	if (abs(dot(world - hit.world_pos, hit.geometric_normal)) <= tolerance)
	{
		float3 emission = surface.emissive;
		surface = decode_gbuffer(gbuffer_a[px], gbuffer_b[px], c, gbuffer_d[px]);
		surface.emissive = emission;
		if (dot(surface.normal_ws, hit.geometric_normal) < 0.0)
			surface.normal_ws = -surface.normal_ws;
	}
}

struct LightReservoir
{
	uint index;
	float3 irradiance;
	float weight, sum, random;
};

// Recycle one uniform variate across weighted reservoir decisions. Only the
// selected light traces a visibility ray, even for a fully shadowed light list.
void consider_light(inout LightReservoir r, uint index, float3 irradiance, float inverse_probability)
{
	irradiance = max(sanitize_finite(irradiance), 0.0);
	float energy = luminance(irradiance) * world_cache.params.exposure;
	if (!isfinite(energy) || energy <= 0.0)
		return;
	float weight = log2(1.0 + energy);
	if (weight <= 0.0)
		return;
	float mass = weight * inverse_probability;
	r.sum += mass;
	float p = mass / r.sum;
	if (r.random < p)
	{
		r.index = index;
		r.irradiance = irradiance;
		r.weight = weight;
		r.random /= p;
	}
	else
		r.random = (r.random - p) / (1.0 - p);
	r.random = min(r.random, 0.99999994);
}

float light_cosine(float front, float ndl, bool foliage)
{
	// Wrap diffuse light around two-sided foliage.
	return foliage ? min(front + saturate((0.5 - ndl) / 2.25) * 0.75, 1.0) : front;
}

float3 local_irradiance(LocalLightData light, float3 world, float3 n, bool foliage)
{
	float3 L;
	float NoL, attenuation;
	float3 radiance = light.radiance;
	if ((light.flags & IS_RECT) != 0)
	{
		FRect rect = build_rect(light, world);
		attenuation = rect_distance_attenuation(light, rect);
		if (attenuation <= 0.0)
			return 0;
		float base;
		L = rect_irradiance_lambert(n, rect, base, NoL);
		attenuation *= base;
		radiance *= sample_source_texture(area_light_atlas, sky_sampler, L, rect, get_rect_texture(light));
	}
	else
	{
		float distance;
		attenuation = evaluate_punctual_light_attenuation(light, world, L, distance);
		NoL = saturate(dot(n, L));
	}
	return radiance * (attenuation * light_cosine(NoL, dot(n, L), foliage));
}

uint sample_phase(uint draw, uint period)
{
	// Reject the incomplete modulus interval. A float or a 16-bit draw would
	// give some ranks more chances than others for non-power-of-two counts.
	if (draw < period)
	{
		uint threshold = (0u - period) % period;
		uint3 seed = uint3(draw, world_cache.params.frame_index, 0u);
		while (draw < threshold)
		{
			seed.z++;
			draw = rand3d_pcg32(seed).y;
		}
	}
	return draw % period;
}

void sample_local_lights(inout LightReservoir r, float3 world, float3 n, bool foliage, uint draw)
{
	if (params.local_light_count == 0)
		return;

	// Count only when subsampling is possible. The grid conservatively rejects
	// zero contributions. The exact range, spot and rectangle tests still apply.
	uint budget = params.max_local_light_candidate_samples;
	uint survivors = 0;
	if (params.local_light_count > budget)
	{
		for (uint base = 0; base < params.local_light_count; base += 32u)
			survivors += countbits(light_grid_mask(light_grids, base, world));
		if (survivors == 0)
			return;
	}

	// Systematic sampling over set bits, carrying the phase across grid blocks.
	// Each bit advances by K modulo N, so exactly K of N survivors are chosen
	// with probability K/N apiece. When they all fit, visit each at unit weight.
	uint period = max(survivors, budget);
	uint phase = survivors > budget ? sample_phase(draw, period) : 0u;
	float inverse_probability = float(period) / float(budget);
	for (uint base = 0; base < params.local_light_count; base += 32u)
	{
		uint mask = light_grid_mask(light_grids, base, world);
		while (mask != 0)
		{
			if (phase < budget)
			{
				uint index = base + firstbitlow(mask);
				float3 irradiance = local_irradiance(local_lights[index], world, n, foliage);
				consider_light(r, index, irradiance, inverse_probability);
				phase += period;
			}
			phase -= budget;
			mask &= mask - 1u;
		}
	}
}

float light_visibility(uint index, float3 world, float3 geom_normal, bool foliage, float2 xi)
{
	float3 origin = offset_ray_origin(world, geom_normal);
	if (index < params.local_light_count)
	{
		LocalLightData light = local_lights[index];
		if ((light.flags & HAS_SHADOW) == 0 || light.shadow_opacity <= 0.0)
			return 1.0;
		float3 direction;
		float distance;
		if ((light.flags & IS_RECT) != 0)
		{
			FSphericalRectSample point = sample_spherical_rect(xi, build_spherical_rect(build_rect(light, world)));
			direction = point.Direction;
			distance = point.Distance;
		}
		else
		{
			direction = light.position - world;
			distance = length(direction);
			direction /= max(distance, 1e-6);
		}
		LocalLightRay shadow = { origin, geom_normal, 0.001 };
		if (foliage)
			return shadow.local_visibility_two_sided(light, direction, distance, world);
		return shadow.local_visibility(light, direction, distance);
	}

	DirectionalLight sun = directional_lights[index - params.local_light_count];
	if (sun.has_shadow == 0)
		return 1.0;
	float3 direction = sun.direction.xyz;
	if (sun.direction.w > 0.0)
		direction = sample_sun_disk(direction, tan(sun.direction.w), xi);
	if (dot(direction, geom_normal) < 0.0)
	{
		if (!foliage)
			return 1.0 - float(sun.has_shadow) / 255.0;
		origin = offset_ray_origin(world, -geom_normal);
	}
	return trace_shadow_ray(origin, direction, 0.001, params.max_trace_distance) ? 1.0 - float(sun.has_shadow) / 255.0 : 1.0;
}

float3 direct_irradiance(RTGeometryHit hit, float3 n, bool foliage, uint2 random, float2 shadow_sample, out uint sun_bit)
{
	sun_bit = 0u;
	LightReservoir r = {};
	r.random = (float(random.x >> 16u) + 0.5) / 65536.0;
	sample_local_lights(r, hit.world_pos, n, foliage, random.y);
	for (uint i = 0; i < params.directional_light_count; ++i)
	{
		DirectionalLight light = directional_lights[i];
		float ndl = dot(n, light.direction.xyz);
		consider_light(r, params.local_light_count + i, light.radiance * light_cosine(saturate(ndl), ndl, foliage), 1.0);
	}
	if (r.weight <= 0.0)
		return 0;
	float visibility = light_visibility(r.index, hit.world_pos, hit.geometric_normal, foliage, shadow_sample);
	if (visibility > 0.0 && r.index >= params.local_light_count)
		sun_bit = 1u << (r.index - params.local_light_count);
	return r.irradiance * (visibility * r.sum / r.weight);
}

void trace_path<let LightFunctions : bool>(uint2 tile)
{
	uint2 base = tile * params.path_downsample_factor;
	if (any(base >= params.viewport_size))
		return;
	uint2 size = min(params.viewport_size - base, params.path_downsample_factor);
	uint2 px = params.viewport_origin + base + uint2(path_noise(tile, 0).xy * size);
	float z = scene_depth[px];
	if (z <= 0.0)
		return;
	SurfaceData seed = decode_gbuffer(gbuffer_a[px], gbuffer_b[px], gbuffer_c[px], gbuffer_d[px]);
	if (!is_lit_shading_model(seed.shading_model_id))
		return;
	float3 world = reconstruct_world_position(px + 0.5, z, frame);
	if (!all(isfinite(world)))
		return;
	RayDesc ray = seed_ray(seed, world, path_noise(tile, 1));

	// Inline queries keep the path in registers. The final ray (also after roulette)
	// only reads previously resolved lighting. The current sums are write-only.
	uint previous = 0xffffffffu;
	float3 previous_albedo = 0.0;
	float throughput = 1.0;
	for (uint bounce = 0; bounce < params.max_bounces; ++bounce)
	{
		RTGeometryHit hit;
		if (!rt_scene.trace_surface_geometry(ray.Origin, ray.Direction, ray.TMin, ray.TMax, hit, true))
		{
			if (previous != 0xffffffffu && params.sky_params.x > 0.0)
			{
				float3 dir = inverse_sky_rotation(ray.Direction, params.sky_params.y, params.sky_params.z);
				float3 sky = sky_cube.SampleLevel(sky_sampler, dir, lumen_sky_prefilter_mip(3.0)).rgb;
				world_cache.accumulate_indirect(previous, previous_albedo, sky * params.sky_params.x);
			}
			break;
		}
		if (!all(isfinite(hit.world_pos)) || !all(isfinite(hit.geometric_normal)))
			break;
		if (!hit.is_double_sided)
		{
			RTInstance inst = rt_scene.instances[hit.instance_id];
			RTSurface mesh = rt_scene.surfaces[inst.first_surface + hit.geometry_index];
			bool cull_front = (rt_scene.materials[mesh.material_id].flags & CULL_FRONT) != 0;
			if (hit.is_front_face == cull_front)
				break;
		}
		if (previous != 0xffffffffu)
		{
			float3 incoming = world_cache.sample_lighting(hit.world_pos, hit.geometric_normal);
			world_cache.accumulate_indirect(previous, previous_albedo, incoming);
			if (throughput <= 0.0 || bounce + 1u == params.max_bounces)
				break;
		}

		uint index = world_cache.insert(hit.world_pos, hit.geometric_normal);
		if (index == 0xffffffffu)
			break;
		RTHit material = rt_scene.evaluate_surface_hit(hit, ray.Direction, float2(0.001, 0.005));
		SurfaceData surface = material.surface;
		if (hit.is_double_sided)
			recover_foliage(hit, surface);
		if (!is_lit_shading_model(surface.shading_model_id))
		{
			world_cache.accumulate(index, surface.self_illumination());
			break;
		}

		float3 n = dot(surface.normal_ws, -ray.Direction) > MIN_N_DOT_V ? surface.normal_ws : hit.geometric_normal;
		bool foliage = surface.shading_model_id == SHADING_TWO_SIDED_FOLIAGE;
		float3 f0 = standard_f0(surface.base_color, surface.metallic, surface.specular);
		float3 albedo = surface.base_color * (1.0 - surface.metallic) + 0.45 * f0;
		if (foliage)
			albedo += foliage_color(surface);
		albedo = apply_diffuse_color_boost(saturate(albedo), world_cache.params.diffuse_color_boost);
		uint3 random = rand3d_pcg32(uint3(px, world_cache.params.frame_index + bounce * 0x9e3779b9u));
		uint sun_bit;
		float3 irradiance = direct_irradiance(hit, n, foliage, random.xy, path_noise(tile, 2u + 2u * bounce).xy, sun_bit);
		float3 direct = albedo * Fd_Lambert() * irradiance;
		// Like visibility, the light function can be evaluated after selection:
		// the reservoir estimator already accounts for the selection probability.
		// Defer emission with sunlight so the combined sample is clamped only once.
		if (LightFunctions && (light_queue[0].light_mask & sun_bit) != 0)
		{
			uint offset;
			InterlockedAdd(light_queue[0].count, 1u, offset);
			WorldCacheLightSample work = { hit.world_pos, index, direct, firstbitlow(sun_bit), surface.emissive, pack_surface(hit.geometric_normal, 0.0).x };
			light_samples[offset] = work;
		}
		else
			world_cache.accumulate(index, surface.emissive + direct);
		if (bounce + 1u == params.max_bounces)
			break;

		previous = index;
		previous_albedo = albedo;
		if (params.russian_roulette != 0 && bounce + 2u < params.max_bounces)
		{
			throughput *= luminance(albedo);
			float survival = sqrt(saturate(throughput));
			float roulette = (float(random.z >> 16u) + 0.5) / 65536.0;
			throughput = roulette < survival ? throughput / max(survival, 1e-6) : 0.0;
		}
		float3 direction = cosine_direction(n, path_noise(tile, 3u + 2u * bounce).xy);
		if (dot(direction, hit.geometric_normal) <= 0.0)
			break;
		float3 origin = offset_ray_origin(hit.world_pos, hit.geometric_normal);
		ray = { origin, 0.001, direction, params.max_trace_distance };
	}
}

[shader("compute")]
[numthreads(8, 8, 1)]
void LumenWorldCacheTracePathsCS(uint3 tid : SV_DispatchThreadID)
{
	trace_path<false>(tid.xy);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void LumenWorldCacheTraceLightFunctionsCS(uint3 group_id : SV_GroupID, uint3 gtid : SV_GroupThreadID)
{
	uint group_index = light_queue[0].group_offset + group_id.x;
	uint groups_x = light_queue[0].groups_x;
	uint2 tile = uint2(group_index % groups_x, group_index / groups_x) * 8u + gtid.xy;
	trace_path<true>(tile);
}
