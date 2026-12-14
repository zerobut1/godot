__exported import lumen_surface_cache;

public struct CardCopyRect
{
	public int2 src, dst, size;
	public uint padding, has_history;
};
[[vk::binding(0, 0)]] public StructuredBuffer<CardCopyRect> rects;
[[vk::binding(1, 0)]] public Texture2D<float4> capture_albedo;
[[vk::binding(2, 0)]] public Texture2D<float4> capture_normal;
[[vk::binding(3, 0)]] public Texture2D<float4> capture_emissive;
[[vk::binding(4, 0)]] public Texture2D<float> capture_depth;

public struct CopyParams { public float inv_atlas_size; };

public struct CopyVertex
{
	public float4 position : SV_Position;
	public nointerpolation uint rect_index : TEXCOORD0;
};

public CopyVertex copy_vertex(uint vertex_id, uint instance_id, float inv_atlas_size)
{
	static const uint corners[6] = { 0, 1, 2, 2, 1, 3 };
	uint corner = corners[vertex_id];
	CardCopyRect rect = rects[instance_id];
	float2 pixel = rect.dst + int2(corner & 1, corner >> 1) * rect.size;
	CopyVertex output;
	output.position = float4(pixel * (2.0 * inv_atlas_size) - 1.0, 0, 1);
	output.rect_index = instance_id;
	return output;
}

public struct CardMaterial
{
	public float4 albedo;
	public float2 normal;
	public float3 emissive;
	public float depth;
};

public CardMaterial read_capture(int2 src)
{
	int3 coord = int3(src, 0);
	float4 normal = capture_normal.Load(coord);
	CardMaterial result;
	result.albedo = capture_albedo.Load(coord);
	result.normal = normal.xy;
	result.emissive = capture_emissive.Load(coord).rgb;
	float depth = capture_depth.Load(coord);
	bool valid = normal.a > 0.5;
	result.depth = encode_surface_cache_depth(1.0 - depth, valid);
	return result;
}
