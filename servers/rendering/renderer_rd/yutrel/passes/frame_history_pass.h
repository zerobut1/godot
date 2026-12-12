/**************************************************************************/
/*  frame_history_pass.h                                                  */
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

#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"

namespace RendererSceneRenderImplementation {

struct YutrelFrameHistoryView {
	RID prev_scene_color;
	RID prev_scene_depth;
	Size2i size;
	bool valid = false;
};

class FrameHistoryPass {
	ComputePipeline shader;

public:
	class History {
		friend class FrameHistoryPass;
		YutrelFrameHistoryView view;

		bool ensure_size(Size2i p_size);

	public:
		~History() { clear(); }
		void clear();
		void invalidate() { view.valid = false; }
		bool has_valid_history(Size2i p_size) const { return view.valid && view.size == p_size; }
		YutrelFrameHistoryView get_view(Size2i p_size) const { return has_valid_history(p_size) ? view : YutrelFrameHistoryView(); }
	};

	void capture(History &r_history, const SceneTextures &p_targets);
};

} // namespace RendererSceneRenderImplementation
