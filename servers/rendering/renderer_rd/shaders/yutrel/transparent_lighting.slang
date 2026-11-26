import common;
import ibl_common;
import ibl_lighting;
import world_gi;
import pbr;
import surface;
import local_lights;
import brdf;
import lumen.lumen_tv_sh;
#define LUMEN_RC_UNIFORM_BINDING 23
#include "lumen/lumen_radiance_cache_common.slang"

public struct TransparentDirectionalLight
{
	public float3 direction;
	public float shadow_opacity;
	public float3 radiance;
	public uint shadow_index;
};

public interface ITransparentShadows : ILocalLightShadows
{
	float visibility(TransparentDirectionalLight light, float3 world, float3 normal);
}

[[vk::binding(3, 0)]] StructuredBuffer<TransparentDirectionalLight> directional_lights;
[[vk::binding(7, 0)]] Texture2D<float2> dfg_lut;
[[vk::binding(8, 0)]] SamplerState linear_clamp;
[[vk::binding(9, 0)]] TextureCube<float4> prefilter_cubemap;
[[vk::binding(10, 0)]] SamplerState cube_sampler;
[[vk::binding(11, 0)]] StructuredBuffer<float4> sh;
[[vk::binding(12, 0)]] ConstantBuffer<WorldGIUniformData> gi_data;
[[vk::binding(13, 0)]] Texture2DArray<float4> probe_irradiance;
[[vk::binding(14, 0)]] Texture2DArray<float2> probe_distance;
[[vk::binding(15, 0)]] Texture2DArray<float4> probe_data;

struct LumenTranslucencySampleUniforms
{
	uint3 grid_size;
	uint rc_enabled;
	float3 grid_z_params;
	uint rc_clipmap_bias;
	float indirect_intensity;
	uint padding0, padding1, padding2;
};
[[vk::binding(20, 0)]] ConstantBuffer<LumenTranslucencySampleUniforms> lumen_tv;
[[vk::binding(21, 0)]] Texture3D<float3> lumen_tv_sh0;
[[vk::binding(22, 0)]] Texture3D<float3> lumen_tv_sh1;
[[vk::binding(24, 0)]] Texture3D<uint> rc_indirection;
[[vk::binding(25, 0)]] StructuredBuffer<float4> rc_offsets;
[[vk::binding(26, 0)]] Texture2D<float3> rc_radiance;

struct DrawData
{
	uint draw_id;
	uint light_count;
	uint has_ibl;
	float sky_intensity;
	float sky_sin_rot;
	float sky_cos_rot;
	float prefilter_max_mip;
	uint pad;
};
[[vk::push_constant]] ConstantBuffer<DrawData> draw;
[[vk::constant_id(0)]] const bool multiply = false;

float interleaved_gradient_noise(float2 pixel, uint temporal_index)
{
	pixel += temporal_index * (float2(47, 17) * 0.695);
	return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

float3 evaluate_translucency_volume(ShadingData p, float material_ao, float3 world, float2 pixel)
{
	float4 clip = mul_4x4(frame.unjittered_view_projection, float4(world, 1));
	float2 uv = clip.xy / clip.w * 0.5 + 0.5;
	float depth = dot(frame.camera_position.xyz - world, frame.camera_forward.xyz);
	float norm_z = log2(max(depth * lumen_tv.grid_z_params.x + lumen_tv.grid_z_params.y, 1.0)) * lumen_tv.grid_z_params.z / lumen_tv.grid_size.z;
	float fade = saturate((1.0 - norm_z) * (lumen_tv.grid_size.z / 0.5));
	float3 irradiance = 0;
	if (fade > 0)
	{
		float3 uvw = saturate(float3(uv, norm_z));
		VolumeSH lighting = decompress_volume_sh(lumen_tv_sh0.SampleLevel(linear_clamp, uvw, 0), lumen_tv_sh1.SampleLevel(linear_clamp, uvw, 0));
		float4 transfer = calc_diffuse_transfer_sh2(p.N);
		irradiance = max(float3(dot(lighting.r, transfer), dot(lighting.g, transfer), dot(lighting.b, transfer)) / PI, 0);
	}
	float3 dir = normalize_or(lerp(reflect(-p.V, p.N), p.N, p.roughness * p.roughness), p.N);
	float3 sky_spec = 0;
	if (draw.has_ibl != 0 && draw.sky_intensity > 0)
	{
		if (fade < 1)
		{
			float3 sky_diffuse = evaluate_sh3(sh, inverse_sky_rotation(p.N, draw.sky_sin_rot, draw.sky_cos_rot)) * draw.sky_intensity;
			irradiance = lerp(sky_diffuse, irradiance, fade);
		}
		float mip = draw.prefilter_max_mip * p.perceptual_roughness * (2.0 - p.perceptual_roughness);
		sky_spec = prefilter_cubemap.SampleLevel(cube_sampler, inverse_sky_rotation(dir, draw.sky_sin_rot, draw.sky_cos_rot), mip).rgb * draw.sky_intensity;
	}
	else
		irradiance *= fade;

	float3 spec_lighting = lerp(sky_spec, irradiance, fade);
	if (lumen_tv.rc_enabled != 0)
	{
		bool valid;
		float dither = interleaved_gradient_noise(pixel, frame.frame_index & 7);
		float3 rc_spec = sample_radiance_cache_for_translucency(world, dir, dither, lumen_tv.rc_clipmap_bias,
				rc_indirection, rc_offsets, rc_radiance, linear_clamp, valid);
		if (valid)
			spec_lighting = lerp(rc_spec, irradiance, lumen_rough_reflections_diffuse_lerp(p.perceptual_roughness));
	}
	float3 response = lerp(p.dfg.xxx, p.dfg.yyy, p.f0) * p.compensation;
	float specular_ao = saturate(pow(p.NoV + material_ao, exp2(-16.0 * p.roughness - 1.0)) - 1.0 + material_ao);
	float3 diffuse = irradiance * p.diffuse * saturate(1.0 - response) * material_ao;
	return (diffuse + spec_lighting * response * specular_ao) * lumen_tv.indirect_intensity;
}

public VertexOutput transparent_vertex(VertexInput input)
{
	return transform_vertex(input, draw.draw_id);
}

public struct TransparentTargets
{
	public float4 color : SV_Target0;
	public float reactive : SV_Target1;
};

public TransparentTargets shade_transparent<S : ITransparentShadows>(VertexOutput input, bool is_front_face, float3 world, S shadows)
{
	SurfaceData surface = sample_surface(input, is_front_face, true);
	float3 color = surface.self_illumination();
	if (surface.shading_model_id == SHADING_STANDARD)
	{
		ShadingData p = prepare_shading(surface, frame, world, dfg_lut, linear_clamp);
		for (uint i = 0; i < draw.light_count; i++)
		{
			TransparentDirectionalLight light = directional_lights[i];
			float3 L = light.direction;
			float NoL = saturate(dot(p.N, L));
			if (NoL > 0.0)
			{
				float visibility = shadows.visibility(light, world, p.N);
				color += direct_brdf(p, L, NoL) * light.radiance * (NoL * visibility);
			}
		}
		color += shade_cluster(input.position.xy, world, p, shadows);
		if (lumen_tv.grid_size.z > 0)
			color += evaluate_translucency_volume(p, surface.material_ao, world, input.position.xy);
		else if (draw.has_ibl != 0)
		{
			IBLParams sky = { draw.sky_intensity, draw.sky_sin_rot, draw.sky_cos_rot, draw.prefilter_max_mip, 0, 0, 1 };
			WorldGIResources gi_res = world_gi_resources(probe_irradiance, probe_distance, probe_data, linear_clamp);
			color += evaluate_ibl(p, surface.material_ao, sky, prefilter_cubemap, cube_sampler, sh,
					world, gi_data, gi_res, float4(0));
		}
	}
	color = clamp(sanitize_finite(color), 0.0, 65504.0);
	// DST_COLOR / ZERO blends this factor directly into the destination.
	TransparentTargets result;
	result.color = float4(multiply ? lerp(1.0, color, surface.alpha) : color, surface.alpha);
	result.reactive = material_blend_mode(input.material_id) == 0 ? saturate(surface.alpha * 0.9)
			: clamp(max(surface.alpha, max(color.r, max(color.g, color.b))) * 0.9, 0.25, 0.9);
	return result;
}
