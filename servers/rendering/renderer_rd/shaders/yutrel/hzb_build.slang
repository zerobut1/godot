/**************************************************************************/
/*  hzb_build.slang                                                       */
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

[[vk::binding(0)]] Texture2D<float> src_furthest;
[[vk::binding(1)]] Texture2D<float> src_closest;
[[vk::binding(2)]] [[vk::image_format("r16f")]] RWTexture2D<float> dest_furthest;
[[vk::binding(3)]] [[vk::image_format("r16f")]] RWTexture2D<float> dest_closest;

struct BuildParams
{
	int2 source_origin;
	int2 source_size;
	int2 dest_size;
	uint is_mip0;
	uint padding;
};
[[vk::push_constant]] ConstantBuffer<BuildParams> params;

float round_up_f16(float z)
{
	uint h = f32tof16(saturate(z));
	float r = f16tof32(h);
	return (r < z && h < 0x3C00u) ? f16tof32(h + 1u) : r;
}

float round_down_f16(float z)
{
	uint h = f32tof16(saturate(z));
	float r = f16tof32(h);
	return (r > z && h > 0u) ? f16tof32(h - 1u) : r;
}

float4 load_quad(Texture2D<float> source, int2 lo, int2 hi)
{
	return float4(source.Load(int3(lo, 0)), source.Load(int3(hi.x, lo.y, 0)),
			source.Load(int3(lo.x, hi.y, 0)), source.Load(int3(hi, 0)));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	if (any(int2(tid.xy) >= params.dest_size))
		return;
	int2 base = params.source_origin + int2(tid.xy) * 2;
	int2 last = params.source_origin + params.source_size - 1;
	int2 lo = clamp(base, params.source_origin, last);
	int2 hi = clamp(base + 1, params.source_origin, last);
	float4 depths = load_quad(src_furthest, lo, hi);
	float furthest = min(min(depths.x, depths.y), min(depths.z, depths.w));
	if (params.is_mip0 == 0)
		depths = load_quad(src_closest, lo, hi);
	float closest = max(max(depths.x, depths.y), max(depths.z, depths.w));
	// Subsequent min/max reductions select values already exactly representable in FP16.
	if (params.is_mip0 != 0)
	{
		furthest = round_down_f16(furthest);
		closest = round_up_f16(closest);
	}
	dest_furthest[tid.xy] = furthest;
	dest_closest[tid.xy] = closest;
}
