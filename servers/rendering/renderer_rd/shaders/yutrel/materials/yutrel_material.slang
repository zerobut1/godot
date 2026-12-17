__exported import common;
__exported import shading_models;

public static const uint YUTREL_MAX_MATERIAL_TEXTURES = 2048;
public static const uint YUTREL_MAX_MATERIAL_TEXTURE_ARRAYS = 256;
public static const uint YUTREL_MAX_MATERIAL_TEXTURES_3D = 256;
[[vk::binding(1, 1)]] public Texture2D<float4> yutrel_material_textures[YUTREL_MAX_MATERIAL_TEXTURES];
[[vk::binding(2, 1)]] public Texture2DArray<float4> yutrel_material_texture_arrays[YUTREL_MAX_MATERIAL_TEXTURE_ARRAYS];
[[vk::binding(3, 1)]] public Texture3D<float4> yutrel_material_textures_3d[YUTREL_MAX_MATERIAL_TEXTURES_3D];

public struct Tex2D
{
	public uint packed;

	public bool is_bound()
	{
		return (packed & 0x80000000u) != 0u;
	}

	public uint slot()
	{
		return packed & 0x7FFFFFFFu;
	}

	public float4 Sample(SamplerState s, float2 uv)
	{
		return yutrel_material_textures[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].Sample(s, uv);
	}

	public float4 SampleBias(SamplerState s, float2 uv, float bias)
	{
		return yutrel_material_textures[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].SampleBias(s, uv, bias);
	}

	public float4 SampleLevel(SamplerState s, float2 uv, float lod)
	{
		return yutrel_material_textures[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].SampleLevel(s, uv, lod);
	}

	public float4 SampleGrad(SamplerState s, float2 uv, float2 ddx, float2 ddy)
	{
		return yutrel_material_textures[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].SampleGrad(s, uv, ddx, ddy);
	}

	public float4 Load(int3 texel)
	{
		return yutrel_material_textures[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].Load(texel);
	}

	public void GetDimensions(out uint width, out uint height)
	{
		yutrel_material_textures[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].GetDimensions(width, height);
	}
};

public struct Tex2DArray
{
	public uint packed;

	public bool is_bound()
	{
		return (packed & 0x80000000u) != 0u;
	}

	public uint slot()
	{
		return packed & 0x7FFFFFFFu;
	}

	public float4 Sample(SamplerState s, float3 uvw)
	{
		return yutrel_material_texture_arrays[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].Sample(s, uvw);
	}

	public float4 SampleBias(SamplerState s, float3 uvw, float bias)
	{
		return yutrel_material_texture_arrays[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].SampleBias(s, uvw, bias);
	}

	public float4 SampleLevel(SamplerState s, float3 uvw, float lod)
	{
		return yutrel_material_texture_arrays[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].SampleLevel(s, uvw, lod);
	}

	public float4 SampleGrad(SamplerState s, float3 uvw, float2 ddx, float2 ddy)
	{
		return yutrel_material_texture_arrays[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].SampleGrad(s, uvw, ddx, ddy);
	}

	public float4 Load(int4 texel)
	{
		return yutrel_material_texture_arrays[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].Load(texel);
	}

	public void GetDimensions(out uint width, out uint height, out uint elements)
	{
		yutrel_material_texture_arrays[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].GetDimensions(width, height, elements);
	}
};

public struct Tex3D
{
	public uint packed;

	public bool is_bound()
	{
		return (packed & 0x80000000u) != 0u;
	}

	public uint slot()
	{
		return packed & 0x7FFFFFFFu;
	}

	public float4 Sample(SamplerState s, float3 uvw)
	{
		return yutrel_material_textures_3d[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].Sample(s, uvw);
	}

	public float4 SampleBias(SamplerState s, float3 uvw, float bias)
	{
		return yutrel_material_textures_3d[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].SampleBias(s, uvw, bias);
	}

	public float4 SampleLevel(SamplerState s, float3 uvw, float lod)
	{
		return yutrel_material_textures_3d[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].SampleLevel(s, uvw, lod);
	}

	public float4 SampleGrad(SamplerState s, float3 uvw, float3 ddx, float3 ddy)
	{
		return yutrel_material_textures_3d[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].SampleGrad(s, uvw, ddx, ddy);
	}

	public float4 Load(int4 texel)
	{
		return yutrel_material_textures_3d[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].Load(texel);
	}

	public void GetDimensions(out uint width, out uint height, out uint depth)
	{
		yutrel_material_textures_3d[NonUniformResourceIndex(packed & 0x7FFFFFFFu)].GetDimensions(width, height, depth);
	}
};

public struct SurfaceInput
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
	public float4 instance_color;
	public float4 instance_custom;
	public float2 screen_pos;
	public uint frame_index;
	public uint subsurface_profile_id;
	public bool is_front_face;
	public bool is_capture;
	public bool has_temporal_aa;
	public SamplerState sampler;
};

public struct MaterialVertexInput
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
};

public struct MaterialVertexOutput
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
};

public MaterialVertexOutput default_material_vertex(MaterialVertexInput input)
{
	MaterialVertexOutput o = {};
	o.world_pos = mul_3x4(input.instance.model, float4(input.position_os, 1.0));
	o.prev_world_pos = mul_3x4(input.instance.prev_model, float4(input.prev_position_os, 1.0));
	o.normal_ws = normalize_or(mul_normal_3x3(input.instance.normal, input.normal_os), float3(0.0, 1.0, 0.0));
	o.tangent_ws = mul_normal_3x3(input.instance.model, input.tangent_os);
	o.binormal_ws = mul_normal_3x3(input.instance.model, input.binormal_os);
	o.uv0 = input.uv0;
	o.uv1 = input.uv1;
	o.vertex_color = input.vertex_color;
	o.custom0 = input.custom0;
	return o;
}

public interface ISurfaceOutput
{
	public SurfaceData to_surface_data();
}

public extension SurfaceData : ISurfaceOutput
{
	public SurfaceData to_surface_data() { return this; }
}

public SurfaceData resolve_surface<T : ISurfaceOutput>(T surface)
{
	SurfaceData s = surface.to_surface_data();
	// Transparent passes bypass the normalized GBuffer attachments.
	if (is_lit_shading_model(s.shading_model_id))
	{
		s.base_color = saturate(s.base_color);
		s.roughness = saturate(s.roughness);
		s.metallic = saturate(s.metallic);
		s.specular = saturate(s.specular);
		s.material_ao = saturate(s.material_ao);
		s.normal_ws = normalize_or(s.normal_ws, float3(0, 0, 1));
		s.custom_data = saturate(s.custom_data);
		s.gbuffer_b_aux = saturate(s.gbuffer_b_aux);
	}
	s.subject_grading = saturate(isfinite(s.subject_grading) ? s.subject_grading : 0.0);
	return s;
}

// Low-level output for materials that select a shading model per pixel.
public SurfaceData default_surface(SurfaceInput input)
{
	SurfaceData s = {};
	s.base_color = 1;
	s.normal_ws = input.normal_ws;
	s.roughness = 0.5;
	s.specular = 0.5;
	s.material_ao = 1;
	s.alpha = 1;
	s.shading_model_id = SHADING_STANDARD;
	return s;
}

SurfaceData make_lit_surface(uint shading_model_id, float3 base_color, float3 normal_ws,
		float roughness, float metallic, float specular, float material_ao, float3 emissive, float alpha)
{
	SurfaceData s = {};
	s.shading_model_id = shading_model_id;
	s.base_color = base_color;
	s.normal_ws = normalize_or(normal_ws, float3(0, 0, 1));
	s.roughness = saturate(roughness);
	s.metallic = saturate(metallic);
	s.specular = saturate(specular);
	s.material_ao = saturate(material_ao);
	s.emissive = emissive;
	s.alpha = saturate(alpha);
	return s;
}

public struct UnlitSurface : ISurfaceOutput
{
	public float3 color = float3(1);
	public float3 emissive = float3(0);
	public float alpha = 1.0;
	public float subject_grading = 0.0;

	public SurfaceData to_surface_data()
	{
		SurfaceData s = {};
		s.shading_model_id = SHADING_UNLIT;
		s.base_color = color;
		s.normal_ws = float3(0, 0, 1);
		s.material_ao = 1.0;
		s.emissive = emissive;
		s.alpha = saturate(alpha);
		s.subject_grading = saturate(subject_grading);
		return s;
	}
};

public UnlitSurface default_unlit(SurfaceInput input)
{
	return UnlitSurface();
}

public struct StandardSurface : ISurfaceOutput
{
	public float3 normal_ws;
	public float3 base_color = float3(1);
	public float roughness = 0.5;
	public float metallic = 0.0;
	public float specular = 0.5;
	public float material_ao = 1.0;
	public float3 emissive = float3(0);
	public float alpha = 1.0;
	public float subject_grading = 0.0;

	public SurfaceData to_surface_data()
	{
		SurfaceData s = make_lit_surface(SHADING_STANDARD, base_color, normal_ws, roughness,
				metallic, specular, material_ao, emissive, alpha);
		s.subject_grading = saturate(subject_grading);
		return s;
	}
};

public StandardSurface default_standard(SurfaceInput input)
{
	return StandardSurface(input.normal_ws);
}

public struct SubsurfaceProfileSurface : ISurfaceOutput
{
	public float3 normal_ws;
	public float3 base_color = float3(1);
	public float roughness = 0.5;
	public float metallic = 0.0;
	public float specular = 0.5;
	public float material_ao = 1.0;
	public float3 emissive = float3(0);
	public float alpha = 1.0;
	public uint subsurface_profile_id = 0;
	public float subsurface_opacity = 1.0;
	public float secondary_roughness = 0.5;
	public float dual_lobe_weight = 0.0;
	public float subject_grading = 0.0;

	public SurfaceData to_surface_data()
	{
		SurfaceData s = make_lit_surface(SHADING_SUBSURFACE_PROFILE, base_color, normal_ws, roughness,
				metallic, specular, material_ao, emissive, alpha);
		s.custom_data = pack_subsurface_profile(SubsurfaceProfileData(subsurface_profile_id,
				secondary_roughness, dual_lobe_weight, subsurface_opacity));
		s.subject_grading = saturate(subject_grading);
		return s;
	}
};

public SubsurfaceProfileSurface default_subsurface_profile(SurfaceInput input)
{
	SubsurfaceProfileSurface s = SubsurfaceProfileSurface(input.normal_ws);
	s.subsurface_profile_id = input.subsurface_profile_id;
	return s;
}

public struct EyeSurface : ISurfaceOutput
{
	public float3 normal_ws;
	public float3 base_color = float3(1);
	public float roughness = 0.06;
	public float specular = 0.5;
	public float material_ao = 1.0;
	public float3 emissive = float3(0);
	public float alpha = 1.0;
	public float3 iris_normal_ws = float3(0);
	public float iris_mask = 0.0;
	public float iris_distance = 0.0;
	public uint subsurface_profile_id = 0;
	public float subject_grading = 0.0;

	public SurfaceData to_surface_data()
	{
		SurfaceData s = make_lit_surface(SHADING_EYE, base_color, normal_ws, roughness,
				0.0, specular, material_ao, emissive, alpha);
		float3 iris = dot(iris_normal_ws, iris_normal_ws) > 1e-12 ? iris_normal_ws : s.normal_ws;
		s.gbuffer_b_aux = pack_eye_profile_id(subsurface_profile_id);
		s.custom_data = pack_eye(EyeData(iris, iris_mask, iris_distance));
		s.subject_grading = saturate(subject_grading);
		return s;
	}
};

public EyeSurface default_eye(SurfaceInput input)
{
	EyeSurface s = EyeSurface(input.normal_ws);
	s.subsurface_profile_id = input.subsurface_profile_id;
	return s;
}

public struct HairSurface : ISurfaceOutput
{
	public float3 normal_ws;
	public float3 tangent_ws;
	public float3 base_color = float3(1);
	public float roughness = 0.35;
	public float specular = 0.5;
	public float material_ao = 1.0;
	public float3 emissive = float3(0);
	public float alpha = 1.0;
	public float scatter = 0.5;
	public float backlit = 0.25;
	public float subject_grading = 0.0;

	public SurfaceData to_surface_data()
	{
		SurfaceData s = make_lit_surface(SHADING_HAIR, base_color, normal_ws, roughness,
				0.0, specular, material_ao, emissive, alpha);
		s.custom_data = pack_hair(HairData(tangent_ws, scatter, backlit));
		s.subject_grading = saturate(subject_grading);
		return s;
	}
};

public HairSurface default_hair(SurfaceInput input)
{
	return HairSurface(input.normal_ws, input.tangent_ws);
}

public struct ClothSurface : ISurfaceOutput
{
	public float3 normal_ws;
	public float3 base_color = float3(1);
	public float roughness = 0.5;
	public float metallic = 0.0;
	public float specular = 0.5;
	public float material_ao = 1.0;
	public float3 emissive = float3(0);
	public float alpha = 1.0;
	public float3 fuzz_color = float3(1);
	public float cloth_weight = 1.0;
	public float fuzz_roughness = -1.0;
	public float subject_grading = 0.0;

	public SurfaceData to_surface_data()
	{
		SurfaceData s = make_lit_surface(SHADING_CLOTH, base_color, normal_ws, roughness,
				metallic, specular, material_ao, emissive, alpha);
		s.gbuffer_b_aux = clamp(fuzz_roughness < 0.0 ? s.roughness : fuzz_roughness, 0.08, 1.0);
		s.custom_data = pack_cloth(ClothData(fuzz_color, cloth_weight));
		s.subject_grading = saturate(subject_grading);
		return s;
	}
};

public ClothSurface default_cloth(SurfaceInput input)
{
	return ClothSurface(input.normal_ws);
}

public struct ClearCoatSurface : ISurfaceOutput
{
	public float3 normal_ws;
	public float3 base_color = float3(1);
	public float roughness = 0.5;
	public float metallic = 0.0;
	public float specular = 0.5;
	public float material_ao = 1.0;
	public float3 emissive = float3(0);
	public float alpha = 1.0;
	public float clear_coat = 1.0;
	public float clear_coat_roughness = 0.1;
	public float3 clear_coat_normal_ws = float3(0);
	public float subject_grading = 0.0;

	public SurfaceData to_surface_data()
	{
		SurfaceData s = make_lit_surface(SHADING_CLEAR_COAT, base_color, normal_ws, roughness,
				metallic, specular, material_ao, emissive, alpha);
		float3 coat = dot(clear_coat_normal_ws, clear_coat_normal_ws) > 1e-12 ? clear_coat_normal_ws : s.normal_ws;
		s.custom_data = pack_clear_coat(ClearCoatData(clear_coat, clear_coat_roughness, coat));
		s.subject_grading = saturate(subject_grading);
		return s;
	}
};

public ClearCoatSurface default_clear_coat(SurfaceInput input)
{
	return ClearCoatSurface(input.normal_ws);
}

public struct TwoSidedFoliageSurface : ISurfaceOutput
{
	public float3 normal_ws;
	public float3 base_color = float3(1);
	public float roughness = 0.5;
	public float metallic = 0.0;
	public float specular = 0.5;
	public float material_ao = 1.0;
	public float3 emissive = float3(0);
	public float alpha = 1.0;
	public float3 subsurface_color = float3(0);
	public float subsurface_opacity = 1.0;
	public float subject_grading = 0.0;

	public SurfaceData to_surface_data()
	{
		SurfaceData s = make_lit_surface(SHADING_TWO_SIDED_FOLIAGE, base_color, normal_ws, roughness,
				metallic, specular, material_ao, emissive, alpha);
		s.custom_data = pack_two_sided_foliage(TwoSidedFoliageData(subsurface_color, subsurface_opacity));
		s.subject_grading = saturate(subject_grading);
		return s;
	}
};

public TwoSidedFoliageSurface default_two_sided_foliage(SurfaceInput input)
{
	return TwoSidedFoliageSurface(input.normal_ws);
}

public float3 apply_normal_map(SurfaceInput input, float2 normal_rg, float scale = 1.0)
{
	float2 xy = normal_rg * 2.0 - 1.0;
	float z = sqrt(saturate(1.0 - dot(xy, xy)));
	return normalize_or(input.tangent_ws * (xy.x * scale) + input.binormal_ws * (xy.y * scale) + input.normal_ws * z, input.normal_ws);
}

public float3 blend_rnm_normals(float3 n1, float3 n2)
{
	float3 t = n1 + float3(0, 0, 1);
	float3 u = n2 * float3(-1, -1, 1);
	return normalize_or(t * dot(t, u) - u * t.z, n1);
}

public float interleaved_gradient_noise(float2 screen_pos, uint frame_index = 0)
{
	screen_pos += frame_index * (float2(47, 17) * 0.695);
	return frac(52.9829189 * frac(dot(screen_pos, float2(0.06711056, 0.00583715))));
}

// Temporal dithered coverage for alpha-masked thin geometry (e.g. hair cards).
// Uses unbiased lerp(cutoff, IGN, strength) only when temporal AA is active on a camera pass,
// keeping depth prepass and equal-depth base pass identical while leaving shadows/captures deterministic.
public float dither_alpha_mask(SurfaceInput input, float alpha, float cutoff, float strength = 1.0)
{
	float a = saturate(alpha);
	if (!input.has_temporal_aa || input.is_capture || strength <= 0.0)
		return a;
	float noise = interleaved_gradient_noise(input.screen_pos, input.frame_index);
	float threshold = lerp(cutoff, noise, saturate(strength));
	return a > threshold ? 1.0 : 0.0;
}
