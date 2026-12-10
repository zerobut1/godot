import lumen_radiance_cache_common;
import common;
[[vk::binding(0)]] ConstantBuffer<LumenRadianceCacheUniforms> rc;
[[vk::binding(1)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> mark_indirection;
[[vk::binding(2)]] ConstantBuffer<FrameData> frame;
[[vk::binding(3)]] Texture2D<float> scene_depth;
struct MarkParams { int2 origin, size; };
[[vk::push_constant]] ConstantBuffer<MarkParams> viewport;

[shader("compute")]
[numthreads(8, 8, 1)]
void MarkUsedRadianceCacheProbesCS(uint3 tile : SV_DispatchThreadID)
{
	if (all(tile == 0))
		mark_position_used_in_indirection(rc, mark_indirection, rc.camera_position, get_radiance_probe_clipmap(rc, rc.camera_position, 0.5));

	int2 base = int2(tile.xy) * int(SPG_DOWNSAMPLE_FACTOR);
	if (any(base >= viewport.size))
		return;
	int2 pixel = viewport.origin + min(base + int(SPG_DOWNSAMPLE_FACTOR / 2), viewport.size - 1);
	float depth = scene_depth.Load(int3(pixel, 0));
	if (depth > 0)
	{
		float3 position = reconstruct_world_position(float2(pixel) + 0.5, depth, frame);
		uint clipmap = get_radiance_probe_clipmap(rc, position, 0.0);
		if (clipmap < RC_NUM_CLIPMAPS)
		{
			mark_position_used_in_indirection(rc, mark_indirection, position, clipmap);
			if (clipmap + 1 < RC_NUM_CLIPMAPS && clipmap_edge_fade(rc, probe_coord_float(rc, position - rc.camera_position, clipmap)) < 1)
				mark_position_used_in_indirection(rc, mark_indirection, position, clipmap + 1);
		}
	}
}
