import common;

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
[[vk::binding(2, 0)]] public StructuredBuffer<RasterMaterialData> materials;
