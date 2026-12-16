// @domain(forward)
// @queue(transparent)
// @prepass(enabled=false)
// @cast_shadow(false)
// @forward(depth_test=less_equal, depth_write=false, blend=alpha, cull=off)
import yutrel_forward;

public struct MaterialParams
{
	// @group("Color & Texture")
	// @color
	public float4 base_color = float4(1.0, 1.0, 1.0, 1.0);
	// @color
	public float3 emissive_color = float3(0.0, 0.0, 0.0);
	// @range(0, 16, 0.01, or_greater)
	public float emissive_strength = 1.0;
	// @srgb
	public Tex2D albedo_texture;
	public bool apply_scene_fog = true;

	// @group("Soft Particles & Proximity")
	// @range(0, 16, 0.01, or_greater)
	public float soft_fade_distance = 0.25;
	// @range(0, 16, 0.01, or_greater)
	public float camera_fade_near = 0.0;

	// @group("Flipbook & UV")
	// @range(1, 64, 1, or_greater)
	public int flipbook_h_frames = 1;
	// @range(1, 64, 1, or_greater)
	public int flipbook_v_frames = 1;
	public bool flipbook_loop = false;
	public float2 uv_scale = float2(1.0, 1.0);
	public float2 uv_offset = float2(0.0, 0.0);
};

public float4 evaluate_forward(ForwardInput input, MaterialParams p)
{
	float2 raw_uv = input.uv0 * p.uv_scale + p.uv_offset;
	int h_frames = max(p.flipbook_h_frames, 1);
	int v_frames = max(p.flipbook_v_frames, 1);
	bool use_flipbook = (h_frames > 1 || v_frames > 1);
	float2 uv = raw_uv;
	float2 uv_dx = ddx(raw_uv);
	float2 uv_dy = ddy(raw_uv);
	if (use_flipbook)
	{
		int total_frames = h_frames * v_frames;
		float anim_phase = max(input.instance.instance_custom.z, 0.0);
		anim_phase = p.flipbook_loop ? frac(anim_phase) : clamp(anim_phase, 0.0, 0.999999);
		int frame = clamp(int(floor(anim_phase * float(total_frames))), 0, total_frames - 1);
		int col = frame % h_frames;
		int row = frame / h_frames;
		float2 inv_grid = float2(1.0 / float(h_frames), 1.0 / float(v_frames));
		uv = (frac(raw_uv) + float2(float(col), float(row))) * inv_grid;
		uv_dx *= inv_grid;
		uv_dy *= inv_grid;
	}

	float4 albedo = float4(1.0);
	if (p.albedo_texture.is_bound())
	{
		albedo = use_flipbook
				? p.albedo_texture.SampleGrad(input.linear_clamp, uv, uv_dx, uv_dy)
				: p.albedo_texture.Sample(input.sampler, uv);
	}

	float4 tint = input.vertex_color * input.instance.instance_color;
	float4 base = p.base_color * albedo * tint;
	float3 emissive = p.emissive_color * p.emissive_strength;

	float soft_fade = yutrel_soft_particle_fade(input, p.soft_fade_distance);
	float near_fade = 1.0;
	if (p.camera_fade_near > 0.0)
	{
		float cam_dist = max(dot(yutrel_frame.camera_position.xyz - input.world_pos, yutrel_frame.camera_forward.xyz), 0.0);
		near_fade = saturate(cam_dist / p.camera_fade_near);
	}
	float fade = soft_fade * near_fade;
	float alpha = saturate(base.a * fade);
	bool fog_active = p.apply_scene_fog && (yutrel_fog.grid_size_flags.w & FOG_FLAG_ENABLED) != 0u;

	if (input.blend_mode == 1u || input.blend_mode == 2u)
	{
		float3 rgb = base.rgb + emissive;
		if (fog_active)
		{
			rgb *= yutrel_evaluate_fog(input.world_pos, input.frag_coord.xy).transmittance;
		}
		return float4(rgb * alpha, alpha);
	}
	if (input.blend_mode == 3u)
	{
		float3 rgb = saturate(base.rgb + emissive);
		if (fog_active)
		{
			rgb = lerp(float3(1.0), rgb, yutrel_evaluate_fog(input.world_pos, input.frag_coord.xy).transmittance);
		}
		return float4(lerp(float3(1.0), rgb, alpha), alpha);
	}
	if (input.blend_mode == 4u)
	{
		float3 rgb = base.rgb * alpha + emissive * fade;
		if (fog_active)
		{
			FogResult fog = yutrel_evaluate_fog(input.world_pos, input.frag_coord.xy);
			rgb = rgb * fog.transmittance + fog.inscatter * alpha;
		}
		return float4(rgb, alpha);
	}

	float3 rgb = base.rgb + emissive;
	if (fog_active)
	{
		rgb = yutrel_apply_fog(rgb, input.world_pos, input.frag_coord.xy);
	}
	return float4(rgb, alpha);
}
