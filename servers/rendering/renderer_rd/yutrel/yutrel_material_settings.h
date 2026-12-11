/**************************************************************************/
/*  yutrel_material_settings.h                                            */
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

#include "yutrel_material_bridge.h"

#include "core/os/mutex.h"
#include "core/templates/hash_map.h"

#include <atomic>

namespace RendererSceneRenderImplementation {

struct YutrelMaterialSettings : YutrelCustomMaterialData {
	YutrelMaterialData data;
	RID textures[YutrelMaterialBridge::TEXTURE_COUNT]; // RenderingServer texture RIDs.
	int32_t render_priority = 0;
	bool albedo_srgb = true;

	static bool is_forward_settings(const YutrelMaterialSettings &p_settings) {
		return p_settings.custom_shader_rid.is_valid() && p_settings.render_config.domain == YutrelShaderDomain::FORWARD;
	}

	static bool is_decal_settings(const YutrelMaterialSettings &p_settings) {
		return p_settings.custom_shader_rid.is_valid() && p_settings.render_config.domain == YutrelShaderDomain::DECAL;
	}

	static bool has_forward_materials() {
		return forward_material_count.load(std::memory_order_relaxed) > 0;
	}

	static bool has_decal_materials() {
		return decal_material_count.load(std::memory_order_relaxed) > 0;
	}

	static bool get(RID p_rid, YutrelMaterialSettings &r_settings) {
		MutexLock lock(mutex);
		const YutrelMaterialSettings *settings = materials.getptr(p_rid);
		if (!settings) {
			return false;
		}
		r_settings = *settings;
		return true;
	}

	static void set(RID p_rid, const YutrelMaterialSettings &p_settings) {
		MutexLock lock(mutex);
		const YutrelMaterialSettings *existing = materials.getptr(p_rid);
		const bool was_forward = existing && is_forward_settings(*existing);
		const bool is_forward = is_forward_settings(p_settings);
		const bool was_decal = existing && is_decal_settings(*existing);
		const bool is_decal = is_decal_settings(p_settings);
		materials.insert(p_rid, p_settings);
		if (!was_forward && is_forward) {
			forward_material_count.fetch_add(1, std::memory_order_relaxed);
		} else if (was_forward && !is_forward) {
			forward_material_count.fetch_sub(1, std::memory_order_relaxed);
		}
		if (!was_decal && is_decal) {
			decal_material_count.fetch_add(1, std::memory_order_relaxed);
		} else if (was_decal && !is_decal) {
			decal_material_count.fetch_sub(1, std::memory_order_relaxed);
		}
		change_revision.fetch_add(1, std::memory_order_relaxed);
	}

	static void erase(RID p_rid) {
		MutexLock lock(mutex);
		const YutrelMaterialSettings *existing = materials.getptr(p_rid);
		if (existing) {
			if (is_forward_settings(*existing)) {
				forward_material_count.fetch_sub(1, std::memory_order_relaxed);
			}
			if (is_decal_settings(*existing)) {
				decal_material_count.fetch_sub(1, std::memory_order_relaxed);
			}
			materials.erase(p_rid);
			change_revision.fetch_add(1, std::memory_order_relaxed);
		}
	}

	static uint64_t get_change_revision() {
		return change_revision.load(std::memory_order_relaxed);
	}

private:
	static inline Mutex mutex;
	static inline HashMap<RID, YutrelMaterialSettings> materials;
	static inline std::atomic<uint64_t> change_revision{ 1 };
	static inline std::atomic<uint32_t> forward_material_count{ 0 };
	static inline std::atomic<uint32_t> decal_material_count{ 0 };
};

} // namespace RendererSceneRenderImplementation
