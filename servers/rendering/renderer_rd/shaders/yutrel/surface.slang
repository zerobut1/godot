import common;
__exported import surface_geometry;

[[vk::binding(0, 0)]] public ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] public StructuredBuffer<InstanceData> instances;
[[vk::binding(2, 0)]] public StructuredBuffer<RasterMaterialData> materials;

public uint material_blend_mode(uint id) { return materials[id].blend_mode; }
