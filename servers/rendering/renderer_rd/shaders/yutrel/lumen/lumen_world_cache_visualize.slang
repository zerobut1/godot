import common;
import rt_scene;
import lumen_world_cache;

[[vk::binding(0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(0, 2)]] ParameterBlock<LumenWorldCacheRead> world_cache;

struct ViewParams
{
	int2 render_origin, render_size, output_origin, output_size;
	uint output_linear;
};
[[vk::push_constant]] ConstantBuffer<ViewParams> params;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target0
{
	float2 uv = (position.xy - params.output_origin) / float2(params.output_size);
	float2 pixel = params.render_origin + min(int2(uv * params.render_size), params.render_size - 1) + 0.5;
	float3 origin = reconstruct_world_position(pixel, 1.0, frame);
	float3 far_point = reconstruct_world_position(pixel, 0.0, frame);
	float3 direction = frame.camera_forward.w != 0 ? -frame.camera_forward.xyz : normalize(origin - frame.camera_position.xyz);
	RTGeometryHit hit;
	if (!rt_scene.trace_surface_geometry(origin, direction, 0.0, length(far_point - origin), hit))
		return float4(0, 0, 0, 1);

	// Show the exact cell, without reflection jitter or a screen-space fallback.
	LumenWorldCacheSample cell = world_cache.sample_cell(hit.world_pos, hit.geometric_normal);
	if (!cell.valid)
		return cell.collision ? float4(1, 0, 1, 1) : float4(1, 1, 0, 1);
	float3 color = cell.lighting / (1.0 + cell.lighting);
	return float4(params.output_linear != 0 ? color : linear_to_srgb(color), 1);
}
