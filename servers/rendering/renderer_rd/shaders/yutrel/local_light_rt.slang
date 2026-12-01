import common;
import local_light;
import local_light_ray;
import local_lights;
import opaque_lighting;
import rtao_common;

struct RTLocalLightShadowFactory : ILocalLightShadowFactory
{
	typealias Shadows = LocalLightRay;

	static Shadows make(int2 pixel, float depth, float3 world, float3 N, bool has_shadowed)
	{
		if (!has_shadowed)
			return { world, N, 0.002 };
		float3 Ng = geometric_normal(scene_depth, frame, pixel, int2(round(1 / frame.inv_viewport_size)), depth, world, N);
		return { offset_ray_origin(world, Ng), Ng, 0.002 };
	}
};

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

[shader("vertex")]
float4 vertex_main_tile(uint vertex_id : SV_VulkanVertexID, uint instance_id : SV_VulkanInstanceID) : SV_Position
{
	return tile_quad_position(vertex_id, instance_id);
}

[shader("fragment")]
SingleLightingTargets fragment_main_standard(float4 position : SV_Position)
{
	return evaluate_local_light_standard<RTLocalLightShadowFactory>(position);
}

[shader("fragment")]
SplitLightingTargets fragment_main_standard_sss(float4 position : SV_Position)
{
	return { evaluate_local_light_standard<RTLocalLightShadowFactory>(position).scene_color, float4(0.0) };
}

[shader("fragment")]
SingleLightingTargets fragment_main_complex(float4 position : SV_Position)
{
	return evaluate_local_light_complex<SingleLightingOutput, RTLocalLightShadowFactory>(position);
}

[shader("fragment")]
SplitLightingTargets fragment_main_complex_sss(float4 position : SV_Position)
{
	return evaluate_local_light_complex<SplitSSSLightingOutput, RTLocalLightShadowFactory>(position);
}
