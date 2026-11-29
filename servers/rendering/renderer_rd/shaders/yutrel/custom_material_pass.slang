// Included by a virtual module with the selected pass defines and a user material import.
import yutrel_material;
import surface_geometry;

#if defined(YUTREL_CAPTURE)
import capture_surface;
#elif defined(YUTREL_SHADOW)
[[vk::binding(1, 0)]] StructuredBuffer<InstanceData> instances;
[[vk::binding(2, 0)]] StructuredBuffer<MaterialData> materials;
#else
import surface;
#endif

#if defined(YUTREL_TRANSPARENT)
import transparent_lighting;
import transparent_csm;
#if defined(YUTREL_LUMEN)
import lumen_transparent_lighting;
#else
import transparent_standard_indirect;
#endif
#if defined(YUTREL_RT)
import local_lights;
#include "transparent_rt_shadows.slang"
#endif
[[vk::binding(31, 0)]] SamplerState yutrel_material_sampler;
#else
import gbuffer;
[[vk::binding(3, 0)]] SamplerState yutrel_material_sampler;
[[vk::constant_id(0)]] const bool scissor = false;
struct CustomDraw
{
#if defined(YUTREL_SHADOW)
	float4 vp[4];
#endif
	uint draw_id;
#if defined(YUTREL_CAPTURE)
	uint view_id;
#elif defined(YUTREL_SHADOW)
	uint frame_index;
#endif
};
[[vk::push_constant]] ConstantBuffer<CustomDraw> draw;
#endif

[[vk::binding(0, 1)]] ParameterBlock<MaterialParams> g_material;

[shader("vertex")]
VertexOutput vertex_main(VertexInput input)
{
#if defined(YUTREL_CAPTURE) || defined(YUTREL_SHADOW)
	InstanceData instance = instances[draw.draw_id];
	VertexOutput v = transform_geometry(input, instance, materials[instance.material_id], unpack_position(input.position, instance), false);
#if defined(YUTREL_CAPTURE)
	v.position = mul_4x4(capture_views[draw.view_id].view_projection, float4(v.world_pos, 1));
#else
	v.position = mul_4x4(draw.vp, float4(v.world_pos, 1));
	v.position.z = min(v.position.z, v.position.w);
#endif
	return v;
#else
	return transform_vertex(input, draw.draw_id);
#endif
}

#if defined(YUTREL_CAPTURE)
#if defined(YUTREL_CARD)
#include "lumen_card_encoding.slang"
#else
struct CaptureTargets
{
	float4 albedo_roughness : SV_Target0;
	float4 normal_metallic : SV_Target1;
	float4 emissive_opacity : SV_Target2;
};
#endif
#define FragmentOutput CaptureTargets
#elif defined(YUTREL_DEPTH) || defined(YUTREL_SHADOW)
#define FragmentOutput void
#elif defined(YUTREL_TRANSPARENT)
#define FragmentOutput TransparentTargets
#else
#define FragmentOutput GBufferTargets
#endif

[shader("fragment")]
FragmentOutput fragment_main(VertexOutput v, bool front : SV_IsFrontFace)
{
	MaterialData material = materials[v.material_id];
	SurfaceInput input;
	input.subsurface_profile_id = (material.flags & SUBSURFACE_PROFILE_MASK) >> SUBSURFACE_PROFILE_SHIFT;
	input.world_pos = v.world_pos;
#if defined(YUTREL_CAPTURE)
	CaptureView view = capture_views[draw.view_id];
	input.view_dir_ws = normalize_or(view.view_projection[2].xyz, float3(0, 0, 1));
	input.frame_index = view.frame_index;
#elif defined(YUTREL_SHADOW)
	input.view_dir_ws = normalize_or(draw.vp[2].xyz, float3(0, 0, 1));
	input.frame_index = draw.frame_index;
#else
	input.view_dir_ws = normalize_or(frame.camera_forward.w != 0 ? frame.camera_forward.xyz : frame.camera_position.xyz - v.world_pos, float3(0, 0, 1));
	input.frame_index = frame.frame_index;
#endif
	float3 n = normalize_or(v.normal, float3(0, 0, 1));
	float3 t = normalize_or(v.tangent - n * dot(n, v.tangent), float3(0));
	input.normal_ws = !front && (material.flags & (DOUBLE_SIDED | CULL_FRONT)) != 0 ? -n : n;
	input.tangent_ws = t;
	input.binormal_ws = cross(n, t) * (dot(cross(n, t), v.binormal) < 0 ? -1 : 1);
	input.uv0 = v.raw_uv;
	input.uv1 = v.uv2;
	input.vertex_color = v.raw_color;
	input.screen_pos = v.position.xy;
	input.is_front_face = front;
	input.sampler = yutrel_material_sampler;
#if defined(YUTREL_TRANSPARENT)
#if defined(YUTREL_RT)
	RayTracedShadows shadows = make_transparent_rt_shadows(v, v.world_pos);
#else
	CascadeShadows shadows = { dot(frame.camera_position.xyz - v.world_pos, frame.camera_forward.xyz), floor(v.position.xy) };
#endif
#endif
	SurfaceData s = resolve_surface(evaluate_material(input, g_material));
#if defined(YUTREL_TRANSPARENT)
	if (s.alpha <= 0) discard;
#if defined(YUTREL_LUMEN)
	return shade_transparent_surface(v, s, v.world_pos, shadows, LumenTransparentIndirect());
#else
	return shade_transparent_surface(v, s, v.world_pos, shadows, StandardTransparentIndirect());
#endif
#else
#if defined(YUTREL_DEPTH) || defined(YUTREL_SHADOW)
	if (s.alpha < material.alpha_scissor_threshold) discard;
#else
	if (scissor && s.alpha < material.alpha_scissor_threshold) discard;
#if defined(YUTREL_CAPTURE)
#if defined(YUTREL_CARD)
	return encode_card(s, view);
#else
	CaptureTargets result = { float4(s.base_color, s.roughness), float4(s.normal_ws * 0.5 + 0.5, s.metallic),
		float4(clamp(sanitize_finite(s.self_illumination()), 0.0, 65504.0), s.alpha) };
	return result;
#endif
#else
	return encode_gbuffer(s, motion_vector_3d(v.curr_clip, v.prev_clip));
#endif
#endif
#endif
}
