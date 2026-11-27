import common;
import surface;
import local_lights;
import transparent_csm;
import transparent_lighting;
import transparent_standard_indirect;

#include "transparent_rt_shadows.slang"

[shader("vertex")]
VertexOutput vertex_main(VertexInput input)
{
	return transparent_vertex(input);
}

[shader("fragment")]
TransparentTargets fragment_main(VertexOutput input, bool is_front_face : SV_IsFrontFace)
{
	float3 world = reconstruct_world_position(input.position.xy, input.position.z, frame);
	RayTracedShadows shadows = make_transparent_rt_shadows(input, world);
	return shade_transparent(input, is_front_face, world, shadows, StandardTransparentIndirect());
}
