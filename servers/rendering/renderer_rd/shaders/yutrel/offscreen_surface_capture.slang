import capture_surface;
import common;

[[vk::constant_id(0)]] const bool scissor = false;

struct CaptureDrawData
{
	uint draw_id;
	uint view_id;
};
[[vk::push_constant]] ConstantBuffer<CaptureDrawData> draw;

[shader("vertex")]
CaptureVertexOutput vertex_main(CaptureVertexInput input)
{
	return transform_capture_vertex(input, draw.draw_id, draw.view_id, scissor);
}

struct CaptureTargets
{
	float4 albedo_roughness : SV_Target0;
	float4 normal_metallic : SV_Target1;
	float4 emissive_opacity : SV_Target2;
};

[shader("fragment")]
CaptureTargets fragment_main(CaptureVertexOutput input, bool is_front_face : SV_IsFrontFace)
{
	SurfaceData surface = sample_capture_surface(input, is_front_face, scissor);
	CaptureTargets output;
	output.albedo_roughness = float4(surface.base_color, surface.roughness);
	output.normal_metallic = float4(surface.normal_ws * 0.5 + 0.5, surface.metallic);
	output.emissive_opacity = float4(clamp(sanitize_finite(surface.self_illumination()), 0.0, 65504.0), surface.alpha);
	return output;
}
