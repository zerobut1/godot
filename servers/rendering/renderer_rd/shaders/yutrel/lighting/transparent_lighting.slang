import common;
import fog_common;
import pbr;
import surface;
import local_lights;
import yutrel_material;

public struct TransparentDirectionalLight
{
	public float3 direction;
	public float shadow_opacity;
	public float3 radiance;
	public uint shadow_index;
};

public interface ITransparentShadows : ILocalLightShadows
{
	float visibility(TransparentDirectionalLight light, float3 world, float3 normal, bool two_sided = false);
}

public interface ITransparentIndirect
{
	float3 evaluate(ShadingData p, float material_ao, float3 world, float2 pixel);
}

[[vk::binding(3, 0)]] StructuredBuffer<TransparentDirectionalLight> directional_lights;
[[vk::binding(7, 0)]] Texture2D<float2> dfg_lut;
[[vk::binding(8, 0)]] public SamplerState linear_clamp;
[[vk::binding(9, 0)]] public TextureCube<float4> prefilter_cubemap;
[[vk::binding(10, 0)]] public SamplerState cube_sampler;
[[vk::binding(11, 0)]] public StructuredBuffer<float4> sh;
[[vk::binding(16, 0)]] Texture2D<float4> area_light_atlas;
[[vk::binding(27, 0)]] public ConstantBuffer<FogUniforms> yutrel_fog;
[[vk::binding(28, 0)]] public Texture3D<float4> yutrel_fog_inscatter_3d;
[[vk::binding(29, 0)]] public Texture3D<float4> yutrel_fog_transmittance_3d;
[[vk::binding(30, 0)]] public Texture3D<float4> yutrel_fog_ap_volume;
[[vk::binding(0, 4)]] ParameterBlock<ClusteredLocalLights> clustered_lights;

public struct DrawData
{
	public uint camera_mirrored;
	public uint light_count;
	public uint has_ibl;
	public float sky_intensity;
	public float sky_sin_rot;
	public float sky_cos_rot;
	public float prefilter_max_mip;
	public uint pad;
};
[[vk::push_constant]] public ConstantBuffer<DrawData> draw;
[[vk::constant_id(0)]] const bool multiply = false;

public struct TransparentTargets
{
	public float4 color : SV_Target0;
	public float reactive : SV_Target1;
};

public TransparentTargets shade_transparent_surface<S : ITransparentShadows, I : ITransparentIndirect>(
		VertexOutput input, SurfaceData surface, float3 world, S shadows, I indirect)
{
	float3 color = surface.self_illumination();
	if (is_lit_shading_model(surface.shading_model_id))
	{
		ShadingData p = prepare_shading(surface, frame, world, dfg_lut, linear_clamp);
		for (uint i = 0; i < draw.light_count; i++)
		{
			TransparentDirectionalLight light = directional_lights[i];
			float3 L = light.direction;
			float NoL = saturate(dot(p.N, L));
			if (p.shading_model_id == SHADING_EYE)
			{
				if (NoL > 0.0 || (p.iris_mask > 0.0 && dot(p.iris_normal, L) > 0.0))
				{
					float visibility = shadows.visibility(light, world, p.N, true);
					color += evaluate_eye_direct(p, L, light.radiance, visibility, false).scene_color;
				}
			}
			else if (p.shading_model_id == SHADING_HAIR)
			{
				float visibility = shadows.visibility(light, world, p.N, true);
				color += evaluate_hair_direct(p, L, light.radiance, visibility).scene_color;
			}
			else if (p.shading_model_id == SHADING_TWO_SIDED_FOLIAGE)
			{
				float visibility = shadows.visibility(light, world, p.N, true);
				color += evaluate_two_sided_foliage_direct(p, L, light.radiance, visibility).scene_color;
			}
			else if (NoL > 0.0 || clear_coat_faces_light(p, L))
			{
				float3 bias_normal = NoL > 0.0 ? p.N : p.clear_coat_normal;
				float visibility = shadows.visibility(light, world, bias_normal);
				color += projected_direct_brdf(p, L, NoL) * light.radiance * visibility;
			}
		}
		uint2 list = clustered_lights.cluster_list(input.position.xy, world);
		float2 xi = 0.0;
		if (cluster_has_rect_light(list) && cluster_has_shadowed_light(list))
		{
			uint t = frame.camera_position.w > 0.5 ? frame.frame_index : 0u;
			float2 px = floor(input.position.xy);
			xi = float2(interleaved_gradient_noise(px, t), interleaved_gradient_noise(px.yx + 17.0, t));
		}
		color += clustered_lights.shade(list, world, p, shadows, area_light_atlas, linear_clamp, xi).scene_color;
		color += indirect.evaluate(p, surface.material_ao, world, input.position.xy);
	}
	color = clamp(sanitize_finite(color), 0.0, 65504.0);
	uint blend_mode = material_blend_mode(input.material_id);
	if ((yutrel_fog.grid_size_flags.w & FOG_FLAG_ENABLED) != 0u)
	{
		float2 vp_uv = (input.position.xy - frame.viewport_origin) * frame.inv_viewport_size;
		FogResult fog_res = evaluate_fog_at_world_pos(world, vp_uv, false, -frame.camera_forward.xyz, frame, yutrel_fog,
				yutrel_fog_inscatter_3d, yutrel_fog_transmittance_3d, yutrel_fog_ap_volume, linear_clamp);
		if (multiply)
		{
			color = lerp(float3(1.0), color, fog_res.transmittance);
		}
		else if (blend_mode == 0u)
		{
			color = color * fog_res.transmittance + fog_res.inscatter;
		}
		else if (blend_mode == 4u)
		{
			color = color * fog_res.transmittance + fog_res.inscatter * surface.alpha;
		}
		else
		{
			color *= fog_res.transmittance;
		}
		color = clamp(sanitize_finite(color), 0.0, 65504.0);
	}
	TransparentTargets result;
	if (multiply)
	{
		// MUL pipeline (DST_COLOR / ZERO) blends this factor directly into destination.
		result.color = float4(lerp(1.0, color, surface.alpha), surface.alpha);
	}
	else if (blend_mode == 0u)
	{
		// MIX via Premultiplied Alpha (ONE / ONE_MINUS_SRC_ALPHA): color * a + dst * (1 - a).
		result.color = float4(color * surface.alpha, surface.alpha);
	}
	else if (blend_mode == 4u)
	{
		// PREMUL via Premultiplied Alpha (ONE / ONE_MINUS_SRC_ALPHA): color + dst * (1 - a).
		result.color = float4(color, surface.alpha);
	}
	else if (blend_mode == 1u)
	{
		// ADD via Premultiplied Alpha (ONE / ONE_MINUS_SRC_ALPHA): color * a + dst * 1.
		result.color = float4(color * surface.alpha, 0.0);
	}
	else
	{
		// SUB pipeline (SRC_ALPHA / ONE / REVERSE_SUBTRACT): dst - color * a.
		result.color = float4(color, surface.alpha);
	}
	result.reactive = (blend_mode == 0u || blend_mode == 4u) ? saturate(surface.alpha * 0.9)
			: clamp(max(surface.alpha, max(color.r, max(color.g, color.b))) * 0.9, 0.25, 0.9);
	return result;
}

