import lumen_radiance_cache_common;
import common;
[[vk::binding(0)]] ConstantBuffer<LumenRadianceCacheUniforms> rc;
[[vk::binding(1)]] ConstantBuffer<FrameData> frame;
[[vk::binding(2)]] Texture3D<uint> indirection;
[[vk::binding(3)]] StructuredBuffer<uint4> visualize_probes;
[[vk::binding(4)]] StructuredBuffer<float4> world_offset;
[[vk::binding(5)]] Texture2D<float3> final_radiance_atlas;
[[vk::binding(6)]] [[vk::image_format("r16ui")]] Texture2D<uint> depth_probe_atlas;
[[vk::binding(7)]] SamplerState linear_clamp;
[[vk::binding(8)]] Texture2D<float> scene_depth;

struct ViewParams { int2 render_origin, render_size, output_origin, output_size; uint output_linear; };
[[vk::push_constant]] ConstantBuffer<ViewParams> params;

struct Vertex
{
	float4 position : SV_Position;
	float3 translated_position : TEXCOORD0;
	nointerpolation float4 sphere : TEXCOORD1;
	nointerpolation uint probe_index : TEXCOORD2;
};

[shader("vertex")]
Vertex vertex_main(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID)
{
	static const uint cube[36] = { 0,2,1, 1,2,3, 4,5,6, 6,5,7, 0,1,4, 4,1,5, 2,6,3, 3,6,7, 0,4,2, 2,4,6, 1,3,5, 5,3,7 };
	uint corner = cube[vertex];
	float3 local = 2.0 * float3(corner & 1, (corner >> 1) & 1, corner >> 2) - 1.0;
	uint4 probe = visualize_probes[min(instance, MAX_NUM_PROBES - 1)];
	Vertex output = {};
	output.probe_index = decode_probe_indirection(indirection.Load(int4(indirection_coord(int3(probe.xyz), probe.w), 0))).probe_index;
	if (output.probe_index >= MAX_NUM_PROBES)
	{
		output.position = float4(0, 0, -1, 1);
		return output;
	}
	output.sphere = float4(probe_center(rc, int3(probe.xyz), probe.w) + world_offset[output.probe_index].xyz,
			0.08 * rc.clipmap_corner_and_cell_size[probe.w].w);
	output.translated_position = output.sphere.xyz + local * output.sphere.w;
	output.position = mul_4x4(frame.view_projection, float4(output.translated_position + rc.camera_position, 1));
	return output;
}

struct SpherePixel { float4 color : SV_Target0; float depth : SV_Depth; };

[shader("fragment")]
SpherePixel fragment_main(Vertex input)
{
	if (input.probe_index >= MAX_NUM_PROBES)
		discard;
	float3 origin = 0, dir = input.translated_position;
	if (frame.camera_forward.w != 0)
	{
		dir = -frame.camera_forward.xyz;
		origin = input.translated_position - dir * dot(input.translated_position, dir);
	}
	float t = ray_intersect_sphere(origin, dir, input.sphere).x;
	if (t <= 0)
		discard;
	float3 position = origin + dir * t;
	float4 clip_pos = mul_4x4(frame.view_projection, float4(position + rc.camera_position, 1));
	if (clip_pos.w <= 0)
		discard;
	float depth = clip_pos.z / clip_pos.w;
	if (depth <= 0 || depth >= 1)
		discard;
	float2 uv = (input.position.xy - params.output_origin) / float2(params.output_size);
	int2 pixel = params.render_origin + clamp(int2(uv * params.render_size), int2(0), params.render_size - 1);
	if (depth < scene_depth.Load(int3(pixel, 0)))
		discard;
	RadianceCacheTextures textures = { final_radiance_atlas, depth_probe_atlas, linear_clamp };
	float3 normal = normalize(position - input.sphere.xyz);
	float3 radiance = max(sanitize_finite(sample_radiance_cache_probe(input.probe_index, normal, textures).radiance), 0.0);
	float3 color = linear_to_srgb(radiance / (1.0 + radiance));
	SpherePixel output = { float4(params.output_linear != 0 ? srgb_to_linear(color) : color, 1), depth };
	return output;
}
