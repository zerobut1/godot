import surface_geometry;
import yutrel_material;
import yutrel_user_material;

public MaterialVertexInput make_material_vertex_input(GpuVertexPosition pos, GpuVertexAttributes attr, float3 prev_position_os,
		InstanceData instance, FrameData frame, SamplerState material_sampler)
{
	MaterialVertexInput vin;
	vin.position_os = pos.position;
	vin.prev_position_os = prev_position_os;
	vin.normal_os = attr.normal;
	vin.tangent_os = attr.tangent;
	vin.binormal_os = pos.tangent_sign != 0.0 ? cross(attr.normal, attr.tangent) * pos.tangent_sign : float3(0.0);
	vin.tangent_sign = pos.tangent_sign;
	vin.uv0 = attr.uv0;
	vin.uv1 = (attr.flags & INSTANCE_HAS_UV2) != 0 ? attr.uv1 : attr.uv0;
	vin.vertex_color = (attr.flags & INSTANCE_HAS_COLOR) != 0 ? unpack_rgba8_unorm(attr.color_rgba) : float4(1.0);
	vin.custom0 = attr.custom0;
	vin.instance = instance;
	vin.frame = frame;
	vin.sampler = material_sampler;
	return vin;
}

public VertexOutput pack_material_vertex_output(MaterialVertexOutput vout, InstanceData instance)
{
	VertexOutput output = {};
	output.world_pos = vout.world_pos;
	output.normal = vout.normal_ws;
	output.tangent = vout.tangent_ws;
	output.binormal = vout.binormal_ws;
	output.raw_color = vout.vertex_color;
	output.raw_uv = vout.uv0;
	output.uv2 = vout.uv1;
	output.material_id = instance.material_id;
	output.instance_flags = instance.flags;
	output.instance_color = instance.instance_color;
	output.instance_custom = instance.instance_custom;
	output.custom0 = vout.custom0;
	return output;
}

public SurfaceData evaluate_custom_surface(VertexOutput v, bool front, RasterMaterialData material, float3 view_dir_ws,
		uint frame_index, SamplerState material_sampler, MaterialParams params,
		bool is_capture = false, bool has_temporal_aa = false)
{
	SurfaceInput input;
	input.subsurface_profile_id = (material.flags & SUBSURFACE_PROFILE_MASK) >> SUBSURFACE_PROFILE_SHIFT;
	input.world_pos = v.world_pos;
	input.view_dir_ws = view_dir_ws;
	input.frame_index = frame_index;
	float3 n = normalize_or(v.normal, float3(0, 0, 1));
	float3 t = normalize_or(v.tangent - n * dot(n, v.tangent), float3(0));
	input.normal_ws = !front && (material.flags & (DOUBLE_SIDED | CULL_FRONT)) != 0 ? -n : n;
	input.tangent_ws = t;
	input.binormal_ws = cross(n, t) * (dot(cross(n, t), v.binormal) < 0 ? -1 : 1);
	input.uv0 = v.raw_uv;
	input.uv1 = v.uv2;
	input.vertex_color = v.raw_color;
	input.custom0 = v.custom0;
	input.instance_color = v.instance_color;
	input.instance_custom = v.instance_custom;
	input.screen_pos = v.position.xy;
	input.is_front_face = front;
	input.is_capture = is_capture;
	input.has_temporal_aa = has_temporal_aa;
	input.sampler = material_sampler;
	return resolve_surface(evaluate_material(input, params));
}
