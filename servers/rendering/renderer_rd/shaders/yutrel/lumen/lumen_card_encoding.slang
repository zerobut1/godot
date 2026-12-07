import capture_surface;
import cloth_lighting;
import common;
import lumen_common;
import shading_models;

public struct CaptureTargets
{
	public float4 albedo : SV_Target0;
	public float4 normal : SV_Target1;
	public float4 emissive : SV_Target2;
};

public CaptureTargets encode_card(SurfaceData surface, CaptureView view)
{
	float3 diffuse = float3(0.0);
	if (is_lit_shading_model(surface.shading_model_id))
	{
		diffuse = surface.base_color * (1.0 - surface.metallic);
		float3 specular = lerp(0.08 * surface.specular.xxx, surface.base_color, surface.metallic);
		diffuse += 0.45 * specular;
		if (surface.shading_model_id == SHADING_CLOTH)
		{
			ClothData cloth = unpack_cloth(surface.custom_data);
			float cloth_weight = saturate(cloth.cloth_weight);
			if (cloth_weight > 0.0)
			{
				float fuzz_roughness = clamp(surface.gbuffer_b_aux, CLOTH_MIN_FUZZ_ROUGHNESS, 1.0);
				float dir_albedo = sheen_ltc_directional_albedo(0.5, fuzz_roughness);
				float transmission = cloth_underlayer_transmission(dir_albedo, cloth_weight);
				diffuse = diffuse * transmission + saturate(cloth.fuzz_color) * (dir_albedo * cloth_weight);
			}
		}
		else if (surface.shading_model_id == SHADING_TWO_SIDED_FOLIAGE)
		{
			TwoSidedFoliageData foliage = unpack_two_sided_foliage(surface.custom_data);
			diffuse += saturate(foliage.subsurface_color) * saturate(foliage.opacity);
		}
	}

	// Orthographic clip rows are scaled camera axes. Undo Vulkan's Y correction.
	float3 x = normalize(view.view_projection[0].xyz);
	float3 y = normalize(-view.view_projection[1].xyz);
	float3 z = cross(x, y);
	float3 n = normalize_or(sanitize_finite(surface.normal_ws), z);
	float2 xy = float2(dot(n, x), dot(n, y)) * (dot(n, z) < 0.0 ? -1.0 : 1.0);

	CaptureTargets result;
	result.albedo = float4(sqrt(saturate(diffuse)), 1);
	result.normal = float4(saturate(xy * 0.5 + 0.5), 0, 1);
	result.emissive = float4(clamp(sanitize_finite(surface.self_illumination() * SURFACE_CACHE_EXPOSURE), 0.0, 65504.0), 1);
	return result;
}
