#include "lumen_card_copy_vertex.slang"

[shader("fragment")]
float fragment_main(CopyVertex input) : SV_Target0
{
	CardCopyRect rect = rects[input.rect_index];
	return read_capture(rect, rect.src + int2(input.position.xy) - rect.dst).depth;
}
