/**************************************************************************/
/*  lumen_surface_cache_allocator.h                                     */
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

#include "lumen_constants.h"

#include "core/math/rect2i.h"
#include "core/templates/local_vector.h"

namespace RendererSceneRenderImplementation {

struct LumenMipMapDesc {
	Size2i res_level_xy;
	Size2i size_in_pages;
	Size2i resolution;
	Size2i page_resolution;
	bool sub_allocation = false;
};

class LumenSurfaceCacheAllocator {
	struct PageBinAllocation {
		Point2i coord;
		uint32_t occupied[8] = {};
		uint32_t free_slots = 0;
	};

	struct PageBin {
		Size2i element_size;
		LocalVector<PageBinAllocation> pages;
	};

	Size2i atlas_pages;
	LocalVector<uint32_t> physical_page_list;
	uint32_t physical_page_free_count = 0;
	LocalVector<PageBin> page_bins;
	uint8_t page_bin_lookup[64] = {};

	bool allocate_page(Point2i &r_coord);
	void free_page(Point2i p_coord);

public:
	struct Allocation {
		Point2i phys_page_coord = Point2i(-1, -1);
		Rect2i phys_atlas_rect;
	};

	struct BinStats {
		Size2i element_size;
		uint32_t allocations;
		uint32_t pages;
	};

	struct Stats {
		uint32_t free_pages = 0;
		uint32_t bin_pages = 0;
		uint32_t bin_wasted_pages = 0;
		uint32_t bin_free_texels = 0;
		LocalVector<BinStats> bins;
	};

	void init(Size2i p_atlas_size_in_pages);
	void reset();
	bool allocate(bool p_sub_alloc, Size2i p_size, Allocation &r_out);
	void free(bool p_sub_alloc, Size2i p_size, Point2i p_coord, const Rect2i &p_rect);
	bool is_space_available(const LumenMipMapDesc &p_desc, bool p_single_page) const;
	Stats get_stats() const;

	LumenSurfaceCacheAllocator() { reset(); }
};

} // namespace RendererSceneRenderImplementation
