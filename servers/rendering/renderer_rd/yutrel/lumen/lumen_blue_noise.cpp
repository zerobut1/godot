/**************************************************************************/
/*  lumen_blue_noise.cpp                                                  */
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

#include "lumen_blue_noise.h"

#include "lumen_blue_noise_data.gen.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"

#include "servers/rendering/rendering_device.h"

namespace RendererSceneRenderImplementation {

namespace {

constexpr uint32_t VOXEL_COUNT = LumenBlueNoise::DIM_XY * LumenBlueNoise::DIM_XY * LumenBlueNoise::DIM_Z;
static_assert(sizeof(LUMEN_STBN_128X128X64_RGB_U64) == size_t(VOXEL_COUNT) * 3);

inline uint8_t read_stbn_byte(size_t p_byte_index) {
	return uint8_t((LUMEN_STBN_128X128X64_RGB_U64[p_byte_index >> 3] >> ((p_byte_index & 7u) * 8u)) & 0xffu);
}

} // namespace

RID LumenBlueNoise::get_texture() {
	if (texture.is_valid()) {
		return texture;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL_V(rd, RID());

	Vector<uint8_t> rgba;
	rgba.resize(size_t(VOXEL_COUNT) * 4);
	uint8_t *dst = rgba.ptrw();
	for (size_t i = 0; i < VOXEL_COUNT; ++i) {
		const size_t src = i * 3;
		dst[i * 4 + 0] = read_stbn_byte(src + 0);
		dst[i * 4 + 1] = read_stbn_byte(src + 1);
		dst[i * 4 + 2] = read_stbn_byte(src + 2);
		dst[i * 4 + 3] = 255;
	}

	RD::TextureFormat format;
	format.texture_type = RD::TEXTURE_TYPE_2D;
	format.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
	format.width = TEXTURE_WIDTH;
	format.height = TEXTURE_HEIGHT;
	format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
	const ScopedGpuLabel upload_label("Lumen Blue Noise Upload", Color(0.4, 0.7, 0.6));
	texture = rd->texture_create(format, {}, { rgba });
	ERR_FAIL_COND_V(texture.is_null(), RID());
	rd->set_resource_name(texture, "Lumen STBN Blue Noise 128x128x64");
	return texture;
}

void LumenBlueNoise::clear() {
	if (texture.is_valid()) {
		if (RD *rd = RD::get_singleton()) {
			rd->free_rid(texture);
		}
		texture = RID();
	}
}

} // namespace RendererSceneRenderImplementation
