/**************************************************************************/
/*  lumen_blue_noise.h                                                    */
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

#include "core/templates/rid.h"

namespace RendererSceneRenderImplementation {

// Owns the shared 128x128x64 Spatiotemporal Blue Noise (STBN) texture matching UE5 BlueNoise:
// stacked 128x8192 R8G8B8A8_UNORM texture where .rg = Vec2 STBN and .b = Scalar STBN.
class LumenBlueNoise {
	RID texture;

public:
	static constexpr uint32_t DIM_XY = 128;
	static constexpr uint32_t DIM_Z = 64;
	static constexpr uint32_t TEXTURE_WIDTH = DIM_XY;
	static constexpr uint32_t TEXTURE_HEIGHT = DIM_XY * DIM_Z;

	LumenBlueNoise() = default;
	LumenBlueNoise(const LumenBlueNoise &) = delete;
	LumenBlueNoise &operator=(const LumenBlueNoise &) = delete;
	~LumenBlueNoise() { clear(); }

	RID get_texture();
	void clear();
};

} // namespace RendererSceneRenderImplementation
