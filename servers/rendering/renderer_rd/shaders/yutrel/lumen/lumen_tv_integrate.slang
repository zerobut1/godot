#include "lumen_tv_common.slang"
import brdf;

[[vk::binding(4)]] Texture3D<float3> volume_trace_radiance;
[[vk::binding(5)]] Texture3D<float3> history_sh0;
[[vk::binding(6)]] Texture3D<float3> history_sh1;
[[vk::binding(7)]] SamplerState linear_clamp;
[[vk::binding(8)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture3D<float4> out_sh0;
[[vk::binding(9)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> out_sh1;

[shader("compute")]
[numthreads(4, 4, 4)]
void IntegrateTranslucencyVolumeCS(uint3 cell : SV_DispatchThreadID)
{
	if (any(cell >= tv.grid_size))
		return;
	VolumeSH lighting = {};
	bool new_valid = is_froxel_visible(cell);
	if (new_valid)
	{
		float scale = 4.0 * PI / (TV_OCT_RESOLUTION * TV_OCT_RESOLUTION * frame.pre_exposure);
		for (uint y = 0; y < TV_OCT_RESOLUTION; ++y)
		for (uint x = 0; x < TV_OCT_RESOLUTION; ++x)
		{
			uint2 texel = uint2(x, y);
			uint3 coord = uint3(cell.xy * TV_OCT_RESOLUTION + texel, cell.z);
			float3 color = volume_trace_radiance.Load(int4(coord, 0)) * scale;
			float4 basis = sh2_basis(equi_area_spherical_mapping((texel + 0.5) / TV_OCT_RESOLUTION));
			lighting.r += color.r * basis;
			lighting.g += color.g * basis;
			lighting.b += color.b * basis;
		}
	}
	if (tv.history_valid != 0)
	{
		float d;
		float3 center = compute_froxel_world_position(cell, float3(0.5), d);
		float4 clip = mul_4x4(frame.prev_unjittered_view_projection, float4(center, 1));
		float prev_depth = dot(frame.prev_camera_position.xyz - center, tv.prev_camera_forward);
		if (prev_depth > 0 && clip.w > 0)
		{
			float3 uvw = float3(clip.xy / clip.w * 0.5 + 0.5, compute_z_slice_from_depth(prev_depth) / tv.grid_size.z);
			if (all(uvw >= 0) && all(uvw < 1))
			{
				VolumeSH history = decompress_volume_sh(history_sh0.SampleLevel(linear_clamp, uvw, 0), history_sh1.SampleLevel(linear_clamp, uvw, 0));
				float alpha = new_valid ? tv.history_weight : 1.0;
				lighting.r = lerp(lighting.r, history.r, alpha);
				lighting.g = lerp(lighting.g, history.g, alpha);
				lighting.b = lerp(lighting.b, history.b, alpha);
			}
		}
	}
	float3 ambient = max(float3(lighting.r.x, lighting.g.x, lighting.b.x), 0);
	out_sh0[cell] = float4(quantize_for_float_render_target(ambient, volume_noise_seed(cell, cell.z), tv.quantization_error), 0);
	out_sh1[cell] = float4(lighting.r.yzw * TV_LUMINANCE.r + lighting.g.yzw * TV_LUMINANCE.g + lighting.b.yzw * TV_LUMINANCE.b, 0);
}
