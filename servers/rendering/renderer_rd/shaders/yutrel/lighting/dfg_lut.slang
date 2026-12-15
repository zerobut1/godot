import brdf;

[[vk::binding(0, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> dfg_lut;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 thread_id : SV_DispatchThreadID)
{
	const uint size = 64;
	const uint sample_count = 1024;
	float2 uv = (float2(thread_id.xy) + 0.5) / float(size);
	float NoV = uv.x;
	float perceptual_roughness = max(uv.y, MIN_PERCEPTUAL_ROUGHNESS);
	float roughness = perceptual_roughness * perceptual_roughness;
	float a2 = roughness * roughness;
	float3 V = float3(sqrt(1.0 - NoV * NoV), 0.0, NoV);
	float smith_v = sqrt((1.0 - a2) * NoV * NoV + a2);

	float2 integral = float2(0.0);
	for (uint i = 0; i < sample_count; ++i)
	{
		float2 u = float2(float(i) / sample_count, float(reversebits(i)) * 2.3283064365386963e-10);
		float3 H = sample_vndf(V, roughness, u);
		float VoH = saturate(dot(V, H));
		float NoL = saturate(2.0 * VoH * H.z - NoV);
		if (NoL > 0.0)
		{
			// VNDF reflection PDF = D * G1(V) / (4 * NoV), leaving G2(V,L) / G1(V).
			float visibility = 2.0 * NoL * (NoV + smith_v) * V_SmithGGXCorrelated(roughness, NoV, NoL);
			integral += visibility * float2(pow5(1.0 - VoH), 1.0);
		}
	}
	dfg_lut[thread_id.xy] = saturate(integral / sample_count);
}
