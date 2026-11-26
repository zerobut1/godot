/**************************************************************************/
/*  lumen_composite.slang                                                 */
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
import gbuffer;
import ibl_common;
import pbr;
import lumen_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float4> gbuffer_a;
[[vk::binding(2, 0)]] Texture2D<float4> gbuffer_b;
[[vk::binding(3, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(4, 0)]] Texture2D<float> scene_depth;
[[vk::binding(5, 0)]] Texture2D<float2> dfg_lut;
[[vk::binding(6, 0)]] SamplerState linear_clamp;
[[vk::binding(7, 0)]] TextureCube<float4> prefilter_cubemap;
[[vk::binding(8, 0)]] SamplerState cube_sampler;
[[vk::binding(9, 0)]] StructuredBuffer<float4> sky_sh;
[[vk::binding(10, 0)]] Texture2D<float4> diffuse_indirect;
[[vk::binding(11, 0)]] Texture2D<float4> rough_specular_indirect;
[[vk::binding(12, 0)]] Texture2D<uint> short_range_ao;

[[vk::binding(13, 0)]] Texture2D<float4> lumen_reflections;

struct LumenCompositeParams
{
	YutrelSkyParams sky;
	float prefilter_max_mip;
	float indirect_intensity;
	// The sky fallback covers every roughness until a traced reflection is available.
	float reflection_max_roughness;
	float reflection_fade_length;
	uint use_screen_probe_gather;
	uint use_short_range_ao;
	uint use_lumen_reflections;
};
[[vk::push_constant]] ConstantBuffer<LumenCompositeParams> params;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target0
{
	int3 pixel = int3(int2(position.xy), 0);
	float depth = scene_depth.Load(pixel);
	float4 a = gbuffer_a.Load(pixel);
	if (depth <= 0.0 || a.a == 0.0)
		discard;

	SurfaceData surface = decode_gbuffer(a, gbuffer_b.Load(pixel), gbuffer_c.Load(pixel));
	float3 world = reconstruct_world_position(position.xy, depth, frame);
	ShadingData p = prepare_shading(surface, frame, world, dfg_lut, linear_clamp);
	float3 response = lerp(p.dfg.xxx, p.dfg.yyy, p.f0) * p.compensation;
	if (params.use_screen_probe_gather != 0)
	{
		int3 local_px = int3(pixel.xy - int2(frame.viewport_origin), 0);
		float3 diffuse_occlusion = float3(1.0);
		float specular_occlusion = 1.0;
		if (params.use_short_range_ao != 0)
		{
			float3 bent_normal = unpack_screen_bent_normal(short_range_ao.Load(local_px));
			float ao = saturate(length(bent_normal));
			diffuse_occlusion = ao_multi_bounce(min(surface.base_color, SPG_MAX_AO_MULTIBOUNCE_ALBEDO), ao);
			specular_occlusion = calculate_specular_occlusion(p.N, p.perceptual_roughness, ao, p.V, bent_normal);
		}
		float3 diffuse = diffuse_indirect.Load(local_px).rgb * p.diffuse * saturate(1.0 - response) * diffuse_occlusion;
		float material_specular_ao = saturate(pow(p.NoV + surface.material_ao, exp2(-16.0 * p.roughness - 1.0)) - 1.0 + surface.material_ao);
		float3 rough_specular = rough_specular_indirect.Load(local_px).rgb * specular_occlusion;
		float3 specular_lighting = rough_specular;
		if (params.use_lumen_reflections != 0)
		{
			float fade_alpha = lumen_combine_reflections_alpha(surface.roughness, params.reflection_max_roughness, params.reflection_fade_length);
			specular_lighting = rough_specular * (1.0 - fade_alpha);
			if (fade_alpha > 0.0)
				specular_lighting += lumen_reflections.Load(local_px).rgb * fade_alpha;
		}
		float3 specular = specular_lighting * response * material_specular_ao;
		float3 color = (diffuse + specular) * params.indirect_intensity;
		return float4(clamp(sanitize_finite(color), 0.0, 65504.0), 0.0);
	}
	float3 n = inverse_sky_rotation(p.N, params.sky.sin_rot, params.sky.cos_rot);
	float3 diffuse = evaluate_sh3(sky_sh, n) * p.diffuse * saturate(1.0 - response) * surface.material_ao;

	float3 r = normalize_or(lerp(reflect(-p.V, p.N), p.N, p.roughness * p.roughness), p.N);
	r = inverse_sky_rotation(r, params.sky.sin_rot, params.sky.cos_rot);
	float mip = params.prefilter_max_mip * p.perceptual_roughness * (2.0 - p.perceptual_roughness);
	float specular_ao = saturate(pow(p.NoV + surface.material_ao, exp2(-16.0 * p.roughness - 1.0)) - 1.0 + surface.material_ao);
	float3 specular = prefilter_cubemap.SampleLevel(cube_sampler, r, mip).rgb * response * specular_ao;
	float3 color = (diffuse + specular) * (params.sky.intensity * params.indirect_intensity);
	return float4(clamp(sanitize_finite(color), 0.0, 65504.0), 0.0);
}
