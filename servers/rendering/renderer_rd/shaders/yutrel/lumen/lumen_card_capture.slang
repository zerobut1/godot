import capture_surface;
import common;

[[vk::constant_id(0)]] const bool scissor = false;

struct CaptureDrawData
{
	uint draw_id, view_id;
};
[[vk::push_constant]] ConstantBuffer<CaptureDrawData> draw;

[shader("vertex")]
CaptureVertexOutput vertex_main(CaptureVertexInput input)
{
	return transform_capture_vertex(input, draw.draw_id, draw.view_id, scissor);
}

struct CaptureTargets
{
	float4 albedo : SV_Target0;
	float4 normal : SV_Target1;
	float4 emissive : SV_Target2;
};

[shader("fragment")]
CaptureTargets fragment_main(CaptureVertexOutput input, bool is_front_face : SV_IsFrontFace)
{
	SurfaceData surface = sample_capture_surface(input, is_front_face, scissor);
	float3 diffuse = surface.base_color * (1.0 - surface.metallic);
	float3 specular = lerp(0.08 * surface.specular.xxx, surface.base_color, surface.metallic);
	diffuse += 0.45 * specular;

	// Orthographic clip rows are scaled camera axes. Undo Vulkan's Y correction.
	CaptureView view = capture_views[input.view_id];
	float3 x = normalize(view.view_projection[0].xyz);
	float3 y = normalize(-view.view_projection[1].xyz);
	float3 z = cross(x, y);
	float3 n = normalize_or(sanitize_finite(surface.normal_ws), z);
	float2 xy = float2(dot(n, x), dot(n, y)) * (dot(n, z) < 0.0 ? -1.0 : 1.0);

	CaptureTargets result;
	result.albedo = float4(sqrt(saturate(diffuse)), 1);
	result.normal = float4(saturate(xy * 0.5 + 0.5), 0, 1);
	result.emissive = float4(clamp(sanitize_finite(surface.self_illumination()), 0.0, 65504.0), 1);
	return result;
}
