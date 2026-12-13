// @domain(forward)
// @queue(transparent)
// @prepass(enabled=false)
// @forward(depth_test=less_equal, depth_write=false, blend=alpha, cull=off)
// @cast_shadow(false)
import yutrel_forward;

public struct MaterialParams
{
	public float soft_fade_distance = 0.5;
	public float use_custom_channel = 0.0;
	public float alpha_scale = 1.0;
};

public float4 evaluate_forward(ForwardInput input, MaterialParams p)
{
	float4 col = input.instance.instance_color;
	if (p.use_custom_channel > 0.5)
	{
		col.rgb = input.instance.instance_custom.rgb;
	}

	float soft_fade = 1.0;
	if (p.soft_fade_distance > 1e-4)
	{
		int2 px = int2(input.frag_coord.xy);
		float scene_depth = yutrel_load_scene_depth(px);
		if (scene_depth > 1e-6)
		{
			float3 scene_ws = yutrel_reconstruct_scene_world_pos(input.frag_coord.xy, scene_depth);
			float dist_to_scene = length(scene_ws - input.frame.camera_position.xyz);
			float dist_to_particle = length(input.world_pos - input.frame.camera_position.xyz);
			float delta = max(dist_to_scene - dist_to_particle, 0.0);
			soft_fade = saturate(delta / p.soft_fade_distance);
		}
	}

	return float4(col.rgb, saturate(col.a * p.alpha_scale * soft_fade));
}
