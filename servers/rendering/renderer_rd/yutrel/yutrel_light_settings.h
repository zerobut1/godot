/**************************************************************************/
/*  yutrel_light_settings.h                                               */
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
#include "core/templates/hash_map.h"
#include "core/templates/rid.h"

#include <atomic>

namespace RendererSceneRenderImplementation {

struct YutrelLightSettings {
	RID light_function_material_rid;
	bool light_function_enabled = true;
	uint64_t revision = 0;

	static bool get(RID p_light_rid, YutrelLightSettings &r_settings) {
		MutexLock lock(mutex);
		const YutrelLightSettings *settings = lights.getptr(p_light_rid);
		if (!settings) {
			return false;
		}
		r_settings = *settings;
		return true;
	}

	static void set(RID p_light_rid, const YutrelLightSettings &p_settings) {
		MutexLock lock(mutex);
		lights.insert(p_light_rid, p_settings);
		change_revision.fetch_add(1, std::memory_order_relaxed);
	}

	static void erase(RID p_light_rid) {
		MutexLock lock(mutex);
		if (lights.erase(p_light_rid)) {
			change_revision.fetch_add(1, std::memory_order_relaxed);
		}
	}

	static uint64_t get_change_revision() {
		return change_revision.load(std::memory_order_relaxed);
	}

private:
	static inline Mutex mutex;
	static inline HashMap<RID, YutrelLightSettings> lights;
	static inline std::atomic<uint64_t> change_revision{ 1 };
};

} // namespace RendererSceneRenderImplementation
