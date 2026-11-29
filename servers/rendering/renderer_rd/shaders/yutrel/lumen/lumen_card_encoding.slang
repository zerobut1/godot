import capture_surface;
import common;

public struct CaptureTargets
{
	public float4 albedo : SV_Target0;
	public float4 normal : SV_Target1;
	public float4 emissive : SV_Target2;
};

public CaptureTargets encode_card(SurfaceData surface, CaptureView view)
{
	float3 diffuse = surface.base_color * (1.0 - surface.metallic);
	float3 specular = lerp(0.08 * surface.specular.xxx, surface.base_color, surface.metallic);
	diffuse += 0.45 * specular;

	// Orthographic clip rows are scaled camera axes. Undo Vulkan's Y correction.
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
