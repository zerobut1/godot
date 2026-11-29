import capture_surface;
import common;

[[vk::constant_id(0)]] const bool scissor = false;

struct CaptureDrawData
{
	uint draw_id, view_id;
};
[[vk::push_constant]] ConstantBuffer<CaptureDrawData> draw;

[shader("vertex")]
CaptureVertexOutput vertex_main(CaptureVertexInput input)
{
	return transform_capture_vertex(input, draw.draw_id, draw.view_id, scissor);
}

#include "lumen_card_encoding.slang"

[shader("fragment")]
CaptureTargets fragment_main(CaptureVertexOutput input, bool is_front_face : SV_IsFrontFace)
{
	SurfaceData surface = sample_capture_surface(input, is_front_face, scissor);
	return encode_card(surface, capture_views[input.view_id]);
}
