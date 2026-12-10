/**************************************************************************/
/*  yutrel_subsurface_profile_settings.h                                  */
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

#include "core/os/mutex.h"
#include "core/templates/safe_refcount.h"

namespace RendererSceneRenderImplementation {

// std430 layout shared with subsurface_burley.slang. RGB values are linear.
struct alignas(16) YutrelSubsurfaceProfileGPU {
	float mean_free_path_color[3] = { 1.0f, 0.25f, 0.12f };
	float mean_free_path_distance = 1.2f; // Centimeters.
	float scatter_tint[3] = { 1.0f, 1.0f, 1.0f };
	float world_unit_scale = 1.0f;
	float transmission_tint[3] = { 1.0f, 0.18f, 0.08f };
	float transmission_strength = 0.0f;
};

static_assert(sizeof(YutrelSubsurfaceProfileGPU) == 48);
static_assert(offsetof(YutrelSubsurfaceProfileGPU, mean_free_path_distance) == 12);
static_assert(offsetof(YutrelSubsurfaceProfileGPU, scatter_tint) == 16);
static_assert(offsetof(YutrelSubsurfaceProfileGPU, world_unit_scale) == 28);
static_assert(offsetof(YutrelSubsurfaceProfileGPU, transmission_tint) == 32);
static_assert(offsetof(YutrelSubsurfaceProfileGPU, transmission_strength) == 44);

class YutrelSubsurfaceProfileRegistry {
public:
	static constexpr int SLOT_COUNT = 256;

	static uint8_t allocate();
	static void update(uint8_t p_slot, const YutrelSubsurfaceProfileGPU &p_data);
	static void free_slot(uint8_t p_slot);
	static uint64_t copy_table(YutrelSubsurfaceProfileGPU p_out[SLOT_COUNT]);
	static uint64_t get_revision() { return revision.get(); }
	static bool has_transmission();

private:
	static inline Mutex mutex;
	static inline YutrelSubsurfaceProfileGPU profiles[SLOT_COUNT];
	static inline bool allocated[SLOT_COUNT] = { true }; // Slot zero is permanent.
	static inline SafeNumeric<uint64_t> revision{ 1 };
};

} // namespace RendererSceneRenderImplementation
