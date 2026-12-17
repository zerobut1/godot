import common;

[[vk::binding(0, 0)]] StructuredBuffer<uint> src_vertex;
[[vk::binding(1, 0)]] StructuredBuffer<uint> src_attrib;
[[vk::binding(2, 0)]] StructuredBuffer<uint> src_index;
[[vk::binding(3, 0)]] RWStructuredBuffer<GpuVertexPosition> dst_positions;
[[vk::binding(4, 0)]] RWStructuredBuffer<GpuVertexAttributes> dst_attributes;
[[vk::binding(5, 0)]] RWStructuredBuffer<uint> dst_indices;

static const uint PACK_COMPRESSED = 1u;
static const uint PACK_HAS_TANGENT = 2u;
static const uint PACK_HAS_COLOR = 4u;
static const uint PACK_HAS_UV = 8u;
static const uint PACK_HAS_UV2 = 16u;
static const uint PACK_HAS_NORMAL = 32u;
static const uint PACK_HAS_CUSTOM0 = 64u;
static const uint PACK_CUSTOM0_FMT_SHIFT = 8u;
static const uint PACK_CUSTOM0_FMT_MASK = 7u;

struct PackParams
{
	uint vertex_count;
	uint index_count;
	uint dst_vertex_offset;
	uint dst_index_offset;
	uint src_index_count;
	uint is_index_16;
	uint format_flags;
	uint normal_word_offset;
	uint attrib_word_stride;
	uint color_word_offset;
	uint uv_word_offset;
	uint uv2_word_offset;
	uint custom0_word_offset;
	uint _pad0;
	uint _pad1;
	uint _pad2;
	float4 aabb_pos;
	float4 aabb_size;
	float4 uv_scale;
};

[[vk::push_constant]] ConstantBuffer<PackParams> params;

[shader("compute")]
[numthreads(64, 1, 1)]
void compute_main(uint3 tid_vec : SV_DispatchThreadID)
{
	uint tid = tid_vec.x;

	if (tid < params.vertex_count)
	{
		bool compressed = (params.format_flags & PACK_COMPRESSED) != 0u;
		bool has_normal = (params.format_flags & PACK_HAS_NORMAL) != 0u;
		bool has_tangent = has_normal && ((params.format_flags & PACK_HAS_TANGENT) != 0u);
		bool has_color = (params.format_flags & PACK_HAS_COLOR) != 0u;
		bool has_uv = (params.format_flags & PACK_HAS_UV) != 0u;
		bool has_uv2 = (params.format_flags & PACK_HAS_UV2) != 0u;
		bool has_custom0 = (params.format_flags & PACK_HAS_CUSTOM0) != 0u;

		float3 local_pos;
		float tbn_angle = 0.0;
		if (compressed)
		{
			uint w0 = src_vertex[tid * 2u + 0u];
			uint w1 = src_vertex[tid * 2u + 1u];
			float3 raw_pos = float3(
					float(w0 & 0xFFFFu),
					float(w0 >> 16u),
					float(w1 & 0xFFFFu)) * (1.0 / 65535.0);
			tbn_angle = float(w1 >> 16u) * (1.0 / 65535.0);
			local_pos = raw_pos * params.aabb_size.xyz + params.aabb_pos.xyz;
		}
		else
		{
			uint base = tid * 3u;
			local_pos = float3(
					asfloat(src_vertex[base + 0u]),
					asfloat(src_vertex[base + 1u]),
					asfloat(src_vertex[base + 2u]));
		}

		float3 normal = float3(0.0, 1.0, 0.0);
		float3 tangent = float3(0.0);
		float3 binormal = float3(0.0);
		float tangent_sign = 0.0;
		if (has_normal)
		{
			float4 axis_tangent;
			if (compressed)
			{
				uint nw = src_vertex[params.normal_word_offset + tid];
				axis_tangent = float4(float(nw & 0xFFFFu), float(nw >> 16u), 0.0, 0.0) * (1.0 / 65535.0);
			}
			else if (has_tangent)
			{
				uint nbase = params.normal_word_offset + tid * 2u;
				uint nw0 = src_vertex[nbase + 0u];
				uint nw1 = src_vertex[nbase + 1u];
				axis_tangent = float4(
						float(nw0 & 0xFFFFu),
						float(nw0 >> 16u),
						float(nw1 & 0xFFFFu),
						float(nw1 >> 16u)) * (1.0 / 65535.0);
			}
			else
			{
				uint nw = src_vertex[params.normal_word_offset + tid];
				axis_tangent = float4(float(nw & 0xFFFFu), float(nw >> 16u), 0.0, 0.0) * (1.0 / 65535.0);
			}

			uint tbn_flags = (compressed ? INSTANCE_COMPRESSED : 0u) | (has_tangent ? INSTANCE_HAS_TANGENT : 0u);
			unpack_tbn(axis_tangent, tbn_angle, tbn_flags, normal, tangent, binormal);
			if (has_tangent)
			{
				tangent_sign = compressed ? (tbn_angle > 0.5 ? 1.0 : -1.0) : ((axis_tangent.w * 2.0 - 1.0) >= 0.0 ? 1.0 : -1.0);
			}
		}

		uint attrib_base = tid * params.attrib_word_stride;
		uint color_rgba = has_color ? src_attrib[attrib_base + params.color_word_offset] : 0xFFFFFFFFu;

		float2 uv0 = float2(0.0);
		if (has_uv)
		{
			if (compressed)
			{
				uint uw = src_attrib[attrib_base + params.uv_word_offset];
				float2 raw_uv = float2(float(uw & 0xFFFFu), float(uw >> 16u)) * (1.0 / 65535.0);
				uv0 = any(params.uv_scale != 0.0) ? (raw_uv - 0.5) * params.uv_scale.xy : raw_uv;
			}
			else
			{
				uint ub = attrib_base + params.uv_word_offset;
				uv0 = float2(asfloat(src_attrib[ub + 0u]), asfloat(src_attrib[ub + 1u]));
			}
		}

		float2 uv1 = float2(0.0);
		if (has_uv2)
		{
			if (compressed)
			{
				uint uw = src_attrib[attrib_base + params.uv2_word_offset];
				float2 raw_uv2 = float2(float(uw & 0xFFFFu), float(uw >> 16u)) * (1.0 / 65535.0);
				uv1 = any(params.uv_scale != 0.0) ? (raw_uv2 - 0.5) * params.uv_scale.zw : raw_uv2;
			}
			else
			{
				uint ub = attrib_base + params.uv2_word_offset;
				uv1 = float2(asfloat(src_attrib[ub + 0u]), asfloat(src_attrib[ub + 1u]));
			}
		}

		float4 custom0 = float4(0.0);
		if (has_custom0)
		{
			uint fmt = (params.format_flags >> PACK_CUSTOM0_FMT_SHIFT) & PACK_CUSTOM0_FMT_MASK;
			uint cb = attrib_base + params.custom0_word_offset;
			if (fmt == 0u) // ARRAY_CUSTOM_RGBA8_UNORM
			{
				custom0 = unpack_rgba8_unorm(src_attrib[cb]);
			}
			else if (fmt == 1u) // ARRAY_CUSTOM_RGBA8_SNORM
			{
				custom0 = unpack_rgba8_snorm(src_attrib[cb]);
			}
			else if (fmt == 2u) // ARRAY_CUSTOM_RG_HALF
			{
				uint w0 = src_attrib[cb];
				custom0 = float4(f16tof32(w0 & 0xFFFFu), f16tof32(w0 >> 16u), 0.0, 0.0);
			}
			else if (fmt == 3u) // ARRAY_CUSTOM_RGBA_HALF
			{
				uint w0 = src_attrib[cb + 0u];
				uint w1 = src_attrib[cb + 1u];
				custom0 = float4(f16tof32(w0 & 0xFFFFu), f16tof32(w0 >> 16u), f16tof32(w1 & 0xFFFFu), f16tof32(w1 >> 16u));
			}
			else if (fmt == 4u) // ARRAY_CUSTOM_R_FLOAT
			{
				custom0 = float4(asfloat(src_attrib[cb]), 0.0, 0.0, 0.0);
			}
			else if (fmt == 5u) // ARRAY_CUSTOM_RG_FLOAT
			{
				custom0 = float4(asfloat(src_attrib[cb + 0u]), asfloat(src_attrib[cb + 1u]), 0.0, 0.0);
			}
			else if (fmt == 6u) // ARRAY_CUSTOM_RGB_FLOAT
			{
				custom0 = float4(asfloat(src_attrib[cb + 0u]), asfloat(src_attrib[cb + 1u]), asfloat(src_attrib[cb + 2u]), 0.0);
			}
			else // ARRAY_CUSTOM_RGBA_FLOAT
			{
				custom0 = float4(asfloat(src_attrib[cb + 0u]), asfloat(src_attrib[cb + 1u]), asfloat(src_attrib[cb + 2u]), asfloat(src_attrib[cb + 3u]));
			}
		}

		uint out_v = params.dst_vertex_offset + tid;
		GpuVertexPosition gp;
		gp.position = local_pos;
		gp.tangent_sign = tangent_sign;
		dst_positions[out_v] = gp;

		GpuVertexAttributes ga;
		ga.normal = normal;
		ga.color_rgba = color_rgba;
		ga.tangent = tangent;
		ga.flags = (has_tangent ? INSTANCE_HAS_TANGENT : 0u) | (has_color ? INSTANCE_HAS_COLOR : 0u) | (has_uv2 ? INSTANCE_HAS_UV2 : 0u) | (has_custom0 ? INSTANCE_HAS_CUSTOM0 : 0u);
		ga.uv0 = uv0;
		ga.uv1 = uv1;
		ga.custom0 = custom0;
		dst_attributes[out_v] = ga;
	}

	if (tid < params.index_count)
	{
		uint idx;
		if (params.src_index_count == 0u)
		{
			idx = tid;
		}
		else if (params.is_index_16 != 0u)
		{
			uint iw = src_index[tid >> 1u];
			idx = (tid & 1u) != 0u ? (iw >> 16u) : (iw & 0xFFFFu);
		}
		else
		{
			idx = src_index[tid];
		}
		dst_indices[params.dst_index_offset + tid] = idx;
	}
}
