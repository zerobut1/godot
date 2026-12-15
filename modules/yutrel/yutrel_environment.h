/**************************************************************************/
/*  yutrel_environment.h                                                  */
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

#include "scene/main/node.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/environment.h"
#include "scene/resources/texture.h"
#include "servers/rendering/renderer_rd/yutrel/environment_settings.h"
#include "yutrel_material.h"

class YutrelEnvironment : public Node {
	GDCLASS(YutrelEnvironment, Node);

public:
	enum UpscalerMode {
		UPSCALER_MODE_OFF,
		UPSCALER_MODE_FSR2,
		UPSCALER_MODE_DLSS,
	};

	enum UpscalerQuality {
		UPSCALER_QUALITY_NATIVE_AA,
		UPSCALER_QUALITY_QUALITY,
		UPSCALER_QUALITY_BALANCED,
		UPSCALER_QUALITY_PERFORMANCE,
	};

	void set_upscaler_mode(UpscalerMode p_value);
	UpscalerMode get_upscaler_mode() const { return upscaler_mode; }

	void set_upscaler_quality(UpscalerQuality p_value);
	UpscalerQuality get_upscaler_quality() const { return upscaler_quality; }

	void set_upscaler_sharpness(float p_value);
	float get_upscaler_sharpness() const { return upscaler_sharpness; }
	void set_upscaler_dlss_ray_reconstruction(bool p_enabled);
	bool get_upscaler_dlss_ray_reconstruction() const { return upscaler_dlss_ray_reconstruction; }
	static bool is_dlss_available();
	static bool is_dlss_ray_reconstruction_available();

	enum DebugViewMode {
		DEBUG_VIEW_FINAL = 0,
		DEBUG_VIEW_AUTO_EXPOSURE = 1,
		DEBUG_VIEW_LUMEN_OVERVIEW = 2,
		DEBUG_VIEW_LUMEN_SCREEN_PROBES = 3,
		DEBUG_VIEW_LUMEN_RADIANCE_CACHE = 4,
		DEBUG_VIEW_LUMEN_REFLECTIONS = 5,
		DEBUG_VIEW_LUMEN_SHORT_RANGE_AO = 6,
		DEBUG_VIEW_LIGHTING = 7,
		DEBUG_VIEW_SHADOW_MASK = 8,
		DEBUG_VIEW_CSM_CASCADES = 9,
		DEBUG_VIEW_SUBSURFACE_DIFFUSE = 10,
		DEBUG_VIEW_ALBEDO = 11,
		DEBUG_VIEW_WORLD_NORMAL = 12,
		DEBUG_VIEW_ROUGHNESS = 13,
		DEBUG_VIEW_METALLIC = 14,
		DEBUG_VIEW_MATERIAL_AO = 15,
		DEBUG_VIEW_SHADING_MODEL = 16,
		DEBUG_VIEW_GBUFFER_CUSTOM_DATA = 17,
		DEBUG_VIEW_DEPTH = 18,
		DEBUG_VIEW_MOTION_VECTORS = 19,
		DEBUG_VIEW_RT_ALBEDO = 20,
		DEBUG_VIEW_RT_WORLD_NORMAL = 21,
		DEBUG_VIEW_RT_GEOMETRIC_NORMAL = 22,
		DEBUG_VIEW_RT_ROUGHNESS = 23,
		DEBUG_VIEW_RT_METALLIC = 24,
		DEBUG_VIEW_RT_EMISSIVE = 25,
		DEBUG_VIEW_RT_HIT_FACE = 26,
		DEBUG_VIEW_DDGI_INDIRECT = 27,
		DEBUG_VIEW_DDGI_PROBES = 28,
		DEBUG_VIEW_RTAO = 29,
		DEBUG_VIEW_RT_REFLECTION = 30,
		DEBUG_VIEW_MAX = 31,
	};

	static void set_viewport_debug_view(RID p_viewport, DebugViewMode p_mode);
	static DebugViewMode get_viewport_debug_view(RID p_viewport);

	enum ShadowMode {
		SHADOW_MODE_CSM,
		SHADOW_MODE_RAY_TRACED,
	};

	enum SkyMode {
		SKY_MODE_CONSTANT_COLOR,
		SKY_MODE_HDRI,
		SKY_MODE_ATMOSPHERE,
		SKY_MODE_CUSTOM_SHADER,
	};

	enum SkyCustomIBLUpdate {
		SKY_CUSTOM_IBL_UPDATE_ON_CHANGE,
		SKY_CUSTOM_IBL_UPDATE_EVERY_FRAME,
	};

	enum CloudTraceResolution {
		CLOUD_TRACE_QUARTER,
		CLOUD_TRACE_FULL,
	};

	enum GIMode {
		GI_MODE_OFF,
		GI_MODE_DDGI,
		GI_MODE_LUMEN,
		GI_MODE_PATH_TRACING,
	};

	enum ForwardRTReflectionRate {
		FORWARD_RT_REFLECTION_RATE_AUTO,
		FORWARD_RT_REFLECTION_RATE_FULL,
		FORWARD_RT_REFLECTION_RATE_HALF,
		FORWARD_RT_REFLECTION_RATE_QUARTER,
	};

	enum ToneMapping {
		TONE_MAPPING_AGX,
		TONE_MAPPING_AGX_PUNCHY,
		TONE_MAPPING_ACES,
		TONE_MAPPING_NONE,
		TONE_MAPPING_ACES_NARKOWICZ,
	};

	void set_shadow_mode(ShadowMode p_mode);
	ShadowMode get_shadow_mode() const { return shadow_mode; }

	void set_shadow_rt_half_resolution(bool p_enabled);
	bool get_shadow_rt_half_resolution() const { return shadow_rt_half_resolution; }

	void set_shadow_rt_half_resolution_when_upscaling(bool p_enabled);
	bool get_shadow_rt_half_resolution_when_upscaling() const { return shadow_rt_half_resolution_when_upscaling; }

	void set_shadow_rt_samples(int p_samples);
	int get_shadow_rt_samples() const { return shadow_rt_samples; }

	void set_shadow_resolution(int p_resolution);
	int get_shadow_resolution() const { return shadow_resolution; }

	void set_sky_mode(SkyMode p_mode);
	SkyMode get_sky_mode() const { return sky_mode; }

	void set_sky_color(const Color &p_color);
	Color get_sky_color() const { return sky_color; }

	void set_sky_texture(const Ref<Texture2D> &p_texture);
	Ref<Texture2D> get_sky_texture() const { return sky_texture; }

	void set_sky_material(const Ref<YutrelMaterial> &p_material);
	Ref<YutrelMaterial> get_sky_material() const { return sky_material; }

	void set_sky_custom_ibl_update(SkyCustomIBLUpdate p_mode);
	SkyCustomIBLUpdate get_sky_custom_ibl_update() const { return sky_custom_ibl_update; }

	void set_sky_intensity(float p_intensity);
	float get_sky_intensity() const { return sky_intensity; }

	void set_sky_rotation(float p_degrees);
	float get_sky_rotation() const { return sky_rotation; }

	void set_atmosphere_planet_radius_km(float p_value);
	float get_atmosphere_planet_radius_km() const { return atmosphere_planet_radius_km; }
	void set_atmosphere_height_km(float p_value);
	float get_atmosphere_height_km() const { return atmosphere_height_km; }
	void set_atmosphere_altitude_offset_km(float p_value);
	float get_atmosphere_altitude_offset_km() const { return atmosphere_altitude_offset_km; }
	void set_atmosphere_ground_albedo(const Color &p_value);
	Color get_atmosphere_ground_albedo() const { return atmosphere_ground_albedo; }
	void set_atmosphere_rayleigh_scattering(const Color &p_value);
	Color get_atmosphere_rayleigh_scattering() const { return atmosphere_rayleigh_scattering; }
	void set_atmosphere_rayleigh_scattering_scale(float p_value);
	float get_atmosphere_rayleigh_scattering_scale() const { return atmosphere_rayleigh_scattering_scale; }
	void set_atmosphere_rayleigh_scale_height_km(float p_value);
	float get_atmosphere_rayleigh_scale_height_km() const { return atmosphere_rayleigh_scale_height_km; }
	void set_atmosphere_mie_scattering(const Color &p_value);
	Color get_atmosphere_mie_scattering() const { return atmosphere_mie_scattering; }
	void set_atmosphere_mie_scattering_scale(float p_value);
	float get_atmosphere_mie_scattering_scale() const { return atmosphere_mie_scattering_scale; }
	void set_atmosphere_mie_absorption(const Color &p_value);
	Color get_atmosphere_mie_absorption() const { return atmosphere_mie_absorption; }
	void set_atmosphere_mie_absorption_scale(float p_value);
	float get_atmosphere_mie_absorption_scale() const { return atmosphere_mie_absorption_scale; }
	void set_atmosphere_mie_anisotropy(float p_value);
	float get_atmosphere_mie_anisotropy() const { return atmosphere_mie_anisotropy; }
	void set_atmosphere_mie_scale_height_km(float p_value);
	float get_atmosphere_mie_scale_height_km() const { return atmosphere_mie_scale_height_km; }
	void set_atmosphere_ozone_absorption(const Color &p_value);
	Color get_atmosphere_ozone_absorption() const { return atmosphere_ozone_absorption; }
	void set_atmosphere_ozone_absorption_scale(float p_value);
	float get_atmosphere_ozone_absorption_scale() const { return atmosphere_ozone_absorption_scale; }
	void set_atmosphere_ozone_tent_center_km(float p_value);
	float get_atmosphere_ozone_tent_center_km() const { return atmosphere_ozone_tent_center_km; }
	void set_atmosphere_ozone_tent_width_km(float p_value);
	float get_atmosphere_ozone_tent_width_km() const { return atmosphere_ozone_tent_width_km; }
	void set_atmosphere_multi_scattering_factor(float p_value);
	float get_atmosphere_multi_scattering_factor() const { return atmosphere_multi_scattering_factor; }
	void set_atmosphere_sky_luminance_factor(const Color &p_value);
	Color get_atmosphere_sky_luminance_factor() const { return atmosphere_sky_luminance_factor; }
	void set_atmosphere_sun_disc_enabled(bool p_value);
	bool get_atmosphere_sun_disc_enabled() const { return atmosphere_sun_disc_enabled; }
	void set_atmosphere_sun_disc_scale(float p_value);
	float get_atmosphere_sun_disc_scale() const { return atmosphere_sun_disc_scale; }
	void set_atmosphere_sun_disc_intensity(float p_value);
	float get_atmosphere_sun_disc_intensity() const { return atmosphere_sun_disc_intensity; }
	void set_atmosphere_aerial_perspective_view_distance_scale(float p_value);
	float get_atmosphere_aerial_perspective_view_distance_scale() const { return atmosphere_aerial_perspective_view_distance_scale; }
	void set_atmosphere_aerial_perspective_start_depth_km(float p_value);
	float get_atmosphere_aerial_perspective_start_depth_km() const { return atmosphere_aerial_perspective_start_depth_km; }
	void set_atmosphere_aerial_perspective_max_distance_km(float p_value);
	float get_atmosphere_aerial_perspective_max_distance_km() const { return atmosphere_aerial_perspective_max_distance_km; }

	void set_cloud_enabled(bool p_value);
	bool get_cloud_enabled() const { return clouds.enabled; }
	void set_cloud_layer_bottom_km(float p_value);
	float get_cloud_layer_bottom_km() const { return clouds.layer_bottom_km; }
	void set_cloud_layer_height_km(float p_value);
	float get_cloud_layer_height_km() const { return clouds.layer_height_km; }
	void set_cloud_coverage(float p_value);
	float get_cloud_coverage() const { return clouds.coverage; }
	void set_cloud_type(float p_value);
	float get_cloud_type() const { return clouds.type; }
	void set_cloud_density(float p_value);
	float get_cloud_density() const { return clouds.density; }
	void set_cloud_erosion_strength(float p_value);
	float get_cloud_erosion_strength() const { return clouds.erosion_strength; }
	void set_cloud_shape_scale(float p_value);
	float get_cloud_shape_scale() const { return clouds.shape_scale; }
	void set_cloud_detail_scale(float p_value);
	float get_cloud_detail_scale() const { return clouds.detail_scale; }
	void set_cloud_albedo(const Color &p_value);
	Color get_cloud_albedo() const { return cloud_albedo; }
	void set_cloud_multi_scattering_contribution(float p_value);
	float get_cloud_multi_scattering_contribution() const { return clouds.multi_scattering_contribution; }
	void set_cloud_multi_scattering_occlusion(float p_value);
	float get_cloud_multi_scattering_occlusion() const { return clouds.multi_scattering_occlusion; }
	void set_cloud_multi_scattering_eccentricity(float p_value);
	float get_cloud_multi_scattering_eccentricity() const { return clouds.multi_scattering_eccentricity; }
	void set_cloud_phase_g1(float p_value);
	float get_cloud_phase_g1() const { return clouds.phase_g1; }
	void set_cloud_phase_g2(float p_value);
	float get_cloud_phase_g2() const { return clouds.phase_g2; }
	void set_cloud_phase_blend(float p_value);
	float get_cloud_phase_blend() const { return clouds.phase_blend; }
	void set_cloud_powder_strength(float p_value);
	float get_cloud_powder_strength() const { return clouds.powder_strength; }
	void set_cloud_ambient_intensity(float p_value);
	float get_cloud_ambient_intensity() const { return clouds.ambient_intensity; }
	void set_cloud_ground_bounce_intensity(float p_value);
	float get_cloud_ground_bounce_intensity() const { return clouds.ground_bounce_intensity; }
	void set_cloud_wind_velocity(const Vector2 &p_value);
	Vector2 get_cloud_wind_velocity() const { return clouds.wind_velocity; }
	void set_cloud_weather_map(const Ref<Texture2D> &p_value);
	Ref<Texture2D> get_cloud_weather_map() const { return cloud_weather_map; }
	void set_cloud_weather_scale_km(float p_value);
	float get_cloud_weather_scale_km() const { return clouds.weather_scale_km; }
	void set_cloud_max_trace_distance_km(float p_value);
	float get_cloud_max_trace_distance_km() const { return clouds.max_trace_distance_km; }
	void set_cloud_tracing_resolution(CloudTraceResolution p_value);
	CloudTraceResolution get_cloud_tracing_resolution() const { return CloudTraceResolution(clouds.tracing_resolution); }
	void set_cloud_temporal_reprojection(bool p_value);
	bool get_cloud_temporal_reprojection() const { return clouds.temporal_reprojection; }
	void set_cloud_temporal_blend_weight(float p_value);
	float get_cloud_temporal_blend_weight() const { return clouds.temporal_blend_weight; }
	void set_cloud_reflection_enabled(bool p_value);
	bool get_cloud_reflection_enabled() const { return clouds.reflection_enabled; }
	void set_cloud_shadow_enabled(bool p_value);
	bool get_cloud_shadow_enabled() const { return clouds.shadow_enabled; }
	void set_cloud_shadow_strength(float p_value);
	float get_cloud_shadow_strength() const { return clouds.shadow_strength; }
	void set_cloud_shadow_extent_km(float p_value);
	float get_cloud_shadow_extent_km() const { return clouds.shadow_extent_km; }
	void set_cloud_aerial_perspective_scale(float p_value);
	float get_cloud_aerial_perspective_scale() const { return clouds.aerial_perspective_scale; }

	void set_fog_enabled(bool p_value);
	bool get_fog_enabled() const { return fog_enabled; }
	void set_fog_density(float p_value);
	float get_fog_density() const { return fog_density; }
	void set_fog_height_falloff(float p_value);
	float get_fog_height_falloff() const { return fog_height_falloff; }
	void set_fog_height_offset(float p_value);
	float get_fog_height_offset() const { return fog_height_offset; }
	void set_fog_secondary_density(float p_value);
	float get_fog_secondary_density() const { return fog_secondary_density; }
	void set_fog_secondary_height_falloff(float p_value);
	float get_fog_secondary_height_falloff() const { return fog_secondary_height_falloff; }
	void set_fog_secondary_height_offset(float p_value);
	float get_fog_secondary_height_offset() const { return fog_secondary_height_offset; }
	void set_fog_inscattering_color(const Color &p_value);
	Color get_fog_inscattering_color() const { return fog_inscattering_color; }
	void set_fog_directional_inscattering_color(const Color &p_value);
	Color get_fog_directional_inscattering_color() const { return fog_directional_inscattering_color; }
	void set_fog_directional_inscattering_exponent(float p_value);
	float get_fog_directional_inscattering_exponent() const { return fog_directional_inscattering_exponent; }
	void set_fog_directional_inscattering_start_distance(float p_value);
	float get_fog_directional_inscattering_start_distance() const { return fog_directional_inscattering_start_distance; }
	void set_fog_start_distance(float p_value);
	float get_fog_start_distance() const { return fog_start_distance; }
	void set_fog_max_opacity(float p_value);
	float get_fog_max_opacity() const { return fog_max_opacity; }
	void set_fog_cutoff_distance(float p_value);
	float get_fog_cutoff_distance() const { return fog_cutoff_distance; }
	void set_fog_affects_sky(bool p_value);
	bool get_fog_affects_sky() const { return fog_affects_sky; }

	void set_fog_volumetric_enabled(bool p_value);
	bool get_fog_volumetric_enabled() const { return fog_volumetric_enabled; }
	void set_fog_volumetric_colored_transmittance(bool p_value);
	bool get_fog_volumetric_colored_transmittance() const { return fog_volumetric_colored_transmittance; }
	void set_fog_volumetric_grid_pixel_size(int p_value);
	int get_fog_volumetric_grid_pixel_size() const { return fog_volumetric_grid_pixel_size; }
	void set_fog_volumetric_depth_slices(int p_value);
	int get_fog_volumetric_depth_slices() const { return fog_volumetric_depth_slices; }
	void set_fog_volumetric_view_distance(float p_value);
	float get_fog_volumetric_view_distance() const { return fog_volumetric_view_distance; }
	void set_fog_volumetric_depth_distribution_scale(float p_value);
	float get_fog_volumetric_depth_distribution_scale() const { return fog_volumetric_depth_distribution_scale; }
	void set_fog_volumetric_temporal_reprojection(bool p_value);
	bool get_fog_volumetric_temporal_reprojection() const { return fog_volumetric_temporal_reprojection; }
	void set_fog_volumetric_temporal_history_weight(float p_value);
	float get_fog_volumetric_temporal_history_weight() const { return fog_volumetric_temporal_history_weight; }
	void set_fog_volumetric_albedo(const Color &p_value);
	Color get_fog_volumetric_albedo() const { return fog_volumetric_albedo; }
	void set_fog_volumetric_absorption_color(const Color &p_value);
	Color get_fog_volumetric_absorption_color() const { return fog_volumetric_absorption_color; }
	void set_fog_volumetric_extinction_scale(float p_value);
	float get_fog_volumetric_extinction_scale() const { return fog_volumetric_extinction_scale; }
	void set_fog_volumetric_emissive(const Color &p_value);
	Color get_fog_volumetric_emissive() const { return fog_volumetric_emissive; }
	void set_fog_volumetric_scattering_distribution(float p_value);
	float get_fog_volumetric_scattering_distribution() const { return fog_volumetric_scattering_distribution; }
	void set_fog_volumetric_directional_intensity(float p_value);
	float get_fog_volumetric_directional_intensity() const { return fog_volumetric_directional_intensity; }
	void set_fog_volumetric_local_light_intensity(float p_value);
	float get_fog_volumetric_local_light_intensity() const { return fog_volumetric_local_light_intensity; }
	void set_fog_volumetric_indirect_intensity(float p_value);
	float get_fog_volumetric_indirect_intensity() const { return fog_volumetric_indirect_intensity; }
	void set_fog_volumetric_noise_intensity(float p_value);
	float get_fog_volumetric_noise_intensity() const { return fog_volumetric_noise_intensity; }
	void set_fog_volumetric_noise_scale(float p_value);
	float get_fog_volumetric_noise_scale() const { return fog_volumetric_noise_scale; }
	void set_fog_volumetric_noise_wind_velocity(const Vector3 &p_value);
	Vector3 get_fog_volumetric_noise_wind_velocity() const { return fog_volumetric_noise_wind_velocity; }
	void set_fog_volumetric_heightmap(const Ref<Texture2D> &p_value);
	Ref<Texture2D> get_fog_volumetric_heightmap() const { return fog_volumetric_heightmap; }
	void set_fog_volumetric_heightmap_world_min_xz(const Vector2 &p_value);
	Vector2 get_fog_volumetric_heightmap_world_min_xz() const { return fog_volumetric_heightmap_world_min_xz; }
	void set_fog_volumetric_heightmap_world_max_xz(const Vector2 &p_value);
	Vector2 get_fog_volumetric_heightmap_world_max_xz() const { return fog_volumetric_heightmap_world_max_xz; }
	void set_fog_volumetric_heightmap_scale(float p_value);
	float get_fog_volumetric_heightmap_scale() const { return fog_volumetric_heightmap_scale; }
	void set_fog_volumetric_heightmap_offset(float p_value);
	float get_fog_volumetric_heightmap_offset() const { return fog_volumetric_heightmap_offset; }
	void set_fog_volumetric_material(const Ref<YutrelMaterial> &p_value);
	Ref<YutrelMaterial> get_fog_volumetric_material() const { return fog_volumetric_material; }

	void set_tone_mapping(ToneMapping p_tone_mapping);
	ToneMapping get_tone_mapping() const { return tone_mapping; }

	void set_exposure(float p_exposure);
	float get_exposure() const { return exposure; }

	void set_gi_mode(GIMode p_mode);
	GIMode get_gi_mode() const { return gi_mode; }

	void set_lumen_world_cache_cell_density(float p_value);
	float get_lumen_world_cache_cell_density() const { return lumen.world_cache_cell_density; }

	void set_lumen_world_cache_path_downsample_factor(int p_value);
	int get_lumen_world_cache_path_downsample_factor() const { return lumen.world_cache_path_downsample_factor; }

	void set_lumen_world_cache_max_bounces(int p_value);
	int get_lumen_world_cache_max_bounces() const { return lumen.world_cache_max_bounces; }

	void set_lumen_world_cache_max_entries_log2(int p_value);
	int get_lumen_world_cache_max_entries_log2() const { return lumen.world_cache_max_entries_log2; }

	void set_lumen_world_cache_max_frames_accumulated(int p_value);
	int get_lumen_world_cache_max_frames_accumulated() const { return lumen.world_cache_max_frames_accumulated; }

	void set_lumen_world_cache_max_frames_unused(int p_value);
	int get_lumen_world_cache_max_frames_unused() const { return lumen.world_cache_max_frames_unused; }

	void set_lumen_world_cache_max_ray_intensity(float p_value);
	float get_lumen_world_cache_max_ray_intensity() const { return lumen.world_cache_max_ray_intensity; }

	void set_lumen_world_cache_max_local_light_candidate_samples(int p_value);
	int get_lumen_world_cache_max_local_light_candidate_samples() const { return lumen.world_cache_max_local_light_candidate_samples; }

	void set_lumen_world_cache_russian_roulette(bool p_value);
	bool get_lumen_world_cache_russian_roulette() const { return lumen.world_cache_russian_roulette; }

	void set_lumen_world_cache_filter_lookup(bool p_value);
	bool get_lumen_world_cache_filter_lookup() const { return lumen.world_cache_filter_lookup; }

	void set_lumen_max_trace_distance(float p_value);
	float get_lumen_max_trace_distance() const { return lumen.max_trace_distance; }

	void set_lumen_final_gather_quality(float p_value);
	float get_lumen_final_gather_quality() const { return lumen.final_gather_quality; }

	void set_lumen_radiance_cache_enabled(bool p_value);
	bool get_lumen_radiance_cache_enabled() const { return lumen.radiance_cache_enabled; }
	void set_lumen_translucency_volume_enabled(bool p_value);
	bool get_lumen_translucency_volume_enabled() const { return lumen.translucency_volume_enabled; }

	void set_lumen_screen_traces_enabled(bool p_value);
	bool get_lumen_screen_traces_enabled() const { return lumen.screen_traces_enabled; }

	void set_lumen_short_range_ao_enabled(bool p_value);
	bool get_lumen_short_range_ao_enabled() const { return lumen.short_range_ao_enabled; }

	void set_lumen_reflections_enabled(bool p_value);
	bool get_lumen_reflections_enabled() const { return lumen.reflections_enabled; }

	void set_lumen_reflection_max_roughness(float p_value);
	float get_lumen_reflection_max_roughness() const { return lumen.reflection_max_roughness; }

	void set_lumen_reflection_fade_length(float p_value);
	float get_lumen_reflection_fade_length() const { return lumen.reflection_fade_length; }
	void set_lumen_reflection_hit_lighting(bool p_value);
	bool get_lumen_reflection_hit_lighting() const { return lumen.reflection_hit_lighting; }
	void set_lumen_reflection_max_bounces(int p_value);
	int get_lumen_reflection_max_bounces() const { return lumen.reflection_max_bounces; }

	void set_lumen_diffuse_color_boost(float p_value);
	float get_lumen_diffuse_color_boost() const { return lumen.diffuse_color_boost; }

	void set_lumen_indirect_intensity(float p_value);
	float get_lumen_indirect_intensity() const { return lumen.indirect_intensity; }

	void set_lumen_sky_light_leaking(float p_value);
	float get_lumen_sky_light_leaking() const { return lumen.sky_light_leaking; }

	void set_pt_max_bounces(int p_value);
	int get_pt_max_bounces() const { return path_tracing.max_bounces; }

	void set_pt_samples_per_pixel(int p_value);
	int get_pt_samples_per_pixel() const { return path_tracing.samples_per_pixel; }

	void set_pt_accumulate(bool p_enabled);
	bool get_pt_accumulate() const { return path_tracing.accumulate; }

	void set_pt_firefly_clamp(float p_value);
	float get_pt_firefly_clamp() const { return path_tracing.firefly_clamp; }

	void set_rtao_enabled(bool p_enabled);
	bool get_rtao_enabled() const { return rtao_enabled; }

	void set_rtao_half_resolution(bool p_enabled);
	bool get_rtao_half_resolution() const { return rtao_half_resolution; }

	void set_rtao_radius(float p_radius);
	float get_rtao_radius() const { return rtao_radius; }

	void set_rtao_intensity(float p_intensity);
	float get_rtao_intensity() const { return rtao_intensity; }

	void set_rtao_samples(int p_samples);
	int get_rtao_samples() const { return rtao_samples; }

	void set_rt_reflection_enabled(bool p_enabled);
	bool get_rt_reflection_enabled() const { return rt_reflection_enabled; }

	void set_rt_reflection_half_resolution(bool p_enabled);
	bool get_rt_reflection_half_resolution() const { return rt_reflection_half_resolution; }

	void set_rt_reflection_max_roughness(float p_roughness);
	float get_rt_reflection_max_roughness() const { return rt_reflection_max_roughness; }

	void set_rt_reflection_samples(int p_samples);
	int get_rt_reflection_samples() const { return rt_reflection_samples; }

	void set_forward_rt_reflection_rate(ForwardRTReflectionRate p_rate);
	ForwardRTReflectionRate get_forward_rt_reflection_rate() const { return forward_rt_reflection_rate; }

	void set_vignette_intensity(float p_value);
	float get_vignette_intensity() const { return vignette_intensity; }

	void set_vignette_smoothness(float p_value);
	float get_vignette_smoothness() const { return vignette_smoothness; }

	void set_debanding_enabled(bool p_value);
	bool get_debanding_enabled() const { return debanding_enabled; }

	void set_auto_exposure_enabled(bool p_value);
	bool get_auto_exposure_enabled() const { return auto_exposure_enabled; }

	void set_auto_exposure_min_ev(float p_value);
	float get_auto_exposure_min_ev() const { return auto_exposure_min_ev; }

	void set_auto_exposure_max_ev(float p_value);
	float get_auto_exposure_max_ev() const { return auto_exposure_max_ev; }

	void set_auto_exposure_compensation(float p_value);
	float get_auto_exposure_compensation() const { return auto_exposure_compensation; }

	void set_auto_exposure_low_percent(float p_value);
	float get_auto_exposure_low_percent() const { return auto_exposure_low_percent; }

	void set_auto_exposure_high_percent(float p_value);
	float get_auto_exposure_high_percent() const { return auto_exposure_high_percent; }

	void set_auto_exposure_speed_up(float p_value);
	float get_auto_exposure_speed_up() const { return auto_exposure_speed_up; }

	void set_auto_exposure_speed_down(float p_value);
	float get_auto_exposure_speed_down() const { return auto_exposure_speed_down; }

	void set_bloom_enabled(bool p_value);
	bool get_bloom_enabled() const { return bloom_enabled; }

	void set_bloom_intensity(float p_value);
	float get_bloom_intensity() const { return bloom_intensity; }

	void set_bloom_threshold(float p_value);
	float get_bloom_threshold() const { return bloom_threshold; }

	void set_bloom_soft_knee(float p_value);
	float get_bloom_soft_knee() const { return bloom_soft_knee; }

	void set_bloom_scatter(float p_value);
	float get_bloom_scatter() const { return bloom_scatter; }

	void set_dof_enabled(bool p_value);
	bool get_dof_enabled() const { return dof.enabled; }

	void set_dof_focus_distance(float p_value);
	float get_dof_focus_distance() const { return dof.focus_distance; }

	void set_dof_fstop(float p_value);
	float get_dof_fstop() const { return dof.fstop; }

	void set_dof_sensor_height_mm(float p_value);
	float get_dof_sensor_height_mm() const { return dof.sensor_height_mm; }

	void set_dof_max_blur_radius(float p_value);
	float get_dof_max_blur_radius() const { return dof.max_blur_radius; }

	void set_dof_blade_count(int p_value);
	int get_dof_blade_count() const { return dof.blade_count; }

	void set_dof_blade_rotation(float p_value);
	float get_dof_blade_rotation() const { return dof.blade_rotation; }

	void set_motion_blur_enabled(bool p_value);
	bool get_motion_blur_enabled() const { return motion_blur.enabled; }

	void set_motion_blur_amount(float p_value);
	float get_motion_blur_amount() const { return motion_blur.amount; }

	void set_motion_blur_max_velocity_percent(float p_value);
	float get_motion_blur_max_velocity_percent() const { return motion_blur.max_velocity_percent; }

	void set_motion_blur_sample_count(int p_value);
	int get_motion_blur_sample_count() const { return motion_blur.sample_count; }

	void set_lens_flare_enabled(bool p_value);
	bool get_lens_flare_enabled() const { return lens_effects.flare_enabled; }

	void set_lens_flare_intensity(float p_value);
	float get_lens_flare_intensity() const { return lens_effects.flare_intensity; }

	void set_lens_flare_threshold(float p_value);
	float get_lens_flare_threshold() const { return lens_effects.flare_threshold; }

	void set_lens_flare_ghost_count(int p_value);
	int get_lens_flare_ghost_count() const { return lens_effects.flare_ghost_count; }

	void set_lens_flare_ghost_dispersal(float p_value);
	float get_lens_flare_ghost_dispersal() const { return lens_effects.flare_ghost_dispersal; }

	void set_lens_flare_halo_intensity(float p_value);
	float get_lens_flare_halo_intensity() const { return lens_effects.flare_halo_intensity; }

	void set_lens_flare_halo_radius(float p_value);
	float get_lens_flare_halo_radius() const { return lens_effects.flare_halo_radius; }

	void set_lens_flare_chromatic_shift(float p_value);
	float get_lens_flare_chromatic_shift() const { return lens_effects.flare_chromatic_shift; }

	void set_lens_chromatic_aberration(float p_value);
	float get_lens_chromatic_aberration() const { return lens_effects.chromatic_aberration; }

	void set_lens_film_grain_intensity(float p_value);
	float get_lens_film_grain_intensity() const { return lens_effects.film_grain_intensity; }

	void set_lens_film_grain_size(float p_value);
	float get_lens_film_grain_size() const { return lens_effects.film_grain_size; }

	void set_grading_temperature(float p_value);
	float get_grading_temperature() const { return grading_temperature; }

	void set_grading_tint(float p_value);
	float get_grading_tint() const { return grading_tint; }

	void set_grading_contrast(float p_value);
	float get_grading_contrast() const { return grading_contrast; }

	void set_grading_saturation(float p_value);
	float get_grading_saturation() const { return grading_saturation; }

	void set_grading_shadows(const Color &p_value);
	Color get_grading_shadows() const { return grading_shadows; }

	void set_grading_midtones(const Color &p_value);
	Color get_grading_midtones() const { return grading_midtones; }

	void set_grading_highlights(const Color &p_value);
	Color get_grading_highlights() const { return grading_highlights; }

	void set_grading_lut(const Ref<Texture2D> &p_value);
	Ref<Texture2D> get_grading_lut() const { return grading_lut; }

	void set_grading_lut_intensity(float p_value);
	float get_grading_lut_intensity() const { return grading_lut_intensity; }

	PackedStringArray get_configuration_warnings() const override;
	~YutrelEnvironment();

protected:
	static void _bind_methods();
	void _notification(int p_what);
	void _validate_property(PropertyInfo &p_property) const;

private:
	UpscalerMode upscaler_mode = UPSCALER_MODE_OFF;
	UpscalerQuality upscaler_quality = UPSCALER_QUALITY_NATIVE_AA;
	float upscaler_sharpness = 0.2f;
	bool upscaler_dlss_ray_reconstruction = false;
	ShadowMode shadow_mode = SHADOW_MODE_RAY_TRACED;
	int shadow_resolution = 2048;
	bool shadow_rt_half_resolution = true;
	bool shadow_rt_half_resolution_when_upscaling = false;
	int shadow_rt_samples = 1;
	SkyMode sky_mode = SKY_MODE_CONSTANT_COLOR;
	Color sky_color = Color(0.22f, 0.25f, 0.30f);
	Ref<Texture2D> sky_texture;
	uint64_t sky_texture_revision = 0;
	void _sky_texture_changed();
	Ref<YutrelMaterial> sky_material;
	SkyCustomIBLUpdate sky_custom_ibl_update = SKY_CUSTOM_IBL_UPDATE_ON_CHANGE;
	void _sky_material_changed();
	float sky_intensity = 1.0f;
	float sky_rotation = 0.0f;
	float atmosphere_planet_radius_km = 6360.0f;
	float atmosphere_height_km = 60.0f;
	float atmosphere_altitude_offset_km = 0.0f;
	Color atmosphere_ground_albedo = Color(0.66518f, 0.66518f, 0.66518f);
	Color atmosphere_rayleigh_scattering = Color(0.45568f, 0.67234f, 1.0f);
	float atmosphere_rayleigh_scattering_scale = 0.0331f;
	float atmosphere_rayleigh_scale_height_km = 8.0f;
	Color atmosphere_mie_scattering = Color(1.0f, 1.0f, 1.0f);
	float atmosphere_mie_scattering_scale = 0.003996f;
	Color atmosphere_mie_absorption = Color(1.0f, 1.0f, 1.0f);
	float atmosphere_mie_absorption_scale = 0.000444f;
	float atmosphere_mie_anisotropy = 0.8f;
	float atmosphere_mie_scale_height_km = 1.2f;
	Color atmosphere_ozone_absorption = Color(0.62260f, 1.0f, 0.23530f);
	float atmosphere_ozone_absorption_scale = 0.001881f;
	float atmosphere_ozone_tent_center_km = 25.0f;
	float atmosphere_ozone_tent_width_km = 15.0f;
	float atmosphere_multi_scattering_factor = 1.0f;
	Color atmosphere_sky_luminance_factor = Color(1.0f, 1.0f, 1.0f);
	bool atmosphere_sun_disc_enabled = true;
	float atmosphere_sun_disc_scale = 1.0f;
	float atmosphere_sun_disc_intensity = 1.0f;
	float atmosphere_aerial_perspective_view_distance_scale = 1.0f;
	float atmosphere_aerial_perspective_start_depth_km = 0.01f;
	float atmosphere_aerial_perspective_max_distance_km = 64.0f;
	yutrel::VolumetricCloudSettings clouds;
	Color cloud_albedo = Color(0.95f, 0.95f, 0.96f);
	Ref<Texture2D> cloud_weather_map;
	void _cloud_weather_map_changed();
	bool fog_enabled = false;
	float fog_density = 0.02f;
	float fog_height_falloff = 0.2f;
	float fog_height_offset = 0.0f;
	float fog_secondary_density = 0.0f;
	float fog_secondary_height_falloff = 0.2f;
	float fog_secondary_height_offset = 0.0f;
	Color fog_inscattering_color = Color(0.700f, 0.819f, 1.0f);
	Color fog_directional_inscattering_color = Color(0.537f, 0.537f, 0.391f);
	float fog_directional_inscattering_exponent = 4.0f;
	float fog_directional_inscattering_start_distance = 100.0f;
	float fog_start_distance = 0.0f;
	float fog_max_opacity = 1.0f;
	float fog_cutoff_distance = 0.0f;
	bool fog_affects_sky = true;
	bool fog_volumetric_enabled = false;
	bool fog_volumetric_colored_transmittance = false;
	int fog_volumetric_grid_pixel_size = 8;
	int fog_volumetric_depth_slices = 64;
	float fog_volumetric_view_distance = 100.0f;
	float fog_volumetric_depth_distribution_scale = 32.0f;
	bool fog_volumetric_temporal_reprojection = true;
	float fog_volumetric_temporal_history_weight = 0.9f;
	Color fog_volumetric_albedo = Color(1.0f, 1.0f, 1.0f);
	Color fog_volumetric_absorption_color = Color(0.0f, 0.0f, 0.0f);
	float fog_volumetric_extinction_scale = 1.0f;
	Color fog_volumetric_emissive = Color(0.0f, 0.0f, 0.0f);
	float fog_volumetric_scattering_distribution = 0.2f;
	float fog_volumetric_directional_intensity = 1.0f;
	float fog_volumetric_local_light_intensity = 1.0f;
	float fog_volumetric_indirect_intensity = 1.0f;
	float fog_volumetric_noise_intensity = 0.0f;
	float fog_volumetric_noise_scale = 0.05f;
	Vector3 fog_volumetric_noise_wind_velocity = Vector3(0.5f, 0.0f, 0.2f);
	Ref<Texture2D> fog_volumetric_heightmap;
	Vector2 fog_volumetric_heightmap_world_min_xz = Vector2(-500.0f, -500.0f);
	Vector2 fog_volumetric_heightmap_world_max_xz = Vector2(500.0f, 500.0f);
	float fog_volumetric_heightmap_scale = 100.0f;
	float fog_volumetric_heightmap_offset = 0.0f;
	Ref<YutrelMaterial> fog_volumetric_material;
	void _fog_volumetric_material_changed();
	ToneMapping tone_mapping = TONE_MAPPING_AGX_PUNCHY;
	float exposure = 1.0f;
	GIMode gi_mode = GI_MODE_DDGI;
	yutrel::LumenSettings lumen;
	yutrel::PathTracingSettings path_tracing;
	bool rtao_enabled = true;
	bool rtao_half_resolution = true;
	float rtao_radius = 1.0f;
	float rtao_intensity = 1.0f;
	int rtao_samples = 1;
	bool rt_reflection_enabled = true;
	bool rt_reflection_half_resolution = true;
	float rt_reflection_max_roughness = 0.6f;
	int rt_reflection_samples = 1;
	ForwardRTReflectionRate forward_rt_reflection_rate = FORWARD_RT_REFLECTION_RATE_AUTO;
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
	yutrel::DepthOfFieldSettings dof;
	yutrel::MotionBlurSettings motion_blur;
	yutrel::LensEffectsSettings lens_effects;
	float grading_temperature = 0.0f;
	float grading_tint = 0.0f;
	float grading_contrast = 1.0f;
	float grading_saturation = 1.0f;
	Color grading_shadows = Color(1, 1, 1);
	Color grading_midtones = Color(1, 1, 1);
	Color grading_highlights = Color(1, 1, 1);
	Ref<Texture2D> grading_lut;
	float grading_lut_intensity = 1.0f;
	uint64_t grading_lut_revision = 0;
	void _grading_lut_changed();
	Ref<Environment> internal_environment;
	Ref<Environment> previous_environment;
	Ref<World3D> world;

	void _publish_settings();
	void _world_changed();
};

VARIANT_ENUM_CAST(YutrelEnvironment::UpscalerMode);
VARIANT_ENUM_CAST(YutrelEnvironment::UpscalerQuality);
VARIANT_ENUM_CAST(YutrelEnvironment::ShadowMode);
VARIANT_ENUM_CAST(YutrelEnvironment::ToneMapping);
VARIANT_ENUM_CAST(YutrelEnvironment::SkyMode);
VARIANT_ENUM_CAST(YutrelEnvironment::SkyCustomIBLUpdate);
VARIANT_ENUM_CAST(YutrelEnvironment::CloudTraceResolution);
VARIANT_ENUM_CAST(YutrelEnvironment::GIMode);
VARIANT_ENUM_CAST(YutrelEnvironment::ForwardRTReflectionRate);
VARIANT_ENUM_CAST(YutrelEnvironment::DebugViewMode);
