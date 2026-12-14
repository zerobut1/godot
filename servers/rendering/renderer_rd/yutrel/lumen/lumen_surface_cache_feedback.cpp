/**************************************************************************/
/*  lumen_surface_cache_feedback.cpp                                    */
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

#include "lumen_surface_cache_feedback.h"

#include "lumen_types.h"

#include "core/object/callable_mp.h"

namespace yutrel {

namespace {
constexpr uint32_t COMPACT_BYTES = LumenSurfaceCacheFeedback::CAPACITY * sizeof(LumenSurfaceCacheFeedbackGPU);

bool ensure_buffer(RID &r_buffer, uint32_t p_bytes) {
	if (r_buffer.is_null()) {
		RD *rd = RD::get_singleton();
		r_buffer = rd->storage_buffer_create(p_bytes);
		if (r_buffer.is_valid() && rd->buffer_clear(r_buffer, 0, p_bytes) != OK) {
			rd->free_rid(r_buffer);
			r_buffer = RID();
		}
	}
	return r_buffer.is_valid();
}

uint32_t reverse_morton_2(uint32_t p_address) {
	uint32_t bits = p_address & 0x55;
	bits = (bits ^ (bits >> 1)) & 0x33;
	return (bits ^ (bits >> 2)) & 0x0f;
}
} // namespace

Point2i LumenSurfaceCacheFeedback::get_tile_jitter() const {
	uint32_t address = jitter_index % 256;
	address = ((address & 0x55) << 1) | ((address >> 1) & 0x55);
	address = ((address & 0x33) << 2) | ((address >> 2) & 0x33);
	address = ((address & 0x0f) << 4) | (address >> 4);
	return Point2i(reverse_morton_2(address), reverse_morton_2(address >> 1));
}

LumenSurfaceCacheFeedback::Params LumenSurfaceCacheFeedback::get_params(uint32_t p_update_frame) const {
	const Point2i jitter = get_tile_jitter();
	return { TILE_SIZE - 1, uint32_t(jitter.x), uint32_t(jitter.y), RES_LEVEL_BIAS, buffer_size, p_update_frame };
}

bool LumenSurfaceCacheFeedback::ensure_resources(Size2i p_render_size, uint32_t p_pages) {
	RD *rd = RD::get_singleton();
	const uint32_t tiles_x = (p_render_size.x + TILE_SIZE - 1) / TILE_SIZE;
	const uint32_t tiles_y = (p_render_size.y + TILE_SIZE - 1) / TILE_SIZE;
	const uint32_t size = tiles_x * tiles_y;
	if (!size) {
		return false;
	}
	if (size > buffer_capacity && feedback.is_valid()) {
		rd->free_rid(feedback);
		feedback = RID();
	}
	buffer_size = size;
	if (!ensure_buffer(allocator, 4)) {
		return false;
	}
	if (feedback.is_null()) {
		const uint32_t next_capacity = MAX(size, buffer_capacity * 2);
		if (!ensure_buffer(feedback, next_capacity * 8)) {
			return false;
		}
		buffer_capacity = next_capacity;
	}
	const uint32_t capacity = MAX(1u, p_pages);
	if (capacity > page_capacity) {
		RID next;
		if (!ensure_buffer(next, capacity * 4)) {
			return false;
		}
		if (last_used.is_valid()) {
			if (rd->buffer_copy(last_used, next, 0, 0, page_capacity * 4) != OK) {
				rd->free_rid(next);
				return false;
			}
			rd->free_rid(last_used);
		}
		last_used = next;
		page_capacity = capacity;
	}
	return true;
}

bool LumenSurfaceCacheFeedback::begin(Size2i p_render_size, uint32_t p_pages) {
	const ScopedGpuLabel label("Lumen Feedback Reset");
	if (!ensure_resources(p_render_size, p_pages)) {
		return false;
	}
	RD *rd = RD::get_singleton();
	return rd->buffer_clear(allocator, 0, 4) == OK && rd->buffer_clear(feedback, 0, buffer_size * 8) == OK;
}

void LumenSurfaceCacheFeedback::ReadbackState::complete(const PackedByteArray &p_data, Ref<ReadbackState> p_state) {
	MutexLock lock(p_state->mutex);
	p_state->result.data = p_data;
	p_state->ready = true;
}

void LumenSurfaceCacheFeedback::take_ready(LocalVector<Result> &r_results) {
	r_results.clear();
	while (pending) {
		Slot &slot = slots[(write_index + MAX_SLOTS - pending) % MAX_SLOTS];
		{
			MutexLock lock(slot.state->mutex);
			if (!slot.state->ready) {
				break;
			}
			r_results.push_back(slot.state->result);
		}
		slot.state.unref();
		--pending;
	}
}

bool LumenSurfaceCacheFeedback::submit(uint64_t p_card_generation) {
	if (pending == MAX_SLOTS) {
		return true;
	}
	const ScopedGpuLabel label("Lumen Feedback Prepare");
	RD *rd = RD::get_singleton();
	if (indirect_args.is_null()) {
		indirect_args = rd->storage_buffer_create(sizeof(LumenDispatchIndirectArgs), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	}
	Slot &slot = slots[write_index];
	if (indirect_args.is_null() || !ensure_buffer(slot.buffer, COMPACT_BYTES) || !ensure_buffer(compacted, COMPACT_BYTES) ||
			!ensure_buffer(keys, HASH_SIZE * 4) || !ensure_buffer(indices, HASH_SIZE * 4) || !ensure_buffer(counts, HASH_SIZE * 4) ||
			!build_args.prepare("lumen/lumen_feedback_indirect_args.slang", nullptr, 0) || !build_hash.prepare("lumen/lumen_feedback_hash.slang", nullptr, 0) ||
			!compact_hash.prepare("lumen/lumen_feedback_compact.slang", nullptr, 0)) {
		return false;
	}
	if (rd->buffer_clear(keys, 0, HASH_SIZE * 4) != OK || rd->buffer_clear(counts, 0, HASH_SIZE * 4) != OK ||
			rd->buffer_clear(compacted, 0, COMPACT_BYTES) != OK) {
		return false;
	}
	auto buffer = [](int p_binding, RID p_rid) { return RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, p_binding, p_rid); };
	const LocalVector<RD::Uniform> uniforms[] = {
		{ buffer(0, allocator), buffer(1, indirect_args) },
		{ buffer(0, allocator), buffer(1, feedback), buffer(2, keys), buffer(3, indices), buffer(4, counts) },
		{ buffer(0, feedback), buffer(1, indices), buffer(2, counts), buffer(3, compacted) },
	};
	const ComputePipeline *shaders[] = { &build_args, &build_hash, &compact_hash };
	for (uint32_t i = 0; i < std_size(shaders); ++i) {
		const ScopedGpuLabel dispatch_label(shaders[i]->dispatch_label.span());
		const RD::ComputeListID list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, shaders[i]->pipeline);
		rd->compute_list_push_descriptors(list, uniforms[i], 0);
		rd->compute_list_set_push_constant(list, &buffer_size, sizeof(buffer_size));
		if (i == 1) {
			rd->compute_list_dispatch_indirect(list, indirect_args, 0);
		} else {
			rd->compute_list_dispatch(list, i == 0 ? 1 : HASH_SIZE / 64, 1, 1);
		}
		rd->compute_list_end();
	}

	Ref<ReadbackState> state;
	state.instantiate();
	state->result.buffer_size = buffer_size;
	state->result.card_generation = p_card_generation;
	// The bound Ref keeps only the CPU mailbox alive across viewport/scene destruction.
	const Callable callback = callable_mp_static(&ReadbackState::complete).bind(state);
	const ScopedGpuLabel readback_label("Lumen Feedback Readback");
	if (rd->buffer_copy(compacted, slot.buffer, 0, 0, COMPACT_BYTES) != OK || rd->buffer_get_data_async(slot.buffer, callback) != OK) {
		return false;
	}
	slot.state = state;
	write_index = (write_index + 1) % MAX_SLOTS;
	++pending;
	++jitter_index;
	return true;
}

LumenSurfaceCacheFeedback::~LumenSurfaceCacheFeedback() {
	for (RID rid : { allocator, feedback, keys, indices, counts, indirect_args, compacted, last_used }) {
		if (rid.is_valid()) {
			RD::get_singleton()->free_rid(rid);
		}
	}
	for (const Slot &slot : slots) {
		if (slot.buffer.is_valid()) {
			RD::get_singleton()->free_rid(slot.buffer);
		}
	}
}

} // namespace yutrel
