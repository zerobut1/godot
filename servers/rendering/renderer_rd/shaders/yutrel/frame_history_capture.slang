/**************************************************************************/
/*  frame_history_capture.slang                                           */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

[[vk::binding(0)]] Texture2D<float4> scene_color;
[[vk::binding(1)]] Texture2D<float> scene_depth;
[[vk::binding(2)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> prev_scene_color;
[[vk::binding(3)]] [[vk::image_format("r32f")]] RWTexture2D<float> prev_scene_depth;

struct CaptureParams
{
	int2 viewport_origin;
	int2 viewport_size;
};
[[vk::push_constant]] ConstantBuffer<CaptureParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	if (any(int2(tid.xy) >= params.viewport_size))
		return;
	int3 pixel = int3(params.viewport_origin + int2(tid.xy), 0);
	prev_scene_color[tid.xy] = scene_color.Load(pixel);
	prev_scene_depth[tid.xy] = scene_depth.Load(pixel);
}
