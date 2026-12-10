/**************************************************************************/
/*  yutrel_viewport_settings.h                                            */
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
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"
#include "core/templates/span.h"

#include <cstring>

namespace RendererSceneRenderImplementation {

// Mode values are shared with the viewport debug shaders.
enum class DebugViewMode : uint32_t {
	FINAL,
	ALBEDO,
	WORLD_NORMAL,
	ROUGHNESS,
	METALLIC,
	MATERIAL_AO,
	LIGHTING,
	DEPTH,
	SHADOW_MASK,
	CSM_CASCADES,
	PATH_TRACER,
	DDGI_INDIRECT,
	DDGI_PROBES,
	RTAO,
	RT_REFLECTION,
	RT_ALBEDO = 15,
	RT_WORLD_NORMAL = 16,
	RT_GEOMETRIC_NORMAL = 17,
	RT_ROUGHNESS = 18,
	RT_METALLIC = 19,
	RT_EMISSIVE = 20,
	RT_HIT_FACE = 21,
	MOTION_VECTORS = 22,
	LUMEN_OVERVIEW = 23,
	LUMEN_SURFACE_CACHE_ALBEDO = 24,
	LUMEN_SURFACE_CACHE_NORMAL = 25,
	LUMEN_SURFACE_CACHE_EMISSIVE = 26,
	LUMEN_SURFACE_CACHE_DIRECT = 27,
	LUMEN_SURFACE_CACHE_INDIRECT = 28,
	LUMEN_SURFACE_CACHE_FINAL = 29,
	LUMEN_MESH_CARDS = 30,
	LUMEN_SCREEN_PROBES = 31,
	LUMEN_RADIANCE_CACHE = 32,
	LUMEN_SHORT_RANGE_AO = 33,
	LUMEN_REFLECTIONS = 34,
	GBUFFER_CUSTOM_DATA = 35,
	SHADING_MODEL = 36,
	SUBSURFACE_DIFFUSE = 37,
	AUTO_EXPOSURE = 38,
};

inline bool is_rt_surface_debug_view(DebugViewMode p_mode) {
	return uint32_t(p_mode) >= uint32_t(DebugViewMode::RT_ALBEDO) && uint32_t(p_mode) <= uint32_t(DebugViewMode::RT_HIT_FACE);
}

struct DebugViewDescriptor {
	DebugViewMode mode;
	const char *label;
	const char *tooltip;
};

struct DebugViewSection {
	const char *title = nullptr;
	Span<const DebugViewDescriptor> views;
};

struct YutrelViewportSettings {
	DebugViewMode debug_view = DebugViewMode::FINAL;

	static YutrelViewportSettings get(RID p_render_target, DebugViewMode p_default = DebugViewMode::FINAL) {
		MutexLock lock(mutex);
		const YutrelViewportSettings *settings = settings_by_target.getptr(p_render_target);
		return settings ? *settings : YutrelViewportSettings{ p_default };
	}

	static void set(RID p_render_target, const YutrelViewportSettings &p_settings) {
		if (p_render_target.is_valid()) {
			MutexLock lock(mutex);
			settings_by_target.insert(p_render_target, p_settings);
		}
	}

	static void erase(RID p_render_target) {
		MutexLock lock(mutex);
		settings_by_target.erase(p_render_target);
	}

	// Titles, descriptors and their strings must have static lifetime.
	static void register_debug_view_section(const char *p_title, Span<const DebugViewDescriptor> p_views) {
		if (!p_title || p_views.is_empty()) {
			return;
		}
		MutexLock lock(mutex);
		for (DebugViewSection &section : debug_view_sections) {
			if (strcmp(section.title, p_title) == 0) {
				section.views = p_views;
				return;
			}
		}
		debug_view_sections.push_back({ p_title, p_views });
	}

	static LocalVector<DebugViewSection> get_debug_view_sections() {
		MutexLock lock(mutex);
		return LocalVector<DebugViewSection>(debug_view_sections);
	}

private:
	static inline LocalVector<DebugViewSection> debug_view_sections;
	static inline Mutex mutex;
	static inline HashMap<RID, YutrelViewportSettings> settings_by_target;
};

} // namespace RendererSceneRenderImplementation
