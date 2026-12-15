import common;

struct SkinningRTVertex
{
	float3 position;
	float u;
	float3 normal;
	float v;
	float4 tangent;
	float4 color;
};

[[vk::binding(0, 0)]] RWStructuredBuffer<GpuVertexPosition> mega_positions;
[[vk::binding(1, 0)]] RWStructuredBuffer<GpuVertexAttributes> mega_attributes;
[[vk::binding(2, 0)]] StructuredBuffer<uint> src_skin;
[[vk::binding(3, 0)]] StructuredBuffer<float4> skeleton_bones;
[[vk::binding(4, 0)]] StructuredBuffer<uint> src_blend_shapes;
[[vk::binding(5, 0)]] StructuredBuffer<float> blend_weights;
[[vk::binding(6, 0)]] RWStructuredBuffer<SkinningRTVertex> dst_rt_vertices;

static const uint SKIN_HAS_SKELETON = 1u;
static const uint SKIN_8_WEIGHTS = 2u;
static const uint SKIN_HAS_BLEND_SHAPES = 4u;
static const uint SKIN_BS_NORMALIZED = 8u;
static const uint SKIN_BS_HAS_NORMAL = 16u;
static const uint SKIN_BS_HAS_TANGENT = 32u;
static const uint SKIN_WRITE_RT = 64u;

struct SkinningParams
{
	uint vertex_count;
	uint rest_vertex_offset;
	uint dst_vertex_offset;
	uint dst_rt_vertex_offset;
	uint flags;
	uint bone_count;
	uint skin_stride;
	uint skin_weight_offset;
	uint blend_shape_count;
	uint bs_nt_words;
	uint _pad0;
	uint _pad1;
};

[[vk::push_constant]] ConstantBuffer<SkinningParams> params;

float2 decode_unorm2x16_snorm(uint word)
{
	float2 u = float2(float(word & 0xFFFFu), float(word >> 16u)) * (1.0 / 65535.0);
	return u * 2.0 - 1.0;
}

float3 decode_oct_normal(uint word)
{
	float2 e = decode_unorm2x16_snorm(word);
	float3 v = float3(e.xy, 1.0 - abs(e.x) - abs(e.y));
	v.xy -= max(-v.z, 0.0) * sign(v.xy);
	return normalize_or(v, float3(0.0, 1.0, 0.0));
}

float3 decode_oct_tangent_xyz(uint word)
{
	float2 enc = decode_unorm2x16_snorm(word);
	float2 oct = float2(enc.x, abs(enc.y) * 2.0 - 1.0);
	float3 v = float3(oct.xy, 1.0 - abs(oct.x) - abs(oct.y));
	v.xy -= max(-v.z, 0.0) * sign(v.xy);
	return normalize_or(v, float3(1.0, 0.0, 0.0));
}

void accumulate_bone(uint bone_idx, float w, inout float4 r0, inout float4 r1, inout float4 r2, inout float total_w)
{
	if (w > 0.0)
	{
		if (bone_idx < params.bone_count)
		{
			uint b = bone_idx * 3u;
			r0 += skeleton_bones[b + 0u] * w;
			r1 += skeleton_bones[b + 1u] * w;
			r2 += skeleton_bones[b + 2u] * w;
		}
		else
		{
			r0 += float4(w, 0.0, 0.0, 0.0);
			r1 += float4(0.0, w, 0.0, 0.0);
			r2 += float4(0.0, 0.0, w, 0.0);
		}
		total_w += w;
	}
}

[shader("compute")]
[numthreads(64, 1, 1)]
void compute_main(uint3 tid_vec : SV_DispatchThreadID)
{
	uint tid = tid_vec.x;
	if (tid >= params.vertex_count)
		return;

	GpuVertexPosition gp = mega_positions[params.rest_vertex_offset + tid];
	GpuVertexAttributes ga = mega_attributes[params.rest_vertex_offset + tid];

	float3 pos = gp.position;
	float tangent_sign = gp.tangent_sign;
	float3 normal = ga.normal;
	float3 tangent = ga.tangent;
	bool has_tangent = (ga.flags & INSTANCE_HAS_TANGENT) != 0u;
	float3 rest_normal = normal;
	float3 rest_tangent = tangent;

	if ((params.flags & SKIN_HAS_BLEND_SHAPES) != 0u && params.blend_shape_count > 0u)
	{
		bool bs_has_normal = (params.flags & SKIN_BS_HAS_NORMAL) != 0u;
		bool bs_has_tangent = (params.flags & SKIN_BS_HAS_TANGENT) != 0u;
		uint bs_shape_stride = params.vertex_count * (3u + params.bs_nt_words);
		uint bs_nt_rel = params.vertex_count * 3u + tid * params.bs_nt_words;

		float blend_total = 0.0;
		float3 blend_pos = float3(0.0);
		float3 blend_normal = float3(0.0);
		float3 blend_tangent = float3(0.0);
		bool any_bs = false;

		for (uint i = 0u; i < params.blend_shape_count; ++i)
		{
			float w = blend_weights[i];
			if (abs(w) > 1e-6)
			{
				any_bs = true;
				uint shape_base = i * bs_shape_stride;
				uint p_base = shape_base + tid * 3u;
				blend_pos += float3(
						asfloat(src_blend_shapes[p_base + 0u]),
						asfloat(src_blend_shapes[p_base + 1u]),
						asfloat(src_blend_shapes[p_base + 2u])) * w;

				uint nt = shape_base + bs_nt_rel;
				if (bs_has_normal)
				{
					blend_normal += decode_oct_normal(src_blend_shapes[nt]) * w;
					nt += 1u;
				}
				if (bs_has_tangent)
				{
					blend_tangent += decode_oct_tangent_xyz(src_blend_shapes[nt]) * w;
				}
				blend_total += w;
			}
		}

		if (any_bs)
		{
			if ((params.flags & SKIN_BS_NORMALIZED) != 0u)
			{
				float base_w = 1.0 - blend_total;
				pos = base_w * pos + blend_pos;
				if (bs_has_normal)
					normal = normalize_or(base_w * normal + blend_normal, rest_normal);
				if (bs_has_tangent)
					tangent = normalize_or(base_w * tangent + blend_tangent, rest_tangent);
			}
			else
			{
				pos += blend_pos;
				if (bs_has_normal)
					normal = normalize_or(normal + blend_normal, rest_normal);
				if (bs_has_tangent)
					tangent = normalize_or(tangent + blend_tangent, rest_tangent);
			}
			if (has_tangent)
			{
				tangent = normalize_or(tangent - normal * dot(normal, tangent), rest_tangent);
			}
		}
	}

	if ((params.flags & SKIN_HAS_SKELETON) != 0u)
	{
		uint skin_base = tid * params.skin_stride;
		uint b01 = src_skin[skin_base + 0u];
		uint b23 = src_skin[skin_base + 1u];
		uint w01 = src_skin[skin_base + params.skin_weight_offset + 0u];
		uint w23 = src_skin[skin_base + params.skin_weight_offset + 1u];

		float4 r0 = float4(0.0);
		float4 r1 = float4(0.0);
		float4 r2 = float4(0.0);
		float total_w = 0.0;

		const float inv_65535 = 1.0 / 65535.0;
		accumulate_bone(b01 & 0xFFFFu, float(w01 & 0xFFFFu) * inv_65535, r0, r1, r2, total_w);
		accumulate_bone(b01 >> 16u, float(w01 >> 16u) * inv_65535, r0, r1, r2, total_w);
		accumulate_bone(b23 & 0xFFFFu, float(w23 & 0xFFFFu) * inv_65535, r0, r1, r2, total_w);
		accumulate_bone(b23 >> 16u, float(w23 >> 16u) * inv_65535, r0, r1, r2, total_w);

		if ((params.flags & SKIN_8_WEIGHTS) != 0u)
		{
			uint b45 = src_skin[skin_base + 2u];
			uint b67 = src_skin[skin_base + 3u];
			uint w45 = src_skin[skin_base + params.skin_weight_offset + 2u];
			uint w67 = src_skin[skin_base + params.skin_weight_offset + 3u];
			accumulate_bone(b45 & 0xFFFFu, float(w45 & 0xFFFFu) * inv_65535, r0, r1, r2, total_w);
			accumulate_bone(b45 >> 16u, float(w45 >> 16u) * inv_65535, r0, r1, r2, total_w);
			accumulate_bone(b67 & 0xFFFFu, float(w67 & 0xFFFFu) * inv_65535, r0, r1, r2, total_w);
			accumulate_bone(b67 >> 16u, float(w67 >> 16u) * inv_65535, r0, r1, r2, total_w);
		}

		if (total_w > 1e-5)
		{
			float inv_w = 1.0 / total_w;
			r0 *= inv_w;
			r1 *= inv_w;
			r2 *= inv_w;

			float4 p4 = float4(pos, 1.0);
			pos = float3(dot(r0, p4), dot(r1, p4), dot(r2, p4));

			// Cofactor matrix handles non-uniform and negative-scale bones accurately:
			// (M*a) x (M*b) == cof(M)*(a x b), so normal stays aligned with triangle winding
			// in both Vulkan rasterization (DOUBLE_SIDED flip) and RT face normals.
			float3 n0 = cross(r1.xyz, r2.xyz);
			float3 n1 = cross(r2.xyz, r0.xyz);
			float3 n2 = cross(r0.xyz, r1.xyz);
			float det = dot(r0.xyz, n0);

			if (abs(det) > 1e-12)
			{
				normal = normalize_or(float3(dot(n0, normal), dot(n1, normal), dot(n2, normal)), rest_normal);
			}
			else
			{
				normal = normalize_or(float3(dot(r0.xyz, normal), dot(r1.xyz, normal), dot(r2.xyz, normal)), rest_normal);
			}

			if (has_tangent)
			{
				float3 t = float3(dot(r0.xyz, tangent), dot(r1.xyz, tangent), dot(r2.xyz, tangent));
				t -= normal * dot(normal, t);
				tangent = normalize_or(t, rest_tangent);
			}
		}
	}

	GpuVertexPosition out_gp;
	out_gp.position = pos;
	out_gp.tangent_sign = tangent_sign;
	mega_positions[params.dst_vertex_offset + tid] = out_gp;

	GpuVertexAttributes out_ga = ga;
	out_ga.normal = normal;
	out_ga.tangent = tangent;
	mega_attributes[params.dst_vertex_offset + tid] = out_ga;

	if ((params.flags & SKIN_WRITE_RT) != 0u)
	{
		SkinningRTVertex rtv;
		rtv.position = pos;
		rtv.u = ga.uv0.x;
		rtv.normal = normal;
		rtv.v = ga.uv0.y;
		rtv.tangent = has_tangent ? float4(tangent, tangent_sign) : float4(0.0);
		rtv.color = unpack_rgba8_unorm(ga.color_rgba);
		dst_rt_vertices[params.dst_rt_vertex_offset + tid] = rtv;
	}
}
