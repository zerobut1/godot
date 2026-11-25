/**************************************************************************/
/*  hzb_pass.h                                                            */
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

#include "servers/rendering/renderer_rd/yutrel/yutrel_render_data.h"

namespace RendererSceneRenderImplementation {

class HZBPass {
	YutrelComputeShader shader;

public:
	struct View {
		RID furthest_hzb;
		RID closest_hzb;
		Size2i hzb_size;
		Size2i view_size;
		Vector2 uv_factor;
		Vector2 inv_uv_factor;
		Vector2 base_texel_size;
		uint32_t mip_count = 0;

		bool is_valid() const { return furthest_hzb.is_valid() && closest_hzb.is_valid() && mip_count > 0; }
	};

	class History {
		friend class HZBPass;
		struct Mip {
			RID furthest;
			RID closest;
		};

		RID furthest_hzb;
		RID closest_hzb;
		LocalVector<Mip> mips;
		Size2i hzb_size;
		Size2i view_size;

		bool ensure_size(Size2i p_size);

	public:
		~History() { clear(); }
		void clear();
		View get_view() const;
	};

	void build(History &r_history, RID p_scene_depth, const Rect2i &p_region);
};

} // namespace RendererSceneRenderImplementation
