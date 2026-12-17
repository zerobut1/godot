import common;

public struct GBufferTargets
{
	public float4 scene_color : SV_Target0;
	public float4 gbuffer_a : SV_Target1;
	public float4 gbuffer_b : SV_Target2;
	public float4 gbuffer_c : SV_Target3;
	public float4 gbuffer_d : SV_Target4;
	public float4 velocity : SV_Target5;
};

public GBufferTargets encode_gbuffer(SurfaceData surface, float3 velocity, bool transparent_bg = false)
{
	GBufferTargets result;
	result.velocity = float4(velocity, 0.0);
	float out_alpha = transparent_bg ? 1.0 : saturate(isfinite(surface.subject_grading) ? surface.subject_grading : 0.0);
	result.scene_color = float4(clamp(sanitize_finite(surface.self_illumination()), 0.0, 65504.0), out_alpha);
	result.gbuffer_a = float4(surface.base_color, surface.material_ao);
	result.gbuffer_b = float4(surface.normal_ws * 0.5 + 0.5, saturate(surface.gbuffer_b_aux));
	result.gbuffer_c = float4(surface.roughness, surface.metallic, surface.specular, float(surface.shading_model_id) / 255.0);
	result.gbuffer_d = saturate(surface.custom_data);
	return result;
}

public SurfaceData decode_gbuffer(float4 a, float4 b, float4 c, float4 d = float4(0.0))
{
	SurfaceData surface = {};
	surface.alpha = 1.0;
	surface.base_color = a.rgb;
	surface.normal_ws = normalize_or(b.rgb * 2.0 - 1.0, float3(0.0, 0.0, 1.0));
	surface.gbuffer_b_aux = b.a;
	surface.roughness = c.r;
	surface.metallic = c.g;
	surface.specular = c.b;
	surface.material_ao = a.a;
	surface.shading_model_id = decode_shading_model_id(c.a);
	surface.custom_data = d;
	return surface;
}
