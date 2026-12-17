/**************************************************************************/
/*  environment_settings.h                                                */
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
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/os/mutex.h"
#include "core/templates/hash_map.h"
#include "core/templates/rid.h"

namespace yutrel {

// Mode values are shared with YutrelEnvironment and output.slang.
enum class ToneMappingMode : uint32_t {
	AGX,
	AGX_PUNCHY,
	ACES,
	NONE,
	ACES_NARKOWICZ,
};

enum class SubjectGradingShaper : uint32_t {
	TONEMAPPED_SRGB = 0,
	LINEAR_HDR_LOG2 = 1,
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

enum class CloudTraceResolution : uint32_t {
	QUARTER,
	FULL,
};

enum class GIMode : uint32_t {
	OFF,
	DDGI,
	LUMEN,
	PATH_TRACING,
};

enum class ForwardRTReflectionRate : uint8_t {
	AUTO = 0,
	FULL = 1,
	HALF = 2,
	QUARTER = 3,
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
struct SkyParams {
	float intensity;
	float sin_rot;
	float cos_rot;
};

static_assert(sizeof(SkyParams) == 12);

struct SkyAtmosphereSettings {
	// Planet and atmosphere geometry (kilometers, Y-up, planet top at world Y = 0).
	float planet_radius_km = 6360.0f;
	float atmosphere_height_km = 60.0f;
	float altitude_offset_km = 0.0f;
	Color linear_ground_albedo = Color(0.66518f, 0.66518f, 0.66518f).srgb_to_linear();

	// Rayleigh scattering (UE 5.9 Earth default: (0.005802, 0.013558, 0.033100) / km).
	Color linear_rayleigh_scattering = Color(0.45568f, 0.67234f, 1.0f).srgb_to_linear();
	float rayleigh_scattering_scale = 0.0331f;
	float rayleigh_scale_height_km = 8.0f;

	// Mie scattering and absorption (UE 5.9 Earth default: 0.003996 / km, 0.000444 / km, g = 0.8).
	Color linear_mie_scattering = Color(1.0f, 1.0f, 1.0f);
	float mie_scattering_scale = 0.003996f;
	Color linear_mie_absorption = Color(1.0f, 1.0f, 1.0f);
	float mie_absorption_scale = 0.000444f;
	float mie_anisotropy = 0.8f;
	float mie_scale_height_km = 1.2f;

	// Ozone absorption tent profile (UE 5.9 Earth default: (0.000650, 0.001881, 0.000085) / km).
	Color linear_ozone_absorption = Color(0.62260f, 1.0f, 0.23530f).srgb_to_linear();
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

struct VolumetricCloudSettings {
	bool enabled = false;
	float layer_bottom_km = 1.5f;
	float layer_height_km = 4.0f;
	float coverage = 0.52f;
	float type = 0.45f; // Stratus (0), cumulus (0.5), cumulonimbus (1).
	float density = 0.045f;
	float erosion_strength = 0.38f;
	float shape_scale = 1.0f;
	float detail_scale = 1.0f;
	Color linear_albedo = Color(0.95f, 0.95f, 0.96f).srgb_to_linear();

	float multi_scattering_contribution = 0.55f;
	float multi_scattering_occlusion = 0.5f;
	float multi_scattering_eccentricity = 0.5f;
	float phase_g1 = 0.8f;
	float phase_g2 = -0.3f;
	float phase_blend = 0.5f;
	float powder_strength = 0.35f;
	float ambient_intensity = 1.0f;
	float ground_bounce_intensity = 0.35f;

	Vector2 wind_velocity = Vector2(18.0f, 6.0f); // World XZ, m/s.
	RID weather_map_rid; // R = coverage, G = density, B = cloud type.
	uint64_t weather_map_revision = 0;
	float weather_scale_km = 40.0f;

	float max_trace_distance_km = 150.0f;
	CloudTraceResolution tracing_resolution = CloudTraceResolution::QUARTER;
	bool temporal_reprojection = true;
	float temporal_blend_weight = 0.9f;

	bool reflection_enabled = true;
	bool shadow_enabled = true;
	float shadow_strength = 0.75f;
	float shadow_extent_km = 20.0f;
	float aerial_perspective_scale = 1.0f;
};

struct FogLayerSettings {
	float density = 0.0f;
	float height_falloff = 0.2f;
	float height_offset = 0.0f;
};

struct FogSettings {
	bool enabled = false;

	// Dual-layer Exponential Height Fog (UE 5.9 FExponentialHeightFogData[2]).
	FogLayerSettings primary = { 0.02f, 0.2f, 0.0f };
	FogLayerSettings secondary = { 0.0f, 0.2f, 0.0f };
	Color linear_inscattering_color = Color(0.700f, 0.819f, 1.0f).srgb_to_linear();
	Color linear_directional_inscattering_color = Color(0.537f, 0.537f, 0.391f).srgb_to_linear();
	float directional_inscattering_exponent = 4.0f;
	float directional_inscattering_start_distance = 100.0f;
	float start_distance = 0.0f;
	float max_opacity = 1.0f;
	float cutoff_distance = 0.0f; // 0 = disabled (infinite).
	bool fog_affects_sky = true;

	// Froxel 3D Volumetric Fog.
	bool volumetric_enabled = false;
	bool volumetric_colored_transmittance = false; // false = single RGBA16F + ONE/SRC_ALPHA; true = 2x R11G11B10F + dualSrcBlend.
	int volumetric_grid_pixel_size = 8;
	int volumetric_depth_slices = 64;
	float volumetric_view_distance = 100.0f;
	float volumetric_depth_distribution_scale = 32.0f;
	bool volumetric_temporal_reprojection = true;
	float volumetric_temporal_history_weight = 0.9f;
	Color linear_volumetric_albedo = Color(1.0f, 1.0f, 1.0f);
	Color linear_volumetric_absorption_color = Color(0.0f, 0.0f, 0.0f);
	float volumetric_extinction_scale = 1.0f;
	Color linear_volumetric_emissive = Color(0.0f, 0.0f, 0.0f);
	float volumetric_scattering_distribution = 0.2f; // Henyey-Greenstein phase g.
	float volumetric_directional_intensity = 1.0f;
	float volumetric_local_light_intensity = 1.0f;
	float volumetric_indirect_intensity = 1.0f;

	// Optional 3D procedural noise modulation.
	float volumetric_noise_intensity = 0.0f;
	float volumetric_noise_scale = 0.05f;
	Vector3 volumetric_noise_wind_velocity = Vector3(0.5f, 0.0f, 0.2f);

	// Optional world-space 2D heightmap texture (terrain-following fog).
	RID volumetric_heightmap_rid;
	uint64_t volumetric_heightmap_revision = 0;
	Vector2 volumetric_heightmap_world_min_xz = Vector2(-500.0f, -500.0f);
	Vector2 volumetric_heightmap_world_max_xz = Vector2(500.0f, 500.0f);
	float volumetric_heightmap_scale = 100.0f;
	float volumetric_heightmap_offset = 0.0f;

	// Optional @domain(volumetric_fog) custom medium material.
	RID volumetric_material_rid;
};

struct LumenSettings {
	float world_cache_cell_density = 20.0f;
	int world_cache_path_downsample_factor = 8;
	int world_cache_max_bounces = 3;
	int world_cache_max_entries_log2 = 20;
	int world_cache_max_frames_accumulated = 16;
	int world_cache_max_frames_unused = 64;
	float world_cache_max_ray_intensity = 40.0f;
	int world_cache_max_local_light_candidate_samples = 16;
	bool world_cache_russian_roulette = true;
	bool world_cache_filter_lookup = true;
	float max_trace_distance = 200.0f;
	float final_gather_quality = 1.0f;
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

struct PathTracingSettings {
	int max_bounces = 3;
	int samples_per_pixel = 1;
	bool accumulate = false;
	float firefly_clamp = 20.0f;
};

struct DepthOfFieldSettings {
	bool enabled = false;
	float focus_distance = 5.0f;
	float fstop = 2.8f;
	float sensor_height_mm = 24.0f;
	float max_blur_radius = 16.0f; // Output pixels at 1080p height.
	int blade_count = 0; // 0-2 circular, 3-9 polygonal.
	float blade_rotation = 0.0f;
};

struct MotionBlurSettings {
	bool enabled = false;
	float amount = 0.5f; // Shutter angle divided by 360 degrees.
	float max_velocity_percent = 5.0f;
	int sample_count = 8; // Symmetric pairs, plus one center tap.
};

struct LensEffectsSettings {
	bool flare_enabled = false;
	float flare_intensity = 0.2f;
	float flare_threshold = 8.0f;
	int flare_ghost_count = 4;
	float flare_ghost_dispersal = 0.4f;
	float flare_halo_intensity = 0.25f;
	float flare_halo_radius = 0.55f;
	float flare_chromatic_shift = 0.01f;
	float chromatic_aberration = 0.0f;
	float film_grain_intensity = 0.0f;
	float film_grain_size = 1.0f;
};

struct EnvironmentSettings {
	ToneMappingMode tone_mapping = ToneMappingMode::AGX_PUNCHY;
	float exposure = 1.0f;
	SkyMode sky_mode = SkyMode::CONSTANT_COLOR;
	Color linear_sky_color = Color(0.22f, 0.25f, 0.30f).srgb_to_linear();
	RID sky_texture_rid;
	uint64_t sky_texture_revision = 0;
	RID sky_material_rid;
	SkyCustomIBLUpdateMode sky_custom_ibl_update = SkyCustomIBLUpdateMode::ON_CHANGE;
	float sky_intensity = 1.0f;
	float sky_rotation_radians = 0.0f;
	SkyAtmosphereSettings atmosphere;
	VolumetricCloudSettings clouds;
	FogSettings fog;
	ShadowMode shadow_mode = ShadowMode::RAY_TRACED;
	int shadow_resolution = 2048;
	bool shadow_rt_half_resolution = true;
	bool shadow_rt_half_resolution_when_upscaling = false;
	int shadow_rt_samples = 1;
	GIMode gi_mode = GIMode::LUMEN;
	LumenSettings lumen;
	PathTracingSettings path_tracing;
	bool rtao_enabled = true;
	bool rtao_half_resolution = true;
	float rtao_radius = 1.0f;
	float rtao_intensity = 1.0f;
	int rtao_samples = 1;
	bool rt_reflection_enabled = true;
	bool rt_reflection_half_resolution = true;
	ForwardRTReflectionRate forward_rt_reflection_rate = ForwardRTReflectionRate::AUTO;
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
	DepthOfFieldSettings dof;
	MotionBlurSettings motion_blur;
	LensEffectsSettings lens_effects;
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
	RID subject_grading_lut_rid;
	uint64_t subject_grading_lut_revision = 0;
	float subject_grading_lut_intensity = 1.0f;
	SubjectGradingShaper subject_grading_shaper = SubjectGradingShaper::TONEMAPPED_SRGB;
	float subject_grading_log_min_ev = -8.55017757f;
	float subject_grading_log_max_ev = 5.44982243f;
	uint64_t revision = 0;

	static EnvironmentSettings get(RID p_environment) {
		if (p_environment.is_null()) {
			return {};
		}
		MutexLock lock(mutex);
		const EnvironmentSettings *settings = settings_by_environment.getptr(p_environment);
		return settings ? *settings : EnvironmentSettings();
	}

	static bool has(RID p_environment) {
		MutexLock lock(mutex);
		return settings_by_environment.has(p_environment);
	}

	static void set(RID p_environment, const EnvironmentSettings &p_settings) {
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
	static inline HashMap<RID, EnvironmentSettings> settings_by_environment;
};

} // namespace yutrel
