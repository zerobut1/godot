import common;

[[vk::binding(0, 0)]] Texture2D<float4> source;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> dest;
[[vk::binding(2, 0)]] SamplerState linear_clamp;
struct GenerateParams
{
	float aspect, dispersal, halo_intensity, halo_radius, chromatic_shift;
	int ghost_count;
};
[[vk::push_constant]] ConstantBuffer<GenerateParams> params;

bool in_bounds(float2 uv)
{
	return all(uv >= 0.0) && all(uv <= 1.0);
}

float3 dispersed(float2 uv, float2 shift)
{
	float r = in_bounds(uv - shift) ? source.SampleLevel(linear_clamp, uv - shift, 0).r : 0.0;
	float g = source.SampleLevel(linear_clamp, uv, 0).g;
	float b = in_bounds(uv + shift) ? source.SampleLevel(linear_clamp, uv + shift, 0).b : 0.0;
	return float3(r, g, b);
}

float disc_mask(float2 uv)
{
	float2 ndc = uv * 2.0 - 1.0;
	return saturate(1.0 - dot(ndc, ndc));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	uint2 size;
	dest.GetDimensions(size.x, size.y);
	if (any(tid.xy >= size)) return;
	float2 uv = (tid.xy + 0.5) / float2(size);
	float2 centered = uv - 0.5;
	float2 aspect = float2(params.aspect, 1.0);
	float2 radial = -centered * aspect;
	float radial_len = length(radial);
	float2 dir = radial / max(radial_len, 1e-6) / aspect;
	float2 shift = dir * (params.chromatic_shift * 0.35);
	float screen_mask = disc_mask(uv);
	float3 color = 0;
	float ghost_norm = 1.0 / sqrt(float(max(params.ghost_count, 1)));
	float scale_mult = params.dispersal / 0.4;
	for (int i = 0; i < params.ghost_count; ++i)
	{
		// True optical inversion across screen center with compact ghost scale k in [0.15, 1.35].
		// S = 0.5 - (uv - 0.5) / k avoids magnifying center sky/walls into screen-filling blotches.
		float t = params.ghost_count > 1 ? float(i) / float(params.ghost_count - 1) : 1.0;
		float k = clamp(lerp(0.32, 1.0, t) * scale_mult, 0.15, 1.35);
		float2 ghost_uv = 0.5 - centered / k;
		if (!in_bounds(ghost_uv)) continue;
		float weight = disc_mask(ghost_uv) * screen_mask;
		float3 tint = lerp(float3(1.0, 0.92, 0.80), float3(0.78, 0.92, 1.0), t);
		color += dispersed(ghost_uv, shift) * tint * (weight * ghost_norm);
	}
	float2 halo_uv = uv + dir * params.halo_radius;
	if (params.halo_intensity > 0.0 && in_bounds(halo_uv) && radial_len > 1e-6)
	{
		float ring_band = saturate(1.0 - abs(radial_len - params.halo_radius) / max(params.halo_radius * 0.22, 0.05));
		float ring_weight = ring_band * ring_band * (3.0 - 2.0 * ring_band);
		float source_weight = disc_mask(halo_uv);
		color += dispersed(halo_uv, shift * 1.15) * (ring_weight * source_weight * params.halo_intensity * 0.45);
	}
	dest[tid.xy] = float4(clamp(sanitize_finite(color), 0.0, 65504.0), 1.0);
}
