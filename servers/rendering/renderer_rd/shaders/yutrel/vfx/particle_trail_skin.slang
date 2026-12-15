import common;

// Each group owns one complete trail. Rest and deformed ranges never overlap.
[[vk::binding(0, 0)]] RWStructuredBuffer<GpuVertexPosition> mega_positions;
[[vk::binding(1, 0)]] RWStructuredBuffer<GpuVertexAttributes> mega_attributes;
[[vk::binding(2, 0)]] StructuredBuffer<uint> skin;
[[vk::binding(3, 0)]] StructuredBuffer<float4> segments;
// Two float4s per trail (min, alive), (max, previous alive).
[[vk::binding(4, 0)]] RWStructuredBuffer<float4> bounds;

struct SkinParams
{
	uint rest_vertex;
	uint vertex_count;
	uint curr_vertex;
	uint prev_vertex;
	uint curr_offset;
	uint prev_offset;
	uint trail_divisor;
	uint skin_stride;
};

[[vk::push_constant]] ConstantBuffer<SkinParams> params;

struct Joint
{
	float4 x;
	float4 y;
	float4 z;
	float4 color;
};

Joint load_joint(uint base, uint index)
{
	uint address = (base + index) * 5u;
	Joint joint;
	joint.x = segments[address];
	joint.y = segments[address + 1u];
	joint.z = segments[address + 2u];
	joint.color = segments[address + 3u];
	return joint;
}

bool live_joint(Joint joint)
{
	// Inactive entries from particles_copy have zero basis and -INF translation.
	float norm = dot(joint.x.xyz, joint.x.xyz) + dot(joint.y.xyz, joint.y.xyz) + dot(joint.z.xyz, joint.z.xyz);
	return norm > 1e-12 && isfinite(norm) && all(isfinite(float3(joint.x.w, joint.y.w, joint.z.w)));
}

groupshared uint first_live;
groupshared uint last_live;
groupshared uint previous_alive;
groupshared float3 group_min[64];
groupshared float3 group_max[64];

Joint current_joint(uint base, uint index)
{
	Joint joint = load_joint(base, index);
	if (!live_joint(joint))
	{
		// Empty prefixes and suffixes are common during birth. Only search inside
		// the live interval for holes, breaking ties toward the head.
		uint nearest = clamp(index, first_live, last_live);
		if (nearest == index)
		{
			uint radius = min(index - first_live, last_live - index);
			for (uint d = 1u; d <= radius; ++d)
			{
				if (live_joint(load_joint(base, index - d)))
				{
					nearest = index - d;
					break;
				}
				if (live_joint(load_joint(base, index + d)))
				{
					nearest = index + d;
					break;
				}
			}
		}
		joint = load_joint(base, nearest);
		joint.x.xyz = joint.y.xyz = joint.z.xyz = float3(0.0);
	}
	if (!all(isfinite(joint.color)))
		joint.color = float4(1.0);
	return joint;
}

float3 transform_position(Joint joint, float4 p)
{
	return float3(dot(joint.x, p), dot(joint.y, p), dot(joint.z, p));
}

uint pack_color(float4 color)
{
	uint4 rgba = uint4(round(saturate(color) * 255.0));
	return rgba.x | (rgba.y << 8u) | (rgba.z << 16u) | (rgba.w << 24u);
}

float3 safe_unit(float3 v, float3 fallback)
{
	float n = dot(v, v);
	return isfinite(n) && n > 1e-12 ? v * rsqrt(n) : fallback;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void compute_main(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	uint particle = group.x;
	uint curr = params.curr_offset + particle * params.trail_divisor;
	uint prev = params.prev_offset + particle * params.trail_divisor;
	bool separate = params.prev_vertex != params.curr_vertex;
	bool native_prev = separate && curr != prev;
	if (lane == 0u)
	{
		first_live = params.trail_divisor;
		last_live = 0u;
		previous_alive = 0u;
		if (separate && !native_prev)
			previous_alive = bounds[2u * particle].w > 0.0 ? 1u : 0u;
	}
	GroupMemoryBarrierWithGroupSync();
	for (uint k = lane; k < params.trail_divisor; k += 64u)
	{
		if (live_joint(load_joint(curr, k)))
		{
			InterlockedMin(first_live, k);
			InterlockedMax(last_live, k);
		}
		if (native_prev && live_joint(load_joint(prev, k)))
			InterlockedOr(previous_alive, 1u);
	}
	GroupMemoryBarrierWithGroupSync();
	if (first_live == params.trail_divisor)
	{
		if (lane == 0u)
		{
			bounds[2u * particle] = float4(0.0);
			bounds[2u * particle + 1u] = float4(0.0);
		}
		return;
	}

	float3 lo = float3(3.402823e38);
	float3 hi = -lo;
	for (uint v = lane; v < params.vertex_count; v += 64u)
	{
		GpuVertexPosition pos = mega_positions[params.rest_vertex + v];
		GpuVertexAttributes attr = mega_attributes[params.rest_vertex + v];
		float4 rest = float4(pos.position, 1.0);

		// Both formats store all uint16 indices first, then all UNORM16 weights.
		// ForwardClustered consumes the first four even in the eight-weight format.
		uint b = v * params.skin_stride;
		uint w = b + params.skin_stride / 2u;
		uint4 indices = uint4(skin[b] & 65535u, skin[b] >> 16u, skin[b + 1u] & 65535u, skin[b + 1u] >> 16u);
		float4 weights = float4(skin[w] & 65535u, skin[w] >> 16u, skin[w + 1u] & 65535u, skin[w + 1u] >> 16u);
		weights = select(indices < params.trail_divisor, weights, float4(0.0));
		float total = dot(weights, float4(1.0));
		if (total > 0.0)
			weights /= total;
		else
		{
			indices.x = first_live;
			weights.x = 1.0;
		}

		Joint blend = {};
		float3 previous = float3(0.0);
		bool valid_previous = previous_alive != 0u;
		for (uint j = 0u; j < 4u; ++j)
		{
			float weight = weights[j];
			if (weight == 0.0)
				continue;

			Joint joint = current_joint(curr, indices[j]);
			blend.x += joint.x * weight;
			blend.y += joint.y * weight;
			blend.z += joint.z * weight;
			blend.color += joint.color * weight;
			if (native_prev && valid_previous)
			{
				Joint prior = load_joint(prev, indices[j]);
				valid_previous = live_joint(prior);
				if (valid_previous)
					previous += transform_position(prior, rest) * weight;
			}
		}

		pos.position = transform_position(blend, rest);
		if (!all(isfinite(pos.position)))
		{
			Joint anchor = load_joint(curr, first_live);
			pos.position = float3(anchor.x.w, anchor.y.w, anchor.z.w);
		}
		lo = min(lo, pos.position);
		hi = max(hi, pos.position);

		// Cofactors preserve the winding of a reflected basis and the handedness
		// of the original tangent frame, including its stored tangent_sign.
		float3 n = attr.normal;
		float3 cof_n = float3(dot(cross(blend.y.xyz, blend.z.xyz), n),
				dot(cross(blend.z.xyz, blend.x.xyz), n), dot(cross(blend.x.xyz, blend.y.xyz), n));
		attr.normal = safe_unit(cof_n, safe_unit(n, float3(0, 1, 0)));
		if ((attr.flags & INSTANCE_HAS_TANGENT) != 0u)
		{
			float3 t = transform_position(blend, float4(attr.tangent, 0.0));
			float3 axis = abs(attr.normal.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0);
			attr.tangent = safe_unit(t - attr.normal * dot(attr.normal, t), normalize(cross(axis, attr.normal)));
		}
		attr.color_rgba = pack_color(unpack_rgba8_unorm(attr.color_rgba) * blend.color);
		attr.flags |= INSTANCE_HAS_COLOR;

		uint offset = particle * params.vertex_count + v;
		mega_positions[params.curr_vertex + offset] = pos;
		mega_attributes[params.curr_vertex + offset] = attr;
		// With Yutrel-only motion vectors, the other range already holds the
		// previous view's vertices. Seed it on birth to suppress a velocity spike.
		if (separate && (native_prev || !valid_previous))
		{
			if (valid_previous && all(isfinite(previous)))
				pos.position = previous;
			mega_positions[params.prev_vertex + offset] = pos;
		}
	}

	group_min[lane] = lo;
	group_max[lane] = hi;
	GroupMemoryBarrierWithGroupSync();
	for (uint step = 32u; step > 0u; step >>= 1u)
	{
		if (lane < step)
		{
			group_min[lane] = min(group_min[lane], group_min[lane + step]);
			group_max[lane] = max(group_max[lane], group_max[lane + step]);
		}
		GroupMemoryBarrierWithGroupSync();
	}
	if (lane == 0u)
	{
		bounds[2u * particle] = float4(group_min[0], 1.0);
		bounds[2u * particle + 1u] = float4(group_max[0], float(previous_alive));
	}
}
