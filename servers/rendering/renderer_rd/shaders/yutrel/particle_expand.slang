import common;

struct DrawIndexedIndirectCommand
{
	uint index_count;
	uint instance_count;
	uint first_index;
	int vertex_offset;
	uint first_instance;
};

struct ParticleExpandJob
{
	float4 emitter_model[3];
	float4 prev_emitter_model[3];
	uint particle_count;
	uint src_curr_offset;
	uint src_prev_offset;
	uint dst_base;
	uint material_id;
	uint base_flags;
	uint job_flags; // bit 0 = use_local_coords, bit 1 = has_prev_buffer, bit 2 = compact_indirect, bit 3 = use_slot_map
	uint indirect_cmd_index;
};

struct ParticleExpandPush
{
	uint job_index;
	uint particle_count;
	uint _pad0;
	uint _pad1;
};

[[vk::binding(0, 0)]] StructuredBuffer<float4> src_particles;
[[vk::binding(1, 0)]] StructuredBuffer<ParticleExpandJob> jobs;
[[vk::binding(2, 0)]] StructuredBuffer<uint> dst_slot_indices;
[[vk::binding(3, 0)]] RWStructuredBuffer<InstanceData> dst_instances;
[[vk::binding(4, 0)]] RWStructuredBuffer<DrawIndexedIndirectCommand> dst_indirect_cmds;

[[vk::push_constant]] ConstantBuffer<ParticleExpandPush> push_params;

static const uint JOB_USE_LOCAL_COORDS = 1u << 0;
static const uint JOB_HAS_PREV_BUFFER = 1u << 1;
static const uint JOB_COMPACT_INDIRECT = 1u << 2;
static const uint JOB_USE_SLOT_MAP = 1u << 3;

bool is_particle_transform_alive(float4 r0, float4 r1, float4 r2)
{
	if (!all(isfinite(r0)) || !all(isfinite(r1)) || !all(isfinite(r2)))
	{
		return false;
	}
	float3 c0 = float3(r0.x, r1.x, r2.x);
	float3 c1 = float3(r0.y, r1.y, r2.y);
	float3 c2 = float3(r0.z, r1.z, r2.z);
	float max_len2 = max(dot(c0, c0), max(dot(c1, c1), dot(c2, c2)));
	return isfinite(max_len2) && max_len2 > 1e-12;
}

void compose_3x4(float4 a[3], float4 b0, float4 b1, float4 b2, out float4 out_m[3])
{
	[unroll]
	for (uint r = 0u; r < 3u; ++r)
	{
		out_m[r].x = a[r].x * b0.x + a[r].y * b1.x + a[r].z * b2.x;
		out_m[r].y = a[r].x * b0.y + a[r].y * b1.y + a[r].z * b2.y;
		out_m[r].z = a[r].x * b0.z + a[r].y * b1.z + a[r].z * b2.z;
		out_m[r].w = a[r].x * b0.w + a[r].y * b1.w + a[r].z * b2.w + a[r].w;
	}
}

void compute_normal_3x3(float4 m[3], out float4 out_n[3], out bool mirrored)
{
	float3 r0 = m[0].xyz;
	float3 r1 = m[1].xyz;
	float3 r2 = m[2].xyz;
	float3 cof0 = cross(r1, r2);
	float3 cof1 = cross(r2, r0);
	float3 cof2 = cross(r0, r1);
	float det = dot(r0, cof0);
	mirrored = det < 0.0;
	if (isfinite(det) && abs(det) > 1e-12)
	{
		float inv_det = 1.0 / det;
		out_n[0] = float4(cof0 * inv_det, 0.0);
		out_n[1] = float4(cof1 * inv_det, 0.0);
		out_n[2] = float4(cof2 * inv_det, 0.0);
	}
	else
	{
		// Safe fallback for flat/degenerate scales (e.g., scale.z == 0 on quads).
		out_n[0] = float4(r0, 0.0);
		out_n[1] = float4(r1, 0.0);
		out_n[2] = float4(r2, 0.0);
	}
}

[shader("compute")]
[numthreads(64, 1, 1)]
void compute_main(uint3 tid_vec : SV_DispatchThreadID)
{
	uint i = tid_vec.x;
	if (i >= push_params.particle_count)
	{
		return;
	}

	ParticleExpandJob job = jobs[push_params.job_index];
	uint curr_base = (job.src_curr_offset + i) * 5u;
	float4 r0 = src_particles[curr_base + 0u];
	float4 r1 = src_particles[curr_base + 1u];
	float4 r2 = src_particles[curr_base + 2u];
	float4 p_color = src_particles[curr_base + 3u];
	float4 p_custom = src_particles[curr_base + 4u];

	bool alive = is_particle_transform_alive(r0, r1, r2);
	bool compact = (job.job_flags & JOB_COMPACT_INDIRECT) != 0u;
	bool use_slot_map = (job.job_flags & JOB_USE_SLOT_MAP) != 0u;

	if (!alive)
	{
		if (compact)
		{
			return;
		}
		uint dst_idx = use_slot_map ? dst_slot_indices[job.dst_base + i] : (job.dst_base + i);
		InstanceData dead_inst = {};
		dead_inst.material_id = job.material_id;
		dst_instances[dst_idx] = dead_inst;
		return;
	}

	bool use_local = (job.job_flags & JOB_USE_LOCAL_COORDS) != 0u;
	float4 world_model[3];
	if (use_local)
	{
		compose_3x4(job.emitter_model, r0, r1, r2, world_model);
	}
	else
	{
		world_model[0] = r0;
		world_model[1] = r1;
		world_model[2] = r2;
	}

	// Re-validate after emitter composition (guards against zero-scaled local emitters).
	if (!is_particle_transform_alive(world_model[0], world_model[1], world_model[2]))
	{
		if (compact)
		{
			return;
		}
		uint dst_idx = use_slot_map ? dst_slot_indices[job.dst_base + i] : (job.dst_base + i);
		InstanceData dead_inst = {};
		dead_inst.material_id = job.material_id;
		dst_instances[dst_idx] = dead_inst;
		return;
	}

	float4 prev_model[3];
	bool has_prev_buf = (job.job_flags & JOB_HAS_PREV_BUFFER) != 0u;
	if (has_prev_buf)
	{
		uint prev_base = (job.src_prev_offset + i) * 5u;
		float4 pr0 = src_particles[prev_base + 0u];
		float4 pr1 = src_particles[prev_base + 1u];
		float4 pr2 = src_particles[prev_base + 2u];
		if (is_particle_transform_alive(pr0, pr1, pr2))
		{
			if (use_local)
			{
				compose_3x4(job.prev_emitter_model, pr0, pr1, pr2, prev_model);
			}
			else
			{
				prev_model[0] = pr0;
				prev_model[1] = pr1;
				prev_model[2] = pr2;
			}
		}
		else
		{
			// Newly spawned particle on this frame: zero motion vector instead of -INF/NaN.
			prev_model[0] = world_model[0];
			prev_model[1] = world_model[1];
			prev_model[2] = world_model[2];
		}
	}
	else if (use_local)
	{
		compose_3x4(job.prev_emitter_model, r0, r1, r2, prev_model);
	}
	else
	{
		prev_model[0] = world_model[0];
		prev_model[1] = world_model[1];
		prev_model[2] = world_model[2];
	}

	float4 world_normal[3];
	bool mirrored = false;
	compute_normal_3x3(world_model, world_normal, mirrored);

	InstanceData inst = {};
	inst.model[0] = world_model[0];
	inst.model[1] = world_model[1];
	inst.model[2] = world_model[2];
	inst.normal[0] = world_normal[0];
	inst.normal[1] = world_normal[1];
	inst.normal[2] = world_normal[2];
	inst.prev_model[0] = prev_model[0];
	inst.prev_model[1] = prev_model[1];
	inst.prev_model[2] = prev_model[2];
	inst.flags = job.base_flags | (mirrored ? INSTANCE_MIRRORED : 0u);
	inst.material_id = job.material_id;
	inst.instance_color = p_color;
	inst.instance_custom = p_custom;

	uint dst_idx;
	if (compact)
	{
		uint local_out;
		InterlockedAdd(dst_indirect_cmds[job.indirect_cmd_index].instance_count, 1u, local_out);
		dst_idx = job.dst_base + local_out;
	}
	else
	{
		dst_idx = use_slot_map ? dst_slot_indices[job.dst_base + i] : (job.dst_base + i);
	}
	dst_instances[dst_idx] = inst;
}
