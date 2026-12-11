__exported import common;
__exported import fog_common;
__exported import gbuffer;
__exported import surface_geometry;
__exported import yutrel_material;
__exported import ibl_common;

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
[[vk::binding(27, 0)]] public ConstantBuffer<FogUniforms> yutrel_fog;
[[vk::binding(28, 0)]] public Texture3D<float4> yutrel_fog_inscatter_3d;
[[vk::binding(29, 0)]] public Texture3D<float4> yutrel_fog_transmittance_3d;
[[vk::binding(30, 0)]] public Texture3D<float4> yutrel_fog_ap_volume;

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
	o.clip_pos = clip_position_from_local(input.position_os, input.instance, input.frame);
	o.curr_clip = mul_4x4(input.frame.unjittered_view_projection, float4(o.world_pos, 1.0));
	o.prev_clip = mul_4x4(input.frame.prev_unjittered_view_projection, float4(o.prev_world_pos, 1.0));
	o.use_custom_clip = false;
	return o;
}

public VertexTransformInput make_vertex_transform_input(VertexInput input, InstanceData instance, RasterMaterialData material, FrameData frame)
{
	VertexTransformInput o;
	o.position_os = unpack_position(input.position, instance);
	o.prev_position_os = o.position_os;
	unpack_tbn(input.axis_tangent, input.position.w, instance.flags, o.normal_os, o.tangent_os, o.binormal_os);
	o.tangent_sign = dot(cross(o.normal_os, o.tangent_os), o.binormal_os) < 0.0 ? -1.0 : 1.0;
	float2 uv0_raw = unpack_uv(input.uv, instance);
	o.uv0 = uv0_raw;
	o.uv1 = (instance.flags & INSTANCE_HAS_UV2) != 0 ? unpack_uv2(input.uv2, instance) : uv0_raw;
	o.vertex_color = (instance.flags & INSTANCE_HAS_COLOR) != 0 ? input.color : float4(1.0);
	o.instance = instance;
	o.frame = frame;
	o.sampler = yutrel_linear_repeat;
	o.linear_clamp = yutrel_linear_clamp;
	o.point_clamp = yutrel_point_clamp;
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
};

public ForwardPrepassOutput default_forward_prepass(SurfaceInput input)
{
	ForwardPrepassOutput o = {};
	o.normal_ws = input.normal_ws;
	o.aux = float4(0.0);
	o.alpha = 1.0;
	o.discard_pixel = false;
	return o;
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
	public float4 frag_coord;
	public float4 curr_clip;
	public float4 prev_clip;
	public uint frame_index;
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
