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
import gbuffer;
import ibl_common;
import lumen_common;

[[vk::binding(0, 0)]] Texture2D<float4> gbuffer_a;
[[vk::binding(1, 0)]] Texture2D<float4> gbuffer_b;
[[vk::binding(2, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(3, 0)]] Texture2D<float4> scene_emissive;
[[vk::binding(4, 0)]] Texture2D<float> closest_hzb;
[[vk::binding(5, 0)]] Texture2D<float> furthest_hzb;
[[vk::binding(6, 0)]] Texture2D<float4> prev_scene_color;
[[vk::binding(7, 0)]] StructuredBuffer<float4> sky_sh;
[[vk::binding(8, 0)]] Texture2D<float> scene_depth;

struct VisualizeParams
{
	int2 viewport_origin, render_size, output_origin, output_size;
	uint mode, output_linear, history_valid, hzb_mip;
	YutrelSkyParams sky;
	float reflection_max_roughness, reflection_fade_length;
};
[[vk::push_constant]] ConstantBuffer<VisualizeParams> params;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

float3 display_radiance(float3 radiance)
{
	float3 color = max(sanitize_finite(radiance), 0.0);
	return linear_to_srgb(color / (1.0 + color));
}

float display_depth(float depth)
{
	return log2(1.0 + 4095.0 * saturate(depth)) / 12.0;
}

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target0
{
	float2 uv = (position.xy - params.output_origin) / float2(params.output_size);
	int2 local = min(int2(uv * params.render_size), params.render_size - 1);
	int3 pixel = int3(params.viewport_origin + local, 0);
	// HZB mip zero covers 2x2 input pixels, independent of power-of-two padding.
	int3 tile = int3(local >> (params.hzb_mip + 1), params.hzb_mip);
	float closest = display_depth(closest_hzb.Load(tile));
	float furthest = display_depth(furthest_hzb.Load(tile));
	SurfaceData surface = decode_gbuffer(gbuffer_a.Load(pixel), gbuffer_b.Load(pixel), gbuffer_c.Load(pixel));
	float3 history = params.history_valid != 0 ? display_radiance(prev_scene_color.Load(int3(local, 0)).rgb) : float3(0.0);
	bool has_surface = scene_depth.Load(pixel) > 0.0;
	float3 normal = has_surface ? surface.normal_ws * 0.5 + 0.5 : float3(0.0);
	float3 color = 0.0;
	switch (params.mode)
	{
		case 23: // Overview: GBuffer, previous opaque color, closest and furthest depth.
			color = uv.y < 0.5 ? (uv.x < 0.5 ? normal : history) : (uv.x < 0.5 ? closest.xxx : furthest.xxx);
			break;
		case 24: color = linear_to_srgb(surface.base_color); break;
		case 25: color = normal; break;
		case 26: color = display_radiance(scene_emissive.Load(pixel).rgb); break;
		case 27: color = closest.xxx; break; // Direct visibility input.
		case 28:
		{
			float3 n = inverse_sky_rotation(surface.normal_ws, params.sky.sin_rot, params.sky.cos_rot);
			color = display_radiance(surface.base_color * evaluate_sh3(sky_sh, n) * params.sky.intensity);
			break;
		}
		case 29: color = history; break;
		case 30: // Color the six candidate card directions by the dominant normal axis and sign.
		{
			float3 a = abs(surface.normal_ws);
			uint axis = a.x >= max(a.y, a.z) ? 0 : (a.y >= a.z ? 1 : 2);
			color[axis] = surface.normal_ws[axis] >= 0.0 ? 1.0 : 0.4;
			break;
		}
		case 31: color = furthest.xxx; break; // Screen-trace input.
		case 32:
		{
			float3 direction = equi_area_spherical_mapping(uv);
			color = display_radiance(evaluate_sh3(sky_sh, inverse_sky_rotation(direction, params.sky.sin_rot, params.sky.cos_rot)) * params.sky.intensity);
			break;
		}
		case 33: color = surface.material_ao.xxx; break;
		case 34: color = lumen_combine_reflections_alpha(surface.roughness, params.reflection_max_roughness, params.reflection_fade_length).xxx; break;
	}
	// These diagnostics describe a material or card direction at the current pixel.
	if (!has_surface && (params.mode == 24 || params.mode == 26 || params.mode == 28 ||
			params.mode == 30 || params.mode == 33 || params.mode == 34))
		color = 0.0;
	return float4(params.output_linear != 0 ? srgb_to_linear(color) : color, 1.0);
}
