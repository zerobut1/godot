__exported import common;
__exported import fog_common;
__exported import gbuffer;
__exported import local_lights;
__exported import surface_geometry;
__exported import yutrel_material;
__exported import ibl_common;

public static const uint FORWARD_INDIRECT_LUMEN_DIFFUSE = 1u << 0;
public static const uint FORWARD_INDIRECT_LUMEN_SPECULAR = 1u << 1;
public static const uint FORWARD_INDIRECT_LUMEN_SRAO = 1u << 2;
public static const uint FORWARD_INDIRECT_RT_REFLECTION = 1u << 3;
public static const uint FORWARD_INDIRECT_RTAO = 1u << 4;

public struct ForwardIndirectParams
{
	public uint flags;
	public float indirect_intensity;
	public float reflection_max_roughness;
	public float reflection_fade_length;
	public float rt_reflection_fade_start;
	public float rt_reflection_max_roughness;
	public uint forward_rt_reflection_rate; // 0 = full, 1 = horizontal pairs, 2 = quads.
	public float _pad1;
};

public struct ForwardDirectionalLight
{
	public float3 direction;
	public float shadow_opacity;
	public float3 radiance;
	public uint shadow_index;
};

public struct ForwardDrawData
{
	public uint draw_id;
	public uint light_count;
	public uint has_ibl;
	public float sky_intensity;
	public float sky_sin_rot;
	public float sky_cos_rot;
	public float prefilter_max_mip;
	public uint has_primary_shadow;
};

[[vk::binding(0, 0)]] public ConstantBuffer<FrameData> yutrel_frame;
[[vk::binding(1, 0)]] public StructuredBuffer<InstanceData> yutrel_instances;
[[vk::binding(2, 0)]] public StructuredBuffer<RasterMaterialData> yutrel_materials;
[[vk::binding(3, 0)]] public StructuredBuffer<ForwardDirectionalLight> yutrel_directional_lights;
[[vk::binding(4, 0)]] public Texture2D<float> yutrel_primary_shadow_mask;
[[vk::binding(5, 0)]] public Texture2D<float> yutrel_scene_depth_copy;
[[vk::binding(6, 0)]] public Texture2D<float4> yutrel_prepass_aux;
[[vk::binding(7, 0)]] public Texture2D<float2> yutrel_dfg_lut;
[[vk::binding(8, 0)]] public SamplerState yutrel_linear_clamp;
[[vk::binding(9, 0)]] public TextureCube<float4> yutrel_prefilter_cubemap;
[[vk::binding(10, 0)]] public SamplerState yutrel_cube_sampler;
[[vk::binding(11, 0)]] public StructuredBuffer<float4> yutrel_sh;
[[vk::binding(12, 0)]] public SamplerState yutrel_linear_repeat;
[[vk::binding(13, 0)]] public SamplerState yutrel_point_clamp;
[[vk::binding(14, 0)]] public Texture2D<float4> yutrel_scene_color_copy;
[[vk::binding(15, 0)]] public Texture2D<float4> yutrel_gbuffer_a;
[[vk::binding(16, 0)]] public Texture2D<float4> yutrel_gbuffer_b;
[[vk::binding(17, 0)]] public Texture2D<float4> yutrel_gbuffer_c;
[[vk::binding(18, 0)]] public StructuredBuffer<GpuVertexPosition> yutrel_mega_positions;
[[vk::binding(19, 0)]] public StructuredBuffer<GpuVertexAttributes> yutrel_mega_attributes;
[[vk::binding(20, 0)]] public StructuredBuffer<int> yutrel_prev_vertex_deltas;
[[vk::binding(21, 0)]] public ConstantBuffer<ForwardIndirectParams> yutrel_indirect_params;
[[vk::binding(22, 0)]] public Texture2D<float4> yutrel_indirect_diffuse;
[[vk::binding(23, 0)]] public Texture2D<float4> yutrel_indirect_rough_specular;
[[vk::binding(24, 0)]] public Texture2D<float4> yutrel_indirect_specular;
[[vk::binding(25, 0)]] public Texture2D<uint> yutrel_indirect_bent_normal;
[[vk::binding(26, 0)]] public Texture2D<float> yutrel_indirect_ao;
[[vk::binding(27, 0)]] public ConstantBuffer<FogUniforms> yutrel_fog;
[[vk::binding(28, 0)]] public Texture3D<float4> yutrel_fog_inscatter_3d;
[[vk::binding(29, 0)]] public Texture3D<float4> yutrel_fog_transmittance_3d;
[[vk::binding(30, 0)]] public Texture3D<float4> yutrel_fog_ap_volume;
[[vk::binding(31, 0)]] public Texture2D<float4> yutrel_area_light_atlas;
[[vk::binding(0, 3)]] public ParameterBlock<ClusteredLocalLights> yutrel_clustered_lights;

public struct VertexTransformInput
{
	public float3 position_os;
	public float3 prev_position_os;
	public float3 normal_os;
	public float3 tangent_os;
	public float3 binormal_os;
	public float tangent_sign;
	public float2 uv0;
	public float2 uv1;
	public float4 vertex_color;
	public float4 custom0;
	public InstanceData instance;
	public FrameData frame;
	public SamplerState sampler;
	public SamplerState linear_clamp;
	public SamplerState point_clamp;
};

public struct VertexTransformOutput
{
	public float3 world_pos;
	public float3 prev_world_pos;
	public float3 normal_ws;
	public float3 tangent_ws;
	public float3 binormal_ws;
	public float2 uv0;
	public float2 uv1;
	public float4 vertex_color;
	public float4 custom0;
	public float4 clip_pos;
	public float4 curr_clip;
	public float4 prev_clip;
	public bool use_custom_clip;
};

public VertexTransformOutput default_vertex_transform(VertexTransformInput input)
{
	VertexTransformOutput o = {};
	o.world_pos = mul_3x4(input.instance.model, float4(input.position_os, 1.0));
	o.prev_world_pos = mul_3x4(input.instance.prev_model, float4(input.prev_position_os, 1.0));
	o.normal_ws = normalize_or(mul_normal_3x3(input.instance.normal, input.normal_os), float3(0, 1, 0));
	o.tangent_ws = mul_normal_3x3(input.instance.model, input.tangent_os);
	o.binormal_ws = mul_normal_3x3(input.instance.model, input.binormal_os);
	o.uv0 = input.uv0;
	o.uv1 = input.uv1;
	o.vertex_color = input.vertex_color;
	o.custom0 = input.custom0;
	o.clip_pos = clip_position_from_local(input.position_os, input.instance, input.frame);
	o.curr_clip = mul_4x4(input.frame.unjittered_view_projection, float4(o.world_pos, 1.0));
	o.prev_clip = mul_4x4(input.frame.prev_unjittered_view_projection, float4(o.prev_world_pos, 1.0));
	o.use_custom_clip = false;
	return o;
}

public VertexTransformInput make_pulled_vertex_transform_input(uint vertex_id, uint draw_id, InstanceData instance, RasterMaterialData material, FrameData frame, bool use_prev_delta)
{
	GpuVertexPosition gp = yutrel_mega_positions[vertex_id];
	GpuVertexAttributes ga = yutrel_mega_attributes[vertex_id];
	float3 prev_pos = gp.position;
	if (use_prev_delta && frame.history_valid != 0u)
	{
		int prev_delta = yutrel_prev_vertex_deltas[draw_id];
		prev_pos = yutrel_mega_positions[uint(int(vertex_id) + prev_delta)].position;
	}

	VertexTransformInput o;
	o.position_os = gp.position;
	o.prev_position_os = prev_pos;
	o.normal_os = ga.normal;
	o.tangent_os = ga.tangent;
	o.tangent_sign = gp.tangent_sign != 0.0 ? gp.tangent_sign : 1.0;
	o.binormal_os = (ga.flags & INSTANCE_HAS_TANGENT) != 0u ? cross(ga.normal, ga.tangent) * o.tangent_sign : float3(0.0);
	o.uv0 = ga.uv0;
	o.uv1 = (ga.flags & INSTANCE_HAS_UV2) != 0u ? ga.uv1 : ga.uv0;
	o.vertex_color = (ga.flags & INSTANCE_HAS_COLOR) != 0u ? unpack_rgba8_unorm(ga.color_rgba) : float4(1.0);
	o.custom0 = ga.custom0;
	o.instance = instance;
	o.frame = frame;
	o.sampler = yutrel_linear_repeat;
	o.linear_clamp = yutrel_linear_clamp;
	o.point_clamp = yutrel_point_clamp;
	return o;
}

public VertexOutput pack_vertex_transform_output(VertexTransformOutput v, InstanceData instance, FrameData frame)
{
	VertexOutput o = {};
	o.world_pos = v.world_pos;
	o.normal = v.normal_ws;
	o.tangent = v.tangent_ws;
	o.binormal = v.binormal_ws;
	o.raw_color = v.vertex_color;
	o.raw_uv = v.uv0;
	o.uv2 = v.uv1;
	o.material_id = instance.material_id;
	o.instance_flags = instance.flags;
	o.instance_color = instance.instance_color;
	o.instance_custom = instance.instance_custom;
	o.custom0 = v.custom0;
	if (v.use_custom_clip)
	{
		o.position = v.clip_pos;
		o.curr_clip = v.curr_clip;
		o.prev_clip = v.prev_clip;
	}
	else
	{
		o.position = mul_4x4(frame.view_projection, float4(v.world_pos, 1.0));
		o.curr_clip = mul_4x4(frame.unjittered_view_projection, float4(v.world_pos, 1.0));
		o.prev_clip = mul_4x4(frame.prev_unjittered_view_projection, float4(v.prev_world_pos, 1.0));
	}
	return o;
}

public struct ForwardPrepassOutput
{
	public float3 normal_ws;
	public float4 aux;
	public float alpha;
	public bool discard_pixel;
	public float3 base_color;
	public float roughness;
	public float metallic;
	public float specular;
	public float material_ao;
	public bool receive_indirect;
	public float shadow_wrap;
	public float subject_grading;
	public float custom_depth;
};

public ForwardPrepassOutput default_forward_prepass(SurfaceInput input)
{
	ForwardPrepassOutput o = {};
	o.normal_ws = input.normal_ws;
	o.aux = float4(0.0);
	o.alpha = 1.0;
	o.discard_pixel = false;
	o.base_color = float3(0.0);
	o.roughness = 0.5;
	o.metallic = 0.0;
	o.specular = 0.5;
	o.material_ao = 1.0;
	o.receive_indirect = true;
	o.shadow_wrap = 0.0;
	o.subject_grading = 0.0;
	o.custom_depth = -1.0;
	return o;
}

public struct ForwardOutput
{
	public float4 color;
	public float custom_depth = -1.0;
	public bool discard_pixel = false;
};

public ForwardOutput make_forward_output(float4 color)
{
	ForwardOutput o;
	o.color = color;
	o.custom_depth = -1.0;
	o.discard_pixel = false;
	return o;
}

public interface IForwardOutput
{
	public ForwardOutput to_forward_output();
}

public extension float4 : IForwardOutput
{
	public ForwardOutput to_forward_output()
	{
		return make_forward_output(this);
	}
}

public extension ForwardOutput : IForwardOutput
{
	public ForwardOutput to_forward_output() { return this; }
}

public ForwardOutput resolve_forward<T : IForwardOutput>(T output)
{
	return output.to_forward_output();
}

public struct ForwardInput
{
	public float3 world_pos;
	public float3 view_dir_ws;
	public float3 normal_ws;
	public float3 tangent_ws;
	public float3 binormal_ws;
	public float2 uv0;
	public float2 uv1;
	public float4 vertex_color;
	public float4 custom0;
	public float4 frag_coord;
	public float4 curr_clip;
	public float4 prev_clip;
	public uint frame_index;
	public uint blend_mode;
	public bool is_front_face;
	public bool has_temporal_aa;
	public InstanceData instance;
	public FrameData frame;
	public ForwardDirectionalLight main_light;
	public uint light_count;
	public float main_light_shadow;
	public bool has_ibl;
	public float sky_intensity;
	public float sky_sin_rot;
	public float sky_cos_rot;
	public float prefilter_max_mip;
	public SamplerState sampler;
	public SamplerState linear_clamp;
	public SamplerState point_clamp;
};

public float yutrel_load_scene_depth(int2 pixel)
{
	uint w, h;
	yutrel_scene_depth_copy.GetDimensions(w, h);
	int2 clamped = clamp(pixel, int2(0, 0), int2(int(w) - 1, int(h) - 1));
	return yutrel_scene_depth_copy.Load(int3(clamped, 0));
}

public float2 yutrel_pixel_to_scene_uv(float2 pixel_xy)
{
	uint w, h;
	yutrel_scene_color_copy.GetDimensions(w, h);
	return pixel_xy / max(float2(w, h), float2(1.0, 1.0));
}

public float3 yutrel_load_scene_color(int2 pixel)
{
	uint w, h;
	yutrel_scene_color_copy.GetDimensions(w, h);
	int2 clamped = clamp(pixel, int2(0, 0), int2(int(w) - 1, int(h) - 1));
	return yutrel_scene_color_copy.Load(int3(clamped, 0)).rgb;
}

public float3 yutrel_sample_scene_color(float2 uv)
{
	return yutrel_scene_color_copy.SampleLevel(yutrel_linear_clamp, uv, 0.0).rgb;
}

public float yutrel_sample_scene_depth(float2 uv)
{
	return yutrel_scene_depth_copy.SampleLevel(yutrel_point_clamp, uv, 0.0);
}

public float3 yutrel_reconstruct_scene_world_pos(float2 pixel_xy, float depth)
{
	return reconstruct_world_position(pixel_xy, depth, yutrel_frame);
}

public float yutrel_soft_particle_fade(ForwardInput input, float fade_distance)
{
	if (fade_distance <= 0.0)
	{
		return 1.0;
	}
	float scene_d = yutrel_load_scene_depth(int2(input.frag_coord.xy));
	if (scene_d <= 0.0)
	{
		return 1.0;
	}
	float3 scene_ws = yutrel_reconstruct_scene_world_pos(input.frag_coord.xy, scene_d);
	float depth_diff = dot(input.world_pos - scene_ws, yutrel_frame.camera_forward.xyz);
	return saturate(depth_diff / fade_distance);
}

public float4 yutrel_load_prepass_aux(int2 pixel)
{
	uint w, h;
	yutrel_prepass_aux.GetDimensions(w, h);
	int2 clamped = clamp(pixel, int2(0, 0), int2(int(w) - 1, int(h) - 1));
	return yutrel_prepass_aux.Load(int3(clamped, 0));
}

public float4 yutrel_sample_prepass_aux(float2 uv)
{
	return yutrel_prepass_aux.SampleLevel(yutrel_linear_clamp, uv, 0.0);
}

public float4 yutrel_load_gbuffer_a(int2 pixel)
{
	uint w, h;
	yutrel_gbuffer_a.GetDimensions(w, h);
	int2 clamped = clamp(pixel, int2(0, 0), int2(int(w) - 1, int(h) - 1));
	return yutrel_gbuffer_a.Load(int3(clamped, 0));
}

public float4 yutrel_load_gbuffer_b(int2 pixel)
{
	uint w, h;
	yutrel_gbuffer_b.GetDimensions(w, h);
	int2 clamped = clamp(pixel, int2(0, 0), int2(int(w) - 1, int(h) - 1));
	return yutrel_gbuffer_b.Load(int3(clamped, 0));
}

public float4 yutrel_load_gbuffer_c(int2 pixel)
{
	uint w, h;
	yutrel_gbuffer_c.GetDimensions(w, h);
	int2 clamped = clamp(pixel, int2(0, 0), int2(int(w) - 1, int(h) - 1));
	return yutrel_gbuffer_c.Load(int3(clamped, 0));
}

public SurfaceData yutrel_load_gbuffer_surface(int2 pixel)
{
	uint w, h;
	yutrel_gbuffer_a.GetDimensions(w, h);
	int2 clamped = clamp(pixel, int2(0, 0), int2(int(w) - 1, int(h) - 1));
	int3 tc = int3(clamped, 0);
	return decode_gbuffer(
			yutrel_gbuffer_a.Load(tc),
			yutrel_gbuffer_b.Load(tc),
			yutrel_gbuffer_c.Load(tc),
			yutrel_prepass_aux.Load(tc));
}

public float3 yutrel_sample_gbuffer_albedo(float2 uv)
{
	return yutrel_gbuffer_a.SampleLevel(yutrel_linear_clamp, uv, 0.0).rgb;
}

public float3 yutrel_sample_gbuffer_normal(float2 uv)
{
	float3 enc = yutrel_gbuffer_b.SampleLevel(yutrel_point_clamp, uv, 0.0).rgb;
	return normalize_or(enc * 2.0 - 1.0, float3(0.0, 0.0, 1.0));
}

public float yutrel_load_shadow_mask(int2 pixel)
{
	uint w, h;
	yutrel_primary_shadow_mask.GetDimensions(w, h);
	int2 clamped = clamp(pixel, int2(0, 0), int2(int(w) - 1, int(h) - 1));
	return yutrel_primary_shadow_mask.Load(int3(clamped, 0));
}

public ForwardDirectionalLight yutrel_directional_light(uint index)
{
	return yutrel_directional_lights[index];
}

public float3 yutrel_sample_ibl_prefilter(float3 dir_ws, float mip, float sky_sin_rot, float sky_cos_rot, float sky_intensity)
{
	return yutrel_prefilter_cubemap.SampleLevel(yutrel_cube_sampler, inverse_sky_rotation(dir_ws, sky_sin_rot, sky_cos_rot), mip).rgb * sky_intensity;
}

public float3 yutrel_evaluate_ambient_sh(float3 normal_ws, float sky_sin_rot, float sky_cos_rot, float sky_intensity)
{
	return evaluate_sh3(yutrel_sh, inverse_sky_rotation(normal_ws, sky_sin_rot, sky_cos_rot)) * sky_intensity;
}

public struct ForwardLocalLightRange
{
	public uint offset;
	public uint count;
	public bool has_shadowed;
};

public uint yutrel_local_light_count()
{
	return yutrel_clustered_lights.params.light_count;
}

public ForwardLocalLightRange yutrel_local_light_range(float3 world_pos, float2 frag_coord_xy)
{
	uint2 list = yutrel_clustered_lights.cluster_list(frag_coord_xy, world_pos);
	ForwardLocalLightRange r;
	r.offset = list.x;
	r.count = cluster_light_count(list);
	r.has_shadowed = cluster_has_shadowed_light(list);
	return r;
}

public LocalLightData yutrel_local_light(ForwardLocalLightRange range, uint index)
{
	uint light_idx = yutrel_clustered_lights.indices[range.offset + index];
	return yutrel_clustered_lights.lights[light_idx];
}

// Incident RGB irradiance including the surface cosine. A Lambert material
// multiplies this by albedo / PI and, optionally, yutrel_rt_local_light_visibility.
public float3 yutrel_local_light_irradiance(LocalLightData light, float3 world_pos, float3 normal_ws,
		out float3 L, out float dist)
{
	if ((light.flags & IS_RECT) == 0u)
	{
		float atten = evaluate_punctual_light_attenuation(light, world_pos, L, dist);
		return light.radiance * (atten * saturate(dot(normal_ws, L)));
	}
	L = 0;
	dist = 0;
	FRect rect = build_rect(light, world_pos);
	float atten = rect_distance_attenuation(light, rect);
	if (atten <= 0.0)
		return 0.0;
	float base, NoL;
	L = rect_irradiance_lambert(normal_ws, rect, base, NoL);
	dist = dot(rect.Axis[2], rect.Origin) / max(dot(rect.Axis[2], L), 1e-6);
	float3 source = sample_source_texture(yutrel_area_light_atlas, yutrel_linear_clamp, L, rect, get_rect_texture(light));
	return light.radiance * source * (atten * base * NoL);
}

int3 forward_clamped_local_px(float2 frag_coord_xy, uint width, uint height)
{
	int2 local_px = int2(frag_coord_xy) - int2(yutrel_frame.viewport_origin);
	return int3(clamp(local_px, int2(0, 0), int2(max(int(width) - 1, 0), max(int(height) - 1, 0))), 0);
}

bool forward_gbuffer_is_lit(float2 frag_coord_xy)
{
	uint w, h;
	yutrel_gbuffer_c.GetDimensions(w, h);
	int2 px = clamp(int2(frag_coord_xy), int2(0, 0), int2(max(int(w) - 1, 0), max(int(h) - 1, 0)));
	return is_lit_shading_model(decode_shading_model_id(yutrel_gbuffer_c.Load(int3(px, 0)).a));
}

float3 forward_unpack_bent_normal(uint packed)
{
	float3 e = float3(float(packed >> 21) / 2047.0, float((packed >> 10) & 2047u) / 2047.0, float(packed & 1023u) / 1023.0);
	return e * 2.0 - 1.0;
}

public bool yutrel_has_indirect_diffuse()
{
	return (yutrel_indirect_params.flags & FORWARD_INDIRECT_LUMEN_DIFFUSE) != 0u;
}

public bool yutrel_has_indirect_specular()
{
	return (yutrel_indirect_params.flags & (FORWARD_INDIRECT_LUMEN_DIFFUSE | FORWARD_INDIRECT_LUMEN_SPECULAR | FORWARD_INDIRECT_RT_REFLECTION)) != 0u;
}

public bool yutrel_has_ambient_occlusion()
{
	return (yutrel_indirect_params.flags & (FORWARD_INDIRECT_LUMEN_SRAO | FORWARD_INDIRECT_RTAO)) != 0u;
}

public float3 yutrel_ao_multi_bounce(float3 albedo, float ao)
{
	float3 clamped = min(max(albedo, 0.0), 0.9);
	float3 a = 2.0404 * clamped - 0.3324;
	float3 b = -4.7951 * clamped + 0.6417;
	float3 c = 2.7552 * clamped + 0.6903;
	return max(ao, ((ao * a + b) * ao + c) * ao);
}

public float yutrel_specular_occlusion(float3 normal_ws, float3 view_dir_ws, float perceptual_roughness, float ao, float3 bent_normal_ws)
{
	float reflection_angle = max(perceptual_roughness, 0.1) * 3.14159265359;
	float unoccluded_angle = saturate(ao) * 3.14159265359;
	float3 bn_dir = normalize_or(bent_normal_ws, normal_ws);
	float angle_between = acos(clamp(dot(bn_dir, reflect(-view_dir_ws, normal_ws)), -1.0, 1.0));
	float diff = abs(reflection_angle - unoccluded_angle);
	float intersect = smoothstep(0.0, 1.0, 1.0 - saturate((angle_between - diff) / max(reflection_angle + unoccluded_angle - diff, 1e-5)));
	return intersect * saturate((unoccluded_angle - 0.1) / 0.2);
}

public float yutrel_load_ambient_occlusion(float2 frag_coord_xy, float3 fallback_normal_ws, out float3 out_bent_normal_ws)
{
	out_bent_normal_ws = fallback_normal_ws;
	if ((yutrel_indirect_params.flags & FORWARD_INDIRECT_LUMEN_SRAO) != 0u && forward_gbuffer_is_lit(frag_coord_xy))
	{
		uint w, h;
		yutrel_indirect_bent_normal.GetDimensions(w, h);
		float3 bent = forward_unpack_bent_normal(yutrel_indirect_bent_normal.Load(forward_clamped_local_px(frag_coord_xy, w, h)));
		float ao = saturate(length(bent));
		out_bent_normal_ws = ao > 1e-4 ? bent / ao : fallback_normal_ws;
		return ao;
	}
	if ((yutrel_indirect_params.flags & FORWARD_INDIRECT_RTAO) != 0u)
	{
		uint w, h;
		yutrel_indirect_ao.GetDimensions(w, h);
		return saturate(yutrel_indirect_ao.Load(forward_clamped_local_px(frag_coord_xy, w, h)));
	}
	return 1.0;
}

public float yutrel_load_ambient_occlusion(float2 frag_coord_xy)
{
	float3 unused_bent;
	return yutrel_load_ambient_occlusion(frag_coord_xy, float3(0.0, 1.0, 0.0), unused_bent);
}

public float3 yutrel_sample_indirect_diffuse(ForwardInput input, float3 normal_ws)
{
	if ((yutrel_indirect_params.flags & FORWARD_INDIRECT_LUMEN_DIFFUSE) != 0u && forward_gbuffer_is_lit(input.frag_coord.xy))
	{
		uint w, h;
		yutrel_indirect_diffuse.GetDimensions(w, h);
		float3 pre_exposed = yutrel_indirect_diffuse.Load(forward_clamped_local_px(input.frag_coord.xy, w, h)).rgb;
		float scale = yutrel_indirect_params.indirect_intensity * rcp(max(yutrel_frame.exposure, 1e-4));
		return max(sanitize_finite(pre_exposed * scale), 0.0);
	}
	if (input.has_ibl && input.sky_intensity > 0.0)
	{
		return yutrel_evaluate_ambient_sh(normal_ws, input.sky_sin_rot, input.sky_cos_rot, input.sky_intensity);
	}
	return float3(0.0);
}

public float3 yutrel_sample_indirect_specular(ForwardInput input, float3 normal_ws, float perceptual_roughness)
{
	float pr = saturate(perceptual_roughness);
	if ((yutrel_indirect_params.flags & FORWARD_INDIRECT_LUMEN_DIFFUSE) != 0u && forward_gbuffer_is_lit(input.frag_coord.xy))
	{
		uint gw, gh;
		yutrel_gbuffer_c.GetDimensions(gw, gh);
		int2 gpx = clamp(int2(input.frag_coord.xy), int2(0, 0), int2(max(int(gw) - 1, 0), max(int(gh) - 1, 0)));
		float prepass_roughness = yutrel_gbuffer_c.Load(int3(gpx, 0)).r;
		float fade_denom = max(yutrel_indirect_params.reflection_fade_length, 1e-4);
		float prepass_alpha = saturate((yutrel_indirect_params.reflection_max_roughness - prepass_roughness) / fade_denom);
		float fade_alpha = ((yutrel_indirect_params.flags & FORWARD_INDIRECT_LUMEN_SPECULAR) != 0u && prepass_alpha > 0.0)
				? saturate((yutrel_indirect_params.reflection_max_roughness - pr) / fade_denom)
				: 0.0;
		float3 spec_pre_exposed = float3(0.0);
		if (fade_alpha < 1.0)
		{
			uint rw, rh;
			yutrel_indirect_rough_specular.GetDimensions(rw, rh);
			spec_pre_exposed = yutrel_indirect_rough_specular.Load(forward_clamped_local_px(input.frag_coord.xy, rw, rh)).rgb * (1.0 - fade_alpha);
		}
		if (fade_alpha > 0.0)
		{
			uint sw, sh;
			yutrel_indirect_specular.GetDimensions(sw, sh);
			spec_pre_exposed += yutrel_indirect_specular.Load(forward_clamped_local_px(input.frag_coord.xy, sw, sh)).rgb * fade_alpha;
		}
		float scale = yutrel_indirect_params.indirect_intensity * rcp(max(yutrel_frame.exposure, 1e-4));
		return max(sanitize_finite(spec_pre_exposed * scale), 0.0);
	}
	float3 fallback = float3(0.0);
	if (input.has_ibl && input.sky_intensity > 0.0)
	{
		fallback = sample_prefiltered_specular(yutrel_prefilter_cubemap, yutrel_cube_sampler,
				normal_ws, input.view_dir_ws, pr,
				input.sky_sin_rot, input.sky_cos_rot, input.prefilter_max_mip) * input.sky_intensity;
	}
	if ((yutrel_indirect_params.flags & FORWARD_INDIRECT_RT_REFLECTION) != 0u && forward_gbuffer_is_lit(input.frag_coord.xy))
	{
		uint sw, sh;
		yutrel_indirect_specular.GetDimensions(sw, sh);
		float4 rt_sample = yutrel_indirect_specular.Load(forward_clamped_local_px(input.frag_coord.xy, sw, sh));
		float rt_valid = rt_sample.a > 0.0 ? 1.0 : 0.0;
		float rt_blend = rt_valid * (1.0 - smoothstep(yutrel_indirect_params.rt_reflection_fade_start,
				yutrel_indirect_params.rt_reflection_max_roughness, pr));
		return max(sanitize_finite(lerp(fallback, rt_sample.rgb, rt_blend)), 0.0);
	}
	return max(sanitize_finite(fallback), 0.0);
}

public FogResult yutrel_evaluate_fog(float3 world_pos, float2 frag_coord_xy)
{
	float2 vp_uv = (frag_coord_xy - yutrel_frame.viewport_origin) * yutrel_frame.inv_viewport_size;
	return evaluate_fog_at_world_pos(world_pos, vp_uv, false, -yutrel_frame.camera_forward.xyz, yutrel_frame, yutrel_fog,
			yutrel_fog_inscatter_3d, yutrel_fog_transmittance_3d, yutrel_fog_ap_volume, yutrel_linear_clamp);
}

public float3 yutrel_apply_fog(float3 color, float3 world_pos, float2 frag_coord_xy)
{
	if ((yutrel_fog.grid_size_flags.w & FOG_FLAG_ENABLED) == 0u)
	{
		return color;
	}
	FogResult r = yutrel_evaluate_fog(world_pos, frag_coord_xy);
	return color * r.transmittance + r.inscatter;
}
