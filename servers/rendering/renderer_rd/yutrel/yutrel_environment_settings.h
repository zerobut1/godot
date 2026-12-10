/**************************************************************************/
/*  yutrel_environment_settings.h                                         */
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

#include "core/math/color.h"
#include "core/os/mutex.h"
#include "core/templates/hash_map.h"
#include "core/templates/rid.h"

namespace RendererSceneRenderImplementation {

// Mode values are shared with YutrelEnvironment and output.slang.
enum class ToneMappingMode : uint32_t {
	AGX,
	AGX_PUNCHY,
	ACES,
	NONE,
	ACES_NARKOWICZ,
};

enum class ShadowMode : uint32_t {
	CSM,
	RAY_TRACED,
};

enum class SkyMode : uint32_t {
	CONSTANT_COLOR,
	HDRI,
	ATMOSPHERE,
	CUSTOM_SHADER,
};

enum class SkyCustomIBLUpdateMode : uint32_t {
	ON_CHANGE,
	EVERY_FRAME,
};

enum class GIMode : uint32_t {
	OFF,
	DDGI,
	LUMEN,
};

enum class UpscalerMode : uint32_t {
	OFF,
	FSR2,
	DLSS,
};

enum class UpscalerQuality : uint32_t {
	NATIVE_AA,
	QUALITY,
	BALANCED,
	PERFORMANCE,
};

// Shared push constant prefix for ibl.slang and skybox.slang.
struct YutrelSkyParams {
	float intensity;
	float sin_rot;
	float cos_rot;
};

static_assert(sizeof(YutrelSkyParams) == 12);

struct YutrelSkyAtmosphereSettings {
	// Planet and atmosphere geometry (kilometers, Y-up, planet top at world Y = 0).
	float planet_radius_km = 6360.0f;
	float atmosphere_height_km = 60.0f;
	float altitude_offset_km = 0.0f;
	Color linear_ground_albedo = Color(0.4f, 0.4f, 0.4f);

	// Rayleigh scattering (UE 5.8.4 Earth default: (0.005802, 0.013558, 0.033100) / km).
	Color linear_rayleigh_scattering = Color(0.175287f, 0.409607f, 1.0f);
	float rayleigh_scattering_scale = 0.0331f;
	float rayleigh_scale_height_km = 8.0f;

	// Mie scattering and absorption (UE 5.8.4 Earth default: 0.003996 / km, 0.000444 / km, g = 0.8).
	Color linear_mie_scattering = Color(1.0f, 1.0f, 1.0f);
	float mie_scattering_scale = 0.003996f;
	Color linear_mie_absorption = Color(1.0f, 1.0f, 1.0f);
	float mie_absorption_scale = 0.000444f;
	float mie_anisotropy = 0.8f;
	float mie_scale_height_km = 1.2f;

	// Ozone absorption tent profile (UE 5.8.4 Earth default: (0.000650, 0.001881, 0.000085) / km).
	Color linear_ozone_absorption = Color(0.345561f, 1.0f, 0.045189f);
	float ozone_absorption_scale = 0.001881f;
	float ozone_tent_center_km = 25.0f;
	float ozone_tent_width_km = 15.0f;

	// Art direction, sun disc, and aerial perspective.
	float multi_scattering_factor = 1.0f;
	Color linear_sky_luminance_factor = Color(1.0f, 1.0f, 1.0f);
	bool sun_disc_enabled = true;
	float sun_disc_scale = 1.0f;
	float sun_disc_intensity = 1.0f;
	float aerial_perspective_view_distance_scale = 1.0f;
	float aerial_perspective_start_depth_km = 0.01f;
	float aerial_perspective_max_distance_km = 64.0f;
};

struct YutrelLumenSettings {
	int surface_cache_atlas_size = 4096;
	bool surface_cache_compress = true;
	float max_trace_distance = 200.0f;
	float scene_lighting_update_speed = 1.0f;
	float final_gather_quality = 1.0f;
	bool radiosity_enabled = true;
	bool radiance_cache_enabled = true;
	bool translucency_volume_enabled = true;
	bool screen_traces_enabled = true;
	bool short_range_ao_enabled = true;
	bool reflections_enabled = true;
	float reflection_max_roughness = 0.4f;
	float reflection_fade_length = 0.1f;
	bool reflection_hit_lighting = true;
	int reflection_max_bounces = 1;
	float diffuse_color_boost = 1.0f;
	float indirect_intensity = 1.0f;
	float sky_light_leaking = 0.0f;
};

struct YutrelEnvironmentSettings {
	ToneMappingMode tone_mapping = ToneMappingMode::AGX_PUNCHY;
	float exposure = 1.0f;
	SkyMode sky_mode = SkyMode::CONSTANT_COLOR;
	Color linear_sky_color = Color(0.08f, 0.08f, 0.08f);
	RID sky_texture_rid;
	RID sky_material_rid;
	SkyCustomIBLUpdateMode sky_custom_ibl_update = SkyCustomIBLUpdateMode::ON_CHANGE;
	float sky_intensity = 1.0f;
	float sky_rotation_radians = 0.0f;
	YutrelSkyAtmosphereSettings atmosphere;
	ShadowMode shadow_mode = ShadowMode::RAY_TRACED;
	int shadow_resolution = 2048;
	bool shadow_rt_half_resolution = true;
	int shadow_rt_samples = 1;
	GIMode gi_mode = GIMode::DDGI;
	YutrelLumenSettings lumen;
	bool rtao_enabled = true;
	bool rtao_half_resolution = true;
	float rtao_radius = 1.0f;
	float rtao_intensity = 1.0f;
	int rtao_samples = 1;
	bool rt_reflection_enabled = true;
	bool rt_reflection_half_resolution = true;
	float rt_reflection_max_roughness = 0.6f;
	int rt_reflection_samples = 1;
	UpscalerMode upscaler_mode = UpscalerMode::OFF;
	UpscalerQuality upscaler_quality = UpscalerQuality::NATIVE_AA;
	float upscaler_sharpness = 0.2f;
	bool dlss_ray_reconstruction = false;
	float vignette_intensity = 0.0f;
	float vignette_smoothness = 0.5f;
	bool debanding_enabled = true;
	bool auto_exposure_enabled = false;
	float auto_exposure_min_ev = -2.0f;
	float auto_exposure_max_ev = 2.0f;
	float auto_exposure_compensation = 0.0f;
	float auto_exposure_low_percent = 50.0f;
	float auto_exposure_high_percent = 95.0f;
	float auto_exposure_speed_up = 3.0f;
	float auto_exposure_speed_down = 1.5f;
	bool bloom_enabled = false;
	float bloom_intensity = 0.15f;
	float bloom_threshold = 1.0f;
	float bloom_soft_knee = 0.5f;
	float bloom_scatter = 0.65f;
	float grading_temperature = 0.0f;
	float grading_tint = 0.0f;
	float grading_contrast = 1.0f;
	float grading_saturation = 1.0f;
	Color grading_shadows = Color(1, 1, 1);
	Color grading_midtones = Color(1, 1, 1);
	Color grading_highlights = Color(1, 1, 1);
	RID grading_lut_rid;
	uint64_t grading_lut_revision = 0;
	float grading_lut_intensity = 1.0f;
	uint64_t revision = 0;

	static YutrelEnvironmentSettings get(RID p_environment) {
		if (p_environment.is_null()) {
			return {};
		}
		MutexLock lock(mutex);
		const YutrelEnvironmentSettings *settings = settings_by_environment.getptr(p_environment);
		return settings ? *settings : YutrelEnvironmentSettings();
	}

	static bool has(RID p_environment) {
		MutexLock lock(mutex);
		return settings_by_environment.has(p_environment);
	}

	static void set(RID p_environment, const YutrelEnvironmentSettings &p_settings) {
		MutexLock lock(mutex);
		settings_by_environment.insert(p_environment, p_settings)->value.revision = ++revision_counter;
	}

	static void erase(RID p_environment) {
		MutexLock lock(mutex);
		settings_by_environment.erase(p_environment);
	}

private:
	static inline uint64_t revision_counter = 0;
	static inline Mutex mutex;
	static inline HashMap<RID, YutrelEnvironmentSettings> settings_by_environment;
};

} // namespace RendererSceneRenderImplementation
