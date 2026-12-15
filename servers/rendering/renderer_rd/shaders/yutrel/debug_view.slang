import common;
import gbuffer;

// Must match yutrel::DebugViewMode in viewport_settings.h.
static const uint DEBUG_VIEW_LIGHTING = 7;
static const uint DEBUG_VIEW_SHADOW_MASK = 8;
static const uint DEBUG_VIEW_CSM_CASCADES = 9;
static const uint DEBUG_VIEW_SUBSURFACE_DIFFUSE = 10;
static const uint DEBUG_VIEW_ALBEDO = 11;
static const uint DEBUG_VIEW_WORLD_NORMAL = 12;
static const uint DEBUG_VIEW_ROUGHNESS = 13;
static const uint DEBUG_VIEW_METALLIC = 14;
static const uint DEBUG_VIEW_MATERIAL_AO = 15;
static const uint DEBUG_VIEW_SHADING_MODEL = 16;
static const uint DEBUG_VIEW_GBUFFER_CUSTOM_DATA = 17;
static const uint DEBUG_VIEW_DEPTH = 18;
static const uint DEBUG_VIEW_MOTION_VECTORS = 19;
static const uint DEBUG_VIEW_RTAO = 29;
static const uint DEBUG_VIEW_RT_REFLECTION = 30;

[[vk::binding(0, 0)]] Texture2D<float4> gbuffer_a;
[[vk::binding(1, 0)]] Texture2D<float4> gbuffer_b;
[[vk::binding(2, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(3, 0)]] Texture2D<float> scene_depth;
[[vk::binding(4, 0)]] Texture2D<float4> lighting_texture;

[[vk::binding(5, 0)]] Texture2D<float> shadow_mask;
[[vk::binding(6, 0)]] Texture2D<float> ao_texture;

[[vk::binding(7, 0)]] Texture2D<float4> rt_reflection_texture;

[[vk::binding(8, 0)]] Texture2D<float4> velocity;
[[vk::binding(9, 0)]] Texture2D<float4> gbuffer_d;

struct DebugData
{
	int2 viewport_origin, render_size, output_origin, output_size;
	uint output_linear;
	uint mode;
	uint has_primary_shadow;
};
[[vk::push_constant]] ConstantBuffer<DebugData> debug_data;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target0
{
	float2 uv = (position.xy - debug_data.output_origin) / float2(debug_data.output_size);
	int3 pixel = int3(debug_data.viewport_origin + int2(uv * debug_data.render_size), 0);
	float depth = scene_depth.Load(pixel);
	if (depth <= 0.0 && debug_data.mode != DEBUG_VIEW_SHADOW_MASK && debug_data.mode != DEBUG_VIEW_RTAO && debug_data.mode != DEBUG_VIEW_MOTION_VECTORS)
	{
		return float4(0.0, 0.0, 0.0, 1.0);
	}
	float4 a = gbuffer_a.Load(pixel);
	float4 b = gbuffer_b.Load(pixel);
	SurfaceData surface = decode_gbuffer(a, b, gbuffer_c.Load(pixel), gbuffer_d.Load(pixel));
	float3 color = float3(0.0);
	bool display_encoded = false;
	switch (debug_data.mode)
	{
		case DEBUG_VIEW_ALBEDO: color = surface.base_color; break;
		case DEBUG_VIEW_WORLD_NORMAL: color = b.rgb; display_encoded = true; break;
		case DEBUG_VIEW_ROUGHNESS: color = surface.roughness; display_encoded = true; break;
		case DEBUG_VIEW_METALLIC: color = surface.metallic; display_encoded = true; break;
		case DEBUG_VIEW_MATERIAL_AO: color = surface.material_ao; display_encoded = true; break;
		case DEBUG_VIEW_LIGHTING:
		case DEBUG_VIEW_SUBSURFACE_DIFFUSE:
		{
			// The inactive subsurface view binds the default black texture.
			uint width, height;
			lighting_texture.GetDimensions(width, height);
			color = max(sanitize_finite(lighting_texture.Load(int3(min(pixel.xy, int2(width, height) - 1), 0)).rgb), 0.0);
			color /= 1.0 + color;
			break;
		}
		case DEBUG_VIEW_SHADOW_MASK:
			color = debug_data.has_primary_shadow != 0 ? shadow_mask.Load(pixel) : 1.0;
			display_encoded = true;
			break;
		case DEBUG_VIEW_CSM_CASCADES:
			color = debug_data.has_primary_shadow != 0 ? lighting_texture.Load(pixel).rgb : float3(0.0);
			break;
		case DEBUG_VIEW_RTAO:
			color = load_viewport_ao(ao_texture, pixel.xy - debug_data.viewport_origin);
			display_encoded = true;
			break;
		case DEBUG_VIEW_RT_REFLECTION:
		{
			float4 rt = load_viewport_reflection(rt_reflection_texture, pixel.xy - debug_data.viewport_origin);
			color = rt.a > 0 ? rt.rgb / (1 + rt.rgb) : 0;
			break;
		}
		case DEBUG_VIEW_MOTION_VECTORS:
		{
			float2 v = velocity.Load(pixel).xy * debug_data.render_size;
			float hue = atan2(v.y, v.x) / 6.28318530718;
			float3 rgb = saturate(abs(frac(hue + float3(0, 2.0 / 3, 1.0 / 3)) * 6 - 3) - 1);
			color = any(v != 0) ? rgb * saturate(length(v) / 16.0) : 0;
			display_encoded = true;
			break;
		}
		case DEBUG_VIEW_GBUFFER_CUSTOM_DATA: color = surface.custom_data.rgb; display_encoded = true; break;
		case DEBUG_VIEW_SHADING_MODEL:
		{
			// Display the low three ID bits as RGB so adjacent models are distinct.
			uint id = surface.shading_model_id;
			color = id == SHADING_FORWARD_LIT
					? float3(0.95, 0.55, 0.15)
					: 0.2 + 0.8 * float3(id & 1u, (id >> 1) & 1u, (id >> 2) & 1u);
			display_encoded = true;
			break;
		}
		case DEBUG_VIEW_DEPTH:
			// A logarithmic display curve reveals distant reverse-Z geometry.
			color = log2(1.0 + 4095.0 * saturate(depth)) / 12.0;
			display_encoded = true;
			break;
	}
	if (display_encoded)
	{
		color = debug_data.output_linear != 0 ? srgb_to_linear(color) : color;
	}
	else if (debug_data.output_linear == 0)
	{
		color = linear_to_srgb(color);
	}
	return float4(color, 1.0);
}
