// @domain(forward)
// @queue(opaque)
// @prepass(enabled=false)
// @forward(depth_test=less_equal, depth_write=true, blend=opaque, cull=back)
// @cast_shadow(false)
import yutrel_forward;

public struct MaterialParams
{
	public float3 outline_color = float3(0.1, 0.9, 0.2);
	public float extrude_scale = 1.6;
	public float z_offset = 0.05;
};

public VertexTransformOutput evaluate_vertex(VertexTransformInput input, MaterialParams p)
{
	VertexTransformOutput o = default_vertex_transform(input);
	float3 pos_os = input.position_os;
	pos_os.xy *= p.extrude_scale;
	pos_os.z -= p.z_offset;
	o.world_pos = mul_3x4(input.instance.model, float4(pos_os, 1.0));
	o.prev_world_pos = mul_3x4(input.instance.prev_model, float4(pos_os, 1.0));
	return o;
}

public float4 evaluate_forward(ForwardInput input, MaterialParams p)
{
	return float4(p.outline_color, 1.0);
}
