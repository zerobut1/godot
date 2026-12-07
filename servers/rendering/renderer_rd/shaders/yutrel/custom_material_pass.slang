import surface_geometry;
import yutrel_material;
import yutrel_user_material;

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
	input.instance_color = v.instance_color;
	input.instance_custom = v.instance_custom;
	input.screen_pos = v.position.xy;
	input.is_front_face = front;
	input.is_capture = is_capture;
	input.has_temporal_aa = has_temporal_aa;
	input.sampler = material_sampler;
	return resolve_surface(evaluate_material(input, params));
}
