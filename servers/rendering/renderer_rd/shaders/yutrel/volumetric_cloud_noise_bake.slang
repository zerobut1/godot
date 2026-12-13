[[vk::binding(0, 0)]] [[vk::image_format("rgba8")]] RWTexture3D<float4> base_out;
[[vk::binding(1, 0)]] [[vk::image_format("rgba8")]] RWTexture3D<float4> detail_out;
[[vk::binding(2, 0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> weather_out;

// Each 4^3 workgroup spans at most two cells per axis at period 64.
// Including both neighbours, the whole lattice fits in 4^3 entries per octave.
groupshared float3 lattice[5][64];
groupshared float4 detail_tile[64];

int tile_index(int3 c)
{
	return c.x + 4 * (c.y + 4 * c.z);
}

float3 cell_random(uint h)
{
	h ^= h >> 16u;
	h *= 0x7feb352du;
	h ^= h >> 15u;
	h *= 0x846ca68bu;
	h ^= h >> 16u;
	return (float3(uint3(h, h >> 10u, h >> 20u) & 1023u) + 0.5) * (1.0 / 1024.0);
}

float3 fade_curve(float3 f)
{
	return f * f * f * (f * (6.0 * f - 15.0) + 10.0);
}

// Smooth compression keeps gradients through the tails of the signed FBM.
float unit_noise(float x)
{
	return 0.5 + 0.5 * x * rsqrt(1.0 + x * x);
}

float perlin(float3 f, int octave)
{
	float3 fade = fade_curve(f);
	float sum = 0.0;
	[unroll]
	for (int i = 0; i < 8; ++i)
	{
		int3 corner = int3(i, i >> 1, i >> 2) & 1;
		float3 gradient = normalize(lattice[octave][tile_index(1 + corner)] - 0.5);
		float3 weights = lerp(1.0 - fade, fade, float3(corner));
		sum += dot(gradient, f - float3(corner)) * weights.x * weights.y * weights.z;
	}
	return sum;
}

float worley(float3 f, int octave, int3 center)
{
	float nearest_sq = 1.0;
	for (int z = -1; z <= 1; ++z)
	{
		for (int y = -1; y <= 1; ++y)
		{
			[unroll]
			for (int x = -1; x <= 1; ++x)
			{
				int3 offset = int3(x, y, z);
				float3 delta = float3(offset) + lattice[octave][tile_index(center + offset)] - f;
				nearest_sq = min(nearest_sq, dot(delta, delta));
			}
		}
	}
	return 1.0 - sqrt(nearest_sq);
}

float fbm(float a, float b, float c)
{
	return dot(float3(a, b, c), float3(0.625, 0.25, 0.125));
}

// Warp the broad lobes with higher-frequency gradients once at bake time.
// The offset and its first derivative vanish at cell boundaries. Limiting
// the displacement keeps the sample in the workgroup's cached cell.
float3 warp_cell(float3 f, float3 flow)
{
	float3 envelope = 4.0 * f * (1.0 - f);
	return f + 0.24 * clamp(flow, -1.0, 1.0) * envelope * envelope;
}

float weather_perlin(float2 uv, uint2 period, uint seed)
{
	float2 pos = uv * float2(period);
	int2 cell = int2(floor(pos));
	float2 f = frac(pos);
	float2 fade = fade_curve(float3(f, 0.0)).xy;
	float sum = 0.0;
	[unroll]
	for (int i = 0; i < 4; ++i)
	{
		int2 corner = int2(i, i >> 1) & 1;
		uint2 c = uint2(cell + corner) & (period - 1u);
		float2 gradient = normalize(cell_random(c.x + period.x * (c.y + period.y * seed)).xy - 0.5);
		float2 weights = lerp(1.0 - fade, fade, float2(corner));
		sum += dot(gradient, f - float2(corner)) * weights.x * weights.y;
	}
	return sum;
}

float weather_fbm(float2 uv, uint2 period, uint seed)
{
	return 0.55 * weather_perlin(uv, period, seed)
			+ 0.30 * weather_perlin(uv, period * 2u, seed)
			+ 0.15 * weather_perlin(uv, period * 4u, seed);
}

float4 bake_weather(float2 uv)
{
	// Warp the broad fronts first. Integer lattice periods keep even the
	// stretched cirrus filaments continuous across the repeating map.
	uv += float2(0.357, 0.683);
	float2 warp = float2(weather_fbm(uv, 4u, 113u), weather_fbm(uv, 4u, 317u));
	float2 banks = uv + 0.175 * warp;
	float front = 0.87 * weather_fbm(banks, 4u, 139u)
			+ 0.085 * weather_perlin(banks, 32u, 139u)
			+ 0.045 * weather_perlin(banks, 64u, 139u);
	float coverage = unit_noise(4.5 * front);
	float richness = 0.4 + 0.4 * unit_noise(4.0 * weather_fbm(banks, 8u, 437u)) + 0.2 * coverage;
	float cloud_type = unit_noise(4.0 * weather_fbm(banks, 4u, 271u));
	// Bend and split the fibres at several scales so the veil does not
	// resolve into parallel bands at low viewing angles.
	float2 cirrus_uv = uv + float2(0.12, 0.085) * warp;
	float filaments = weather_fbm(cirrus_uv, uint2(8, 32), 593u);
	filaments += 0.30 * weather_perlin(cirrus_uv, uint2(32, 64), 389u);
	float envelope = weather_fbm(uv + warp * 0.10, 4u, 829u);
	float cirrus = smoothstep(-0.10, 0.32, filaments) * smoothstep(-0.10, 0.18, envelope);
	return float4(coverage, richness, cloud_type, cirrus);
}

[shader("compute")]
[numthreads(4, 4, 4)]
void compute_main(uint3 tid : SV_DispatchThreadID, uint3 local : SV_GroupThreadID, uint lane : SV_GroupIndex)
{
	// VolumetricCloudPass dispatches exactly 128^3 threads. Wrap only the
	// feature indices, retaining unwrapped distances across tile seams.
	const uint size = 128u;
	[unroll]
	for (uint octave = 0u; octave < 5u; ++octave)
	{
		uint period = 4u << octave;
		uint3 origin = (tid - local) * period / size;
		uint3 c = (origin + local - 1u) & (period - 1u);
		lattice[octave][lane] = cell_random(c.x + period * (c.y + period * c.z + period * period));
	}
	GroupMemoryBarrierWithGroupSync();

	float3 uvw = (float3(tid) + 0.5) / float(size);
	float3 fine_gradient = float3(perlin(frac(uvw * 8.0), 1), perlin(frac(uvw * 16.0), 2),
			perlin(frac(uvw * 32.0), 3));
	float3 f4 = warp_cell(frac(uvw * 4.0), fine_gradient);
	float3 f8 = warp_cell(frac(uvw * 8.0), fine_gradient.yzx);
	float4 gradient = float4(perlin(f4, 0), fine_gradient);
	float w4 = worley(f4, 0, 1);
	float w8 = worley(f8, 1, 1);
	float w16 = worley(frac(uvw * 16.0), 2, 1);
	float w32 = worley(frac(uvw * 32.0), 3, 1);
	float w64 = worley(frac(uvw * 64.0), 4, 1 + int3(local >> 1u));
	float3 bands = float3(fbm(w4, w8, w16), fbm(w8, w16, w32), fbm(w16, w32, w64));

	// Dilate valleys with inverted Worley, retaining some cellular relief
	// even at Perlin crests. Both endpoints stay inside the unit interval.
	const float4 weights = float4(0.50, 0.27, 0.15, 0.08);
	float perlin_fbm = unit_noise(5.0 * dot(gradient, weights));
	float worley_fbm = dot(float4(w4, w8, w16, w32), weights);
	float perlin_worley = lerp(0.50 * worley_fbm, 0.70 + 0.30 * worley_fbm, perlin_fbm);
	base_out[tid] = float4(perlin_worley, bands);

	// Box-filter all eight samples before decimation. Permute the detail
	// axes and retain a signed gradient signal (encoded in A) for turbulence.
	detail_tile[lane] = float4(bands, unit_noise(4.0 * fbm(gradient.y, gradient.z, gradient.w)));
	GroupMemoryBarrierWithGroupSync();
	if (all((local & 1u) == 0u))
	{
		float4 total = float4(0.0);
		[unroll]
		for (int i = 0; i < 8; ++i)
		{
			int3 corner = int3(i, i >> 1, i >> 2) & 1;
			total += detail_tile[tile_index(int3(local) + corner)];
		}
		detail_out[tid.zxy >> 1u] = total * 0.125;
	}

	if (tid.z < 4u)
	{
		uint2 pixel = tid.xy + size * uint2(tid.z & 1u, tid.z >> 1u);
		weather_out[pixel] = bake_weather((float2(pixel) + 0.5) / float(2u * size));
	}
}
