/**************************************************************************/
/*  world_gi.h                                                            */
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

#pragma once

#include "core/templates/local_vector.h"
#include "servers/rendering/rendering_device.h"

namespace yutrel {

// Non-owning shader bindings. Inactive backends still supply valid descriptors for sky-only lighting.
struct WorldGIBindings {
	static constexpr uint32_t UNIFORM_BUFFER_SIZE = 128; // WorldGIUniformData in world_gi.slang.
	static constexpr uint32_t TEXTURE_COUNT = 3;
	RID uniform_buffer;
	RID textures[TEXTURE_COUNT];
	bool active = false;

	bool is_active() const { return active; }
	bool is_valid() const {
		return uniform_buffer.is_valid() && textures[0].is_valid() && textures[1].is_valid() && textures[2].is_valid();
	}
	// The buffer identifies this volume allocation across frames (including the inactive binding).
	uint64_t get_hash() const { return uniform_buffer.get_id(); }

	void append_uniforms(LocalVector<RD::Uniform> &r_uniforms, uint32_t p_first_binding) const {
		r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, p_first_binding, uniform_buffer));
		for (uint32_t i = 0; i < TEXTURE_COUNT; i++) {
			r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, p_first_binding + 1 + i, textures[i]));
		}
	}
};

// Owns the shared zeroed 128B UBO + 1x1x1 2DArray dummy textures for sky-only / inactive WorldGI consumers.
class WorldGIFallback {
	RID uniform_buffer;
	RID rgba_array;
	RID rg_array;

public:
	~WorldGIFallback();
	WorldGIBindings get_inactive();
};

} // namespace yutrel
