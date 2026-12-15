import common;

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
[[vk::binding(10, 0)]] RWStructuredBuffer<uint> phase2_candidates;
// Candidate count followed by separate P1 and P2 instance counts for each MultiMesh group.
[[vk::binding(11, 0)]] RWStructuredBuffer<uint> cull_counts;
[[vk::binding(12, 0)]] Texture2D<float> hzb_tex;
[[vk::binding(13, 0)]] RWStructuredBuffer<uint> visible_instance_slots;
[[vk::binding(14, 0)]] StructuredBuffer<uint> instance_group_map;

struct CullParams
{
	float4 hzb_vp[4];        // Phase 0/1/2: HZB VP; Phase 3 (CSM): Cascade Light VP
	uint visible_count;
	uint camera_mirrored;    // Phase 3: cascade_mirrored
	uint depth_bucket_count; // Phase 3: shadow_bucket_count per cascade
	uint base_bucket_count;  // Phase 3: cascade_cmd_base_offset
	uint phase;              // 0/1 = Opaque P1/P2, 2 = Transparent, 3 = CSM Shadow, 4/5 = emit P1/P2 groups
	uint use_hzb;            // Phase 0/1/2: enable HZB; Phase 3: cascade_count_base_offset
	uint hzb_mip_count;
	uint group_count;
	uint view_width;
	uint view_height;
	uint hzb_width;
	uint hzb_height;
};

[[vk::push_constant]] ConstantBuffer<CullParams> params;

float4 mul_vp_point(float4 vp[4], float3 p)
{
	float4 v = float4(p, 1.0);
	return float4(dot(vp[0], v), dot(vp[1], v), dot(vp[2], v), dot(vp[3], v));
}

float4 mul_vp_vec(float4 vp[4], float3 d)
{
	return float4(dot(vp[0].xyz, d), dot(vp[1].xyz, d), dot(vp[2].xyz, d), dot(vp[3].xyz, d));
}

bool aabb_in_frustum(float3 center, float3 extent, float4 vp[4], bool skip_near_plane = false)
{
	// Reverse-Z Vulkan clip volume: x,y in [-w, w], z in [0, w].
	float4 planes[6];
	planes[0] = vp[3] + vp[0]; // Left
	planes[1] = vp[3] - vp[0]; // Right
	planes[2] = vp[3] + vp[1]; // Bottom
	planes[3] = vp[3] - vp[1]; // Top
	planes[4] = vp[2];         // Far  (z >= 0)
	planes[5] = vp[3] - vp[2]; // Near (z <= w)

	int plane_count = skip_near_plane ? 5 : 6;
	for (int i = 0; i < plane_count; ++i)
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

// Conservative Reverse-Z HZB occlusion test against furthest_hzb (min depth, rounded down to FP16).
// Projects the tight 8-corner local OBB via (hzb_vp * model) and tests max_ndc_z < min(2x2 HZB).
bool is_occluded_by_hzb(float3 local_center, float3 local_extent, float4 model[3], float4 vp[4], bool is_phase1)
{
	float3 c_ws = mul_3x4(model, float4(local_center, 1.0));
	float3 ex_ws = float3(model[0].x, model[1].x, model[2].x) * local_extent.x;
	float3 ey_ws = float3(model[0].y, model[1].y, model[2].y) * local_extent.y;
	float3 ez_ws = float3(model[0].z, model[1].z, model[2].z) * local_extent.z;

	float4 cc = mul_vp_point(vp, c_ws);
	float4 cx = mul_vp_vec(vp, ex_ws);
	float4 cy = mul_vp_vec(vp, ey_ws);
	float4 cz = mul_vp_vec(vp, ez_ws);

	// If any corner crosses or touches the near plane (w <= 0 or z >= w in Reverse-Z),
	// perspective division is unsafe or the box spans the camera -> conservatively visible.
	float min_w = cc.w - (abs(cx.w) + abs(cy.w) + abs(cz.w));
	float max_z_minus_w = (cc.z - cc.w) + (abs(cx.z - cx.w) + abs(cy.z - cy.w) + abs(cz.z - cz.w));
	if (min_w <= 1e-4 || max_z_minus_w >= 0.0)
	{
		return false;
	}

	// All 8 corners have w > 1e-4 and z < w; linear-fractional extrema occur at the 8 OBB vertices.
	float2 min_ndc = float2(1e30, 1e30);
	float2 max_ndc = float2(-1e30, -1e30);
	float max_ndc_z = 0.0;

	[unroll]
	for (uint i = 0u; i < 8u; ++i)
	{
		float sx = (i & 1u) != 0u ? 1.0 : -1.0;
		float sy = (i & 2u) != 0u ? 1.0 : -1.0;
		float sz = (i & 4u) != 0u ? 1.0 : -1.0;
		float4 clip = cc + sx * cx + sy * cy + sz * cz;
		float3 ndc = clip.xyz / clip.w;
		min_ndc = min(min_ndc, ndc.xy);
		max_ndc = max(max_ndc, ndc.xy);
		max_ndc_z = max(max_ndc_z, ndc.z);
	}

	float2 raw_min_uv = min_ndc * 0.5 + 0.5;
	float2 raw_max_uv = max_ndc * 0.5 + 0.5;

	// If the projected OBB was completely off-screen in the previous frame, prev_hzb has no
	// coverage for it; draw immediately in Phase 1 instead of deferring to Phase 2.
	if (raw_max_uv.x <= 0.0 || raw_min_uv.x >= 1.0 || raw_max_uv.y <= 0.0 || raw_min_uv.y >= 1.0)
	{
		return !is_phase1;
	}

	float2 min_uv = saturate(raw_min_uv);
	float2 max_uv = saturate(raw_max_uv);

	float2 view_sz = float2(float(params.view_width), float(params.view_height));
	float2 max_px_limit = view_sz - 1.0;
	// 0.5-pixel guard band protects rasterizer fill-rule edges and FP rounding.
	uint2 min_px = uint2(clamp(floor(min_uv * view_sz - 0.5), float2(0.0, 0.0), max_px_limit));
	uint2 max_px = uint2(clamp(floor(max_uv * view_sz + 0.5), float2(0.0, 0.0), max_px_limit));

	// HZB mip 0 texel (tx, ty) covers scene_depth pixels [2*tx, 2*tx+1] x [2*ty, 2*ty+1].
	uint2 min_t0 = min_px >> 1u;
	uint2 max_t0 = max_px >> 1u;
	uint max_span = max(max_t0.x - min_t0.x, max_t0.y - min_t0.y);
	uint mip = max_span == 0u ? 0u : firstbithigh(max_span);
	uint max_mip = params.hzb_mip_count - 1u;
	mip = min(mip, max_mip);

	uint2 min_tm = min_t0 >> mip;
	uint2 max_tm = max_t0 >> mip;
	if (any((max_tm - min_tm) > 1u) && mip < max_mip)
	{
		mip += 1u;
		min_tm = min_t0 >> mip;
		max_tm = max_t0 >> mip;
	}

	uint2 mip_max = max(uint2(1u, 1u), uint2(params.hzb_width, params.hzb_height) >> mip) - 1u;
	min_tm = min(min_tm, mip_max);
	max_tm = min(max_tm, mip_max);

	float d00 = hzb_tex.Load(int3(min_tm.x, min_tm.y, mip));
	float d10 = hzb_tex.Load(int3(max_tm.x, min_tm.y, mip));
	float d01 = hzb_tex.Load(int3(min_tm.x, max_tm.y, mip));
	float d11 = hzb_tex.Load(int3(max_tm.x, max_tm.y, mip));
	float hzb_furthest = min(min(d00, d10), min(d01, d11));

	// Reverse-Z: 1.0 = near, 0.0 = far. Occluded iff closest OBB depth is strictly behind furthest HZB depth.
	return max_ndc_z < hzb_furthest;
}

void emit_draw(uint first_instance, uint instance_count, GpuDrawRecord rec)
{
	uint eff_cull = (rec.flags & 3u) ^ (params.camera_mirrored != 0u ? 2u : 0u);
	bool alpha_scissor = (rec.flags & 4u) != 0u;
	bool custom_vertex = (rec.flags & 16u) != 0u;
	uint depth_bucket = (alpha_scissor || custom_vertex) ? (4u + rec.shader_index * 8u + (alpha_scissor ? 4u : 0u) + eff_cull) : eff_cull;
	uint base_bucket = rec.shader_index * 8u + (alpha_scissor ? 4u : 0u) + eff_cull;

	DrawIndexedIndirectCommand cmd;
	cmd.index_count = rec.index_count;
	cmd.instance_count = instance_count;
	cmd.first_index = rec.first_index;
	cmd.vertex_offset = rec.vertex_offset;
	cmd.first_instance = first_instance;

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

// P2 appends to BasePass while redrawing only rescued depth. Keep P1 slots intact
// until BasePass has consumed both slices, including the single-instance draws.
void append_visible(uint input_index, uint slot_id, GpuDrawRecord rec)
{
	uint phase_base = params.phase * params.visible_count;
	if (params.group_count != 0u)
	{
		uint group_id = instance_group_map[input_index];
		if (group_id != 0u)
		{
			uint first = instance_group_map[params.visible_count + group_id - 1u];
			uint local_index;
			InterlockedAdd(cull_counts[params.phase * params.group_count + group_id], 1u, local_index);
			visible_instance_slots[phase_base + first + local_index] = slot_id;
			return;
		}
	}
	visible_instance_slots[phase_base + input_index] = slot_id;
	emit_draw(phase_base + input_index, 1u, rec);
}

bool is_instance_alive(InstanceData inst)
{
	float len2 = dot(inst.model[0].xyz, inst.model[0].xyz) +
			dot(inst.model[1].xyz, inst.model[1].xyz) +
			dot(inst.model[2].xyz, inst.model[2].xyz);
	return len2 > 0.0;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void compute_main(uint3 tid_vec : SV_DispatchThreadID)
{
	uint tid = tid_vec.x;
	if (params.phase == 0u)
	{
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
		if (!is_instance_alive(inst))
		{
			return;
		}
		float3 world_center = mul_3x4(inst.model, float4(rec.local_aabb_center, 1.0));
		float3 world_extent = float3(
				dot(abs(inst.model[0].xyz), rec.local_aabb_extent),
				dot(abs(inst.model[1].xyz), rec.local_aabb_extent),
				dot(abs(inst.model[2].xyz), rec.local_aabb_extent));

		if (!aabb_in_frustum(world_center, world_extent, frame.view_projection))
		{
			return;
		}

		if (params.use_hzb != 0u)
		{
			if (is_occluded_by_hzb(rec.local_aabb_center, rec.local_aabb_extent, inst.prev_model, params.hzb_vp, true))
			{
				uint p2_idx;
				InterlockedAdd(cull_counts[0], 1u, p2_idx);
				phase2_candidates[p2_idx] = tid; // Preserve the original group and singleton index.
				return;
			}
		}

		append_visible(tid, slot_id, rec);
	}
	else if (params.phase == 1u)
	{
		uint candidate_count = cull_counts[0];
		if (tid >= candidate_count)
		{
			return;
		}
		uint input_index = phase2_candidates[tid];
		uint slot_id = visible_slots[input_index];
		GpuDrawRecord rec = draw_records[slot_id];
		if (rec.index_count == 0u)
		{
			return;
		}
		InstanceData inst = instances[slot_id];
		if (!is_instance_alive(inst))
		{
			return;
		}
		// Already passed current-frame frustum test in Phase 1; re-test against current-frame HZB.
		if (is_occluded_by_hzb(rec.local_aabb_center, rec.local_aabb_extent, inst.model, params.hzb_vp, false))
		{
			return;
		}
		append_visible(input_index, slot_id, rec);
	}
	else if (params.phase == 2u)
	{
		// Phase 2 (Transparent): order-preserving Frustum + current-frame Opaque HZB occlusion cull.
		// Writes cmd[tid] in-place with instance_count = 0 when culled so MultiDrawIndirect stays back-to-front.
		if (tid >= params.visible_count)
		{
			return;
		}
		uint slot_id = visible_slots[tid];
		GpuDrawRecord rec = draw_records[slot_id];
		DrawIndexedIndirectCommand cmd;
		cmd.index_count = rec.index_count;
		cmd.instance_count = 0u;
		cmd.first_index = rec.first_index;
		cmd.vertex_offset = rec.vertex_offset;
		cmd.first_instance = slot_id;

		if (rec.index_count != 0u)
		{
			InstanceData inst = instances[slot_id];
			if (is_instance_alive(inst))
			{
				float3 world_center = mul_3x4(inst.model, float4(rec.local_aabb_center, 1.0));
				float3 world_extent = float3(
						dot(abs(inst.model[0].xyz), rec.local_aabb_extent),
						dot(abs(inst.model[1].xyz), rec.local_aabb_extent),
						dot(abs(inst.model[2].xyz), rec.local_aabb_extent));

				bool visible = aabb_in_frustum(world_center, world_extent, frame.view_projection);
				if (visible && params.use_hzb != 0u)
				{
					visible = !is_occluded_by_hzb(rec.local_aabb_center, rec.local_aabb_extent, inst.model, params.hzb_vp, false);
				}
				cmd.instance_count = visible ? 1u : 0u;
			}
		}
		depth_indirect_cmds[tid] = cmd;
	}
	else if (params.phase == 3u)
	{
		// Phase 3 (CSM Shadow): 5-plane ortho frustum cull (skip Near plane z <= w for depth pancaking)
		// + per-cascade bucket compaction into sliced shadow indirect/count buffers.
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
		if (!is_instance_alive(inst))
		{
			return;
		}
		float3 world_center = mul_3x4(inst.model, float4(rec.local_aabb_center, 1.0));
		float3 world_extent = float3(
				dot(abs(inst.model[0].xyz), rec.local_aabb_extent),
				dot(abs(inst.model[1].xyz), rec.local_aabb_extent),
				dot(abs(inst.model[2].xyz), rec.local_aabb_extent));

		if (!aabb_in_frustum(world_center, world_extent, params.hzb_vp, true))
		{
			return;
		}

		bool shadow_ds = (rec.flags & 8u) != 0u;
		uint eff_cull = ((rec.flags & 2u) ^ (params.camera_mirrored != 0u ? 2u : 0u)) | (shadow_ds ? 1u : 0u);
		bool alpha_scissor = (rec.flags & 4u) != 0u;
		bool custom_vertex = (rec.flags & 16u) != 0u;
		uint shadow_bucket = (alpha_scissor || custom_vertex) ? (4u + rec.shader_index * 8u + (alpha_scissor ? 4u : 0u) + eff_cull) : eff_cull;
		if (shadow_bucket < params.depth_bucket_count)
		{
			DrawIndexedIndirectCommand cmd;
			cmd.index_count = rec.index_count;
			cmd.instance_count = 1u;
			cmd.first_index = rec.first_index;
			cmd.vertex_offset = rec.vertex_offset;
			cmd.first_instance = slot_id;

			uint s_local;
			InterlockedAdd(depth_draw_counts[params.use_hzb + shadow_bucket], 1u, s_local);
			depth_indirect_cmds[params.base_bucket_count + depth_bucket_offsets[shadow_bucket] + s_local] = cmd;
		}
	}
	else if (tid < params.group_count)
	{
		// Separate dispatch after the cull barrier. No lane has to initialize a command
		// while other workgroups are still incrementing its instance count.
		uint phase = params.phase - 4u;
		uint count = cull_counts[1u + phase * params.group_count + tid];
		if (count != 0u)
		{
			uint first = instance_group_map[params.visible_count + tid];
			emit_draw(phase * params.visible_count + first, count, draw_records[visible_slots[first]]);
		}
	}
}
