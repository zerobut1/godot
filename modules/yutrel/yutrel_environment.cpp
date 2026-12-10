/**************************************************************************/
/*  yutrel_environment.cpp                                                */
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

#include "yutrel_environment.h"

#ifdef VULKAN_ENABLED
#include "drivers/vulkan/yutrel_dlss_vulkan.h"
#endif

#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "scene/main/viewport.h"
#include "servers/rendering/rendering_server_default.h"

using RendererSceneRenderImplementation::ToneMappingMode;
using RendererSceneRenderImplementation::YutrelEnvironmentSettings;

static_assert(int(YutrelEnvironment::TONE_MAPPING_AGX) == int(ToneMappingMode::AGX));
static_assert(int(YutrelEnvironment::TONE_MAPPING_AGX_PUNCHY) == int(ToneMappingMode::AGX_PUNCHY));
static_assert(int(YutrelEnvironment::TONE_MAPPING_ACES) == int(ToneMappingMode::ACES));
static_assert(int(YutrelEnvironment::TONE_MAPPING_NONE) == int(ToneMappingMode::NONE));
static_assert(int(YutrelEnvironment::TONE_MAPPING_ACES_NARKOWICZ) == int(ToneMappingMode::ACES_NARKOWICZ));
static_assert(int(YutrelEnvironment::SKY_MODE_CONSTANT_COLOR) == int(RendererSceneRenderImplementation::SkyMode::CONSTANT_COLOR));
static_assert(int(YutrelEnvironment::SKY_MODE_HDRI) == int(RendererSceneRenderImplementation::SkyMode::HDRI));
static_assert(int(YutrelEnvironment::SKY_MODE_ATMOSPHERE) == int(RendererSceneRenderImplementation::SkyMode::ATMOSPHERE));
static_assert(int(YutrelEnvironment::SKY_MODE_CUSTOM_SHADER) == int(RendererSceneRenderImplementation::SkyMode::CUSTOM_SHADER));
static_assert(int(YutrelEnvironment::SKY_CUSTOM_IBL_UPDATE_ON_CHANGE) == int(RendererSceneRenderImplementation::SkyCustomIBLUpdateMode::ON_CHANGE));
static_assert(int(YutrelEnvironment::SKY_CUSTOM_IBL_UPDATE_EVERY_FRAME) == int(RendererSceneRenderImplementation::SkyCustomIBLUpdateMode::EVERY_FRAME));

static_assert(int(YutrelEnvironment::GI_MODE_OFF) == int(RendererSceneRenderImplementation::GIMode::OFF));
static_assert(int(YutrelEnvironment::GI_MODE_DDGI) == int(RendererSceneRenderImplementation::GIMode::DDGI));
static_assert(int(YutrelEnvironment::GI_MODE_LUMEN) == int(RendererSceneRenderImplementation::GIMode::LUMEN));

static_assert(int(YutrelEnvironment::SHADOW_MODE_CSM) == int(RendererSceneRenderImplementation::ShadowMode::CSM));
static_assert(int(YutrelEnvironment::SHADOW_MODE_RAY_TRACED) == int(RendererSceneRenderImplementation::ShadowMode::RAY_TRACED));

static_assert(int(YutrelEnvironment::UPSCALER_MODE_OFF) == int(RendererSceneRenderImplementation::UpscalerMode::OFF));
static_assert(int(YutrelEnvironment::UPSCALER_MODE_FSR2) == int(RendererSceneRenderImplementation::UpscalerMode::FSR2));
static_assert(int(YutrelEnvironment::UPSCALER_MODE_DLSS) == int(RendererSceneRenderImplementation::UpscalerMode::DLSS));
static_assert(int(YutrelEnvironment::UPSCALER_QUALITY_NATIVE_AA) == int(RendererSceneRenderImplementation::UpscalerQuality::NATIVE_AA));
static_assert(int(YutrelEnvironment::UPSCALER_QUALITY_QUALITY) == int(RendererSceneRenderImplementation::UpscalerQuality::QUALITY));
static_assert(int(YutrelEnvironment::UPSCALER_QUALITY_BALANCED) == int(RendererSceneRenderImplementation::UpscalerQuality::BALANCED));
static_assert(int(YutrelEnvironment::UPSCALER_QUALITY_PERFORMANCE) == int(RendererSceneRenderImplementation::UpscalerQuality::PERFORMANCE));

void YutrelEnvironment::_bind_methods() {
	BIND_ENUM_CONSTANT(UPSCALER_MODE_OFF);
	BIND_ENUM_CONSTANT(UPSCALER_MODE_FSR2);
	BIND_ENUM_CONSTANT(UPSCALER_MODE_DLSS);
	BIND_ENUM_CONSTANT(UPSCALER_QUALITY_NATIVE_AA);
	BIND_ENUM_CONSTANT(UPSCALER_QUALITY_QUALITY);
	BIND_ENUM_CONSTANT(UPSCALER_QUALITY_BALANCED);
	BIND_ENUM_CONSTANT(UPSCALER_QUALITY_PERFORMANCE);
	ClassDB::bind_method(D_METHOD("set_upscaler_mode", "value"), &YutrelEnvironment::set_upscaler_mode);
	ClassDB::bind_method(D_METHOD("get_upscaler_mode"), &YutrelEnvironment::get_upscaler_mode);
	ClassDB::bind_method(D_METHOD("set_upscaler_quality", "value"), &YutrelEnvironment::set_upscaler_quality);
	ClassDB::bind_method(D_METHOD("get_upscaler_quality"), &YutrelEnvironment::get_upscaler_quality);
	ClassDB::bind_method(D_METHOD("set_upscaler_sharpness", "value"), &YutrelEnvironment::set_upscaler_sharpness);
	ClassDB::bind_method(D_METHOD("get_upscaler_sharpness"), &YutrelEnvironment::get_upscaler_sharpness);
	ClassDB::bind_method(D_METHOD("set_upscaler_dlss_ray_reconstruction", "enabled"), &YutrelEnvironment::set_upscaler_dlss_ray_reconstruction);
	ClassDB::bind_method(D_METHOD("get_upscaler_dlss_ray_reconstruction"), &YutrelEnvironment::get_upscaler_dlss_ray_reconstruction);
	ClassDB::bind_static_method("YutrelEnvironment", D_METHOD("is_dlss_available"), &YutrelEnvironment::is_dlss_available);
	ClassDB::bind_static_method("YutrelEnvironment", D_METHOD("is_dlss_ray_reconstruction_available"), &YutrelEnvironment::is_dlss_ray_reconstruction_available);

	ClassDB::bind_method(D_METHOD("set_sky_mode", "sky_mode"), &YutrelEnvironment::set_sky_mode);
	ClassDB::bind_method(D_METHOD("get_sky_mode"), &YutrelEnvironment::get_sky_mode);
	ClassDB::bind_method(D_METHOD("set_sky_color", "sky_color"), &YutrelEnvironment::set_sky_color);
	ClassDB::bind_method(D_METHOD("get_sky_color"), &YutrelEnvironment::get_sky_color);
	ClassDB::bind_method(D_METHOD("set_sky_texture", "sky_texture"), &YutrelEnvironment::set_sky_texture);
	ClassDB::bind_method(D_METHOD("get_sky_texture"), &YutrelEnvironment::get_sky_texture);
	ClassDB::bind_method(D_METHOD("set_sky_material", "sky_material"), &YutrelEnvironment::set_sky_material);
	ClassDB::bind_method(D_METHOD("get_sky_material"), &YutrelEnvironment::get_sky_material);
	ClassDB::bind_method(D_METHOD("set_sky_custom_ibl_update", "mode"), &YutrelEnvironment::set_sky_custom_ibl_update);
	ClassDB::bind_method(D_METHOD("get_sky_custom_ibl_update"), &YutrelEnvironment::get_sky_custom_ibl_update);
	ClassDB::bind_method(D_METHOD("set_sky_intensity", "sky_intensity"), &YutrelEnvironment::set_sky_intensity);
	ClassDB::bind_method(D_METHOD("get_sky_intensity"), &YutrelEnvironment::get_sky_intensity);
	ClassDB::bind_method(D_METHOD("set_sky_rotation", "sky_rotation"), &YutrelEnvironment::set_sky_rotation);
	ClassDB::bind_method(D_METHOD("get_sky_rotation"), &YutrelEnvironment::get_sky_rotation);
	ClassDB::bind_method(D_METHOD("set_tone_mapping", "tone_mapping"), &YutrelEnvironment::set_tone_mapping);
	ClassDB::bind_method(D_METHOD("get_tone_mapping"), &YutrelEnvironment::get_tone_mapping);
	ClassDB::bind_method(D_METHOD("set_exposure", "exposure"), &YutrelEnvironment::set_exposure);
	ClassDB::bind_method(D_METHOD("get_exposure"), &YutrelEnvironment::get_exposure);

	BIND_ENUM_CONSTANT(SHADOW_MODE_CSM);
	BIND_ENUM_CONSTANT(SHADOW_MODE_RAY_TRACED);
	BIND_ENUM_CONSTANT(TONE_MAPPING_AGX);
	BIND_ENUM_CONSTANT(TONE_MAPPING_AGX_PUNCHY);
	BIND_ENUM_CONSTANT(TONE_MAPPING_ACES);
	BIND_ENUM_CONSTANT(TONE_MAPPING_NONE);
	BIND_ENUM_CONSTANT(TONE_MAPPING_ACES_NARKOWICZ);
	BIND_ENUM_CONSTANT(SKY_MODE_CONSTANT_COLOR);
	BIND_ENUM_CONSTANT(SKY_MODE_HDRI);
	BIND_ENUM_CONSTANT(SKY_MODE_ATMOSPHERE);
	BIND_ENUM_CONSTANT(SKY_MODE_CUSTOM_SHADER);
	BIND_ENUM_CONSTANT(SKY_CUSTOM_IBL_UPDATE_ON_CHANGE);
	BIND_ENUM_CONSTANT(SKY_CUSTOM_IBL_UPDATE_EVERY_FRAME);
	BIND_ENUM_CONSTANT(GI_MODE_OFF);
	BIND_ENUM_CONSTANT(GI_MODE_DDGI);
	BIND_ENUM_CONSTANT(GI_MODE_LUMEN);

	ClassDB::bind_method(D_METHOD("set_gi_mode", "mode"), &YutrelEnvironment::set_gi_mode);
	ClassDB::bind_method(D_METHOD("get_gi_mode"), &YutrelEnvironment::get_gi_mode);
	ClassDB::bind_method(D_METHOD("set_shadow_mode", "mode"), &YutrelEnvironment::set_shadow_mode);
	ClassDB::bind_method(D_METHOD("get_shadow_mode"), &YutrelEnvironment::get_shadow_mode);
	ClassDB::bind_method(D_METHOD("set_shadow_rt_half_resolution", "enabled"), &YutrelEnvironment::set_shadow_rt_half_resolution);
	ClassDB::bind_method(D_METHOD("get_shadow_rt_half_resolution"), &YutrelEnvironment::get_shadow_rt_half_resolution);
	ClassDB::bind_method(D_METHOD("set_shadow_rt_samples", "samples"), &YutrelEnvironment::set_shadow_rt_samples);
	ClassDB::bind_method(D_METHOD("get_shadow_rt_samples"), &YutrelEnvironment::get_shadow_rt_samples);
	ClassDB::bind_method(D_METHOD("set_shadow_resolution", "resolution"), &YutrelEnvironment::set_shadow_resolution);
	ClassDB::bind_method(D_METHOD("get_shadow_resolution"), &YutrelEnvironment::get_shadow_resolution);
	ClassDB::bind_method(D_METHOD("set_rtao_enabled", "enabled"), &YutrelEnvironment::set_rtao_enabled);
	ClassDB::bind_method(D_METHOD("get_rtao_enabled"), &YutrelEnvironment::get_rtao_enabled);
	ClassDB::bind_method(D_METHOD("set_rtao_half_resolution", "enabled"), &YutrelEnvironment::set_rtao_half_resolution);
	ClassDB::bind_method(D_METHOD("get_rtao_half_resolution"), &YutrelEnvironment::get_rtao_half_resolution);
	ClassDB::bind_method(D_METHOD("set_rtao_radius", "radius"), &YutrelEnvironment::set_rtao_radius);
	ClassDB::bind_method(D_METHOD("get_rtao_radius"), &YutrelEnvironment::get_rtao_radius);
	ClassDB::bind_method(D_METHOD("set_rtao_intensity", "intensity"), &YutrelEnvironment::set_rtao_intensity);
	ClassDB::bind_method(D_METHOD("get_rtao_intensity"), &YutrelEnvironment::get_rtao_intensity);
	ClassDB::bind_method(D_METHOD("set_rtao_samples", "samples"), &YutrelEnvironment::set_rtao_samples);
	ClassDB::bind_method(D_METHOD("get_rtao_samples"), &YutrelEnvironment::get_rtao_samples);

	ClassDB::bind_method(D_METHOD("set_rt_reflection_enabled", "enabled"), &YutrelEnvironment::set_rt_reflection_enabled);
	ClassDB::bind_method(D_METHOD("get_rt_reflection_enabled"), &YutrelEnvironment::get_rt_reflection_enabled);
	ClassDB::bind_method(D_METHOD("set_rt_reflection_half_resolution", "enabled"), &YutrelEnvironment::set_rt_reflection_half_resolution);
	ClassDB::bind_method(D_METHOD("get_rt_reflection_half_resolution"), &YutrelEnvironment::get_rt_reflection_half_resolution);
	ClassDB::bind_method(D_METHOD("set_rt_reflection_max_roughness", "roughness"), &YutrelEnvironment::set_rt_reflection_max_roughness);
	ClassDB::bind_method(D_METHOD("get_rt_reflection_max_roughness"), &YutrelEnvironment::get_rt_reflection_max_roughness);
	ClassDB::bind_method(D_METHOD("set_rt_reflection_samples", "samples"), &YutrelEnvironment::set_rt_reflection_samples);
	ClassDB::bind_method(D_METHOD("get_rt_reflection_samples"), &YutrelEnvironment::get_rt_reflection_samples);

	ADD_GROUP("Sky", "sky_");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "sky_mode", PROPERTY_HINT_ENUM, "Constant Color,HDRI Texture,Physical Atmosphere,Custom Shader"), "set_sky_mode", "get_sky_mode");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "sky_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_sky_color", "get_sky_color");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "sky_texture", PROPERTY_HINT_RESOURCE_TYPE, "Texture2D"), "set_sky_texture", "get_sky_texture");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "sky_material", PROPERTY_HINT_RESOURCE_TYPE, "YutrelMaterial"), "set_sky_material", "get_sky_material");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "sky_custom_ibl_update", PROPERTY_HINT_ENUM, "On Change,Every Frame"), "set_sky_custom_ibl_update", "get_sky_custom_ibl_update");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sky_intensity", PROPERTY_HINT_RANGE, "0.0,16.0,0.05,or_greater"), "set_sky_intensity", "get_sky_intensity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sky_rotation", PROPERTY_HINT_RANGE, "-180.0,180.0,0.5,suffix:\u00b0"), "set_sky_rotation", "get_sky_rotation");

	ClassDB::bind_method(D_METHOD("set_atmosphere_planet_radius_km", "value"), &YutrelEnvironment::set_atmosphere_planet_radius_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_planet_radius_km"), &YutrelEnvironment::get_atmosphere_planet_radius_km);
	ClassDB::bind_method(D_METHOD("set_atmosphere_height_km", "value"), &YutrelEnvironment::set_atmosphere_height_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_height_km"), &YutrelEnvironment::get_atmosphere_height_km);
	ClassDB::bind_method(D_METHOD("set_atmosphere_altitude_offset_km", "value"), &YutrelEnvironment::set_atmosphere_altitude_offset_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_altitude_offset_km"), &YutrelEnvironment::get_atmosphere_altitude_offset_km);
	ClassDB::bind_method(D_METHOD("set_atmosphere_ground_albedo", "value"), &YutrelEnvironment::set_atmosphere_ground_albedo);
	ClassDB::bind_method(D_METHOD("get_atmosphere_ground_albedo"), &YutrelEnvironment::get_atmosphere_ground_albedo);
	ClassDB::bind_method(D_METHOD("set_atmosphere_rayleigh_scattering", "value"), &YutrelEnvironment::set_atmosphere_rayleigh_scattering);
	ClassDB::bind_method(D_METHOD("get_atmosphere_rayleigh_scattering"), &YutrelEnvironment::get_atmosphere_rayleigh_scattering);
	ClassDB::bind_method(D_METHOD("set_atmosphere_rayleigh_scattering_scale", "value"), &YutrelEnvironment::set_atmosphere_rayleigh_scattering_scale);
	ClassDB::bind_method(D_METHOD("get_atmosphere_rayleigh_scattering_scale"), &YutrelEnvironment::get_atmosphere_rayleigh_scattering_scale);
	ClassDB::bind_method(D_METHOD("set_atmosphere_rayleigh_scale_height_km", "value"), &YutrelEnvironment::set_atmosphere_rayleigh_scale_height_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_rayleigh_scale_height_km"), &YutrelEnvironment::get_atmosphere_rayleigh_scale_height_km);
	ClassDB::bind_method(D_METHOD("set_atmosphere_mie_scattering", "value"), &YutrelEnvironment::set_atmosphere_mie_scattering);
	ClassDB::bind_method(D_METHOD("get_atmosphere_mie_scattering"), &YutrelEnvironment::get_atmosphere_mie_scattering);
	ClassDB::bind_method(D_METHOD("set_atmosphere_mie_scattering_scale", "value"), &YutrelEnvironment::set_atmosphere_mie_scattering_scale);
	ClassDB::bind_method(D_METHOD("get_atmosphere_mie_scattering_scale"), &YutrelEnvironment::get_atmosphere_mie_scattering_scale);
	ClassDB::bind_method(D_METHOD("set_atmosphere_mie_absorption", "value"), &YutrelEnvironment::set_atmosphere_mie_absorption);
	ClassDB::bind_method(D_METHOD("get_atmosphere_mie_absorption"), &YutrelEnvironment::get_atmosphere_mie_absorption);
	ClassDB::bind_method(D_METHOD("set_atmosphere_mie_absorption_scale", "value"), &YutrelEnvironment::set_atmosphere_mie_absorption_scale);
	ClassDB::bind_method(D_METHOD("get_atmosphere_mie_absorption_scale"), &YutrelEnvironment::get_atmosphere_mie_absorption_scale);
	ClassDB::bind_method(D_METHOD("set_atmosphere_mie_anisotropy", "value"), &YutrelEnvironment::set_atmosphere_mie_anisotropy);
	ClassDB::bind_method(D_METHOD("get_atmosphere_mie_anisotropy"), &YutrelEnvironment::get_atmosphere_mie_anisotropy);
	ClassDB::bind_method(D_METHOD("set_atmosphere_mie_scale_height_km", "value"), &YutrelEnvironment::set_atmosphere_mie_scale_height_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_mie_scale_height_km"), &YutrelEnvironment::get_atmosphere_mie_scale_height_km);
	ClassDB::bind_method(D_METHOD("set_atmosphere_ozone_absorption", "value"), &YutrelEnvironment::set_atmosphere_ozone_absorption);
	ClassDB::bind_method(D_METHOD("get_atmosphere_ozone_absorption"), &YutrelEnvironment::get_atmosphere_ozone_absorption);
	ClassDB::bind_method(D_METHOD("set_atmosphere_ozone_absorption_scale", "value"), &YutrelEnvironment::set_atmosphere_ozone_absorption_scale);
	ClassDB::bind_method(D_METHOD("get_atmosphere_ozone_absorption_scale"), &YutrelEnvironment::get_atmosphere_ozone_absorption_scale);
	ClassDB::bind_method(D_METHOD("set_atmosphere_ozone_tent_center_km", "value"), &YutrelEnvironment::set_atmosphere_ozone_tent_center_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_ozone_tent_center_km"), &YutrelEnvironment::get_atmosphere_ozone_tent_center_km);
	ClassDB::bind_method(D_METHOD("set_atmosphere_ozone_tent_width_km", "value"), &YutrelEnvironment::set_atmosphere_ozone_tent_width_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_ozone_tent_width_km"), &YutrelEnvironment::get_atmosphere_ozone_tent_width_km);
	ClassDB::bind_method(D_METHOD("set_atmosphere_multi_scattering_factor", "value"), &YutrelEnvironment::set_atmosphere_multi_scattering_factor);
	ClassDB::bind_method(D_METHOD("get_atmosphere_multi_scattering_factor"), &YutrelEnvironment::get_atmosphere_multi_scattering_factor);
	ClassDB::bind_method(D_METHOD("set_atmosphere_sky_luminance_factor", "value"), &YutrelEnvironment::set_atmosphere_sky_luminance_factor);
	ClassDB::bind_method(D_METHOD("get_atmosphere_sky_luminance_factor"), &YutrelEnvironment::get_atmosphere_sky_luminance_factor);
	ClassDB::bind_method(D_METHOD("set_atmosphere_sun_disc_enabled", "value"), &YutrelEnvironment::set_atmosphere_sun_disc_enabled);
	ClassDB::bind_method(D_METHOD("get_atmosphere_sun_disc_enabled"), &YutrelEnvironment::get_atmosphere_sun_disc_enabled);
	ClassDB::bind_method(D_METHOD("set_atmosphere_sun_disc_scale", "value"), &YutrelEnvironment::set_atmosphere_sun_disc_scale);
	ClassDB::bind_method(D_METHOD("get_atmosphere_sun_disc_scale"), &YutrelEnvironment::get_atmosphere_sun_disc_scale);
	ClassDB::bind_method(D_METHOD("set_atmosphere_sun_disc_intensity", "value"), &YutrelEnvironment::set_atmosphere_sun_disc_intensity);
	ClassDB::bind_method(D_METHOD("get_atmosphere_sun_disc_intensity"), &YutrelEnvironment::get_atmosphere_sun_disc_intensity);
	ClassDB::bind_method(D_METHOD("set_atmosphere_aerial_perspective_view_distance_scale", "value"), &YutrelEnvironment::set_atmosphere_aerial_perspective_view_distance_scale);
	ClassDB::bind_method(D_METHOD("get_atmosphere_aerial_perspective_view_distance_scale"), &YutrelEnvironment::get_atmosphere_aerial_perspective_view_distance_scale);
	ClassDB::bind_method(D_METHOD("set_atmosphere_aerial_perspective_start_depth_km", "value"), &YutrelEnvironment::set_atmosphere_aerial_perspective_start_depth_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_aerial_perspective_start_depth_km"), &YutrelEnvironment::get_atmosphere_aerial_perspective_start_depth_km);
	ClassDB::bind_method(D_METHOD("set_atmosphere_aerial_perspective_max_distance_km", "value"), &YutrelEnvironment::set_atmosphere_aerial_perspective_max_distance_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_aerial_perspective_max_distance_km"), &YutrelEnvironment::get_atmosphere_aerial_perspective_max_distance_km);

	ADD_SUBGROUP("Atmosphere", "atmosphere_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_planet_radius_km", PROPERTY_HINT_RANGE, "100.0,100000.0,1.0,or_greater,suffix:km"), "set_atmosphere_planet_radius_km", "get_atmosphere_planet_radius_km");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_height_km", PROPERTY_HINT_RANGE, "1.0,500.0,0.5,or_greater,suffix:km"), "set_atmosphere_height_km", "get_atmosphere_height_km");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_altitude_offset_km", PROPERTY_HINT_RANGE, "-10.0,100.0,0.01,or_greater,suffix:km"), "set_atmosphere_altitude_offset_km", "get_atmosphere_altitude_offset_km");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "atmosphere_ground_albedo", PROPERTY_HINT_COLOR_NO_ALPHA), "set_atmosphere_ground_albedo", "get_atmosphere_ground_albedo");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "atmosphere_rayleigh_scattering", PROPERTY_HINT_COLOR_NO_ALPHA), "set_atmosphere_rayleigh_scattering", "get_atmosphere_rayleigh_scattering");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_rayleigh_scattering_scale", PROPERTY_HINT_RANGE, "0.0,2.0,0.0001,or_greater"), "set_atmosphere_rayleigh_scattering_scale", "get_atmosphere_rayleigh_scattering_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_rayleigh_scale_height_km", PROPERTY_HINT_RANGE, "0.1,50.0,0.1,or_greater,suffix:km"), "set_atmosphere_rayleigh_scale_height_km", "get_atmosphere_rayleigh_scale_height_km");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "atmosphere_mie_scattering", PROPERTY_HINT_COLOR_NO_ALPHA), "set_atmosphere_mie_scattering", "get_atmosphere_mie_scattering");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_mie_scattering_scale", PROPERTY_HINT_RANGE, "0.0,0.5,0.0001,or_greater"), "set_atmosphere_mie_scattering_scale", "get_atmosphere_mie_scattering_scale");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "atmosphere_mie_absorption", PROPERTY_HINT_COLOR_NO_ALPHA), "set_atmosphere_mie_absorption", "get_atmosphere_mie_absorption");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_mie_absorption_scale", PROPERTY_HINT_RANGE, "0.0,0.5,0.0001,or_greater"), "set_atmosphere_mie_absorption_scale", "get_atmosphere_mie_absorption_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_mie_anisotropy", PROPERTY_HINT_RANGE, "0.0,0.999,0.005"), "set_atmosphere_mie_anisotropy", "get_atmosphere_mie_anisotropy");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_mie_scale_height_km", PROPERTY_HINT_RANGE, "0.05,20.0,0.05,or_greater,suffix:km"), "set_atmosphere_mie_scale_height_km", "get_atmosphere_mie_scale_height_km");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "atmosphere_ozone_absorption", PROPERTY_HINT_COLOR_NO_ALPHA), "set_atmosphere_ozone_absorption", "get_atmosphere_ozone_absorption");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_ozone_absorption_scale", PROPERTY_HINT_RANGE, "0.0,0.2,0.0001,or_greater"), "set_atmosphere_ozone_absorption_scale", "get_atmosphere_ozone_absorption_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_ozone_tent_center_km", PROPERTY_HINT_RANGE, "0.0,100.0,0.5,or_greater,suffix:km"), "set_atmosphere_ozone_tent_center_km", "get_atmosphere_ozone_tent_center_km");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_ozone_tent_width_km", PROPERTY_HINT_RANGE, "0.1,100.0,0.5,or_greater,suffix:km"), "set_atmosphere_ozone_tent_width_km", "get_atmosphere_ozone_tent_width_km");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_multi_scattering_factor", PROPERTY_HINT_RANGE, "0.0,4.0,0.05,or_greater"), "set_atmosphere_multi_scattering_factor", "get_atmosphere_multi_scattering_factor");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "atmosphere_sky_luminance_factor", PROPERTY_HINT_COLOR_NO_ALPHA), "set_atmosphere_sky_luminance_factor", "get_atmosphere_sky_luminance_factor");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "atmosphere_sun_disc_enabled"), "set_atmosphere_sun_disc_enabled", "get_atmosphere_sun_disc_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_sun_disc_scale", PROPERTY_HINT_RANGE, "0.1,10.0,0.05,or_greater"), "set_atmosphere_sun_disc_scale", "get_atmosphere_sun_disc_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_sun_disc_intensity", PROPERTY_HINT_RANGE, "0.0,16.0,0.05,or_greater"), "set_atmosphere_sun_disc_intensity", "get_atmosphere_sun_disc_intensity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_aerial_perspective_view_distance_scale", PROPERTY_HINT_RANGE, "0.0,10.0,0.05,or_greater"), "set_atmosphere_aerial_perspective_view_distance_scale", "get_atmosphere_aerial_perspective_view_distance_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_aerial_perspective_start_depth_km", PROPERTY_HINT_RANGE, "0.0,10.0,0.005,or_greater,suffix:km"), "set_atmosphere_aerial_perspective_start_depth_km", "get_atmosphere_aerial_perspective_start_depth_km");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_aerial_perspective_max_distance_km", PROPERTY_HINT_RANGE, "1.0,256.0,1.0,or_greater,suffix:km"), "set_atmosphere_aerial_perspective_max_distance_km", "get_atmosphere_aerial_perspective_max_distance_km");

	ADD_GROUP("Shadows", "shadow_");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shadow_mode", PROPERTY_HINT_ENUM, "CSM,Ray Traced"), "set_shadow_mode", "get_shadow_mode");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shadow_resolution", PROPERTY_HINT_ENUM, "1024:1024,2048:2048,4096:4096"), "set_shadow_resolution", "get_shadow_resolution");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "shadow_rt_half_resolution"), "set_shadow_rt_half_resolution", "get_shadow_rt_half_resolution");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shadow_rt_samples", PROPERTY_HINT_RANGE, "1,8,1"), "set_shadow_rt_samples", "get_shadow_rt_samples");

	ADD_GROUP("Global Illumination", "gi_");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "gi_mode", PROPERTY_HINT_ENUM, "Off,DDGI,Lumen"), "set_gi_mode", "get_gi_mode");
	ClassDB::bind_method(D_METHOD("set_lumen_surface_cache_atlas_size", "value"), &YutrelEnvironment::set_lumen_surface_cache_atlas_size);
	ClassDB::bind_method(D_METHOD("get_lumen_surface_cache_atlas_size"), &YutrelEnvironment::get_lumen_surface_cache_atlas_size);
	ClassDB::bind_method(D_METHOD("set_lumen_surface_cache_compress", "value"), &YutrelEnvironment::set_lumen_surface_cache_compress);
	ClassDB::bind_method(D_METHOD("get_lumen_surface_cache_compress"), &YutrelEnvironment::get_lumen_surface_cache_compress);
	ClassDB::bind_method(D_METHOD("set_lumen_max_trace_distance", "value"), &YutrelEnvironment::set_lumen_max_trace_distance);
	ClassDB::bind_method(D_METHOD("get_lumen_max_trace_distance"), &YutrelEnvironment::get_lumen_max_trace_distance);
	ClassDB::bind_method(D_METHOD("set_lumen_scene_lighting_update_speed", "value"), &YutrelEnvironment::set_lumen_scene_lighting_update_speed);
	ClassDB::bind_method(D_METHOD("get_lumen_scene_lighting_update_speed"), &YutrelEnvironment::get_lumen_scene_lighting_update_speed);
	ClassDB::bind_method(D_METHOD("set_lumen_final_gather_quality", "value"), &YutrelEnvironment::set_lumen_final_gather_quality);
	ClassDB::bind_method(D_METHOD("get_lumen_final_gather_quality"), &YutrelEnvironment::get_lumen_final_gather_quality);
	ClassDB::bind_method(D_METHOD("set_lumen_radiosity_enabled", "value"), &YutrelEnvironment::set_lumen_radiosity_enabled);
	ClassDB::bind_method(D_METHOD("get_lumen_radiosity_enabled"), &YutrelEnvironment::get_lumen_radiosity_enabled);
	ClassDB::bind_method(D_METHOD("set_lumen_radiance_cache_enabled", "value"), &YutrelEnvironment::set_lumen_radiance_cache_enabled);
	ClassDB::bind_method(D_METHOD("get_lumen_radiance_cache_enabled"), &YutrelEnvironment::get_lumen_radiance_cache_enabled);
	ClassDB::bind_method(D_METHOD("set_lumen_translucency_volume_enabled", "value"), &YutrelEnvironment::set_lumen_translucency_volume_enabled);
	ClassDB::bind_method(D_METHOD("get_lumen_translucency_volume_enabled"), &YutrelEnvironment::get_lumen_translucency_volume_enabled);
	ClassDB::bind_method(D_METHOD("set_lumen_screen_traces_enabled", "value"), &YutrelEnvironment::set_lumen_screen_traces_enabled);
	ClassDB::bind_method(D_METHOD("get_lumen_screen_traces_enabled"), &YutrelEnvironment::get_lumen_screen_traces_enabled);
	ClassDB::bind_method(D_METHOD("set_lumen_short_range_ao_enabled", "value"), &YutrelEnvironment::set_lumen_short_range_ao_enabled);
	ClassDB::bind_method(D_METHOD("get_lumen_short_range_ao_enabled"), &YutrelEnvironment::get_lumen_short_range_ao_enabled);
	ClassDB::bind_method(D_METHOD("set_lumen_reflections_enabled", "value"), &YutrelEnvironment::set_lumen_reflections_enabled);
	ClassDB::bind_method(D_METHOD("get_lumen_reflections_enabled"), &YutrelEnvironment::get_lumen_reflections_enabled);
	ClassDB::bind_method(D_METHOD("set_lumen_reflection_max_roughness", "value"), &YutrelEnvironment::set_lumen_reflection_max_roughness);
	ClassDB::bind_method(D_METHOD("get_lumen_reflection_max_roughness"), &YutrelEnvironment::get_lumen_reflection_max_roughness);
	ClassDB::bind_method(D_METHOD("set_lumen_reflection_fade_length", "value"), &YutrelEnvironment::set_lumen_reflection_fade_length);
	ClassDB::bind_method(D_METHOD("get_lumen_reflection_fade_length"), &YutrelEnvironment::get_lumen_reflection_fade_length);
	ClassDB::bind_method(D_METHOD("set_lumen_reflection_hit_lighting", "value"), &YutrelEnvironment::set_lumen_reflection_hit_lighting);
	ClassDB::bind_method(D_METHOD("get_lumen_reflection_hit_lighting"), &YutrelEnvironment::get_lumen_reflection_hit_lighting);
	ClassDB::bind_method(D_METHOD("set_lumen_reflection_max_bounces", "value"), &YutrelEnvironment::set_lumen_reflection_max_bounces);
	ClassDB::bind_method(D_METHOD("get_lumen_reflection_max_bounces"), &YutrelEnvironment::get_lumen_reflection_max_bounces);
	ClassDB::bind_method(D_METHOD("set_lumen_diffuse_color_boost", "value"), &YutrelEnvironment::set_lumen_diffuse_color_boost);
	ClassDB::bind_method(D_METHOD("get_lumen_diffuse_color_boost"), &YutrelEnvironment::get_lumen_diffuse_color_boost);
	ClassDB::bind_method(D_METHOD("set_lumen_indirect_intensity", "value"), &YutrelEnvironment::set_lumen_indirect_intensity);
	ClassDB::bind_method(D_METHOD("get_lumen_indirect_intensity"), &YutrelEnvironment::get_lumen_indirect_intensity);
	ClassDB::bind_method(D_METHOD("set_lumen_sky_light_leaking", "value"), &YutrelEnvironment::set_lumen_sky_light_leaking);
	ClassDB::bind_method(D_METHOD("get_lumen_sky_light_leaking"), &YutrelEnvironment::get_lumen_sky_light_leaking);

	ADD_GROUP("Lumen", "lumen_");
	ADD_SUBGROUP("Lighting & Gather", "lumen_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_indirect_intensity", PROPERTY_HINT_RANGE, "0,4,0.01,or_greater"), "set_lumen_indirect_intensity", "get_lumen_indirect_intensity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_final_gather_quality", PROPERTY_HINT_RANGE, "0.25,2,0.05,or_greater"), "set_lumen_final_gather_quality", "get_lumen_final_gather_quality");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_max_trace_distance", PROPERTY_HINT_RANGE, "0.01,20971.52,0.01,or_greater,suffix:m"), "set_lumen_max_trace_distance", "get_lumen_max_trace_distance");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_diffuse_color_boost", PROPERTY_HINT_RANGE, "1,4,0.01"), "set_lumen_diffuse_color_boost", "get_lumen_diffuse_color_boost");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_sky_light_leaking", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_lumen_sky_light_leaking", "get_lumen_sky_light_leaking");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_screen_traces_enabled"), "set_lumen_screen_traces_enabled", "get_lumen_screen_traces_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_short_range_ao_enabled"), "set_lumen_short_range_ao_enabled", "get_lumen_short_range_ao_enabled");
	ADD_SUBGROUP("Reflections", "lumen_");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_reflections_enabled"), "set_lumen_reflections_enabled", "get_lumen_reflections_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_reflection_max_roughness", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_lumen_reflection_max_roughness", "get_lumen_reflection_max_roughness");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_reflection_fade_length", PROPERTY_HINT_RANGE, "0.001,1,0.001"), "set_lumen_reflection_fade_length", "get_lumen_reflection_fade_length");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_reflection_hit_lighting"), "set_lumen_reflection_hit_lighting", "get_lumen_reflection_hit_lighting");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "lumen_reflection_max_bounces", PROPERTY_HINT_RANGE, "1,4,1"), "set_lumen_reflection_max_bounces", "get_lumen_reflection_max_bounces");
	ADD_SUBGROUP("Surface Cache & Volumes", "lumen_");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "lumen_surface_cache_atlas_size", PROPERTY_HINT_ENUM, "1024:1024,2048:2048,4096:4096"), "set_lumen_surface_cache_atlas_size", "get_lumen_surface_cache_atlas_size");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_surface_cache_compress"), "set_lumen_surface_cache_compress", "get_lumen_surface_cache_compress");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_scene_lighting_update_speed", PROPERTY_HINT_RANGE, "0.5,4,0.05,or_greater"), "set_lumen_scene_lighting_update_speed", "get_lumen_scene_lighting_update_speed");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_radiosity_enabled"), "set_lumen_radiosity_enabled", "get_lumen_radiosity_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_radiance_cache_enabled"), "set_lumen_radiance_cache_enabled", "get_lumen_radiance_cache_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_translucency_volume_enabled"), "set_lumen_translucency_volume_enabled", "get_lumen_translucency_volume_enabled");

	ADD_GROUP("Ray-Traced AO", "rtao_");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "rtao_enabled"), "set_rtao_enabled", "get_rtao_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "rtao_half_resolution"), "set_rtao_half_resolution", "get_rtao_half_resolution");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rtao_radius", PROPERTY_HINT_RANGE, "0.05,10.0,0.05,suffix:m"), "set_rtao_radius", "get_rtao_radius");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rtao_intensity", PROPERTY_HINT_RANGE, "0.0,4.0,0.05"), "set_rtao_intensity", "get_rtao_intensity");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "rtao_samples", PROPERTY_HINT_RANGE, "1,8,1"), "set_rtao_samples", "get_rtao_samples");

	ADD_GROUP("Ray-Traced Reflections", "rt_reflection_");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "rt_reflection_enabled"), "set_rt_reflection_enabled", "get_rt_reflection_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "rt_reflection_half_resolution"), "set_rt_reflection_half_resolution", "get_rt_reflection_half_resolution");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rt_reflection_max_roughness", PROPERTY_HINT_RANGE, "0.1,1.0,0.05"), "set_rt_reflection_max_roughness", "get_rt_reflection_max_roughness");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "rt_reflection_samples", PROPERTY_HINT_RANGE, "1,4,1"), "set_rt_reflection_samples", "get_rt_reflection_samples");

	ADD_GROUP("Upscaling", "upscaler_");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "upscaler_mode", PROPERTY_HINT_ENUM, "Off,FSR 2,DLSS"), "set_upscaler_mode", "get_upscaler_mode");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "upscaler_quality", PROPERTY_HINT_ENUM, "Native AA,Quality,Balanced,Performance"), "set_upscaler_quality", "get_upscaler_quality");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "upscaler_sharpness", PROPERTY_HINT_RANGE, "0.0,1.0,0.05"), "set_upscaler_sharpness", "get_upscaler_sharpness");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "upscaler_dlss_ray_reconstruction"), "set_upscaler_dlss_ray_reconstruction", "get_upscaler_dlss_ray_reconstruction");

	ADD_GROUP("Exposure", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "exposure", PROPERTY_HINT_RANGE, "0.0,16.0,0.05,or_greater"), "set_exposure", "get_exposure");
	ADD_SUBGROUP("Auto Exposure", "auto_exposure_");
	ClassDB::bind_method(D_METHOD("set_auto_exposure_enabled", "value"), &YutrelEnvironment::set_auto_exposure_enabled);
	ClassDB::bind_method(D_METHOD("get_auto_exposure_enabled"), &YutrelEnvironment::get_auto_exposure_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "auto_exposure_enabled"), "set_auto_exposure_enabled", "get_auto_exposure_enabled");
	ClassDB::bind_method(D_METHOD("set_auto_exposure_compensation", "value"), &YutrelEnvironment::set_auto_exposure_compensation);
	ClassDB::bind_method(D_METHOD("get_auto_exposure_compensation"), &YutrelEnvironment::get_auto_exposure_compensation);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "auto_exposure_compensation", PROPERTY_HINT_RANGE, "-8.0,8.0,0.05,suffix:EV"), "set_auto_exposure_compensation", "get_auto_exposure_compensation");
	ClassDB::bind_method(D_METHOD("set_auto_exposure_min_ev", "value"), &YutrelEnvironment::set_auto_exposure_min_ev);
	ClassDB::bind_method(D_METHOD("get_auto_exposure_min_ev"), &YutrelEnvironment::get_auto_exposure_min_ev);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "auto_exposure_min_ev", PROPERTY_HINT_RANGE, "-12.0,12.0,0.1,suffix:EV"), "set_auto_exposure_min_ev", "get_auto_exposure_min_ev");
	ClassDB::bind_method(D_METHOD("set_auto_exposure_max_ev", "value"), &YutrelEnvironment::set_auto_exposure_max_ev);
	ClassDB::bind_method(D_METHOD("get_auto_exposure_max_ev"), &YutrelEnvironment::get_auto_exposure_max_ev);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "auto_exposure_max_ev", PROPERTY_HINT_RANGE, "-12.0,12.0,0.1,suffix:EV"), "set_auto_exposure_max_ev", "get_auto_exposure_max_ev");
	ClassDB::bind_method(D_METHOD("set_auto_exposure_low_percent", "value"), &YutrelEnvironment::set_auto_exposure_low_percent);
	ClassDB::bind_method(D_METHOD("get_auto_exposure_low_percent"), &YutrelEnvironment::get_auto_exposure_low_percent);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "auto_exposure_low_percent", PROPERTY_HINT_RANGE, "0.0,99.0,1.0,suffix:%"), "set_auto_exposure_low_percent", "get_auto_exposure_low_percent");
	ClassDB::bind_method(D_METHOD("set_auto_exposure_high_percent", "value"), &YutrelEnvironment::set_auto_exposure_high_percent);
	ClassDB::bind_method(D_METHOD("get_auto_exposure_high_percent"), &YutrelEnvironment::get_auto_exposure_high_percent);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "auto_exposure_high_percent", PROPERTY_HINT_RANGE, "1.0,100.0,1.0,suffix:%"), "set_auto_exposure_high_percent", "get_auto_exposure_high_percent");
	ClassDB::bind_method(D_METHOD("set_auto_exposure_speed_up", "value"), &YutrelEnvironment::set_auto_exposure_speed_up);
	ClassDB::bind_method(D_METHOD("get_auto_exposure_speed_up"), &YutrelEnvironment::get_auto_exposure_speed_up);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "auto_exposure_speed_up", PROPERTY_HINT_RANGE, "0.05,20.0,0.05"), "set_auto_exposure_speed_up", "get_auto_exposure_speed_up");
	ClassDB::bind_method(D_METHOD("set_auto_exposure_speed_down", "value"), &YutrelEnvironment::set_auto_exposure_speed_down);
	ClassDB::bind_method(D_METHOD("get_auto_exposure_speed_down"), &YutrelEnvironment::get_auto_exposure_speed_down);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "auto_exposure_speed_down", PROPERTY_HINT_RANGE, "0.05,20.0,0.05"), "set_auto_exposure_speed_down", "get_auto_exposure_speed_down");

	ADD_GROUP("Bloom", "bloom_");
	ClassDB::bind_method(D_METHOD("set_bloom_enabled", "value"), &YutrelEnvironment::set_bloom_enabled);
	ClassDB::bind_method(D_METHOD("get_bloom_enabled"), &YutrelEnvironment::get_bloom_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "bloom_enabled"), "set_bloom_enabled", "get_bloom_enabled");
	ClassDB::bind_method(D_METHOD("set_bloom_intensity", "value"), &YutrelEnvironment::set_bloom_intensity);
	ClassDB::bind_method(D_METHOD("get_bloom_intensity"), &YutrelEnvironment::get_bloom_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "bloom_intensity", PROPERTY_HINT_RANGE, "0.0,2.0,0.01,or_greater"), "set_bloom_intensity", "get_bloom_intensity");
	ClassDB::bind_method(D_METHOD("set_bloom_threshold", "value"), &YutrelEnvironment::set_bloom_threshold);
	ClassDB::bind_method(D_METHOD("get_bloom_threshold"), &YutrelEnvironment::get_bloom_threshold);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "bloom_threshold", PROPERTY_HINT_RANGE, "0.0,16.0,0.05,or_greater"), "set_bloom_threshold", "get_bloom_threshold");
	ClassDB::bind_method(D_METHOD("set_bloom_soft_knee", "value"), &YutrelEnvironment::set_bloom_soft_knee);
	ClassDB::bind_method(D_METHOD("get_bloom_soft_knee"), &YutrelEnvironment::get_bloom_soft_knee);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "bloom_soft_knee", PROPERTY_HINT_RANGE, "0.0,1.0,0.02"), "set_bloom_soft_knee", "get_bloom_soft_knee");
	ClassDB::bind_method(D_METHOD("set_bloom_scatter", "value"), &YutrelEnvironment::set_bloom_scatter);
	ClassDB::bind_method(D_METHOD("get_bloom_scatter"), &YutrelEnvironment::get_bloom_scatter);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "bloom_scatter", PROPERTY_HINT_RANGE, "0.05,0.95,0.02"), "set_bloom_scatter", "get_bloom_scatter");

	ADD_GROUP("Tone Mapping & Color Grading", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "tone_mapping", PROPERTY_HINT_ENUM, "AgX:0,AgX Punchy:1,ACES:2,ACES (Narkowicz):4,None:3"), "set_tone_mapping", "get_tone_mapping");
	ADD_SUBGROUP("Color Grading", "grading_");
	ClassDB::bind_method(D_METHOD("set_grading_temperature", "value"), &YutrelEnvironment::set_grading_temperature);
	ClassDB::bind_method(D_METHOD("get_grading_temperature"), &YutrelEnvironment::get_grading_temperature);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "grading_temperature", PROPERTY_HINT_RANGE, "-1.0,1.0,0.01"), "set_grading_temperature", "get_grading_temperature");
	ClassDB::bind_method(D_METHOD("set_grading_tint", "value"), &YutrelEnvironment::set_grading_tint);
	ClassDB::bind_method(D_METHOD("get_grading_tint"), &YutrelEnvironment::get_grading_tint);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "grading_tint", PROPERTY_HINT_RANGE, "-1.0,1.0,0.01"), "set_grading_tint", "get_grading_tint");
	ClassDB::bind_method(D_METHOD("set_grading_contrast", "value"), &YutrelEnvironment::set_grading_contrast);
	ClassDB::bind_method(D_METHOD("get_grading_contrast"), &YutrelEnvironment::get_grading_contrast);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "grading_contrast", PROPERTY_HINT_RANGE, "0.0,2.0,0.01"), "set_grading_contrast", "get_grading_contrast");
	ClassDB::bind_method(D_METHOD("set_grading_saturation", "value"), &YutrelEnvironment::set_grading_saturation);
	ClassDB::bind_method(D_METHOD("get_grading_saturation"), &YutrelEnvironment::get_grading_saturation);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "grading_saturation", PROPERTY_HINT_RANGE, "0.0,2.0,0.01"), "set_grading_saturation", "get_grading_saturation");
	ADD_SUBGROUP("Color Wheels", "grading_");
	ClassDB::bind_method(D_METHOD("set_grading_shadows", "value"), &YutrelEnvironment::set_grading_shadows);
	ClassDB::bind_method(D_METHOD("get_grading_shadows"), &YutrelEnvironment::get_grading_shadows);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "grading_shadows", PROPERTY_HINT_COLOR_NO_ALPHA), "set_grading_shadows", "get_grading_shadows");
	ClassDB::bind_method(D_METHOD("set_grading_midtones", "value"), &YutrelEnvironment::set_grading_midtones);
	ClassDB::bind_method(D_METHOD("get_grading_midtones"), &YutrelEnvironment::get_grading_midtones);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "grading_midtones", PROPERTY_HINT_COLOR_NO_ALPHA), "set_grading_midtones", "get_grading_midtones");
	ClassDB::bind_method(D_METHOD("set_grading_highlights", "value"), &YutrelEnvironment::set_grading_highlights);
	ClassDB::bind_method(D_METHOD("get_grading_highlights"), &YutrelEnvironment::get_grading_highlights);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "grading_highlights", PROPERTY_HINT_COLOR_NO_ALPHA), "set_grading_highlights", "get_grading_highlights");
	ADD_SUBGROUP("External LUT", "grading_");
	ClassDB::bind_method(D_METHOD("set_grading_lut", "value"), &YutrelEnvironment::set_grading_lut);
	ClassDB::bind_method(D_METHOD("get_grading_lut"), &YutrelEnvironment::get_grading_lut);
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "grading_lut", PROPERTY_HINT_RESOURCE_TYPE, "Texture2D"), "set_grading_lut", "get_grading_lut");
	ClassDB::bind_method(D_METHOD("set_grading_lut_intensity", "value"), &YutrelEnvironment::set_grading_lut_intensity);
	ClassDB::bind_method(D_METHOD("get_grading_lut_intensity"), &YutrelEnvironment::get_grading_lut_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "grading_lut_intensity", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_grading_lut_intensity", "get_grading_lut_intensity");

	ADD_GROUP("Lens & Output", "");
	ClassDB::bind_method(D_METHOD("set_vignette_intensity", "value"), &YutrelEnvironment::set_vignette_intensity);
	ClassDB::bind_method(D_METHOD("get_vignette_intensity"), &YutrelEnvironment::get_vignette_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "vignette_intensity", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_vignette_intensity", "get_vignette_intensity");
	ClassDB::bind_method(D_METHOD("set_vignette_smoothness", "value"), &YutrelEnvironment::set_vignette_smoothness);
	ClassDB::bind_method(D_METHOD("get_vignette_smoothness"), &YutrelEnvironment::get_vignette_smoothness);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "vignette_smoothness", PROPERTY_HINT_RANGE, "0.05,1.0,0.01"), "set_vignette_smoothness", "get_vignette_smoothness");
	ClassDB::bind_method(D_METHOD("set_debanding_enabled", "value"), &YutrelEnvironment::set_debanding_enabled);
	ClassDB::bind_method(D_METHOD("get_debanding_enabled"), &YutrelEnvironment::get_debanding_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "debanding_enabled"), "set_debanding_enabled", "get_debanding_enabled");
}

void YutrelEnvironment::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			Viewport *viewport = get_viewport();
			if (!viewport) {
				return;
			}
			world = viewport->find_world_3d();
			if (world.is_null()) {
				return;
			}
			if (internal_environment.is_null()) {
				internal_environment.instantiate();
			}
			_publish_settings();
			world->connect_changed(callable_mp(this, &YutrelEnvironment::_world_changed));
			_world_changed();
		} break;

		case NOTIFICATION_EXIT_TREE: {
			if (world.is_null()) {
				return;
			}
			world->disconnect_changed(callable_mp(this, &YutrelEnvironment::_world_changed));
			YutrelEnvironmentSettings::erase(internal_environment->get_rid());
			if (world->get_environment() == internal_environment) {
				world->set_environment(previous_environment);
			}
			previous_environment.unref();
			world.unref();
		} break;
	}
}

void YutrelEnvironment::_validate_property(PropertyInfo &p_property) const {
	const StringName &name = p_property.name;
	if (sky_mode == SKY_MODE_CONSTANT_COLOR) {
		if (name == SNAME("sky_texture") || name == SNAME("sky_rotation")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	} else if (sky_mode == SKY_MODE_HDRI) {
		if (sky_texture.is_valid() && name == SNAME("sky_color")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	} else if (sky_mode == SKY_MODE_ATMOSPHERE) {
		if (name == SNAME("sky_color") || name == SNAME("sky_texture") || name == SNAME("sky_rotation")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
		if (!atmosphere_sun_disc_enabled && (name == SNAME("atmosphere_sun_disc_scale") || name == SNAME("atmosphere_sun_disc_intensity"))) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	} else if (sky_mode == SKY_MODE_CUSTOM_SHADER) {
		if (name == SNAME("sky_texture") || name == SNAME("sky_rotation")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
		if (sky_material.is_valid() && sky_material->is_sky() && name == SNAME("sky_color")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	}
	if (sky_mode != SKY_MODE_CUSTOM_SHADER && (name == SNAME("sky_material") || name == SNAME("sky_custom_ibl_update"))) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}
	if (sky_mode != SKY_MODE_ATMOSPHERE && name.operator String().begins_with("atmosphere_")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}

	if (shadow_mode == SHADOW_MODE_CSM) {
		if (name == SNAME("shadow_rt_half_resolution") || name == SNAME("shadow_rt_samples")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	} else if (name == SNAME("shadow_resolution")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}

	if (gi_mode == GI_MODE_LUMEN) {
		if (name.operator String().begins_with("rtao_") || name.operator String().begins_with("rt_reflection_")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		} else if (!lumen.reflections_enabled && name.operator String().begins_with("lumen_reflection_")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	} else {
		if (name.operator String().begins_with("lumen_")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		} else if (!rtao_enabled && name.operator String().begins_with("rtao_") && name != SNAME("rtao_enabled")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		} else if (!rt_reflection_enabled && name.operator String().begins_with("rt_reflection_") && name != SNAME("rt_reflection_enabled")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	}

	if (upscaler_mode == UPSCALER_MODE_OFF) {
		if (name == SNAME("upscaler_quality") || name == SNAME("upscaler_sharpness") || name == SNAME("upscaler_dlss_ray_reconstruction")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	} else if (upscaler_mode != UPSCALER_MODE_FSR2 && name == SNAME("upscaler_sharpness")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	} else if (upscaler_mode != UPSCALER_MODE_DLSS && name == SNAME("upscaler_dlss_ray_reconstruction")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}

	if (auto_exposure_enabled) {
		if (name == SNAME("exposure")) {
			p_property.usage |= PROPERTY_USAGE_READ_ONLY;
		}
	} else if (name.operator String().begins_with("auto_exposure_") && name != SNAME("auto_exposure_enabled")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}

	if (!bloom_enabled && name.operator String().begins_with("bloom_") && name != SNAME("bloom_enabled")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}

	if (grading_lut.is_null() && name == SNAME("grading_lut_intensity")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}
}

void YutrelEnvironment::set_upscaler_mode(UpscalerMode p_value) {
	ERR_FAIL_COND(p_value < UPSCALER_MODE_OFF || p_value > UPSCALER_MODE_DLSS);
	if (upscaler_mode == p_value) {
		return;
	}
	upscaler_mode = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_upscaler_quality(UpscalerQuality p_value) {
	ERR_FAIL_COND(p_value < UPSCALER_QUALITY_NATIVE_AA || p_value > UPSCALER_QUALITY_PERFORMANCE);
	upscaler_quality = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_upscaler_sharpness(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	upscaler_sharpness = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_upscaler_dlss_ray_reconstruction(bool p_enabled) {
	if (upscaler_dlss_ray_reconstruction == p_enabled) {
		return;
	}
	upscaler_dlss_ray_reconstruction = p_enabled;
	_publish_settings();
}

bool YutrelEnvironment::is_dlss_available() {
#ifdef VULKAN_ENABLED
	return YutrelDLSS::is_available();
#else
	return false;
#endif
}

bool YutrelEnvironment::is_dlss_ray_reconstruction_available() {
#ifdef VULKAN_ENABLED
	return YutrelDLSS::is_ray_reconstruction_available();
#else
	return false;
#endif
}

void YutrelEnvironment::set_shadow_mode(ShadowMode p_mode) {
	ERR_FAIL_COND(p_mode != SHADOW_MODE_CSM && p_mode != SHADOW_MODE_RAY_TRACED);
	if (shadow_mode == p_mode) {
		return;
	}
	shadow_mode = p_mode;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_shadow_rt_half_resolution(bool p_enabled) {
	shadow_rt_half_resolution = p_enabled;
	_publish_settings();
}

void YutrelEnvironment::set_shadow_rt_samples(int p_samples) {
	shadow_rt_samples = CLAMP(p_samples, 1, 8);
	_publish_settings();
}

void YutrelEnvironment::set_shadow_resolution(int p_resolution) {
	ERR_FAIL_COND(p_resolution != 1024 && p_resolution != 2048 && p_resolution != 4096);
	shadow_resolution = p_resolution;
	_publish_settings();
}

void YutrelEnvironment::set_sky_mode(SkyMode p_mode) {
	ERR_FAIL_COND(p_mode < SKY_MODE_CONSTANT_COLOR || p_mode > SKY_MODE_CUSTOM_SHADER);
	if (sky_mode == p_mode) {
		return;
	}
	sky_mode = p_mode;
	notify_property_list_changed();
	update_configuration_warnings();
	_publish_settings();
}

void YutrelEnvironment::set_sky_color(const Color &p_color) {
	ERR_FAIL_COND(!Math::is_finite(p_color.r) || !Math::is_finite(p_color.g) || !Math::is_finite(p_color.b) || !Math::is_finite(p_color.a));
	sky_color = p_color;
	_publish_settings();
}

void YutrelEnvironment::set_sky_texture(const Ref<Texture2D> &p_texture) {
	const bool had_texture = sky_texture.is_valid();
	sky_texture = p_texture;
	if (had_texture != sky_texture.is_valid()) {
		notify_property_list_changed();
	}
	_publish_settings();
}

void YutrelEnvironment::_sky_material_changed() {
	notify_property_list_changed();
	update_configuration_warnings();
	_publish_settings();
}

void YutrelEnvironment::set_sky_material(const Ref<YutrelMaterial> &p_material) {
	if (sky_material == p_material) {
		return;
	}
	if (sky_material.is_valid()) {
		sky_material->disconnect_changed(callable_mp(this, &YutrelEnvironment::_sky_material_changed));
	}
	sky_material = p_material;
	if (sky_material.is_valid()) {
		sky_material->connect_changed(callable_mp(this, &YutrelEnvironment::_sky_material_changed));
	}
	notify_property_list_changed();
	update_configuration_warnings();
	_publish_settings();
}

void YutrelEnvironment::set_sky_custom_ibl_update(SkyCustomIBLUpdate p_mode) {
	ERR_FAIL_COND(p_mode != SKY_CUSTOM_IBL_UPDATE_ON_CHANGE && p_mode != SKY_CUSTOM_IBL_UPDATE_EVERY_FRAME);
	if (sky_custom_ibl_update == p_mode) {
		return;
	}
	sky_custom_ibl_update = p_mode;
	_publish_settings();
}

void YutrelEnvironment::set_sky_intensity(float p_intensity) {
	ERR_FAIL_COND(!Math::is_finite(p_intensity) || p_intensity < 0.0f);
	sky_intensity = p_intensity;
	_publish_settings();
}

void YutrelEnvironment::set_sky_rotation(float p_degrees) {
	ERR_FAIL_COND(!Math::is_finite(p_degrees));
	sky_rotation = p_degrees;
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_planet_radius_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_planet_radius_km = MAX(p_value, 100.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_height_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_height_km = MAX(p_value, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_altitude_offset_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_altitude_offset_km = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_ground_albedo(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	atmosphere_ground_albedo = Color(CLAMP(p_value.r, 0.0f, 1.0f), CLAMP(p_value.g, 0.0f, 1.0f), CLAMP(p_value.b, 0.0f, 1.0f));
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_rayleigh_scattering(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	atmosphere_rayleigh_scattering = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_rayleigh_scattering_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_rayleigh_scattering_scale = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_rayleigh_scale_height_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_rayleigh_scale_height_km = MAX(p_value, 0.05f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_mie_scattering(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	atmosphere_mie_scattering = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_mie_scattering_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_mie_scattering_scale = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_mie_absorption(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	atmosphere_mie_absorption = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_mie_absorption_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_mie_absorption_scale = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_mie_anisotropy(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_mie_anisotropy = CLAMP(p_value, 0.0f, 0.999f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_mie_scale_height_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_mie_scale_height_km = MAX(p_value, 0.05f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_ozone_absorption(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	atmosphere_ozone_absorption = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_ozone_absorption_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_ozone_absorption_scale = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_ozone_tent_center_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_ozone_tent_center_km = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_ozone_tent_width_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_ozone_tent_width_km = MAX(p_value, 0.1f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_multi_scattering_factor(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_multi_scattering_factor = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_sky_luminance_factor(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	atmosphere_sky_luminance_factor = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_sun_disc_enabled(bool p_value) {
	if (atmosphere_sun_disc_enabled == p_value) {
		return;
	}
	atmosphere_sun_disc_enabled = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_sun_disc_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_sun_disc_scale = CLAMP(p_value, 0.05f, 20.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_sun_disc_intensity(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_sun_disc_intensity = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_aerial_perspective_view_distance_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_aerial_perspective_view_distance_scale = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_aerial_perspective_start_depth_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_aerial_perspective_start_depth_km = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_aerial_perspective_max_distance_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	atmosphere_aerial_perspective_max_distance_km = MAX(p_value, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_tone_mapping(ToneMapping p_tone_mapping) {
	ERR_FAIL_COND(p_tone_mapping < TONE_MAPPING_AGX || p_tone_mapping > TONE_MAPPING_ACES_NARKOWICZ);
	tone_mapping = p_tone_mapping;
	_publish_settings();
}

void YutrelEnvironment::set_exposure(float p_exposure) {
	ERR_FAIL_COND(!Math::is_finite(p_exposure) || p_exposure < 0.0f);
	exposure = p_exposure;
	_publish_settings();
}

void YutrelEnvironment::set_gi_mode(GIMode p_mode) {
	ERR_FAIL_COND(p_mode < GI_MODE_OFF || p_mode > GI_MODE_LUMEN);
	if (gi_mode == p_mode) {
		return;
	}
	gi_mode = p_mode;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_lumen_surface_cache_atlas_size(int p_value) {
	ERR_FAIL_COND(p_value != 1024 && p_value != 2048 && p_value != 4096);
	lumen.surface_cache_atlas_size = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_surface_cache_compress(bool p_value) {
	lumen.surface_cache_compress = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_max_trace_distance(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	lumen.max_trace_distance = MAX(p_value, 0.01f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_scene_lighting_update_speed(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	lumen.scene_lighting_update_speed = MAX(p_value, 0.5f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_final_gather_quality(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	lumen.final_gather_quality = MAX(p_value, 0.25f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_radiosity_enabled(bool p_value) {
	lumen.radiosity_enabled = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_radiance_cache_enabled(bool p_value) {
	lumen.radiance_cache_enabled = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_translucency_volume_enabled(bool p_value) {
	lumen.translucency_volume_enabled = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_screen_traces_enabled(bool p_value) {
	lumen.screen_traces_enabled = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_short_range_ao_enabled(bool p_value) {
	lumen.short_range_ao_enabled = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_reflections_enabled(bool p_value) {
	if (lumen.reflections_enabled == p_value) {
		return;
	}
	lumen.reflections_enabled = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_lumen_reflection_max_roughness(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	lumen.reflection_max_roughness = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_reflection_fade_length(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	lumen.reflection_fade_length = CLAMP(p_value, 0.001f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_reflection_hit_lighting(bool p_value) {
	lumen.reflection_hit_lighting = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_reflection_max_bounces(int p_value) {
	lumen.reflection_max_bounces = CLAMP(p_value, 1, 4);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_diffuse_color_boost(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	lumen.diffuse_color_boost = CLAMP(p_value, 1.0f, 4.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_indirect_intensity(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	lumen.indirect_intensity = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_sky_light_leaking(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	lumen.sky_light_leaking = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_rtao_enabled(bool p_enabled) {
	if (rtao_enabled == p_enabled) {
		return;
	}
	rtao_enabled = p_enabled;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_rtao_half_resolution(bool p_enabled) {
	rtao_half_resolution = p_enabled;
	_publish_settings();
}

void YutrelEnvironment::set_rtao_radius(float p_radius) {
	ERR_FAIL_COND(!Math::is_finite(p_radius));
	rtao_radius = CLAMP(p_radius, 0.05f, 10.0f);
	_publish_settings();
}

void YutrelEnvironment::set_rtao_intensity(float p_intensity) {
	ERR_FAIL_COND(!Math::is_finite(p_intensity));
	rtao_intensity = CLAMP(p_intensity, 0.0f, 4.0f);
	_publish_settings();
}

void YutrelEnvironment::set_rtao_samples(int p_samples) {
	rtao_samples = CLAMP(p_samples, 1, 8);
	_publish_settings();
}

void YutrelEnvironment::set_rt_reflection_enabled(bool p_enabled) {
	if (rt_reflection_enabled == p_enabled) {
		return;
	}
	rt_reflection_enabled = p_enabled;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_rt_reflection_half_resolution(bool p_enabled) {
	rt_reflection_half_resolution = p_enabled;
	_publish_settings();
}

void YutrelEnvironment::set_rt_reflection_max_roughness(float p_roughness) {
	ERR_FAIL_COND(!Math::is_finite(p_roughness));
	rt_reflection_max_roughness = CLAMP(p_roughness, 0.1f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_rt_reflection_samples(int p_samples) {
	rt_reflection_samples = CLAMP(p_samples, 1, 4);
	_publish_settings();
}

void YutrelEnvironment::set_vignette_intensity(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	vignette_intensity = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_vignette_smoothness(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	vignette_smoothness = CLAMP(p_value, 0.05f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_debanding_enabled(bool p_value) {
	debanding_enabled = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_enabled(bool p_value) {
	if (auto_exposure_enabled == p_value) {
		return;
	}
	auto_exposure_enabled = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_min_ev(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	auto_exposure_min_ev = CLAMP(p_value, -12.0f, 12.0f);
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_max_ev(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	auto_exposure_max_ev = CLAMP(p_value, -12.0f, 12.0f);
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_compensation(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	auto_exposure_compensation = CLAMP(p_value, -8.0f, 8.0f);
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_low_percent(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	auto_exposure_low_percent = CLAMP(p_value, 0.0f, 99.0f);
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_high_percent(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	auto_exposure_high_percent = CLAMP(p_value, 1.0f, 100.0f);
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_speed_up(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	auto_exposure_speed_up = CLAMP(p_value, 0.01f, 20.0f);
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_speed_down(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	auto_exposure_speed_down = CLAMP(p_value, 0.01f, 20.0f);
	_publish_settings();
}

void YutrelEnvironment::set_bloom_enabled(bool p_value) {
	if (bloom_enabled == p_value) {
		return;
	}
	bloom_enabled = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_bloom_intensity(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	bloom_intensity = CLAMP(p_value, 0.0f, 4.0f);
	_publish_settings();
}

void YutrelEnvironment::set_bloom_threshold(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	bloom_threshold = CLAMP(p_value, 0.0f, 64.0f);
	_publish_settings();
}

void YutrelEnvironment::set_bloom_soft_knee(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	bloom_soft_knee = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_bloom_scatter(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	bloom_scatter = CLAMP(p_value, 0.05f, 0.95f);
	_publish_settings();
}

void YutrelEnvironment::set_grading_temperature(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	grading_temperature = CLAMP(p_value, -1.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_grading_tint(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	grading_tint = CLAMP(p_value, -1.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_grading_contrast(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	grading_contrast = CLAMP(p_value, 0.0f, 2.0f);
	_publish_settings();
}

void YutrelEnvironment::set_grading_saturation(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	grading_saturation = CLAMP(p_value, 0.0f, 2.0f);
	_publish_settings();
}

void YutrelEnvironment::set_grading_shadows(const Color &p_value) {
	if (!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b) || !Math::is_finite(p_value.a)) {
		return;
	}
	grading_shadows = Color(CLAMP(p_value.r, 0.0f, 1.0f), CLAMP(p_value.g, 0.0f, 1.0f), CLAMP(p_value.b, 0.0f, 1.0f));
	_publish_settings();
}

void YutrelEnvironment::set_grading_midtones(const Color &p_value) {
	if (!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b) || !Math::is_finite(p_value.a)) {
		return;
	}
	grading_midtones = Color(CLAMP(p_value.r, 0.0f, 1.0f), CLAMP(p_value.g, 0.0f, 1.0f), CLAMP(p_value.b, 0.0f, 1.0f));
	_publish_settings();
}

void YutrelEnvironment::set_grading_highlights(const Color &p_value) {
	if (!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b) || !Math::is_finite(p_value.a)) {
		return;
	}
	grading_highlights = Color(CLAMP(p_value.r, 0.0f, 1.0f), CLAMP(p_value.g, 0.0f, 1.0f), CLAMP(p_value.b, 0.0f, 1.0f));
	_publish_settings();
}

void YutrelEnvironment::set_grading_lut(const Ref<Texture2D> &p_value) {
	if (grading_lut == p_value) {
		return;
	}
	const bool had_lut = grading_lut.is_valid();
	if (grading_lut.is_valid()) {
		grading_lut->disconnect_changed(callable_mp(this, &YutrelEnvironment::_grading_lut_changed));
	}
	grading_lut = p_value;
	if (grading_lut.is_valid()) {
		grading_lut->connect_changed(callable_mp(this, &YutrelEnvironment::_grading_lut_changed));
	}
	if (had_lut != grading_lut.is_valid()) {
		notify_property_list_changed();
	}
	_grading_lut_changed();
}

void YutrelEnvironment::set_grading_lut_intensity(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	grading_lut_intensity = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::_grading_lut_changed() {
	++grading_lut_revision;
	_publish_settings();
}

void YutrelEnvironment::_publish_settings() {
	if (world.is_valid()) {
		YutrelEnvironmentSettings settings;
		settings.tone_mapping = ToneMappingMode(tone_mapping);
		settings.exposure = exposure;
		settings.sky_mode = RendererSceneRenderImplementation::SkyMode(sky_mode);
		settings.linear_sky_color = sky_color.srgb_to_linear();
		settings.sky_texture_rid = sky_texture.is_valid() ? sky_texture->get_rid() : RID();
		settings.sky_material_rid = sky_material.is_valid() ? sky_material->get_rid() : RID();
		settings.sky_custom_ibl_update = RendererSceneRenderImplementation::SkyCustomIBLUpdateMode(sky_custom_ibl_update);
		settings.sky_intensity = sky_intensity;
		settings.sky_rotation_radians = Math::deg_to_rad(sky_rotation);
		settings.atmosphere.planet_radius_km = atmosphere_planet_radius_km;
		settings.atmosphere.atmosphere_height_km = atmosphere_height_km;
		settings.atmosphere.altitude_offset_km = atmosphere_altitude_offset_km;
		settings.atmosphere.linear_ground_albedo = atmosphere_ground_albedo.srgb_to_linear();
		settings.atmosphere.linear_rayleigh_scattering = atmosphere_rayleigh_scattering.srgb_to_linear();
		settings.atmosphere.rayleigh_scattering_scale = atmosphere_rayleigh_scattering_scale;
		settings.atmosphere.rayleigh_scale_height_km = atmosphere_rayleigh_scale_height_km;
		settings.atmosphere.linear_mie_scattering = atmosphere_mie_scattering.srgb_to_linear();
		settings.atmosphere.mie_scattering_scale = atmosphere_mie_scattering_scale;
		settings.atmosphere.linear_mie_absorption = atmosphere_mie_absorption.srgb_to_linear();
		settings.atmosphere.mie_absorption_scale = atmosphere_mie_absorption_scale;
		settings.atmosphere.mie_anisotropy = atmosphere_mie_anisotropy;
		settings.atmosphere.mie_scale_height_km = atmosphere_mie_scale_height_km;
		settings.atmosphere.linear_ozone_absorption = atmosphere_ozone_absorption.srgb_to_linear();
		settings.atmosphere.ozone_absorption_scale = atmosphere_ozone_absorption_scale;
		settings.atmosphere.ozone_tent_center_km = atmosphere_ozone_tent_center_km;
		settings.atmosphere.ozone_tent_width_km = atmosphere_ozone_tent_width_km;
		settings.atmosphere.multi_scattering_factor = atmosphere_multi_scattering_factor;
		settings.atmosphere.linear_sky_luminance_factor = atmosphere_sky_luminance_factor.srgb_to_linear();
		settings.atmosphere.sun_disc_enabled = atmosphere_sun_disc_enabled;
		settings.atmosphere.sun_disc_scale = atmosphere_sun_disc_scale;
		settings.atmosphere.sun_disc_intensity = atmosphere_sun_disc_intensity;
		settings.atmosphere.aerial_perspective_view_distance_scale = atmosphere_aerial_perspective_view_distance_scale;
		settings.atmosphere.aerial_perspective_start_depth_km = atmosphere_aerial_perspective_start_depth_km;
		settings.atmosphere.aerial_perspective_max_distance_km = atmosphere_aerial_perspective_max_distance_km;
		settings.shadow_mode = RendererSceneRenderImplementation::ShadowMode(shadow_mode);
		settings.shadow_resolution = shadow_resolution;
		settings.shadow_rt_half_resolution = shadow_rt_half_resolution;
		settings.shadow_rt_samples = shadow_rt_samples;
		settings.gi_mode = RendererSceneRenderImplementation::GIMode(gi_mode);
		settings.lumen = lumen;
		settings.rtao_enabled = rtao_enabled;
		settings.rtao_half_resolution = rtao_half_resolution;
		settings.rtao_radius = rtao_radius;
		settings.rtao_intensity = rtao_intensity;
		settings.rtao_samples = rtao_samples;
		settings.rt_reflection_enabled = rt_reflection_enabled;
		settings.rt_reflection_half_resolution = rt_reflection_half_resolution;
		settings.rt_reflection_max_roughness = rt_reflection_max_roughness;
		settings.rt_reflection_samples = rt_reflection_samples;
		settings.upscaler_mode = RendererSceneRenderImplementation::UpscalerMode(upscaler_mode);
		settings.upscaler_quality = RendererSceneRenderImplementation::UpscalerQuality(upscaler_quality);
		settings.upscaler_sharpness = upscaler_sharpness;
		settings.dlss_ray_reconstruction = upscaler_dlss_ray_reconstruction;
		settings.vignette_intensity = vignette_intensity;
		settings.vignette_smoothness = vignette_smoothness;
		settings.debanding_enabled = debanding_enabled;
		settings.auto_exposure_enabled = auto_exposure_enabled;
		settings.auto_exposure_min_ev = auto_exposure_min_ev;
		settings.auto_exposure_max_ev = auto_exposure_max_ev;
		settings.auto_exposure_compensation = auto_exposure_compensation;
		settings.auto_exposure_low_percent = auto_exposure_low_percent;
		settings.auto_exposure_high_percent = auto_exposure_high_percent;
		settings.auto_exposure_speed_up = auto_exposure_speed_up;
		settings.auto_exposure_speed_down = auto_exposure_speed_down;
		settings.bloom_enabled = bloom_enabled;
		settings.bloom_intensity = bloom_intensity;
		settings.bloom_threshold = bloom_threshold;
		settings.bloom_soft_knee = bloom_soft_knee;
		settings.bloom_scatter = bloom_scatter;
		settings.grading_temperature = grading_temperature;
		settings.grading_tint = grading_tint;
		settings.grading_contrast = grading_contrast;
		settings.grading_saturation = grading_saturation;
		settings.grading_shadows = grading_shadows.srgb_to_linear();
		settings.grading_midtones = grading_midtones.srgb_to_linear();
		settings.grading_highlights = grading_highlights.srgb_to_linear();
		settings.grading_lut_rid = grading_lut.is_valid() ? grading_lut->get_rid() : RID();
		settings.grading_lut_revision = grading_lut_revision;
		settings.grading_lut_intensity = grading_lut_intensity;
		YutrelEnvironmentSettings::set(internal_environment->get_rid(), settings);
		RenderingServerDefault::redraw_request();
	}
}

void YutrelEnvironment::_world_changed() {
	const Ref<Environment> current = world->get_environment();
	if (current.is_null() || !YutrelEnvironmentSettings::has(current->get_rid())) {
		previous_environment = current;
		world->set_environment(internal_environment);
	}
	update_configuration_warnings();
}

PackedStringArray YutrelEnvironment::get_configuration_warnings() const {
	PackedStringArray warnings = Node::get_configuration_warnings();
	if (world.is_valid() && world->get_environment() != internal_environment) {
		warnings.push_back(RTR("Another environment is active in this World3D. Only one environment can be active in each world."));
	}
	if (sky_mode == SKY_MODE_CUSTOM_SHADER) {
		if (sky_material.is_null()) {
			warnings.push_back(RTR("Sky Mode is set to Custom Shader, but no sky_material is assigned (falling back to sky_color)."));
		} else if (!sky_material->is_sky()) {
			warnings.push_back(RTR("Assigned sky_material does not use a @domain(sky) shader (falling back to sky_color)."));
		}
	}
	return warnings;
}

YutrelEnvironment::~YutrelEnvironment() {
	if (sky_material.is_valid()) {
		sky_material->disconnect_changed(callable_mp(this, &YutrelEnvironment::_sky_material_changed));
	}
	if (grading_lut.is_valid()) {
		grading_lut->disconnect_changed(callable_mp(this, &YutrelEnvironment::_grading_lut_changed));
	}
}
