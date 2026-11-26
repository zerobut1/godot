#include "lumen_tv_common.slang"

struct FilterParams { int3 direction; uint pass_index; };
[[vk::push_constant]] ConstantBuffer<FilterParams> filter;
[[vk::binding(4)]] Texture3D<float3> volume_trace_radiance;
[[vk::binding(5)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture3D<float4> out_trace_radiance;

[shader("compute")]
[numthreads(8, 8, 1)]
void FilterTranslucencyVolumeCS(uint3 tid : SV_DispatchThreadID)
{
	uint3 cell = uint3(tid.xy / TV_OCT_RESOLUTION, tid.z);
	if (any(cell >= tv.grid_size))
		return;
	if (!is_froxel_visible(cell))
	{
		out_trace_radiance[tid] = 0;
		return;
	}
	float3 sum = 0;
	float weight_sum = 0;
	for (int i = -int(TV_SPATIAL_FILTER_SAMPLE_COUNT); i <= int(TV_SPATIAL_FILTER_SAMPLE_COUNT); ++i)
	{
		int3 neighbor = int3(cell) + filter.direction * i;
		if (any(neighbor < 0) || any(neighbor >= int3(tv.grid_size)) || !is_froxel_visible(uint3(neighbor)))
			continue;
		float weight = exp(-float(i * i) / (2.0 * TV_SPATIAL_FILTER_STD_DEV * TV_SPATIAL_FILTER_STD_DEV));
		int3 coord = int3(neighbor.xy * TV_OCT_RESOLUTION + tid.xy % TV_OCT_RESOLUTION, neighbor.z);
		sum += weight * volume_trace_radiance.Load(int4(coord, 0));
		weight_sum += weight;
	}
	out_trace_radiance[tid] = float4(quantize_for_float_render_target(sum / max(weight_sum, 1e-5),
			volume_noise_seed(tid, tid.z * 3 + filter.pass_index), tv.quantization_error), 0);
}
