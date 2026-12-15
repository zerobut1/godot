import common;
import rt_scene;

// Must match yutrel::DebugViewMode in viewport_settings.h.
static const uint DEBUG_VIEW_RT_ALBEDO = 20;
static const uint DEBUG_VIEW_RT_WORLD_NORMAL = 21;
static const uint DEBUG_VIEW_RT_GEOMETRIC_NORMAL = 22;
static const uint DEBUG_VIEW_RT_ROUGHNESS = 23;
static const uint DEBUG_VIEW_RT_METALLIC = 24;
static const uint DEBUG_VIEW_RT_EMISSIVE = 25;
static const uint DEBUG_VIEW_RT_HIT_FACE = 26;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;

struct RTDebugData
{
	uint output_linear, mode, has_tlas, padding;
};
[[vk::push_constant]] ConstantBuffer<RTDebugData> debug_data;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target0
{
	if (debug_data.has_tlas == 0)
		return float4(0, 0, 0, 1);
	float3 origin = reconstruct_world_position(position.xy, 1.0, frame);
	float3 dir = frame.camera_forward.w != 0 ? -frame.camera_forward.xyz : normalize(origin - frame.camera_position.xyz);
	RTHit hit;
	if (!trace_surface(origin, dir, 0.0, 1e20, hit, debug_data.mode == DEBUG_VIEW_RT_HIT_FACE))
		return float4(0, 0, 0, 1);

	float3 color = 0;
	bool display_encoded = true;
	switch (debug_data.mode)
	{
		case DEBUG_VIEW_RT_ALBEDO: color = hit.surface.base_color; display_encoded = false; break;
		case DEBUG_VIEW_RT_WORLD_NORMAL: color = hit.surface.normal_ws * 0.5 + 0.5; break;
		case DEBUG_VIEW_RT_GEOMETRIC_NORMAL: color = hit.geometric_normal * 0.5 + 0.5; break;
		case DEBUG_VIEW_RT_ROUGHNESS: color = float3(hit.surface.roughness); break;
		case DEBUG_VIEW_RT_METALLIC: color = float3(hit.surface.metallic); break;
		case DEBUG_VIEW_RT_EMISSIVE:
			color = max(sanitize_finite(hit.surface.self_illumination()), 0.0);
			color /= 1.0 + color;
			display_encoded = false;
			break;
		case DEBUG_VIEW_RT_HIT_FACE:
			if (hit.is_front_face)
				color = float3(0.15, 0.85, 0.25);
			else
				color = hit.is_double_sided ? float3(0.95, 0.80, 0.15) : float3(0.95, 0.15, 0.20);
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
