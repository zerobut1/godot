import common;
__exported import surface_geometry;
import surface_evaluation;

[[vk::binding(0, 0)]] public ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] StructuredBuffer<InstanceData> instances;
[[vk::binding(2, 0)]] public StructuredBuffer<MaterialData> materials;

[[vk::binding(0, 1)]] Texture2D<float4> albedo_texture;
[[vk::binding(1, 1)]] Texture2D<float4> normal_texture;
[[vk::binding(2, 1)]] Texture2D<float4> roughness_texture;
[[vk::binding(3, 1)]] Texture2D<float4> metallic_texture;
[[vk::binding(4, 1)]] Texture2D<float4> ao_texture;
[[vk::binding(5, 1)]] Texture2D<float4> emissive_texture;
[[vk::binding(6, 1)]] SamplerState material_sampler;

public VertexOutput transform_vertex(VertexInput input, uint draw_id, bool scissor = false)
{
	InstanceData instance = instances[draw_id];
	float3 local = unpack_position(input.position, instance);
	VertexOutput output = transform_geometry(input, instance, materials[instance.material_id], local, scissor);
	output.position = clip_position_from_local(local, instance, frame);
	output.curr_clip = mul_4x4(frame.unjittered_view_projection, float4(output.world_pos, 1));
	output.prev_clip = mul_4x4(frame.prev_unjittered_view_projection, float4(mul_3x4(instance.prev_model, float4(local, 1.0)), 1));
	return output;
}

struct RasterSurfaceMaps : ISurfaceMaps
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

public uint material_blend_mode(uint id) { return materials[id].blend_mode; }

public SurfaceData sample_surface(VertexOutput input, bool is_front_face, bool transparent, bool scissor = false)
{
	MaterialData material = materials[input.material_id];
	RasterSurfaceMaps maps = { input.uv };
	float4 albedo = (material.flags & HAS_ALBEDO_TEXTURE) != 0 ? maps.sample_texture(SurfaceTexture::Albedo) : float4(1.0);
	float4 base = evaluate_base(material, albedo, input.raw_color);
	if (scissor)
	{
		// Use the same interpolated alpha and multiplication order as the depth prepass.
		base.a = input.scissor_alpha * albedo.a;
		if (base.a < material.alpha_scissor_threshold)
			discard;
	}
	if (transparent && (base.a <= 0.0 || ((material.flags & ALPHA_SCISSOR) != 0 && base.a < material.alpha_scissor_threshold)))
		discard;
	return evaluate_surface(material, maps, base, normalize(input.normal), input.tangent, input.binormal, is_front_face);
}
