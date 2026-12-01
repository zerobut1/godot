/**************************************************************************/
/*  yutrel_subsurface_profile_settings.cpp                                */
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

#include "yutrel_subsurface_profile_settings.h"

#include "core/error/error_macros.h"

#include <cstring>

namespace RendererSceneRenderImplementation {

uint8_t YutrelSubsurfaceProfileRegistry::allocate() {
	{
		MutexLock lock(mutex);
		for (int i = 1; i < SLOT_COUNT; i++) {
			if (!allocated[i]) {
				allocated[i] = true;
				return i;
			}
		}
	}
	ERR_PRINT("All 255 Yutrel subsurface profile slots are in use. Using the built-in skin profile.");
	return 0;
}

void YutrelSubsurfaceProfileRegistry::update(uint8_t p_slot, const YutrelSubsurfaceProfileGPU &p_data) {
	if (p_slot == 0) {
		return;
	}
	MutexLock lock(mutex);
	ERR_FAIL_COND(!allocated[p_slot]);
	profiles[p_slot] = p_data;
	revision.increment();
}

void YutrelSubsurfaceProfileRegistry::free_slot(uint8_t p_slot) {
	if (p_slot == 0) {
		return;
	}
	MutexLock lock(mutex);
	ERR_FAIL_COND(!allocated[p_slot]);
	allocated[p_slot] = false;
	profiles[p_slot] = YutrelSubsurfaceProfileGPU();
	revision.increment();
}

uint64_t YutrelSubsurfaceProfileRegistry::copy_table(YutrelSubsurfaceProfileGPU p_out[SLOT_COUNT]) {
	MutexLock lock(mutex);
	memcpy(p_out, profiles, sizeof(profiles));
	return revision.get();
}

bool YutrelSubsurfaceProfileRegistry::has_transmission() {
	MutexLock lock(mutex);
	for (int i = 0; i < SLOT_COUNT; i++) {
		if (allocated[i] && profiles[i].transmission_strength > 0.0f) {
			return true;
		}
	}
	return false;
}

} // namespace RendererSceneRenderImplementation
