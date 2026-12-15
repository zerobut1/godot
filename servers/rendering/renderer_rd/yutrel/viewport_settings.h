/**************************************************************************/
/*  viewport_settings.h                                                   */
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
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/rid.h"

namespace yutrel {

// Dense contiguous mode IDs (0..30) ordered in Lumen-first (D-019) category order.
// Shared with YutrelEnvironment::DebugViewMode and viewport debug shaders.
enum class DebugViewMode : uint32_t {
	// Output
	FINAL = 0,
	AUTO_EXPOSURE = 1,
	// Lumen
	LUMEN_OVERVIEW = 2,
	LUMEN_SCREEN_PROBES = 3,
	LUMEN_RADIANCE_CACHE = 4,
	LUMEN_REFLECTIONS = 5,
	LUMEN_SHORT_RANGE_AO = 6,
	// Lighting & Shadows
	LIGHTING = 7,
	SHADOW_MASK = 8,
	CSM_CASCADES = 9,
	SUBSURFACE_DIFFUSE = 10,
	// G-Buffer
	ALBEDO = 11,
	WORLD_NORMAL = 12,
	ROUGHNESS = 13,
	METALLIC = 14,
	MATERIAL_AO = 15,
	SHADING_MODEL = 16,
	GBUFFER_CUSTOM_DATA = 17,
	DEPTH = 18,
	MOTION_VECTORS = 19,
	// RT Surface
	RT_ALBEDO = 20,
	RT_WORLD_NORMAL = 21,
	RT_GEOMETRIC_NORMAL = 22,
	RT_ROUGHNESS = 23,
	RT_METALLIC = 24,
	RT_EMISSIVE = 25,
	RT_HIT_FACE = 26,
	// Fallback GI (DDGI / Standalone RT)
	DDGI_INDIRECT = 27,
	DDGI_PROBES = 28,
	RTAO = 29,
	RT_REFLECTION = 30,

	MAX = 31,
};

enum class DebugViewCategory : uint8_t {
	OUTPUT,
	LUMEN,
	LIGHTING_AND_SHADOWS,
	GBUFFER,
	RT_SURFACE,
	FALLBACK_GI,
};

inline constexpr const char *debug_view_category_title(DebugViewCategory p_category) {
	switch (p_category) {
		case DebugViewCategory::OUTPUT:
			return TTRC("Output");
		case DebugViewCategory::LUMEN:
			return TTRC("Lumen");
		case DebugViewCategory::LIGHTING_AND_SHADOWS:
			return TTRC("Lighting & Shadows");
		case DebugViewCategory::GBUFFER:
			return TTRC("G-Buffer");
		case DebugViewCategory::RT_SURFACE:
			return TTRC("RT Surface");
		case DebugViewCategory::FALLBACK_GI:
			return TTRC("Fallback GI (DDGI / Standalone RT)");
	}
	return "";
}

enum class DebugViewOutputRoute : uint8_t {
	TONEMAP_FINAL,      // FINAL, AUTO_EXPOSURE, DDGI_PROBES
	DEBUG_VIEW_PASS,    // debug_view.slang
	RT_SURFACE_PASS,    // rt_debug_view.slang
	PROVIDER_VISUALIZE, // active_provider->render_debug_view() (Lumen views + DDGI_INDIRECT; clears black if unhandled)
};

struct DebugViewTraits {
	DebugViewMode mode;
	DebugViewCategory category;
	DebugViewOutputRoute output_route;
	const char *label;
	const char *tooltip;
	bool requires_hwrt = false;                     // RT_ALBEDO..RT_HIT_FACE
	bool bypasses_deferred_lighting = false;        // RT_ALBEDO..RT_HIT_FACE (skips decals/HZB/sky/history; resets history on toggle)
	bool allow_upscaler = false;                    // FINAL, AUTO_EXPOSURE
	bool full_post_and_sky = false;                 // FINAL, AUTO_EXPOSURE, DDGI_PROBES
	bool evaluates_lighting = false;                // FINAL, AUTO_EXPOSURE, DDGI_PROBES, LIGHTING, SUBSURFACE_DIFFUSE
	bool evaluates_forward_and_transparent = false; // FINAL, AUTO_EXPOSURE, DDGI_PROBES, LIGHTING (false for SUBSURFACE_DIFFUSE)
	bool neutralizes_base_emission = false;         // LIGHTING
	bool requires_motion_vectors = false;           // MOTION_VECTORS
	bool evaluates_shadow_mask = false;             // SHADOW_MASK
	bool forces_csm_cascades = false;               // CSM_CASCADES
	bool auto_exposure_overlay = false;             // AUTO_EXPOSURE
	bool provider_post_overlay = false;             // DDGI_PROBES (calls active_provider->render_post_tonemap_overlay)
	bool copy_output_depth = false;                 // DDGI_PROBES
};

inline constexpr DebugViewTraits DEBUG_VIEW_TRAITS[uint32_t(DebugViewMode::MAX)] = {
	// Output (0..1)
	{ DebugViewMode::FINAL, DebugViewCategory::OUTPUT, DebugViewOutputRoute::TONEMAP_FINAL, TTRC("Final"), "",
			false, false, /*allow_upscaler=*/true, /*full_post_and_sky=*/true, /*evaluates_lighting=*/true, /*evaluates_forward_and_transparent=*/true },
	{ DebugViewMode::AUTO_EXPOSURE, DebugViewCategory::OUTPUT, DebugViewOutputRoute::TONEMAP_FINAL, TTRC("Auto Exposure Histogram"),
			TTRC("Overlays the 256-bin log2 luminance histogram, metering percentile window, EV clamp bounds, and live adapted EV."),
			false, false, /*allow_upscaler=*/true, /*full_post_and_sky=*/true, /*evaluates_lighting=*/true, /*evaluates_forward_and_transparent=*/true,
			false, false, false, false, /*auto_exposure_overlay=*/true },

	// Lumen (2..6)
	{ DebugViewMode::LUMEN_OVERVIEW, DebugViewCategory::LUMEN, DebugViewOutputRoute::PROVIDER_VISUALIZE, TTRC("Overview"),
			TTRC("Shows World Cache lighting. Magenta marks hash collisions and yellow marks missing cells.") },
	{ DebugViewMode::LUMEN_SCREEN_PROBES, DebugViewCategory::LUMEN, DebugViewOutputRoute::PROVIDER_VISUALIZE, TTRC("Screen Probes"),
			TTRC("Shows interpolated Screen Probe irradiance with adaptive probe placements highlighted.") },
	{ DebugViewMode::LUMEN_RADIANCE_CACHE, DebugViewCategory::LUMEN, DebugViewOutputRoute::PROVIDER_VISUALIZE, TTRC("Radiance Cache"),
			TTRC("Visualizes active world-space Radiance Cache probes as directional radiance spheres.") },
	{ DebugViewMode::LUMEN_REFLECTIONS, DebugViewCategory::LUMEN, DebugViewOutputRoute::PROVIDER_VISUALIZE, TTRC("Reflections"),
			TTRC("Shows tone-mapped Lumen Reflections specular radiance within the roughness fade range.") },
	{ DebugViewMode::LUMEN_SHORT_RANGE_AO, DebugViewCategory::LUMEN, DebugViewOutputRoute::PROVIDER_VISUALIZE, TTRC("Short Range AO"),
			TTRC("Shows screen-space horizon-searched Short Range Ambient Occlusion.") },

	// Lighting & Shadows (7..10)
	{ DebugViewMode::LIGHTING, DebugViewCategory::LIGHTING_AND_SHADOWS, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("Lighting"),
			TTRC("Shows directional, local, and indirect light contributions."),
			false, false, false, false, /*evaluates_lighting=*/true, /*evaluates_forward_and_transparent=*/true, /*neutralizes_base_emission=*/true },
	{ DebugViewMode::SHADOW_MASK, DebugViewCategory::LIGHTING_AND_SHADOWS, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("Shadow Mask"), "",
			false, false, false, false, false, false, false, false, /*evaluates_shadow_mask=*/true },
	{ DebugViewMode::CSM_CASCADES, DebugViewCategory::LIGHTING_AND_SHADOWS, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("CSM Cascades"), "",
			false, false, false, false, false, false, false, false, false, /*forces_csm_cascades=*/true },
	{ DebugViewMode::SUBSURFACE_DIFFUSE, DebugViewCategory::LIGHTING_AND_SHADOWS, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("Subsurface Diffuse"),
			TTRC("Shows the pre-scattering split diffuse buffer for Subsurface Profile surfaces."),
			false, false, false, false, /*evaluates_lighting=*/true },

	// G-Buffer (11..19)
	{ DebugViewMode::ALBEDO, DebugViewCategory::GBUFFER, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("Base Color"), "" },
	{ DebugViewMode::WORLD_NORMAL, DebugViewCategory::GBUFFER, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("World Normal"), "" },
	{ DebugViewMode::ROUGHNESS, DebugViewCategory::GBUFFER, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("Roughness"), "" },
	{ DebugViewMode::METALLIC, DebugViewCategory::GBUFFER, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("Metallic"), "" },
	{ DebugViewMode::MATERIAL_AO, DebugViewCategory::GBUFFER, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("Material AO"), "" },
	{ DebugViewMode::SHADING_MODEL, DebugViewCategory::GBUFFER, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("Shading Model"), "" },
	{ DebugViewMode::GBUFFER_CUSTOM_DATA, DebugViewCategory::GBUFFER, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("G-Buffer Custom Data (RGB)"), "" },
	{ DebugViewMode::DEPTH, DebugViewCategory::GBUFFER, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("Depth"), "" },
	{ DebugViewMode::MOTION_VECTORS, DebugViewCategory::GBUFFER, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("Motion Vectors"), "",
			false, false, false, false, false, false, false, /*requires_motion_vectors=*/true },

	// RT Surface (20..26)
	{ DebugViewMode::RT_ALBEDO, DebugViewCategory::RT_SURFACE, DebugViewOutputRoute::RT_SURFACE_PASS, TTRC("RT Base Color"), "",
			/*requires_hwrt=*/true, /*bypasses_deferred_lighting=*/true },
	{ DebugViewMode::RT_WORLD_NORMAL, DebugViewCategory::RT_SURFACE, DebugViewOutputRoute::RT_SURFACE_PASS, TTRC("RT Shading Normal"), "",
			/*requires_hwrt=*/true, /*bypasses_deferred_lighting=*/true },
	{ DebugViewMode::RT_GEOMETRIC_NORMAL, DebugViewCategory::RT_SURFACE, DebugViewOutputRoute::RT_SURFACE_PASS, TTRC("RT Geometric Normal"), "",
			/*requires_hwrt=*/true, /*bypasses_deferred_lighting=*/true },
	{ DebugViewMode::RT_ROUGHNESS, DebugViewCategory::RT_SURFACE, DebugViewOutputRoute::RT_SURFACE_PASS, TTRC("RT Roughness"), "",
			/*requires_hwrt=*/true, /*bypasses_deferred_lighting=*/true },
	{ DebugViewMode::RT_METALLIC, DebugViewCategory::RT_SURFACE, DebugViewOutputRoute::RT_SURFACE_PASS, TTRC("RT Metallic"), "",
			/*requires_hwrt=*/true, /*bypasses_deferred_lighting=*/true },
	{ DebugViewMode::RT_EMISSIVE, DebugViewCategory::RT_SURFACE, DebugViewOutputRoute::RT_SURFACE_PASS, TTRC("RT Emissive"), "",
			/*requires_hwrt=*/true, /*bypasses_deferred_lighting=*/true },
	{ DebugViewMode::RT_HIT_FACE, DebugViewCategory::RT_SURFACE, DebugViewOutputRoute::RT_SURFACE_PASS, TTRC("RT Hit & Facing"),
			TTRC("Green: front face, Yellow: double-sided back face, Red: single-sided back face, Black: miss."),
			/*requires_hwrt=*/true, /*bypasses_deferred_lighting=*/true },

	// Fallback GI (DDGI / Standalone RT) (27..30)
	{ DebugViewMode::DDGI_INDIRECT, DebugViewCategory::FALLBACK_GI, DebugViewOutputRoute::PROVIDER_VISUALIZE, TTRC("DDGI Indirect"),
			TTRC("Shows DDGI probe diffuse irradiance (applies when GI Mode is DDGI).") },
	{ DebugViewMode::DDGI_PROBES, DebugViewCategory::FALLBACK_GI, DebugViewOutputRoute::TONEMAP_FINAL, TTRC("DDGI Probes"),
			TTRC("Overlays active DDGI probe irradiance spheres (applies when GI Mode is DDGI)."),
			false, false, false, /*full_post_and_sky=*/true, /*evaluates_lighting=*/true, /*evaluates_forward_and_transparent=*/true,
			false, false, false, false, false, /*provider_post_overlay=*/true, /*copy_output_depth=*/true },
	{ DebugViewMode::RTAO, DebugViewCategory::FALLBACK_GI, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("RTAO"),
			TTRC("Shows standalone Ray-Traced Ambient Occlusion (applies when GI Mode is Off or DDGI).") },
	{ DebugViewMode::RT_REFLECTION, DebugViewCategory::FALLBACK_GI, DebugViewOutputRoute::DEBUG_VIEW_PASS, TTRC("RT Reflection"),
			TTRC("Shows standalone Ray-Traced Reflections (applies when GI Mode is Off or DDGI).") },
};

constexpr bool _validate_debug_view_traits_table() {
	for (uint32_t i = 0; i < uint32_t(DebugViewMode::MAX); i++) {
		if (uint32_t(DEBUG_VIEW_TRAITS[i].mode) != i) {
			return false;
		}
	}
	return true;
}
static_assert(_validate_debug_view_traits_table(), "DEBUG_VIEW_TRAITS indices must match DebugViewMode enum values.");

inline constexpr const DebugViewTraits &get_debug_view_traits(DebugViewMode p_mode) {
	const uint32_t index = uint32_t(p_mode) < uint32_t(DebugViewMode::MAX) ? uint32_t(p_mode) : 0u;
	return DEBUG_VIEW_TRAITS[index];
}

inline constexpr bool is_rt_surface_debug_view(DebugViewMode p_mode) {
	return get_debug_view_traits(p_mode).output_route == DebugViewOutputRoute::RT_SURFACE_PASS;
}

struct ViewportSettings {
	DebugViewMode debug_view = DebugViewMode::FINAL;

	static ViewportSettings get(RID p_render_target, DebugViewMode p_default = DebugViewMode::FINAL) {
		MutexLock lock(mutex);
		const ViewportSettings *settings = settings_by_target.getptr(p_render_target);
		return settings ? *settings : ViewportSettings{ p_default };
	}

	static void set(RID p_render_target, const ViewportSettings &p_settings) {
		if (p_render_target.is_valid()) {
			const DebugViewMode mode = uint32_t(p_settings.debug_view) < uint32_t(DebugViewMode::MAX)
					? p_settings.debug_view
					: DebugViewMode::FINAL;
			MutexLock lock(mutex);
			settings_by_target.insert(p_render_target, ViewportSettings{ mode });
		}
	}

	static void erase(RID p_render_target) {
		MutexLock lock(mutex);
		settings_by_target.erase(p_render_target);
	}

private:
	static inline Mutex mutex;
	static inline HashMap<RID, ViewportSettings> settings_by_target;
};

} // namespace yutrel
