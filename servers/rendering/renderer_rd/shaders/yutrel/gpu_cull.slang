import common;

public struct GpuDrawRecord
{
	public float3 local_aabb_center;
	public uint first_index;
	public float3 local_aabb_extent;
	public uint index_count;
	public int vertex_offset;
	public uint shader_index;
	public uint flags; // bits 0..1 = base_cull_key, bit 2 = alpha_scissor
	public uint _pad;
};

struct DrawIndexedIndirectCommand
{
	uint index_count;
	uint instance_count;
	uint first_index;
	int vertex_offset;
	uint first_instance;
};

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] StructuredBuffer<InstanceData> instances;
[[vk::binding(2, 0)]] StructuredBuffer<GpuDrawRecord> draw_records;
[[vk::binding(3, 0)]] StructuredBuffer<uint> visible_slots;
[[vk::binding(4, 0)]] StructuredBuffer<uint> depth_bucket_offsets;
[[vk::binding(5, 0)]] StructuredBuffer<uint> base_bucket_offsets;
[[vk::binding(6, 0)]] RWStructuredBuffer<DrawIndexedIndirectCommand> depth_indirect_cmds;
[[vk::binding(7, 0)]] RWStructuredBuffer<uint> depth_draw_counts;
[[vk::binding(8, 0)]] RWStructuredBuffer<DrawIndexedIndirectCommand> base_indirect_cmds;
[[vk::binding(9, 0)]] RWStructuredBuffer<uint> base_draw_counts;

struct CullParams
{
	uint visible_count;
	uint camera_mirrored;
	uint depth_bucket_count;
	uint base_bucket_count;
};

[[vk::push_constant]] ConstantBuffer<CullParams> params;

bool aabb_in_frustum(float3 center, float3 extent, float4 vp[4])
{
	// Reverse-Z Vulkan clip volume: x,y in [-w, w], z in [0, w].
	float4 planes[6];
	planes[0] = vp[3] + vp[0]; // Left
	planes[1] = vp[3] - vp[0]; // Right
	planes[2] = vp[3] + vp[1]; // Bottom
	planes[3] = vp[3] - vp[1]; // Top
	planes[4] = vp[2];         // Far  (z >= 0)
	planes[5] = vp[3] - vp[2]; // Near (z <= w)

	[unroll]
	for (int i = 0; i < 6; ++i)
	{
		float4 p = planes[i];
		float len2 = dot(p.xyz, p.xyz);
		if (len2 < 1e-12)
		{
			continue;
		}
		float dist = dot(p.xyz, center) + p.w;
		float radius = dot(abs(p.xyz), extent);
		// Small conservative margin protects TAA-jittered sub-pixel edges.
		if (dist + radius * 1.001 + 1e-3 < 0.0)
		{
			return false;
		}
	}
	return true;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void compute_main(uint3 tid_vec : SV_DispatchThreadID)
{
	uint tid = tid_vec.x;
	if (tid >= params.visible_count)
	{
		return;
	}
	uint slot_id = visible_slots[tid];
	GpuDrawRecord rec = draw_records[slot_id];
	if (rec.index_count == 0u)
	{
		return;
	}

	InstanceData inst = instances[slot_id];
	float3 world_center = mul_3x4(inst.model, float4(rec.local_aabb_center, 1.0));
	float3 world_extent = float3(
			dot(abs(inst.model[0].xyz), rec.local_aabb_extent),
			dot(abs(inst.model[1].xyz), rec.local_aabb_extent),
			dot(abs(inst.model[2].xyz), rec.local_aabb_extent));

	if (!aabb_in_frustum(world_center, world_extent, frame.view_projection))
	{
		return;
	}

	uint eff_cull = (rec.flags & 3u) ^ (params.camera_mirrored != 0u ? 2u : 0u);
	bool alpha_scissor = (rec.flags & 4u) != 0u;
	uint depth_bucket = alpha_scissor ? (4u + rec.shader_index * 4u + eff_cull) : eff_cull;
	uint base_bucket = rec.shader_index * 8u + (alpha_scissor ? 4u : 0u) + eff_cull;

	DrawIndexedIndirectCommand cmd;
	cmd.index_count = rec.index_count;
	cmd.instance_count = 1u;
	cmd.first_index = rec.first_index;
	cmd.vertex_offset = rec.vertex_offset;
	cmd.first_instance = slot_id;

	if (depth_bucket < params.depth_bucket_count)
	{
		uint d_local;
		InterlockedAdd(depth_draw_counts[depth_bucket], 1u, d_local);
		depth_indirect_cmds[depth_bucket_offsets[depth_bucket] + d_local] = cmd;
	}
	if (base_bucket < params.base_bucket_count)
	{
		uint b_local;
		InterlockedAdd(base_draw_counts[base_bucket], 1u, b_local);
		base_indirect_cmds[base_bucket_offsets[base_bucket] + b_local] = cmd;
	}
}
