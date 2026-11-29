/**************************************************************************/
/*  lumen_surface_cache_feedback.h                                      */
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

#include "core/object/ref_counted.h"
#include "core/os/mutex.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_render_data.h"

namespace RendererSceneRenderImplementation {

class LumenSurfaceCacheFeedback {
public:
	static constexpr uint32_t TILE_SIZE = 16;
	static constexpr uint32_t MIN_PAGE_HITS = 16;
	static constexpr float RES_LEVEL_BIAS = -0.5f;
	static constexpr uint32_t CAPACITY = 1024;
	static constexpr uint32_t HASH_SIZE = CAPACITY * 2;
	struct Result {
		PackedByteArray data;
		uint32_t buffer_size = 0;
		uint64_t card_generation = 0;
	};
	struct Params {
		uint32_t tile_wrap_mask;
		uint32_t jitter_x, jitter_y;
		float res_level_bias;
		uint32_t buffer_size;
		uint32_t update_frame_index;
	};

private:
	struct ReadbackState : public RefCounted {
		GDSOFTCLASS(ReadbackState, RefCounted);

	public:
		Mutex mutex;
		Result result;
		bool ready = false;
		static void complete(const PackedByteArray &p_data, Ref<ReadbackState> p_state);
	};
	struct Slot {
		RID buffer;
		Ref<ReadbackState> state;
	};
	static constexpr uint32_t MAX_SLOTS = 8;
	Slot slots[MAX_SLOTS];
	uint32_t write_index = 0;
	uint32_t pending = 0;
	uint32_t frame_index = 0;
	uint32_t jitter_index = 0;
	uint64_t last_submit_frame = UINT64_MAX;
	uint32_t buffer_size = 0;
	uint32_t buffer_capacity = 0;
	uint32_t page_capacity = 0;
	RID allocator, feedback, keys, indices, counts, indirect_args, compacted;
	RID last_used[2];
	YutrelComputeShader build_args, build_hash, compact_hash;

public:
	~LumenSurfaceCacheFeedback();
	bool ensure_resources(Size2i p_render_size, uint32_t p_pages);
	bool begin(Size2i p_render_size, uint32_t p_pages);
	bool submit(uint64_t p_card_generation = 0);
	Result take_latest();
	void take_ready(LocalVector<Result> &r_results);
	Point2i get_tile_jitter() const;
	Params get_params(uint32_t p_update_frame) const;
	uint32_t get_frame_index() const { return frame_index; }
	uint32_t get_page_capacity() const { return page_capacity; }
	RID get_allocator() const { return allocator; }
	RID get_feedback() const { return feedback; }
	RID get_last_used(bool p_hi_res) const { return last_used[p_hi_res]; }
};

} // namespace RendererSceneRenderImplementation
