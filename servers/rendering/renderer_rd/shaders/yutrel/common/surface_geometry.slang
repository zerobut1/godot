import common;

public struct VertexOutput
{
	[vk::invariant] public precise float4 position : SV_Position;
	[[vk::location(0)]] public float3 normal : NORMAL0;
	[[vk::location(1)]] public float3 tangent : TANGENT0;
	[[vk::location(2)]] public float3 binormal : BINORMAL0;
	[[vk::location(3)]] public float4 raw_color : COLOR0;
	[[vk::location(4)]] public float2 raw_uv : TEXCOORD0;
	[[vk::location(5)]] public nointerpolation uint material_id : TEXCOORD1;
	[[vk::location(6)]] public float4 curr_clip : TEXCOORD2;
	[[vk::location(7)]] public float4 prev_clip : TEXCOORD3;
	[[vk::location(8)]] public float2 uv2 : TEXCOORD4;
	[[vk::location(9)]] public float3 world_pos : TEXCOORD5;
	[[vk::location(10)]] public nointerpolation uint instance_flags : TEXCOORD6;
	[[vk::location(11)]] public nointerpolation float4 instance_color : TEXCOORD7;
	[[vk::location(12)]] public nointerpolation float4 instance_custom : TEXCOORD8;
	[[vk::location(13)]] public nointerpolation uint draw_instance_id : TEXCOORD9;
	[[vk::location(14)]] public float4 custom0 : TEXCOORD10;
};

public VertexOutput transform_pulled_geometry(GpuVertexPosition pos, GpuVertexAttributes attr, InstanceData instance)
{
	float3 world = mul_3x4(instance.model, float4(pos.position, 1.0));
	float3 local_binormal = pos.tangent_sign != 0.0 ? cross(attr.normal, attr.tangent) * pos.tangent_sign : float3(0.0);

	VertexOutput output = {};
	output.world_pos = world;
	output.normal = normalize(mul_normal_3x3(instance.normal, attr.normal));
	output.tangent = mul_normal_3x3(instance.model, attr.tangent);
	output.binormal = mul_normal_3x3(instance.model, local_binormal);
	output.raw_color = (attr.flags & INSTANCE_HAS_COLOR) != 0 ? unpack_rgba8_unorm(attr.color_rgba) : float4(1.0);
	output.raw_uv = attr.uv0;
	output.uv2 = (attr.flags & INSTANCE_HAS_UV2) != 0 ? attr.uv1 : attr.uv0;
	output.material_id = instance.material_id;
	output.instance_flags = instance.flags;
	output.instance_color = instance.instance_color;
	output.instance_custom = instance.instance_custom;
	output.custom0 = attr.custom0;
	return output;
}
