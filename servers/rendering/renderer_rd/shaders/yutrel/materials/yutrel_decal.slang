__exported import common;
__exported import gbuffer;
__exported import surface_geometry;
__exported import yutrel_material;

public struct DecalDrawData
{
	public uint draw_id;
};

[[vk::binding(0, 0)]] public ConstantBuffer<FrameData> yutrel_frame;
[[vk::binding(1, 0)]] public StructuredBuffer<InstanceData> yutrel_instances;
[[vk::binding(2, 0)]] public StructuredBuffer<RasterMaterialData> yutrel_materials;
[[vk::binding(3, 0)]] public SamplerState yutrel_linear_repeat;
[[vk::binding(4, 0)]] public SamplerState yutrel_linear_clamp;
[[vk::binding(5, 0)]] public SamplerState yutrel_point_clamp;
[[vk::binding(6, 0)]] public StructuredBuffer<GpuVertexPosition> yutrel_mega_positions;
[[vk::binding(7, 0)]] public StructuredBuffer<GpuVertexAttributes> yutrel_mega_attributes;

public struct DecalVertexInput
{
	public float3 position_os;
	public float3 normal_os;
	public float3 tangent_os;
	public float3 binormal_os;
	public float tangent_sign;
	public float2 uv0;
	public float2 uv1;
	public float4 vertex_color;
	public float4 custom0;
	public InstanceData instance;
	public FrameData frame;
	public SamplerState sampler;
	public SamplerState linear_clamp;
	public SamplerState point_clamp;
};

public struct DecalVertexOutput
{
	public float3 world_pos;
	public float3 normal_ws;
	public float3 tangent_ws;
	public float3 binormal_ws;
	public float2 uv0;
	public float2 uv1;
	public float4 vertex_color;
	public float4 custom0;
	public float4 clip_pos;
	public bool use_custom_clip;
};

public DecalVertexOutput default_decal_vertex(DecalVertexInput input)
{
	DecalVertexOutput o = {};
	o.world_pos = mul_3x4(input.instance.model, float4(input.position_os, 1.0));
	o.normal_ws = normalize_or(mul_normal_3x3(input.instance.normal, input.normal_os), float3(0, 1, 0));
	o.tangent_ws = mul_normal_3x3(input.instance.model, input.tangent_os);
	o.binormal_ws = mul_normal_3x3(input.instance.model, input.binormal_os);
	o.uv0 = input.uv0;
	o.uv1 = input.uv1;
	o.vertex_color = input.vertex_color;
	o.custom0 = input.custom0;
	o.clip_pos = clip_position_from_local(input.position_os, input.instance, input.frame);
	o.use_custom_clip = false;
	return o;
}

public DecalVertexInput make_pulled_decal_vertex_input(uint vertex_id, InstanceData instance, FrameData frame)
{
	GpuVertexPosition gp = yutrel_mega_positions[vertex_id];
	GpuVertexAttributes ga = yutrel_mega_attributes[vertex_id];

	DecalVertexInput o;
	o.position_os = gp.position;
	o.normal_os = ga.normal;
	o.tangent_os = ga.tangent;
	o.tangent_sign = gp.tangent_sign != 0.0 ? gp.tangent_sign : 1.0;
	o.binormal_os = (ga.flags & INSTANCE_HAS_TANGENT) != 0u ? cross(ga.normal, ga.tangent) * o.tangent_sign : float3(0.0);
	o.uv0 = ga.uv0;
	o.uv1 = (ga.flags & INSTANCE_HAS_UV2) != 0u ? ga.uv1 : ga.uv0;
	o.vertex_color = (ga.flags & INSTANCE_HAS_COLOR) != 0u ? unpack_rgba8_unorm(ga.color_rgba) : float4(1.0);
	o.custom0 = ga.custom0;
	o.instance = instance;
	o.frame = frame;
	o.sampler = yutrel_linear_repeat;
	o.linear_clamp = yutrel_linear_clamp;
	o.point_clamp = yutrel_point_clamp;
	return o;
}

public VertexOutput pack_decal_vertex_output(DecalVertexOutput v, InstanceData instance, FrameData frame)
{
	VertexOutput o = {};
	o.world_pos = v.world_pos;
	o.normal = v.normal_ws;
	o.tangent = v.tangent_ws;
	o.binormal = v.binormal_ws;
	o.raw_color = v.vertex_color;
	o.raw_uv = v.uv0;
	o.uv2 = v.uv1;
	o.material_id = instance.material_id;
	o.instance_flags = instance.flags;
	o.instance_color = instance.instance_color;
	o.instance_custom = instance.instance_custom;
	o.custom0 = v.custom0;
	o.position = v.use_custom_clip ? v.clip_pos : mul_4x4(frame.view_projection, float4(v.world_pos, 1.0));
	return o;
}

public struct DecalInput
{
	public float3 world_pos;
	public float3 view_dir_ws;
	public float3 normal_ws;
	public float3 tangent_ws;
	public float3 binormal_ws;
	public float2 uv0;
	public float2 uv1;
	public float4 vertex_color;
	public float4 custom0;
	public float4 instance_color;
	public float4 instance_custom;
	public float2 screen_pos;
	public float4 frag_coord;
	public uint frame_index;
	public float time;
	public bool is_front_face;
	public bool has_temporal_aa;
	public InstanceData instance;
	public FrameData frame;
	public SamplerState sampler;
	public SamplerState linear_clamp;
	public SamplerState point_clamp;
};

public struct DecalOutput
{
	public float3 base_color;
	public float alpha;
	public float3 normal_ws;
	public float normal_alpha; // < 0 inherits `alpha`
	public float roughness;
	public float metallic;
	public float specular;
	public float rma_alpha; // < 0 inherits `alpha`
	public float3 emissive;
	public float emissive_alpha; // < 0 inherits `alpha`
	public bool discard_pixel;
};

public DecalOutput default_decal(DecalInput input)
{
	DecalOutput o = {};
	o.base_color = float3(1.0, 1.0, 1.0);
	o.alpha = 1.0;
	o.normal_ws = input.normal_ws;
	o.normal_alpha = -1.0;
	o.roughness = 0.5;
	o.metallic = 0.0;
	o.specular = 0.5;
	o.rma_alpha = -1.0;
	o.emissive = float3(0.0, 0.0, 0.0);
	o.emissive_alpha = -1.0;
	o.discard_pixel = false;
	return o;
}

public float3 decal_tangent_to_world_normal(DecalInput input, float3 ts_normal)
{
	float3 n = normalize_or(input.normal_ws, float3(0.0, 1.0, 0.0));
	float3 t = input.tangent_ws;
	float3 b = input.binormal_ws;
	if (dot(t, t) < 1e-8 || dot(b, b) < 1e-8)
	{
		return n;
	}
	t = normalize(t);
	b = normalize(b);
	return normalize_or(t * ts_normal.x + b * ts_normal.y + n * ts_normal.z, n);
}

public float3 decal_normal_from_rg(DecalInput input, float2 rg, float strength = 1.0)
{
	float2 xy = (rg * 2.0 - 1.0) * strength;
	float z = sqrt(saturate(1.0 - dot(xy, xy)));
	return decal_tangent_to_world_normal(input, float3(xy.x, xy.y, z));
}
