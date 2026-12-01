import common;
import surface_evaluation;

public struct CaptureView
{
	public float4 view_projection[4];
	public float4 viewport_rect;
	public uint user_data;
	public uint frame_index;
	public uint padding[2];
};

[[vk::binding(0, 0)]] public StructuredBuffer<CaptureView> capture_views;
[[vk::binding(1, 0)]] public StructuredBuffer<InstanceData> instances;
[[vk::binding(2, 0)]] public StructuredBuffer<MaterialData> materials;

[[vk::binding(0, 1)]] public Texture2D<float4> albedo_texture;
[[vk::binding(1, 1)]] public Texture2D<float4> normal_texture;
[[vk::binding(2, 1)]] public Texture2D<float4> roughness_texture;
[[vk::binding(3, 1)]] public Texture2D<float4> metallic_texture;
[[vk::binding(4, 1)]] public Texture2D<float4> ao_texture;
[[vk::binding(5, 1)]] public Texture2D<float4> emissive_texture;
[[vk::binding(6, 1)]] public SamplerState material_sampler;

public struct CaptureVertexInput
{
	[[vk::location(0)]] public float4 position : POSITION0;
	[[vk::location(1)]] public float4 axis_tangent : NORMAL0;
	[[vk::location(3)]] public float4 color : COLOR0;
	[[vk::location(4)]] public float2 uv : TEXCOORD0;
	[[vk::location(5)]] public float2 uv2 : TEXCOORD1;
};

public struct CaptureVertexOutput
{
	public precise float4 position : SV_Position;
	[[vk::location(0)]] public float3 normal : NORMAL0;
	[[vk::location(1)]] public float3 tangent : TANGENT0;
	[[vk::location(2)]] public float3 binormal : BINORMAL0;
	[[vk::location(3)]] public float4 raw_color : COLOR0;
	[[vk::location(4)]] public float2 uv : TEXCOORD0;
	[[vk::location(5)]] public nointerpolation uint material_id : TEXCOORD1;
	[[vk::location(6)]] public nointerpolation uint view_id : TEXCOORD2;
	[[vk::location(7)]] public float3 world_pos : TEXCOORD3;
	[[vk::location(8)]] public float2 uv2 : TEXCOORD4;
	[[vk::location(9)]] public float2 raw_uv : TEXCOORD5;
	[[vk::location(10)]] public float scissor_alpha : TEXCOORD6;
};

public CaptureVertexOutput transform_capture_vertex(CaptureVertexInput input, uint draw_id, uint view_id, bool scissor = false)
{
	InstanceData instance = instances[draw_id];
	MaterialData material = materials[instance.material_id];
	float3 local = unpack_position(input.position, instance);
	float3 normal, tangent, binormal;
	unpack_tbn(input.axis_tangent, input.position.w, instance.flags, normal, tangent, binormal);

	CaptureVertexOutput output;
	output.world_pos = mul_3x4(instance.model, float4(local, 1.0));
	output.position = mul_4x4(capture_views[view_id].view_projection, float4(output.world_pos, 1.0));
	output.normal = normalize(mul_normal_3x3(instance.normal, normal));
	output.tangent = mul_normal_3x3(instance.model, tangent);
	output.binormal = mul_normal_3x3(instance.model, binormal);
	output.raw_color = linear_vertex_color(material, (instance.flags & INSTANCE_HAS_COLOR) != 0 ? input.color : float4(1.0));
	output.scissor_alpha = scissor ? scissor_vertex_alpha(input.color.a, instance, material) : 1.0;
	float2 uv0_raw = unpack_uv(input.uv, instance);
	float2 uv1_raw = (instance.flags & INSTANCE_HAS_UV2) != 0 ? unpack_uv2(input.uv2, instance) : uv0_raw;
	output.raw_uv = uv0_raw;
	output.uv = uv0_raw * material.uv_transform.xy + material.uv_transform.zw;
	output.uv2 = uv1_raw;
	output.material_id = instance.material_id;
	output.view_id = view_id;
	return output;
}

struct CaptureSurfaceMaps : ISurfaceMaps
{
	float2 uv;

	float4 sample_texture(SurfaceTexture slot)
	{
		switch (slot)
		{
		case SurfaceTexture::Albedo: return albedo_texture.Sample(material_sampler, uv);
		case SurfaceTexture::Normal: return normal_texture.Sample(material_sampler, uv);
		case SurfaceTexture::Roughness: return roughness_texture.Sample(material_sampler, uv);
		case SurfaceTexture::Metallic: return metallic_texture.Sample(material_sampler, uv);
		case SurfaceTexture::Occlusion: return ao_texture.Sample(material_sampler, uv);
		default: return emissive_texture.Sample(material_sampler, uv);
		}
	}
};

public SurfaceData sample_capture_surface(CaptureVertexOutput input, bool is_front_face, bool scissor = false)
{
	MaterialData material = materials[input.material_id];
	CaptureSurfaceMaps maps = { input.uv };
	float4 albedo = (material.flags & HAS_ALBEDO_TEXTURE) != 0 ? maps.sample_texture(SurfaceTexture::Albedo) : float4(1.0);
	float4 base = evaluate_base(material, albedo, input.raw_color);
	if (scissor)
	{
		base.a = input.scissor_alpha * albedo.a;
		if (base.a < material.alpha_scissor_threshold)
			discard;
	}
	return evaluate_surface(material, maps, base, normalize(input.normal), input.tangent, input.binormal, is_front_face);
}
