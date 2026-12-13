import brdf;
import cloth_lighting;
import common;
import eye_lighting;
import gbuffer;
import local_lights;
import opaque_lighting;
import pbr;

[[vk::binding(0, 0)]] public ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float4> gbuffer_a;
[[vk::binding(2, 0)]] Texture2D<float4> gbuffer_b;
[[vk::binding(3, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(4, 0)]] public Texture2D<float> scene_depth;
[[vk::binding(5, 0)]] Texture2D<float2> dfg_lut;
[[vk::binding(6, 0)]] SamplerState dfg_sampler;
[[vk::binding(7, 0)]] Texture2D<float4> gbuffer_d;
[[vk::binding(8, 0)]] StructuredBuffer<uint> complex_tile_list;
[[vk::binding(0, 2)]] ParameterBlock<ClusteredLocalLights> clustered_lights;

[[vk::binding(0, 3)]] Texture2D<float4> ltc_matrix;
[[vk::binding(1, 3)]] Texture2D<float2> ltc_amplitude;
[[vk::binding(2, 3)]] Texture2D<float4> ltc_sheen;
[[vk::binding(3, 3)]] Texture2D<float4> area_light_atlas;
[[vk::binding(4, 3)]] SamplerState rect_sampler;

public interface ILocalLightShadowFactory
{
	associatedtype Shadows : ILocalLightShadows;
	static float rect_visibility(Shadows shadows, LocalLightData light, FRect rect, bool two_sided_receiver);
	static Shadows make(int2 pixel, float depth, float3 world, float3 N, bool has_shadowed);
}

public struct UnshadowedLocalLightFactory : ILocalLightShadowFactory
{
	public typealias Shadows = UnshadowedLocalLights;

	public static float rect_visibility(Shadows shadows, LocalLightData light, FRect rect, bool two_sided_receiver) { return 1.0; }

	public static Shadows make(int2 pixel, float depth, float3 world, float3 N, bool has_shadowed)
	{
		return UnshadowedLocalLights();
	}
};

public float4 tile_quad_position(uint vertex_id, uint instance_id)
{
	uint packed = complex_tile_list[instance_id];
	uint2 tile = uint2(packed & 0xFFFFu, packed >> 16);
	uint corner = vertex_id < 3u ? vertex_id : (6u - vertex_id);
	float2 px = float2((tile + uint2(corner & 1u, corner >> 1)) * 8u);
	return float4(px * frame.inv_viewport_size * 2.0 - 1.0, 0.0, 1.0);
}

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

[shader("vertex")]
float4 vertex_main_tile(uint vertex_id : SV_VulkanVertexID, uint instance_id : SV_VulkanInstanceID) : SV_Position
{
	return tile_quad_position(vertex_id, instance_id);
}

public SingleLightingTargets evaluate_local_light_standard<F : ILocalLightShadowFactory>(float4 position)
{
	int3 pixel = int3(int2(position.xy), 0);
	float depth = scene_depth.Load(pixel);
	float4 c = gbuffer_c.Load(pixel);
	if (depth <= 0.0 || decode_shading_model_id(c.a) != SHADING_STANDARD)
	{
		discard;
	}
	float3 world = reconstruct_world_position(position.xy, depth, frame);
	uint2 list = clustered_lights.cluster_list(position.xy, world);
	if (cluster_light_count(list) == 0)
	{
		discard;
	}
	SurfaceData surface = decode_gbuffer(gbuffer_a.Load(pixel), gbuffer_b.Load(pixel), c);
	StandardLocalLightSurface s = prepare_standard_local_light_surface(surface, frame, world, dfg_lut, dfg_sampler);
	F::Shadows shadows = F::make(pixel.xy, depth, world, s.N, cluster_has_shadowed_light(list));
	float3 lighting = clustered_lights.shade_list_standard(list, world, s, shadows);
	if (cluster_has_rect_light(list))
	{
		for (uint i = cluster_punctual_count(list); i < cluster_light_count(list); ++i)
		{
			LocalLightData light = clustered_lights.lights[clustered_lights.indices[list.x + i]];
			FRect rect = build_rect(light, world);
			float attenuation = rect_distance_attenuation(light, rect);
			if (attenuation <= 0.0)
				continue;
			FRectTexture rt = get_rect_texture(light);
			float base, NoL;
			float3 L = rect_irradiance_lambert(s.N, rect, base, NoL);
			float3 diffuse = s.diffuse_brdf * (base * NoL) * sample_source_texture(area_light_atlas, rect_sampler, L, rect, rt);
			float3 specular = rect_ggx_ltc(sqrt(s.roughness), s.f0_comp, s.f0_comp + s.f90_minus_f0_comp, s.N, s.V,
					rect, rt, ltc_matrix, ltc_amplitude, area_light_atlas, rect_sampler);
			lighting += (diffuse + specular) * light.radiance * (attenuation * F::rect_visibility(shadows, light, rect, false));
		}
	}
	return SingleLightingOutput::pack({ lighting, float3(0.0) }, -65504.0);
}

LightingContribution evaluate_complex_rect(ShadingData p, float3 radiance, FRect rect, FRectTexture rt, float visibility)
{
	float base, NoL;
	float3 L = rect_irradiance_lambert(p.N, rect, base, NoL);
	float3 incident = radiance * base * sample_source_texture(area_light_atlas, rect_sampler, L, rect, rt);
	if (p.shading_model_id == SHADING_HAIR)
		return evaluate_hair_direct(p, L, incident, visibility);

	float3 specular = rect_ggx_ltc(p.perceptual_roughness, p.f0, p.f90, p.N, p.V, rect, rt,
			ltc_matrix, ltc_amplitude, area_light_atlas, rect_sampler) * p.compensation;
	if (p.shading_model_id == SHADING_EYE)
	{
		float iris_NoL = eye_iris_ndl(p.iris_normal, p.caustic_normal, p.caustic_inv_z, L);
		float3 transmitted = incident * (visibility * Fd_Lambert()) * saturate(1.0 - p.primary_response);
		return route_eye_lighting(specular * radiance * visibility, transmitted * iris_NoL, transmitted * NoL,
				p.diffuse, p.iris_mask, p.is_subsurface);
	}
	float3 diffuse = p.diffuse * saturate(1.0 - p.specular_albedo) * (NoL * Fd_Lambert()) * incident;
	if (p.dual_lobe_weight > 0.0)
	{
		float3 secondary = rect_ggx_ltc(p.secondary_perceptual_roughness, p.f0, p.f90, p.N, p.V, rect, rt,
				ltc_matrix, ltc_amplitude, area_light_atlas, rect_sampler) * p.secondary_compensation;
		specular = lerp(specular, secondary, p.dual_lobe_weight);
	}
	else if (p.clear_coat > 0.0)
	{
		float transmission = lerp(1.0, p.clear_coat_direct_transmission, p.clear_coat);
		diffuse *= transmission;
		float3 coat = rect_ggx_ltc(p.clear_coat_perceptual_roughness, 0.04, 1.0, p.clear_coat_normal, p.V, rect, rt,
				ltc_matrix, ltc_amplitude, area_light_atlas, rect_sampler);
		specular = specular * transmission + coat * (p.clear_coat_compensation * p.clear_coat);
	}
	else if (p.cloth_weight > 0.0)
	{
		float albedo;
		float3 sheen = rect_sheen_ltc(p.cloth_fuzz_roughness, p.N, p.V, rect, rt, ltc_sheen, area_light_atlas, rect_sampler, albedo);
		float transmission = cloth_underlayer_transmission(albedo, p.cloth_weight);
		diffuse *= transmission;
		specular = specular * transmission + p.cloth_fuzz_color * (p.cloth_weight * sheen);
	}
	else if (p.shading_model_id == SHADING_TWO_SIDED_FOLIAGE)
	{
		float wrapped = saturate((-dot(p.N, L) + 0.5) / 2.25);
		diffuse += incident * p.foliage_subsurface * (wrapped * D_GGX(0.6, saturate(-dot(p.V, L))));
	}
	return route_lighting({ diffuse * visibility, specular * radiance * visibility }, p.is_subsurface);
}

bool is_helper_invocation()
{
	return spirv_asm { result:$$bool = OpLoad builtin(HelperInvocation:bool); };
}

public Output::Targets evaluate_local_light_complex<Output : IOpaqueLightingOutput, F : ILocalLightShadowFactory>(float4 position)
{
	if (is_helper_invocation())
	{
		return Output::pack({ float3(0.0), float3(0.0) }, 0.0);
	}
	int3 pixel = int3(int2(position.xy), 0);
	float depth = scene_depth.Load(pixel);
	float4 c = gbuffer_c.Load(pixel);
	uint shading_model_id = decode_shading_model_id(c.a);
	if (depth <= 0.0 || shading_model_id <= SHADING_STANDARD || shading_model_id == SHADING_FORWARD_LIT)
	{
		discard;
	}
	float3 world = reconstruct_world_position(position.xy, depth, frame);
	uint2 list = clustered_lights.cluster_list(position.xy, world);
	if (cluster_light_count(list) == 0)
	{
		discard;
	}
	SurfaceData surface = decode_gbuffer(gbuffer_a.Load(pixel), gbuffer_b.Load(pixel), c, gbuffer_d.Load(pixel));
	ShadingData p = Output::prepare(surface, frame, world, dfg_lut, dfg_sampler);

	F::Shadows shadows = F::make(pixel.xy, depth, world, p.N, cluster_has_shadowed_light(list));
	LightingContribution lighting = clustered_lights.shade_list(list, world, p, shadows, p.is_subsurface);
	if (cluster_has_rect_light(list))
	{
		bool two_sided = shading_model_id == SHADING_HAIR || shading_model_id == SHADING_TWO_SIDED_FOLIAGE || shading_model_id == SHADING_EYE;
		for (uint i = cluster_punctual_count(list); i < cluster_light_count(list); ++i)
		{
			LocalLightData light = clustered_lights.lights[clustered_lights.indices[list.x + i]];
			FRect rect = build_rect(light, world);
			float attenuation = rect_distance_attenuation(light, rect);
			if (attenuation <= 0.0)
				continue;
			float visibility = F::rect_visibility(shadows, light, rect, two_sided);
			LightingContribution value = evaluate_complex_rect(p, light.radiance * attenuation, rect, get_rect_texture(light), visibility);
			lighting.scene_color += value.scene_color;
			lighting.sss_diffuse += value.sss_diffuse;
		}
	}
	return Output::pack(lighting, -65504.0);
}

[shader("fragment")]
SingleLightingTargets fragment_main_standard(float4 position : SV_Position)
{
	return evaluate_local_light_standard<UnshadowedLocalLightFactory>(position);
}

[shader("fragment")]
SplitLightingTargets fragment_main_standard_sss(float4 position : SV_Position)
{
	return { evaluate_local_light_standard<UnshadowedLocalLightFactory>(position).scene_color, float4(0.0) };
}

[shader("fragment")]
SingleLightingTargets fragment_main_complex(float4 position : SV_Position)
{
	return evaluate_local_light_complex<SingleLightingOutput, UnshadowedLocalLightFactory>(position);
}

[shader("fragment")]
SplitLightingTargets fragment_main_complex_sss(float4 position : SV_Position)
{
	return evaluate_local_light_complex<SplitSSSLightingOutput, UnshadowedLocalLightFactory>(position);
}
