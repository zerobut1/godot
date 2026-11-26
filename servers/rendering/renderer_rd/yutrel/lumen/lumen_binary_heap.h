/**************************************************************************/
/*  lumen_binary_heap.h                                                 */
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

namespace RendererSceneRenderImplementation {

class LumenBinaryHeap {
	struct Entry {
		uint32_t key = 0;
		uint32_t position = UINT32_MAX;
	};
	LocalVector<Entry> entries;
	LocalVector<uint32_t> heap;

	void place(uint32_t p_position, uint32_t p_index) {
		heap[p_position] = p_index;
		entries[p_index].position = p_position;
	}

	void sift(uint32_t p_position, uint32_t p_index) {
		const uint32_t key = entries[p_index].key;
		if (p_position && key < get_key(heap[(p_position - 1) / 2])) {
			do {
				const uint32_t parent = (p_position - 1) / 2;
				place(p_position, heap[parent]);
				p_position = parent;
			} while (p_position && key < get_key(heap[(p_position - 1) / 2]));
		} else {
			for (uint32_t child = 2 * p_position + 1; child < size(); child = 2 * p_position + 1) {
				if (child + 1 < size() && get_key(heap[child + 1]) <= get_key(heap[child])) {
					++child;
				}
				if (key <= get_key(heap[child])) {
					break;
				}
				place(p_position, heap[child]);
				p_position = child;
			}
		}
		place(p_position, p_index);
	}

public:
	bool is_present(uint32_t p_index) const { return p_index < entries.size() && entries[p_index].position != UINT32_MAX; }
	uint32_t size() const { return heap.size(); }
	uint32_t top() const { return heap[0]; }
	uint32_t get_key(uint32_t p_index) const { return entries[p_index].key; }

	void add(uint32_t p_key, uint32_t p_index) {
		ERR_FAIL_COND(is_present(p_index));
		if (p_index >= entries.size()) {
			entries.resize(p_index + 1);
		}
		entries[p_index].key = p_key;
		heap.push_back(p_index);
		sift(size() - 1, p_index);
	}

	void update(uint32_t p_key, uint32_t p_index) {
		ERR_FAIL_COND(!is_present(p_index));
		entries[p_index].key = p_key;
		sift(entries[p_index].position, p_index);
	}

	void remove(uint32_t p_index) {
		if (is_present(p_index)) {
			const uint32_t position = entries[p_index].position;
			const uint32_t last = heap[size() - 1];
			heap.resize(size() - 1);
			entries[p_index].position = UINT32_MAX;
			if (position < size()) {
				sift(position, last);
			}
		}
	}

	void pop() { remove(top()); }
	void clear() {
		entries.clear();
		heap.clear();
	}
};

} // namespace RendererSceneRenderImplementation
