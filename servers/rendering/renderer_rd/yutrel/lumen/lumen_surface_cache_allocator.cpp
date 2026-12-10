/**************************************************************************/
/*  lumen_surface_cache_allocator.cpp                                   */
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

#include "lumen_surface_cache_allocator.h"

#include "core/math/math_funcs_binary.h"

#include <algorithm>

namespace RendererSceneRenderImplementation {

namespace {

constexpr int PAGE = LumenConstants::PHYSICAL_PAGE_SIZE;
constexpr int MIN_ELEMENT = LumenConstants::MIN_CARD_RESOLUTION;

int bin_key(Size2i p_size) {
	if (p_size.x < MIN_ELEMENT || p_size.y < MIN_ELEMENT || p_size.x > PAGE || p_size.y > PAGE) {
		return -1;
	}
	const int x = Math::get_shift_from_power_of_2(uint32_t(p_size.x));
	const int y = Math::get_shift_from_power_of_2(uint32_t(p_size.y));
	return x < 0 || y < 0 ? -1 : x + 8 * y;
}

uint32_t take_free_bit(uint32_t *p_words, uint32_t p_count) {
	for (uint32_t i = 0; i < (p_count + 31) / 32; ++i) {
		const uint32_t available = ~p_words[i];
		if (available) {
			const uint32_t bit = available & (0u - available);
			const uint32_t index = i * 32 + uint32_t(Math::get_shift_from_power_of_2(bit));
			if (index < p_count) {
				p_words[i] |= bit;
				return index;
			}
		}
	}
	return UINT32_MAX;
}

} // namespace

void LumenSurfaceCacheAllocator::reset() {
	atlas_pages = {};
	physical_page_free_count = 0;
	physical_page_list.clear();
	page_bins.clear();
	std::fill_n(page_bin_lookup, 64, UINT8_MAX);
}

void LumenSurfaceCacheAllocator::init(Size2i p_atlas_size_in_pages) {
	reset();
	ERR_FAIL_COND(p_atlas_size_in_pages.x <= 0 || p_atlas_size_in_pages.y <= 0);
	atlas_pages = p_atlas_size_in_pages;
	physical_page_free_count = atlas_pages.x * atlas_pages.y;
	physical_page_list.resize_initialized((physical_page_free_count + 31) / 32);
}

bool LumenSurfaceCacheAllocator::allocate_page(Point2i &r_coord) {
	if (!physical_page_free_count) {
		return false;
	}
	const uint32_t index = take_free_bit(physical_page_list.ptr(), atlas_pages.x * atlas_pages.y);
	ERR_FAIL_COND_V(index == UINT32_MAX, false);
	r_coord = Point2i(index % atlas_pages.x, index / atlas_pages.x);
	--physical_page_free_count;
	return true;
}

void LumenSurfaceCacheAllocator::free_page(Point2i p_coord) {
	ERR_FAIL_COND(!Rect2i(Point2i(), atlas_pages).has_point(p_coord));
	const uint32_t index = p_coord.x + p_coord.y * atlas_pages.x;
	const uint32_t bit = 1u << (index % 32);
	ERR_FAIL_COND(!(physical_page_list[index / 32] & bit));
	physical_page_list[index / 32] &= ~bit;
	++physical_page_free_count;
}

bool LumenSurfaceCacheAllocator::allocate(bool p_sub_alloc, Size2i p_size, Allocation &r_out) {
	r_out = {};
	if (!p_sub_alloc) {
		if (!allocate_page(r_out.phys_page_coord)) {
			return false;
		}
		r_out.phys_atlas_rect = Rect2i(r_out.phys_page_coord * PAGE, Size2i(PAGE, PAGE));
		return true;
	}

	const int key = bin_key(p_size);
	ERR_FAIL_COND_V(key < 0, false);
	if (page_bin_lookup[key] == UINT8_MAX) {
		page_bin_lookup[key] = uint8_t(page_bins.size());
		page_bins.push_back({ p_size, {} });
	}
	PageBin &bin = page_bins[page_bin_lookup[key]];
	PageBinAllocation *page = nullptr;
	for (PageBinAllocation &entry : bin.pages) {
		if (entry.free_slots) {
			page = &entry;
			break;
		}
	}
	const Size2i slots = Size2i(PAGE, PAGE) / p_size;
	if (!page) {
		PageBinAllocation new_page;
		if (!allocate_page(new_page.coord)) {
			return false;
		}
		new_page.free_slots = slots.x * slots.y;
		bin.pages.push_back(new_page);
		page = &bin.pages[bin.pages.size() - 1];
	}

	const uint32_t index = take_free_bit(page->occupied, slots.x * slots.y);
	ERR_FAIL_COND_V(index == UINT32_MAX, false);
	--page->free_slots;
	r_out.phys_page_coord = page->coord;
	r_out.phys_atlas_rect = Rect2i(page->coord * PAGE + Point2i(index % slots.x, index / slots.x) * p_size, p_size);
	return true;
}

void LumenSurfaceCacheAllocator::free(bool p_sub_alloc, Size2i p_size, Point2i p_coord, const Rect2i &p_rect) {
	if (p_sub_alloc) {
		const int key = bin_key(p_size);
		ERR_FAIL_COND(key < 0 || page_bin_lookup[key] == UINT8_MAX);
		PageBin &bin = page_bins[page_bin_lookup[key]];
		uint32_t i = 0;
		while (i < bin.pages.size() && bin.pages[i].coord != p_coord) {
			++i;
		}
		ERR_FAIL_UNSIGNED_INDEX(i, bin.pages.size());
		PageBinAllocation &page = bin.pages[i];
		const Point2i offset = p_rect.position - p_coord * PAGE;
		const Point2i slot = offset / p_size;
		const Size2i slots = Size2i(PAGE, PAGE) / p_size;
		ERR_FAIL_COND(!Rect2i(Point2i(), slots).has_point(slot) || slot * p_size != offset || p_rect.size != p_size);
		const uint32_t index = slot.y * slots.x + slot.x;
		const uint32_t bit = 1u << (index % 32);
		ERR_FAIL_COND(!(page.occupied[index / 32] & bit));
		page.occupied[index / 32] &= ~bit;
		if (++page.free_slots < uint32_t(slots.x * slots.y)) {
			return;
		}
		bin.pages.remove_at_unordered(i);
	}
	free_page(p_coord);
}

bool LumenSurfaceCacheAllocator::is_space_available(const LumenMipMapDesc &p_desc, bool p_single_page) const {
	if (physical_page_free_count >= (p_single_page ? 1u : uint32_t(p_desc.size_in_pages.x * p_desc.size_in_pages.y))) {
		return true;
	}
	const int key = p_desc.sub_allocation ? bin_key(p_desc.page_resolution) : -1;
	if (key >= 0 && page_bin_lookup[key] != UINT8_MAX) {
		for (const PageBinAllocation &page : page_bins[page_bin_lookup[key]].pages) {
			if (page.free_slots) {
				return true;
			}
		}
	}
	return false;
}

LumenSurfaceCacheAllocator::Stats LumenSurfaceCacheAllocator::get_stats() const {
	Stats stats;
	stats.free_pages = physical_page_free_count;
	for (const PageBin &bin : page_bins) {
		uint32_t free_slots = 0;
		for (const PageBinAllocation &page : bin.pages) {
			free_slots += page.free_slots;
		}
		const uint32_t area = bin.element_size.x * bin.element_size.y;
		const uint32_t slots = PAGE * PAGE / area;
		const uint32_t pages = bin.pages.size();
		if (pages) {
			stats.bins.push_back({ bin.element_size, pages * slots - free_slots, pages });
			stats.bin_pages += pages;
			stats.bin_wasted_pages += free_slots / slots;
			stats.bin_free_texels += free_slots * area;
		}
	}
	return stats;
}

} // namespace RendererSceneRenderImplementation
