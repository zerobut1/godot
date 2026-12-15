/**************************************************************************/
/*  world_gi.cpp                                                          */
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

#include "world_gi.h"

#include "rd_helpers.h"

namespace yutrel {

WorldGIFallback::~WorldGIFallback() {
	RD *rd = RD::get_singleton();
	if (!rd) {
		return;
	}
	for (RID rid : { uniform_buffer, rgba_array, rg_array }) {
		if (rid.is_valid()) {
			rd->free_rid(rid);
		}
	}
}

WorldGIBindings WorldGIFallback::get_inactive() {
	if (uniform_buffer.is_valid() && rgba_array.is_valid() && rg_array.is_valid()) {
		return { uniform_buffer, { rgba_array, rg_array, rgba_array }, false };
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL_V(rd, WorldGIBindings());
	const ScopedGpuLabel init_label("Yutrel World GI Fallback Init");
	if (uniform_buffer.is_null()) {
		Vector<uint8_t> zero;
		zero.resize(WorldGIBindings::UNIFORM_BUFFER_SIZE);
		zero.fill(0);
		uniform_buffer = rd->uniform_buffer_create(zero.size(), zero);
		ERR_FAIL_COND_V(uniform_buffer.is_null(), WorldGIBindings());
		rd->set_resource_name(uniform_buffer, "Yutrel Inactive World GI UBO");
	}
	if (rgba_array.is_null()) {
		RD::TextureFormat format;
		format.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
		format.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		format.width = format.height = format.array_layers = 1;
		format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		Vector<uint8_t> zero8;
		zero8.resize(8);
		zero8.fill(0);
		rgba_array = rd->texture_create(format, {}, { zero8 });
		ERR_FAIL_COND_V(rgba_array.is_null(), WorldGIBindings());
		rd->set_resource_name(rgba_array, "Yutrel Inactive World GI RGBA");
	}
	if (rg_array.is_null()) {
		RD::TextureFormat format;
		format.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
		format.format = RD::DATA_FORMAT_R16G16_SFLOAT;
		format.width = format.height = format.array_layers = 1;
		format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		Vector<uint8_t> zero4;
		zero4.resize(4);
		zero4.fill(0);
		rg_array = rd->texture_create(format, {}, { zero4 });
		ERR_FAIL_COND_V(rg_array.is_null(), WorldGIBindings());
		rd->set_resource_name(rg_array, "Yutrel Inactive World GI RG");
	}
	return { uniform_buffer, { rgba_array, rg_array, rgba_array }, false };
}

} // namespace yutrel
