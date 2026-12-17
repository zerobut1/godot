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
#include "servers/rendering/renderer_rd/yutrel/viewport_settings.h"
#include "servers/rendering/rendering_server_default.h"

static_assert(int(YutrelEnvironment::TONE_MAPPING_AGX) == int(yutrel::ToneMappingMode::AGX));
static_assert(int(YutrelEnvironment::TONE_MAPPING_AGX_PUNCHY) == int(yutrel::ToneMappingMode::AGX_PUNCHY));
static_assert(int(YutrelEnvironment::TONE_MAPPING_ACES) == int(yutrel::ToneMappingMode::ACES));
static_assert(int(YutrelEnvironment::TONE_MAPPING_NONE) == int(yutrel::ToneMappingMode::NONE));
static_assert(int(YutrelEnvironment::TONE_MAPPING_ACES_NARKOWICZ) == int(yutrel::ToneMappingMode::ACES_NARKOWICZ));
static_assert(int(YutrelEnvironment::SKY_MODE_CONSTANT_COLOR) == int(yutrel::SkyMode::CONSTANT_COLOR));
static_assert(int(YutrelEnvironment::SKY_MODE_HDRI) == int(yutrel::SkyMode::HDRI));
static_assert(int(YutrelEnvironment::SKY_MODE_ATMOSPHERE) == int(yutrel::SkyMode::ATMOSPHERE));
static_assert(int(YutrelEnvironment::SKY_MODE_CUSTOM_SHADER) == int(yutrel::SkyMode::CUSTOM_SHADER));
static_assert(int(YutrelEnvironment::SKY_CUSTOM_IBL_UPDATE_ON_CHANGE) == int(yutrel::SkyCustomIBLUpdateMode::ON_CHANGE));
static_assert(int(YutrelEnvironment::SKY_CUSTOM_IBL_UPDATE_EVERY_FRAME) == int(yutrel::SkyCustomIBLUpdateMode::EVERY_FRAME));
static_assert(int(YutrelEnvironment::CLOUD_TRACE_QUARTER) == int(yutrel::CloudTraceResolution::QUARTER));
static_assert(int(YutrelEnvironment::CLOUD_TRACE_FULL) == int(yutrel::CloudTraceResolution::FULL));

static_assert(int(YutrelEnvironment::GI_MODE_OFF) == int(yutrel::GIMode::OFF));
static_assert(int(YutrelEnvironment::GI_MODE_DDGI) == int(yutrel::GIMode::DDGI));
static_assert(int(YutrelEnvironment::GI_MODE_LUMEN) == int(yutrel::GIMode::LUMEN));
static_assert(int(YutrelEnvironment::GI_MODE_PATH_TRACING) == int(yutrel::GIMode::PATH_TRACING));
static_assert(int(YutrelEnvironment::FORWARD_RT_REFLECTION_RATE_AUTO) == int(yutrel::ForwardRTReflectionRate::AUTO));
static_assert(int(YutrelEnvironment::FORWARD_RT_REFLECTION_RATE_FULL) == int(yutrel::ForwardRTReflectionRate::FULL));
static_assert(int(YutrelEnvironment::FORWARD_RT_REFLECTION_RATE_HALF) == int(yutrel::ForwardRTReflectionRate::HALF));
static_assert(int(YutrelEnvironment::FORWARD_RT_REFLECTION_RATE_QUARTER) == int(yutrel::ForwardRTReflectionRate::QUARTER));

static_assert(int(YutrelEnvironment::SHADOW_MODE_CSM) == int(yutrel::ShadowMode::CSM));
static_assert(int(YutrelEnvironment::SHADOW_MODE_RAY_TRACED) == int(yutrel::ShadowMode::RAY_TRACED));

static_assert(int(YutrelEnvironment::UPSCALER_MODE_OFF) == int(yutrel::UpscalerMode::OFF));
static_assert(int(YutrelEnvironment::UPSCALER_MODE_FSR2) == int(yutrel::UpscalerMode::FSR2));
static_assert(int(YutrelEnvironment::UPSCALER_MODE_DLSS) == int(yutrel::UpscalerMode::DLSS));
static_assert(int(YutrelEnvironment::UPSCALER_QUALITY_NATIVE_AA) == int(yutrel::UpscalerQuality::NATIVE_AA));
static_assert(int(YutrelEnvironment::UPSCALER_QUALITY_QUALITY) == int(yutrel::UpscalerQuality::QUALITY));
static_assert(int(YutrelEnvironment::UPSCALER_QUALITY_BALANCED) == int(yutrel::UpscalerQuality::BALANCED));
static_assert(int(YutrelEnvironment::UPSCALER_QUALITY_PERFORMANCE) == int(yutrel::UpscalerQuality::PERFORMANCE));

static_assert(int(YutrelEnvironment::DEBUG_VIEW_FINAL) == int(yutrel::DebugViewMode::FINAL));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_AUTO_EXPOSURE) == int(yutrel::DebugViewMode::AUTO_EXPOSURE));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_LUMEN_OVERVIEW) == int(yutrel::DebugViewMode::LUMEN_OVERVIEW));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_LUMEN_SCREEN_PROBES) == int(yutrel::DebugViewMode::LUMEN_SCREEN_PROBES));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_LUMEN_RADIANCE_CACHE) == int(yutrel::DebugViewMode::LUMEN_RADIANCE_CACHE));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_LUMEN_REFLECTIONS) == int(yutrel::DebugViewMode::LUMEN_REFLECTIONS));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_LUMEN_SHORT_RANGE_AO) == int(yutrel::DebugViewMode::LUMEN_SHORT_RANGE_AO));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_LIGHTING) == int(yutrel::DebugViewMode::LIGHTING));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_SHADOW_MASK) == int(yutrel::DebugViewMode::SHADOW_MASK));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_CSM_CASCADES) == int(yutrel::DebugViewMode::CSM_CASCADES));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_SUBSURFACE_DIFFUSE) == int(yutrel::DebugViewMode::SUBSURFACE_DIFFUSE));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_ALBEDO) == int(yutrel::DebugViewMode::ALBEDO));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_WORLD_NORMAL) == int(yutrel::DebugViewMode::WORLD_NORMAL));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_ROUGHNESS) == int(yutrel::DebugViewMode::ROUGHNESS));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_METALLIC) == int(yutrel::DebugViewMode::METALLIC));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_MATERIAL_AO) == int(yutrel::DebugViewMode::MATERIAL_AO));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_SHADING_MODEL) == int(yutrel::DebugViewMode::SHADING_MODEL));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_GBUFFER_CUSTOM_DATA) == int(yutrel::DebugViewMode::GBUFFER_CUSTOM_DATA));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_DEPTH) == int(yutrel::DebugViewMode::DEPTH));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_MOTION_VECTORS) == int(yutrel::DebugViewMode::MOTION_VECTORS));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_RT_ALBEDO) == int(yutrel::DebugViewMode::RT_ALBEDO));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_RT_WORLD_NORMAL) == int(yutrel::DebugViewMode::RT_WORLD_NORMAL));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_RT_GEOMETRIC_NORMAL) == int(yutrel::DebugViewMode::RT_GEOMETRIC_NORMAL));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_RT_ROUGHNESS) == int(yutrel::DebugViewMode::RT_ROUGHNESS));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_RT_METALLIC) == int(yutrel::DebugViewMode::RT_METALLIC));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_RT_EMISSIVE) == int(yutrel::DebugViewMode::RT_EMISSIVE));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_RT_HIT_FACE) == int(yutrel::DebugViewMode::RT_HIT_FACE));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_DDGI_INDIRECT) == int(yutrel::DebugViewMode::DDGI_INDIRECT));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_DDGI_PROBES) == int(yutrel::DebugViewMode::DDGI_PROBES));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_RTAO) == int(yutrel::DebugViewMode::RTAO));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_RT_REFLECTION) == int(yutrel::DebugViewMode::RT_REFLECTION));
static_assert(int(YutrelEnvironment::DEBUG_VIEW_MAX) == int(yutrel::DebugViewMode::MAX));
static_assert(int(YutrelEnvironment::SUBJECT_GRADING_SHAPER_TONEMAPPED_SRGB) == int(yutrel::SubjectGradingShaper::TONEMAPPED_SRGB));
static_assert(int(YutrelEnvironment::SUBJECT_GRADING_SHAPER_LINEAR_HDR_LOG2) == int(yutrel::SubjectGradingShaper::LINEAR_HDR_LOG2));

void YutrelEnvironment::_bind_methods() {
	BIND_ENUM_CONSTANT(DEBUG_VIEW_FINAL);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_AUTO_EXPOSURE);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_LUMEN_OVERVIEW);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_LUMEN_SCREEN_PROBES);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_LUMEN_RADIANCE_CACHE);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_LUMEN_REFLECTIONS);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_LUMEN_SHORT_RANGE_AO);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_LIGHTING);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_SHADOW_MASK);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_CSM_CASCADES);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_SUBSURFACE_DIFFUSE);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_ALBEDO);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_WORLD_NORMAL);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_ROUGHNESS);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_METALLIC);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_MATERIAL_AO);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_SHADING_MODEL);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_GBUFFER_CUSTOM_DATA);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_DEPTH);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_MOTION_VECTORS);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_RT_ALBEDO);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_RT_WORLD_NORMAL);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_RT_GEOMETRIC_NORMAL);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_RT_ROUGHNESS);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_RT_METALLIC);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_RT_EMISSIVE);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_RT_HIT_FACE);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_DDGI_INDIRECT);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_DDGI_PROBES);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_RTAO);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_RT_REFLECTION);
	BIND_ENUM_CONSTANT(DEBUG_VIEW_MAX);

	BIND_ENUM_CONSTANT(UPSCALER_MODE_OFF);
	BIND_ENUM_CONSTANT(UPSCALER_MODE_FSR2);
	BIND_ENUM_CONSTANT(UPSCALER_MODE_DLSS);
	BIND_ENUM_CONSTANT(UPSCALER_QUALITY_NATIVE_AA);
	BIND_ENUM_CONSTANT(UPSCALER_QUALITY_QUALITY);
	BIND_ENUM_CONSTANT(UPSCALER_QUALITY_BALANCED);
	BIND_ENUM_CONSTANT(UPSCALER_QUALITY_PERFORMANCE);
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
	BIND_ENUM_CONSTANT(CLOUD_TRACE_QUARTER);
	BIND_ENUM_CONSTANT(CLOUD_TRACE_FULL);
	BIND_ENUM_CONSTANT(GI_MODE_OFF);
	BIND_ENUM_CONSTANT(GI_MODE_DDGI);
	BIND_ENUM_CONSTANT(GI_MODE_LUMEN);
	BIND_ENUM_CONSTANT(GI_MODE_PATH_TRACING);
	BIND_ENUM_CONSTANT(FORWARD_RT_REFLECTION_RATE_AUTO);
	BIND_ENUM_CONSTANT(FORWARD_RT_REFLECTION_RATE_FULL);
	BIND_ENUM_CONSTANT(FORWARD_RT_REFLECTION_RATE_HALF);
	BIND_ENUM_CONSTANT(FORWARD_RT_REFLECTION_RATE_QUARTER);
	BIND_ENUM_CONSTANT(SUBJECT_GRADING_SHAPER_TONEMAPPED_SRGB);
	BIND_ENUM_CONSTANT(SUBJECT_GRADING_SHAPER_LINEAR_HDR_LOG2);

	ClassDB::bind_static_method("YutrelEnvironment", D_METHOD("is_dlss_available"), &YutrelEnvironment::is_dlss_available);
	ClassDB::bind_static_method("YutrelEnvironment", D_METHOD("is_dlss_ray_reconstruction_available"), &YutrelEnvironment::is_dlss_ray_reconstruction_available);
	ClassDB::bind_static_method("YutrelEnvironment", D_METHOD("set_viewport_debug_view", "viewport", "mode"), &YutrelEnvironment::set_viewport_debug_view);
	ClassDB::bind_static_method("YutrelEnvironment", D_METHOD("get_viewport_debug_view", "viewport"), &YutrelEnvironment::get_viewport_debug_view);

	// =========================================================================
	// Group 1: Sky & Clouds (63 properties)
	// =========================================================================
	ADD_GROUP("Sky & Clouds", "sky_");
	ClassDB::bind_method(D_METHOD("set_sky_mode", "sky_mode"), &YutrelEnvironment::set_sky_mode);
	ClassDB::bind_method(D_METHOD("get_sky_mode"), &YutrelEnvironment::get_sky_mode);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "sky_mode", PROPERTY_HINT_ENUM, "Constant Color,HDRI Texture,Physical Atmosphere,Custom Shader"), "set_sky_mode", "get_sky_mode");
	ClassDB::bind_method(D_METHOD("set_sky_color", "sky_color"), &YutrelEnvironment::set_sky_color);
	ClassDB::bind_method(D_METHOD("get_sky_color"), &YutrelEnvironment::get_sky_color);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "sky_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_sky_color", "get_sky_color");
	ClassDB::bind_method(D_METHOD("set_sky_texture", "sky_texture"), &YutrelEnvironment::set_sky_texture);
	ClassDB::bind_method(D_METHOD("get_sky_texture"), &YutrelEnvironment::get_sky_texture);
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "sky_texture", PROPERTY_HINT_RESOURCE_TYPE, "Texture2D"), "set_sky_texture", "get_sky_texture");
	ClassDB::bind_method(D_METHOD("set_sky_material", "sky_material"), &YutrelEnvironment::set_sky_material);
	ClassDB::bind_method(D_METHOD("get_sky_material"), &YutrelEnvironment::get_sky_material);
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "sky_material", PROPERTY_HINT_RESOURCE_TYPE, "YutrelMaterial"), "set_sky_material", "get_sky_material");
	ClassDB::bind_method(D_METHOD("set_sky_custom_ibl_update", "mode"), &YutrelEnvironment::set_sky_custom_ibl_update);
	ClassDB::bind_method(D_METHOD("get_sky_custom_ibl_update"), &YutrelEnvironment::get_sky_custom_ibl_update);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "sky_custom_ibl_update", PROPERTY_HINT_ENUM, "On Change,Every Frame"), "set_sky_custom_ibl_update", "get_sky_custom_ibl_update");
	ClassDB::bind_method(D_METHOD("set_sky_intensity", "sky_intensity"), &YutrelEnvironment::set_sky_intensity);
	ClassDB::bind_method(D_METHOD("get_sky_intensity"), &YutrelEnvironment::get_sky_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sky_intensity", PROPERTY_HINT_RANGE, "0.0,16.0,0.05,or_greater"), "set_sky_intensity", "get_sky_intensity");
	ClassDB::bind_method(D_METHOD("set_sky_rotation", "sky_rotation"), &YutrelEnvironment::set_sky_rotation);
	ClassDB::bind_method(D_METHOD("get_sky_rotation"), &YutrelEnvironment::get_sky_rotation);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sky_rotation", PROPERTY_HINT_RANGE, "-180.0,180.0,0.5,suffix:\u00b0"), "set_sky_rotation", "get_sky_rotation");

	ADD_SUBGROUP("Atmosphere", "atmosphere_");
	ClassDB::bind_method(D_METHOD("set_atmosphere_planet_radius_km", "value"), &YutrelEnvironment::set_atmosphere_planet_radius_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_planet_radius_km"), &YutrelEnvironment::get_atmosphere_planet_radius_km);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_planet_radius_km", PROPERTY_HINT_RANGE, "100.0,100000.0,1.0,or_greater,suffix:km"), "set_atmosphere_planet_radius_km", "get_atmosphere_planet_radius_km");
	ClassDB::bind_method(D_METHOD("set_atmosphere_height_km", "value"), &YutrelEnvironment::set_atmosphere_height_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_height_km"), &YutrelEnvironment::get_atmosphere_height_km);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_height_km", PROPERTY_HINT_RANGE, "1.0,500.0,0.5,or_greater,suffix:km"), "set_atmosphere_height_km", "get_atmosphere_height_km");
	ClassDB::bind_method(D_METHOD("set_atmosphere_altitude_offset_km", "value"), &YutrelEnvironment::set_atmosphere_altitude_offset_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_altitude_offset_km"), &YutrelEnvironment::get_atmosphere_altitude_offset_km);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_altitude_offset_km", PROPERTY_HINT_RANGE, "-10.0,100.0,0.01,or_greater,suffix:km"), "set_atmosphere_altitude_offset_km", "get_atmosphere_altitude_offset_km");
	ClassDB::bind_method(D_METHOD("set_atmosphere_ground_albedo", "value"), &YutrelEnvironment::set_atmosphere_ground_albedo);
	ClassDB::bind_method(D_METHOD("get_atmosphere_ground_albedo"), &YutrelEnvironment::get_atmosphere_ground_albedo);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "atmosphere_ground_albedo", PROPERTY_HINT_COLOR_NO_ALPHA), "set_atmosphere_ground_albedo", "get_atmosphere_ground_albedo");
	ClassDB::bind_method(D_METHOD("set_atmosphere_rayleigh_scattering", "value"), &YutrelEnvironment::set_atmosphere_rayleigh_scattering);
	ClassDB::bind_method(D_METHOD("get_atmosphere_rayleigh_scattering"), &YutrelEnvironment::get_atmosphere_rayleigh_scattering);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "atmosphere_rayleigh_scattering", PROPERTY_HINT_COLOR_NO_ALPHA), "set_atmosphere_rayleigh_scattering", "get_atmosphere_rayleigh_scattering");
	ClassDB::bind_method(D_METHOD("set_atmosphere_rayleigh_scattering_scale", "value"), &YutrelEnvironment::set_atmosphere_rayleigh_scattering_scale);
	ClassDB::bind_method(D_METHOD("get_atmosphere_rayleigh_scattering_scale"), &YutrelEnvironment::get_atmosphere_rayleigh_scattering_scale);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_rayleigh_scattering_scale", PROPERTY_HINT_RANGE, "0.0,2.0,0.0001,or_greater"), "set_atmosphere_rayleigh_scattering_scale", "get_atmosphere_rayleigh_scattering_scale");
	ClassDB::bind_method(D_METHOD("set_atmosphere_rayleigh_scale_height_km", "value"), &YutrelEnvironment::set_atmosphere_rayleigh_scale_height_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_rayleigh_scale_height_km"), &YutrelEnvironment::get_atmosphere_rayleigh_scale_height_km);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_rayleigh_scale_height_km", PROPERTY_HINT_RANGE, "0.1,50.0,0.1,or_greater,suffix:km"), "set_atmosphere_rayleigh_scale_height_km", "get_atmosphere_rayleigh_scale_height_km");
	ClassDB::bind_method(D_METHOD("set_atmosphere_mie_scattering", "value"), &YutrelEnvironment::set_atmosphere_mie_scattering);
	ClassDB::bind_method(D_METHOD("get_atmosphere_mie_scattering"), &YutrelEnvironment::get_atmosphere_mie_scattering);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "atmosphere_mie_scattering", PROPERTY_HINT_COLOR_NO_ALPHA), "set_atmosphere_mie_scattering", "get_atmosphere_mie_scattering");
	ClassDB::bind_method(D_METHOD("set_atmosphere_mie_scattering_scale", "value"), &YutrelEnvironment::set_atmosphere_mie_scattering_scale);
	ClassDB::bind_method(D_METHOD("get_atmosphere_mie_scattering_scale"), &YutrelEnvironment::get_atmosphere_mie_scattering_scale);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_mie_scattering_scale", PROPERTY_HINT_RANGE, "0.0,0.5,0.0001,or_greater"), "set_atmosphere_mie_scattering_scale", "get_atmosphere_mie_scattering_scale");
	ClassDB::bind_method(D_METHOD("set_atmosphere_mie_absorption", "value"), &YutrelEnvironment::set_atmosphere_mie_absorption);
	ClassDB::bind_method(D_METHOD("get_atmosphere_mie_absorption"), &YutrelEnvironment::get_atmosphere_mie_absorption);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "atmosphere_mie_absorption", PROPERTY_HINT_COLOR_NO_ALPHA), "set_atmosphere_mie_absorption", "get_atmosphere_mie_absorption");
	ClassDB::bind_method(D_METHOD("set_atmosphere_mie_absorption_scale", "value"), &YutrelEnvironment::set_atmosphere_mie_absorption_scale);
	ClassDB::bind_method(D_METHOD("get_atmosphere_mie_absorption_scale"), &YutrelEnvironment::get_atmosphere_mie_absorption_scale);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_mie_absorption_scale", PROPERTY_HINT_RANGE, "0.0,0.5,0.0001,or_greater"), "set_atmosphere_mie_absorption_scale", "get_atmosphere_mie_absorption_scale");
	ClassDB::bind_method(D_METHOD("set_atmosphere_mie_anisotropy", "value"), &YutrelEnvironment::set_atmosphere_mie_anisotropy);
	ClassDB::bind_method(D_METHOD("get_atmosphere_mie_anisotropy"), &YutrelEnvironment::get_atmosphere_mie_anisotropy);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_mie_anisotropy", PROPERTY_HINT_RANGE, "0.0,0.999,0.005"), "set_atmosphere_mie_anisotropy", "get_atmosphere_mie_anisotropy");
	ClassDB::bind_method(D_METHOD("set_atmosphere_mie_scale_height_km", "value"), &YutrelEnvironment::set_atmosphere_mie_scale_height_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_mie_scale_height_km"), &YutrelEnvironment::get_atmosphere_mie_scale_height_km);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_mie_scale_height_km", PROPERTY_HINT_RANGE, "0.05,20.0,0.05,or_greater,suffix:km"), "set_atmosphere_mie_scale_height_km", "get_atmosphere_mie_scale_height_km");
	ClassDB::bind_method(D_METHOD("set_atmosphere_ozone_absorption", "value"), &YutrelEnvironment::set_atmosphere_ozone_absorption);
	ClassDB::bind_method(D_METHOD("get_atmosphere_ozone_absorption"), &YutrelEnvironment::get_atmosphere_ozone_absorption);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "atmosphere_ozone_absorption", PROPERTY_HINT_COLOR_NO_ALPHA), "set_atmosphere_ozone_absorption", "get_atmosphere_ozone_absorption");
	ClassDB::bind_method(D_METHOD("set_atmosphere_ozone_absorption_scale", "value"), &YutrelEnvironment::set_atmosphere_ozone_absorption_scale);
	ClassDB::bind_method(D_METHOD("get_atmosphere_ozone_absorption_scale"), &YutrelEnvironment::get_atmosphere_ozone_absorption_scale);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_ozone_absorption_scale", PROPERTY_HINT_RANGE, "0.0,0.2,0.0001,or_greater"), "set_atmosphere_ozone_absorption_scale", "get_atmosphere_ozone_absorption_scale");
	ClassDB::bind_method(D_METHOD("set_atmosphere_ozone_tent_center_km", "value"), &YutrelEnvironment::set_atmosphere_ozone_tent_center_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_ozone_tent_center_km"), &YutrelEnvironment::get_atmosphere_ozone_tent_center_km);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_ozone_tent_center_km", PROPERTY_HINT_RANGE, "0.0,100.0,0.5,or_greater,suffix:km"), "set_atmosphere_ozone_tent_center_km", "get_atmosphere_ozone_tent_center_km");
	ClassDB::bind_method(D_METHOD("set_atmosphere_ozone_tent_width_km", "value"), &YutrelEnvironment::set_atmosphere_ozone_tent_width_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_ozone_tent_width_km"), &YutrelEnvironment::get_atmosphere_ozone_tent_width_km);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_ozone_tent_width_km", PROPERTY_HINT_RANGE, "0.1,100.0,0.5,or_greater,suffix:km"), "set_atmosphere_ozone_tent_width_km", "get_atmosphere_ozone_tent_width_km");
	ClassDB::bind_method(D_METHOD("set_atmosphere_multi_scattering_factor", "value"), &YutrelEnvironment::set_atmosphere_multi_scattering_factor);
	ClassDB::bind_method(D_METHOD("get_atmosphere_multi_scattering_factor"), &YutrelEnvironment::get_atmosphere_multi_scattering_factor);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_multi_scattering_factor", PROPERTY_HINT_RANGE, "0.0,4.0,0.05,or_greater"), "set_atmosphere_multi_scattering_factor", "get_atmosphere_multi_scattering_factor");
	ClassDB::bind_method(D_METHOD("set_atmosphere_sky_luminance_factor", "value"), &YutrelEnvironment::set_atmosphere_sky_luminance_factor);
	ClassDB::bind_method(D_METHOD("get_atmosphere_sky_luminance_factor"), &YutrelEnvironment::get_atmosphere_sky_luminance_factor);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "atmosphere_sky_luminance_factor", PROPERTY_HINT_COLOR_NO_ALPHA), "set_atmosphere_sky_luminance_factor", "get_atmosphere_sky_luminance_factor");
	ClassDB::bind_method(D_METHOD("set_atmosphere_sun_disc_enabled", "value"), &YutrelEnvironment::set_atmosphere_sun_disc_enabled);
	ClassDB::bind_method(D_METHOD("get_atmosphere_sun_disc_enabled"), &YutrelEnvironment::get_atmosphere_sun_disc_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "atmosphere_sun_disc_enabled"), "set_atmosphere_sun_disc_enabled", "get_atmosphere_sun_disc_enabled");
	ClassDB::bind_method(D_METHOD("set_atmosphere_sun_disc_scale", "value"), &YutrelEnvironment::set_atmosphere_sun_disc_scale);
	ClassDB::bind_method(D_METHOD("get_atmosphere_sun_disc_scale"), &YutrelEnvironment::get_atmosphere_sun_disc_scale);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_sun_disc_scale", PROPERTY_HINT_RANGE, "0.1,10.0,0.05,or_greater"), "set_atmosphere_sun_disc_scale", "get_atmosphere_sun_disc_scale");
	ClassDB::bind_method(D_METHOD("set_atmosphere_sun_disc_intensity", "value"), &YutrelEnvironment::set_atmosphere_sun_disc_intensity);
	ClassDB::bind_method(D_METHOD("get_atmosphere_sun_disc_intensity"), &YutrelEnvironment::get_atmosphere_sun_disc_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_sun_disc_intensity", PROPERTY_HINT_RANGE, "0.0,16.0,0.05,or_greater"), "set_atmosphere_sun_disc_intensity", "get_atmosphere_sun_disc_intensity");
	ClassDB::bind_method(D_METHOD("set_atmosphere_aerial_perspective_view_distance_scale", "value"), &YutrelEnvironment::set_atmosphere_aerial_perspective_view_distance_scale);
	ClassDB::bind_method(D_METHOD("get_atmosphere_aerial_perspective_view_distance_scale"), &YutrelEnvironment::get_atmosphere_aerial_perspective_view_distance_scale);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_aerial_perspective_view_distance_scale", PROPERTY_HINT_RANGE, "0.0,10.0,0.05,or_greater"), "set_atmosphere_aerial_perspective_view_distance_scale", "get_atmosphere_aerial_perspective_view_distance_scale");
	ClassDB::bind_method(D_METHOD("set_atmosphere_aerial_perspective_start_depth_km", "value"), &YutrelEnvironment::set_atmosphere_aerial_perspective_start_depth_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_aerial_perspective_start_depth_km"), &YutrelEnvironment::get_atmosphere_aerial_perspective_start_depth_km);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_aerial_perspective_start_depth_km", PROPERTY_HINT_RANGE, "0.0,10.0,0.005,or_greater,suffix:km"), "set_atmosphere_aerial_perspective_start_depth_km", "get_atmosphere_aerial_perspective_start_depth_km");
	ClassDB::bind_method(D_METHOD("set_atmosphere_aerial_perspective_max_distance_km", "value"), &YutrelEnvironment::set_atmosphere_aerial_perspective_max_distance_km);
	ClassDB::bind_method(D_METHOD("get_atmosphere_aerial_perspective_max_distance_km"), &YutrelEnvironment::get_atmosphere_aerial_perspective_max_distance_km);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "atmosphere_aerial_perspective_max_distance_km", PROPERTY_HINT_RANGE, "1.0,256.0,1.0,or_greater,suffix:km"), "set_atmosphere_aerial_perspective_max_distance_km", "get_atmosphere_aerial_perspective_max_distance_km");

	ADD_SUBGROUP("Volumetric Clouds", "cloud_");
	ClassDB::bind_method(D_METHOD("set_cloud_enabled", "value"), &YutrelEnvironment::set_cloud_enabled);
	ClassDB::bind_method(D_METHOD("get_cloud_enabled"), &YutrelEnvironment::get_cloud_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "cloud_enabled"), "set_cloud_enabled", "get_cloud_enabled");
	ClassDB::bind_method(D_METHOD("set_cloud_layer_bottom_km", "value"), &YutrelEnvironment::set_cloud_layer_bottom_km);
	ClassDB::bind_method(D_METHOD("get_cloud_layer_bottom_km"), &YutrelEnvironment::get_cloud_layer_bottom_km);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_layer_bottom_km", PROPERTY_HINT_RANGE, "0.1,20.0,0.01,suffix:km"), "set_cloud_layer_bottom_km", "get_cloud_layer_bottom_km");
	ClassDB::bind_method(D_METHOD("set_cloud_layer_height_km", "value"), &YutrelEnvironment::set_cloud_layer_height_km);
	ClassDB::bind_method(D_METHOD("get_cloud_layer_height_km"), &YutrelEnvironment::get_cloud_layer_height_km);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_layer_height_km", PROPERTY_HINT_RANGE, "0.2,20.0,0.01,suffix:km"), "set_cloud_layer_height_km", "get_cloud_layer_height_km");
	ClassDB::bind_method(D_METHOD("set_cloud_coverage", "value"), &YutrelEnvironment::set_cloud_coverage);
	ClassDB::bind_method(D_METHOD("get_cloud_coverage"), &YutrelEnvironment::get_cloud_coverage);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_coverage", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_cloud_coverage", "get_cloud_coverage");
	ClassDB::bind_method(D_METHOD("set_cloud_type", "value"), &YutrelEnvironment::set_cloud_type);
	ClassDB::bind_method(D_METHOD("get_cloud_type"), &YutrelEnvironment::get_cloud_type);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_type", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_cloud_type", "get_cloud_type");
	ClassDB::bind_method(D_METHOD("set_cloud_density", "value"), &YutrelEnvironment::set_cloud_density);
	ClassDB::bind_method(D_METHOD("get_cloud_density"), &YutrelEnvironment::get_cloud_density);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_density", PROPERTY_HINT_RANGE, "0.0,0.5,0.001"), "set_cloud_density", "get_cloud_density");
	ClassDB::bind_method(D_METHOD("set_cloud_erosion_strength", "value"), &YutrelEnvironment::set_cloud_erosion_strength);
	ClassDB::bind_method(D_METHOD("get_cloud_erosion_strength"), &YutrelEnvironment::get_cloud_erosion_strength);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_erosion_strength", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_cloud_erosion_strength", "get_cloud_erosion_strength");
	ClassDB::bind_method(D_METHOD("set_cloud_shape_scale", "value"), &YutrelEnvironment::set_cloud_shape_scale);
	ClassDB::bind_method(D_METHOD("get_cloud_shape_scale"), &YutrelEnvironment::get_cloud_shape_scale);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_shape_scale", PROPERTY_HINT_RANGE, "0.1,10.0,0.01"), "set_cloud_shape_scale", "get_cloud_shape_scale");
	ClassDB::bind_method(D_METHOD("set_cloud_detail_scale", "value"), &YutrelEnvironment::set_cloud_detail_scale);
	ClassDB::bind_method(D_METHOD("get_cloud_detail_scale"), &YutrelEnvironment::get_cloud_detail_scale);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_detail_scale", PROPERTY_HINT_RANGE, "0.1,10.0,0.01"), "set_cloud_detail_scale", "get_cloud_detail_scale");
	ClassDB::bind_method(D_METHOD("set_cloud_albedo", "value"), &YutrelEnvironment::set_cloud_albedo);
	ClassDB::bind_method(D_METHOD("get_cloud_albedo"), &YutrelEnvironment::get_cloud_albedo);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "cloud_albedo", PROPERTY_HINT_COLOR_NO_ALPHA), "set_cloud_albedo", "get_cloud_albedo");
	ClassDB::bind_method(D_METHOD("set_cloud_multi_scattering_contribution", "value"), &YutrelEnvironment::set_cloud_multi_scattering_contribution);
	ClassDB::bind_method(D_METHOD("get_cloud_multi_scattering_contribution"), &YutrelEnvironment::get_cloud_multi_scattering_contribution);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_multi_scattering_contribution", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_cloud_multi_scattering_contribution", "get_cloud_multi_scattering_contribution");
	ClassDB::bind_method(D_METHOD("set_cloud_multi_scattering_occlusion", "value"), &YutrelEnvironment::set_cloud_multi_scattering_occlusion);
	ClassDB::bind_method(D_METHOD("get_cloud_multi_scattering_occlusion"), &YutrelEnvironment::get_cloud_multi_scattering_occlusion);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_multi_scattering_occlusion", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_cloud_multi_scattering_occlusion", "get_cloud_multi_scattering_occlusion");
	ClassDB::bind_method(D_METHOD("set_cloud_multi_scattering_eccentricity", "value"), &YutrelEnvironment::set_cloud_multi_scattering_eccentricity);
	ClassDB::bind_method(D_METHOD("get_cloud_multi_scattering_eccentricity"), &YutrelEnvironment::get_cloud_multi_scattering_eccentricity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_multi_scattering_eccentricity", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_cloud_multi_scattering_eccentricity", "get_cloud_multi_scattering_eccentricity");
	ClassDB::bind_method(D_METHOD("set_cloud_phase_g1", "value"), &YutrelEnvironment::set_cloud_phase_g1);
	ClassDB::bind_method(D_METHOD("get_cloud_phase_g1"), &YutrelEnvironment::get_cloud_phase_g1);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_phase_g1", PROPERTY_HINT_RANGE, "0.0,0.95,0.01"), "set_cloud_phase_g1", "get_cloud_phase_g1");
	ClassDB::bind_method(D_METHOD("set_cloud_phase_g2", "value"), &YutrelEnvironment::set_cloud_phase_g2);
	ClassDB::bind_method(D_METHOD("get_cloud_phase_g2"), &YutrelEnvironment::get_cloud_phase_g2);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_phase_g2", PROPERTY_HINT_RANGE, "-0.95,0.0,0.01"), "set_cloud_phase_g2", "get_cloud_phase_g2");
	ClassDB::bind_method(D_METHOD("set_cloud_phase_blend", "value"), &YutrelEnvironment::set_cloud_phase_blend);
	ClassDB::bind_method(D_METHOD("get_cloud_phase_blend"), &YutrelEnvironment::get_cloud_phase_blend);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_phase_blend", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_cloud_phase_blend", "get_cloud_phase_blend");
	ClassDB::bind_method(D_METHOD("set_cloud_powder_strength", "value"), &YutrelEnvironment::set_cloud_powder_strength);
	ClassDB::bind_method(D_METHOD("get_cloud_powder_strength"), &YutrelEnvironment::get_cloud_powder_strength);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_powder_strength", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_cloud_powder_strength", "get_cloud_powder_strength");
	ClassDB::bind_method(D_METHOD("set_cloud_ambient_intensity", "value"), &YutrelEnvironment::set_cloud_ambient_intensity);
	ClassDB::bind_method(D_METHOD("get_cloud_ambient_intensity"), &YutrelEnvironment::get_cloud_ambient_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_ambient_intensity", PROPERTY_HINT_RANGE, "0.0,4.0,0.01"), "set_cloud_ambient_intensity", "get_cloud_ambient_intensity");
	ClassDB::bind_method(D_METHOD("set_cloud_ground_bounce_intensity", "value"), &YutrelEnvironment::set_cloud_ground_bounce_intensity);
	ClassDB::bind_method(D_METHOD("get_cloud_ground_bounce_intensity"), &YutrelEnvironment::get_cloud_ground_bounce_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_ground_bounce_intensity", PROPERTY_HINT_RANGE, "0.0,2.0,0.01"), "set_cloud_ground_bounce_intensity", "get_cloud_ground_bounce_intensity");
	ClassDB::bind_method(D_METHOD("set_cloud_wind_velocity", "value"), &YutrelEnvironment::set_cloud_wind_velocity);
	ClassDB::bind_method(D_METHOD("get_cloud_wind_velocity"), &YutrelEnvironment::get_cloud_wind_velocity);
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR2, "cloud_wind_velocity"), "set_cloud_wind_velocity", "get_cloud_wind_velocity");
	ClassDB::bind_method(D_METHOD("set_cloud_weather_map", "value"), &YutrelEnvironment::set_cloud_weather_map);
	ClassDB::bind_method(D_METHOD("get_cloud_weather_map"), &YutrelEnvironment::get_cloud_weather_map);
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "cloud_weather_map", PROPERTY_HINT_RESOURCE_TYPE, "Texture2D"), "set_cloud_weather_map", "get_cloud_weather_map");
	ClassDB::bind_method(D_METHOD("set_cloud_weather_scale_km", "value"), &YutrelEnvironment::set_cloud_weather_scale_km);
	ClassDB::bind_method(D_METHOD("get_cloud_weather_scale_km"), &YutrelEnvironment::get_cloud_weather_scale_km);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_weather_scale_km", PROPERTY_HINT_RANGE, "2.0,200.0,0.1,suffix:km"), "set_cloud_weather_scale_km", "get_cloud_weather_scale_km");
	ClassDB::bind_method(D_METHOD("set_cloud_max_trace_distance_km", "value"), &YutrelEnvironment::set_cloud_max_trace_distance_km);
	ClassDB::bind_method(D_METHOD("get_cloud_max_trace_distance_km"), &YutrelEnvironment::get_cloud_max_trace_distance_km);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_max_trace_distance_km", PROPERTY_HINT_RANGE, "10.0,400.0,1.0,suffix:km"), "set_cloud_max_trace_distance_km", "get_cloud_max_trace_distance_km");
	ClassDB::bind_method(D_METHOD("set_cloud_tracing_resolution", "value"), &YutrelEnvironment::set_cloud_tracing_resolution);
	ClassDB::bind_method(D_METHOD("get_cloud_tracing_resolution"), &YutrelEnvironment::get_cloud_tracing_resolution);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "cloud_tracing_resolution", PROPERTY_HINT_ENUM, "Quarter,Full"), "set_cloud_tracing_resolution", "get_cloud_tracing_resolution");
	ClassDB::bind_method(D_METHOD("set_cloud_temporal_reprojection", "value"), &YutrelEnvironment::set_cloud_temporal_reprojection);
	ClassDB::bind_method(D_METHOD("get_cloud_temporal_reprojection"), &YutrelEnvironment::get_cloud_temporal_reprojection);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "cloud_temporal_reprojection"), "set_cloud_temporal_reprojection", "get_cloud_temporal_reprojection");
	ClassDB::bind_method(D_METHOD("set_cloud_temporal_blend_weight", "value"), &YutrelEnvironment::set_cloud_temporal_blend_weight);
	ClassDB::bind_method(D_METHOD("get_cloud_temporal_blend_weight"), &YutrelEnvironment::get_cloud_temporal_blend_weight);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_temporal_blend_weight", PROPERTY_HINT_RANGE, "0.0,0.98,0.01"), "set_cloud_temporal_blend_weight", "get_cloud_temporal_blend_weight");
	ClassDB::bind_method(D_METHOD("set_cloud_reflection_enabled", "value"), &YutrelEnvironment::set_cloud_reflection_enabled);
	ClassDB::bind_method(D_METHOD("get_cloud_reflection_enabled"), &YutrelEnvironment::get_cloud_reflection_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "cloud_reflection_enabled"), "set_cloud_reflection_enabled", "get_cloud_reflection_enabled");
	ClassDB::bind_method(D_METHOD("set_cloud_shadow_enabled", "value"), &YutrelEnvironment::set_cloud_shadow_enabled);
	ClassDB::bind_method(D_METHOD("get_cloud_shadow_enabled"), &YutrelEnvironment::get_cloud_shadow_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "cloud_shadow_enabled"), "set_cloud_shadow_enabled", "get_cloud_shadow_enabled");
	ClassDB::bind_method(D_METHOD("set_cloud_shadow_strength", "value"), &YutrelEnvironment::set_cloud_shadow_strength);
	ClassDB::bind_method(D_METHOD("get_cloud_shadow_strength"), &YutrelEnvironment::get_cloud_shadow_strength);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_shadow_strength", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_cloud_shadow_strength", "get_cloud_shadow_strength");
	ClassDB::bind_method(D_METHOD("set_cloud_shadow_extent_km", "value"), &YutrelEnvironment::set_cloud_shadow_extent_km);
	ClassDB::bind_method(D_METHOD("get_cloud_shadow_extent_km"), &YutrelEnvironment::get_cloud_shadow_extent_km);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_shadow_extent_km", PROPERTY_HINT_RANGE, "2.0,100.0,0.1,suffix:km"), "set_cloud_shadow_extent_km", "get_cloud_shadow_extent_km");
	ClassDB::bind_method(D_METHOD("set_cloud_aerial_perspective_scale", "value"), &YutrelEnvironment::set_cloud_aerial_perspective_scale);
	ClassDB::bind_method(D_METHOD("get_cloud_aerial_perspective_scale"), &YutrelEnvironment::get_cloud_aerial_perspective_scale);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_aerial_perspective_scale", PROPERTY_HINT_RANGE, "0.0,2.0,0.01"), "set_cloud_aerial_perspective_scale", "get_cloud_aerial_perspective_scale");

	// =========================================================================
	// Group 2: Fog (40 properties)
	// =========================================================================
	ADD_GROUP("Fog", "fog_");
	ClassDB::bind_method(D_METHOD("set_fog_enabled", "value"), &YutrelEnvironment::set_fog_enabled);
	ClassDB::bind_method(D_METHOD("get_fog_enabled"), &YutrelEnvironment::get_fog_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "fog_enabled"), "set_fog_enabled", "get_fog_enabled");

	ADD_SUBGROUP("Height Fog", "fog_");
	ClassDB::bind_method(D_METHOD("set_fog_density", "value"), &YutrelEnvironment::set_fog_density);
	ClassDB::bind_method(D_METHOD("get_fog_density"), &YutrelEnvironment::get_fog_density);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_density", PROPERTY_HINT_RANGE, "0.0,1.0,0.001,or_greater"), "set_fog_density", "get_fog_density");
	ClassDB::bind_method(D_METHOD("set_fog_height_falloff", "value"), &YutrelEnvironment::set_fog_height_falloff);
	ClassDB::bind_method(D_METHOD("get_fog_height_falloff"), &YutrelEnvironment::get_fog_height_falloff);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_height_falloff", PROPERTY_HINT_RANGE, "0.001,2.0,0.005,or_greater"), "set_fog_height_falloff", "get_fog_height_falloff");
	ClassDB::bind_method(D_METHOD("set_fog_height_offset", "value"), &YutrelEnvironment::set_fog_height_offset);
	ClassDB::bind_method(D_METHOD("get_fog_height_offset"), &YutrelEnvironment::get_fog_height_offset);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_height_offset", PROPERTY_HINT_RANGE, "-500.0,500.0,0.5,or_less,or_greater,suffix:m"), "set_fog_height_offset", "get_fog_height_offset");
	ClassDB::bind_method(D_METHOD("set_fog_secondary_density", "value"), &YutrelEnvironment::set_fog_secondary_density);
	ClassDB::bind_method(D_METHOD("get_fog_secondary_density"), &YutrelEnvironment::get_fog_secondary_density);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_secondary_density", PROPERTY_HINT_RANGE, "0.0,1.0,0.001,or_greater"), "set_fog_secondary_density", "get_fog_secondary_density");
	ClassDB::bind_method(D_METHOD("set_fog_secondary_height_falloff", "value"), &YutrelEnvironment::set_fog_secondary_height_falloff);
	ClassDB::bind_method(D_METHOD("get_fog_secondary_height_falloff"), &YutrelEnvironment::get_fog_secondary_height_falloff);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_secondary_height_falloff", PROPERTY_HINT_RANGE, "0.001,2.0,0.005,or_greater"), "set_fog_secondary_height_falloff", "get_fog_secondary_height_falloff");
	ClassDB::bind_method(D_METHOD("set_fog_secondary_height_offset", "value"), &YutrelEnvironment::set_fog_secondary_height_offset);
	ClassDB::bind_method(D_METHOD("get_fog_secondary_height_offset"), &YutrelEnvironment::get_fog_secondary_height_offset);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_secondary_height_offset", PROPERTY_HINT_RANGE, "-500.0,500.0,0.5,or_less,or_greater,suffix:m"), "set_fog_secondary_height_offset", "get_fog_secondary_height_offset");
	ClassDB::bind_method(D_METHOD("set_fog_inscattering_color", "value"), &YutrelEnvironment::set_fog_inscattering_color);
	ClassDB::bind_method(D_METHOD("get_fog_inscattering_color"), &YutrelEnvironment::get_fog_inscattering_color);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "fog_inscattering_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_fog_inscattering_color", "get_fog_inscattering_color");
	ClassDB::bind_method(D_METHOD("set_fog_directional_inscattering_color", "value"), &YutrelEnvironment::set_fog_directional_inscattering_color);
	ClassDB::bind_method(D_METHOD("get_fog_directional_inscattering_color"), &YutrelEnvironment::get_fog_directional_inscattering_color);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "fog_directional_inscattering_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_fog_directional_inscattering_color", "get_fog_directional_inscattering_color");
	ClassDB::bind_method(D_METHOD("set_fog_directional_inscattering_exponent", "value"), &YutrelEnvironment::set_fog_directional_inscattering_exponent);
	ClassDB::bind_method(D_METHOD("get_fog_directional_inscattering_exponent"), &YutrelEnvironment::get_fog_directional_inscattering_exponent);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_directional_inscattering_exponent", PROPERTY_HINT_RANGE, "1.0,64.0,0.25,or_greater"), "set_fog_directional_inscattering_exponent", "get_fog_directional_inscattering_exponent");
	ClassDB::bind_method(D_METHOD("set_fog_directional_inscattering_start_distance", "value"), &YutrelEnvironment::set_fog_directional_inscattering_start_distance);
	ClassDB::bind_method(D_METHOD("get_fog_directional_inscattering_start_distance"), &YutrelEnvironment::get_fog_directional_inscattering_start_distance);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_directional_inscattering_start_distance", PROPERTY_HINT_RANGE, "0.0,2000.0,1.0,or_greater,suffix:m"), "set_fog_directional_inscattering_start_distance", "get_fog_directional_inscattering_start_distance");
	ClassDB::bind_method(D_METHOD("set_fog_start_distance", "value"), &YutrelEnvironment::set_fog_start_distance);
	ClassDB::bind_method(D_METHOD("get_fog_start_distance"), &YutrelEnvironment::get_fog_start_distance);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_start_distance", PROPERTY_HINT_RANGE, "0.0,1000.0,0.5,or_greater,suffix:m"), "set_fog_start_distance", "get_fog_start_distance");
	ClassDB::bind_method(D_METHOD("set_fog_max_opacity", "value"), &YutrelEnvironment::set_fog_max_opacity);
	ClassDB::bind_method(D_METHOD("get_fog_max_opacity"), &YutrelEnvironment::get_fog_max_opacity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_max_opacity", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_fog_max_opacity", "get_fog_max_opacity");
	ClassDB::bind_method(D_METHOD("set_fog_cutoff_distance", "value"), &YutrelEnvironment::set_fog_cutoff_distance);
	ClassDB::bind_method(D_METHOD("get_fog_cutoff_distance"), &YutrelEnvironment::get_fog_cutoff_distance);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_cutoff_distance", PROPERTY_HINT_RANGE, "0.0,10000.0,1.0,or_greater,suffix:m"), "set_fog_cutoff_distance", "get_fog_cutoff_distance");
	ClassDB::bind_method(D_METHOD("set_fog_affects_sky", "value"), &YutrelEnvironment::set_fog_affects_sky);
	ClassDB::bind_method(D_METHOD("get_fog_affects_sky"), &YutrelEnvironment::get_fog_affects_sky);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "fog_affects_sky"), "set_fog_affects_sky", "get_fog_affects_sky");

	ADD_SUBGROUP("Volumetric Fog", "fog_volumetric_");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_enabled", "value"), &YutrelEnvironment::set_fog_volumetric_enabled);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_enabled"), &YutrelEnvironment::get_fog_volumetric_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "fog_volumetric_enabled"), "set_fog_volumetric_enabled", "get_fog_volumetric_enabled");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_colored_transmittance", "value"), &YutrelEnvironment::set_fog_volumetric_colored_transmittance);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_colored_transmittance"), &YutrelEnvironment::get_fog_volumetric_colored_transmittance);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "fog_volumetric_colored_transmittance"), "set_fog_volumetric_colored_transmittance", "get_fog_volumetric_colored_transmittance");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_grid_pixel_size", "value"), &YutrelEnvironment::set_fog_volumetric_grid_pixel_size);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_grid_pixel_size"), &YutrelEnvironment::get_fog_volumetric_grid_pixel_size);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "fog_volumetric_grid_pixel_size", PROPERTY_HINT_ENUM, "4 px:4,8 px:8,16 px:16"), "set_fog_volumetric_grid_pixel_size", "get_fog_volumetric_grid_pixel_size");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_depth_slices", "value"), &YutrelEnvironment::set_fog_volumetric_depth_slices);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_depth_slices"), &YutrelEnvironment::get_fog_volumetric_depth_slices);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "fog_volumetric_depth_slices", PROPERTY_HINT_ENUM, "32:32,64:64,128:128"), "set_fog_volumetric_depth_slices", "get_fog_volumetric_depth_slices");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_view_distance", "value"), &YutrelEnvironment::set_fog_volumetric_view_distance);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_view_distance"), &YutrelEnvironment::get_fog_volumetric_view_distance);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_volumetric_view_distance", PROPERTY_HINT_RANGE, "1.0,2000.0,1.0,or_greater,suffix:m"), "set_fog_volumetric_view_distance", "get_fog_volumetric_view_distance");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_depth_distribution_scale", "value"), &YutrelEnvironment::set_fog_volumetric_depth_distribution_scale);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_depth_distribution_scale"), &YutrelEnvironment::get_fog_volumetric_depth_distribution_scale);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_volumetric_depth_distribution_scale", PROPERTY_HINT_RANGE, "1.0,128.0,0.5,or_greater"), "set_fog_volumetric_depth_distribution_scale", "get_fog_volumetric_depth_distribution_scale");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_temporal_reprojection", "value"), &YutrelEnvironment::set_fog_volumetric_temporal_reprojection);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_temporal_reprojection"), &YutrelEnvironment::get_fog_volumetric_temporal_reprojection);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "fog_volumetric_temporal_reprojection"), "set_fog_volumetric_temporal_reprojection", "get_fog_volumetric_temporal_reprojection");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_temporal_history_weight", "value"), &YutrelEnvironment::set_fog_volumetric_temporal_history_weight);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_temporal_history_weight"), &YutrelEnvironment::get_fog_volumetric_temporal_history_weight);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_volumetric_temporal_history_weight", PROPERTY_HINT_RANGE, "0.0,0.98,0.01"), "set_fog_volumetric_temporal_history_weight", "get_fog_volumetric_temporal_history_weight");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_albedo", "value"), &YutrelEnvironment::set_fog_volumetric_albedo);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_albedo"), &YutrelEnvironment::get_fog_volumetric_albedo);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "fog_volumetric_albedo", PROPERTY_HINT_COLOR_NO_ALPHA), "set_fog_volumetric_albedo", "get_fog_volumetric_albedo");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_absorption_color", "value"), &YutrelEnvironment::set_fog_volumetric_absorption_color);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_absorption_color"), &YutrelEnvironment::get_fog_volumetric_absorption_color);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "fog_volumetric_absorption_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_fog_volumetric_absorption_color", "get_fog_volumetric_absorption_color");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_extinction_scale", "value"), &YutrelEnvironment::set_fog_volumetric_extinction_scale);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_extinction_scale"), &YutrelEnvironment::get_fog_volumetric_extinction_scale);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_volumetric_extinction_scale", PROPERTY_HINT_RANGE, "0.0,10.0,0.05,or_greater"), "set_fog_volumetric_extinction_scale", "get_fog_volumetric_extinction_scale");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_emissive", "value"), &YutrelEnvironment::set_fog_volumetric_emissive);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_emissive"), &YutrelEnvironment::get_fog_volumetric_emissive);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "fog_volumetric_emissive", PROPERTY_HINT_COLOR_NO_ALPHA), "set_fog_volumetric_emissive", "get_fog_volumetric_emissive");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_scattering_distribution", "value"), &YutrelEnvironment::set_fog_volumetric_scattering_distribution);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_scattering_distribution"), &YutrelEnvironment::get_fog_volumetric_scattering_distribution);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_volumetric_scattering_distribution", PROPERTY_HINT_RANGE, "-0.9,0.9,0.01"), "set_fog_volumetric_scattering_distribution", "get_fog_volumetric_scattering_distribution");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_directional_intensity", "value"), &YutrelEnvironment::set_fog_volumetric_directional_intensity);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_directional_intensity"), &YutrelEnvironment::get_fog_volumetric_directional_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_volumetric_directional_intensity", PROPERTY_HINT_RANGE, "0.0,8.0,0.05,or_greater"), "set_fog_volumetric_directional_intensity", "get_fog_volumetric_directional_intensity");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_local_light_intensity", "value"), &YutrelEnvironment::set_fog_volumetric_local_light_intensity);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_local_light_intensity"), &YutrelEnvironment::get_fog_volumetric_local_light_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_volumetric_local_light_intensity", PROPERTY_HINT_RANGE, "0.0,8.0,0.05,or_greater"), "set_fog_volumetric_local_light_intensity", "get_fog_volumetric_local_light_intensity");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_indirect_intensity", "value"), &YutrelEnvironment::set_fog_volumetric_indirect_intensity);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_indirect_intensity"), &YutrelEnvironment::get_fog_volumetric_indirect_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_volumetric_indirect_intensity", PROPERTY_HINT_RANGE, "0.0,8.0,0.05,or_greater"), "set_fog_volumetric_indirect_intensity", "get_fog_volumetric_indirect_intensity");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_noise_intensity", "value"), &YutrelEnvironment::set_fog_volumetric_noise_intensity);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_noise_intensity"), &YutrelEnvironment::get_fog_volumetric_noise_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_volumetric_noise_intensity", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_fog_volumetric_noise_intensity", "get_fog_volumetric_noise_intensity");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_noise_scale", "value"), &YutrelEnvironment::set_fog_volumetric_noise_scale);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_noise_scale"), &YutrelEnvironment::get_fog_volumetric_noise_scale);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_volumetric_noise_scale", PROPERTY_HINT_RANGE, "0.001,2.0,0.005,or_greater"), "set_fog_volumetric_noise_scale", "get_fog_volumetric_noise_scale");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_noise_wind_velocity", "value"), &YutrelEnvironment::set_fog_volumetric_noise_wind_velocity);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_noise_wind_velocity"), &YutrelEnvironment::get_fog_volumetric_noise_wind_velocity);
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "fog_volumetric_noise_wind_velocity"), "set_fog_volumetric_noise_wind_velocity", "get_fog_volumetric_noise_wind_velocity");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_heightmap", "value"), &YutrelEnvironment::set_fog_volumetric_heightmap);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_heightmap"), &YutrelEnvironment::get_fog_volumetric_heightmap);
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "fog_volumetric_heightmap", PROPERTY_HINT_RESOURCE_TYPE, "Texture2D"), "set_fog_volumetric_heightmap", "get_fog_volumetric_heightmap");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_heightmap_world_min_xz", "value"), &YutrelEnvironment::set_fog_volumetric_heightmap_world_min_xz);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_heightmap_world_min_xz"), &YutrelEnvironment::get_fog_volumetric_heightmap_world_min_xz);
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR2, "fog_volumetric_heightmap_world_min_xz"), "set_fog_volumetric_heightmap_world_min_xz", "get_fog_volumetric_heightmap_world_min_xz");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_heightmap_world_max_xz", "value"), &YutrelEnvironment::set_fog_volumetric_heightmap_world_max_xz);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_heightmap_world_max_xz"), &YutrelEnvironment::get_fog_volumetric_heightmap_world_max_xz);
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR2, "fog_volumetric_heightmap_world_max_xz"), "set_fog_volumetric_heightmap_world_max_xz", "get_fog_volumetric_heightmap_world_max_xz");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_heightmap_scale", "value"), &YutrelEnvironment::set_fog_volumetric_heightmap_scale);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_heightmap_scale"), &YutrelEnvironment::get_fog_volumetric_heightmap_scale);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_volumetric_heightmap_scale", PROPERTY_HINT_RANGE, "0.0,1000.0,0.5,or_greater,suffix:m"), "set_fog_volumetric_heightmap_scale", "get_fog_volumetric_heightmap_scale");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_heightmap_offset", "value"), &YutrelEnvironment::set_fog_volumetric_heightmap_offset);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_heightmap_offset"), &YutrelEnvironment::get_fog_volumetric_heightmap_offset);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fog_volumetric_heightmap_offset", PROPERTY_HINT_RANGE, "-500.0,500.0,0.5,or_less,or_greater,suffix:m"), "set_fog_volumetric_heightmap_offset", "get_fog_volumetric_heightmap_offset");
	ClassDB::bind_method(D_METHOD("set_fog_volumetric_material", "value"), &YutrelEnvironment::set_fog_volumetric_material);
	ClassDB::bind_method(D_METHOD("get_fog_volumetric_material"), &YutrelEnvironment::get_fog_volumetric_material);
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "fog_volumetric_material", PROPERTY_HINT_RESOURCE_TYPE, "YutrelMaterial"), "set_fog_volumetric_material", "get_fog_volumetric_material");

	// =========================================================================
	// Group 3: Shadows (5 properties)
	// =========================================================================
	ADD_GROUP("Shadows", "shadow_");
	ClassDB::bind_method(D_METHOD("set_shadow_mode", "mode"), &YutrelEnvironment::set_shadow_mode);
	ClassDB::bind_method(D_METHOD("get_shadow_mode"), &YutrelEnvironment::get_shadow_mode);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shadow_mode", PROPERTY_HINT_ENUM, "CSM,Ray Traced"), "set_shadow_mode", "get_shadow_mode");
	ClassDB::bind_method(D_METHOD("set_shadow_resolution", "resolution"), &YutrelEnvironment::set_shadow_resolution);
	ClassDB::bind_method(D_METHOD("get_shadow_resolution"), &YutrelEnvironment::get_shadow_resolution);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shadow_resolution", PROPERTY_HINT_ENUM, "1024:1024,2048:2048,4096:4096"), "set_shadow_resolution", "get_shadow_resolution");
	ClassDB::bind_method(D_METHOD("set_shadow_rt_half_resolution", "enabled"), &YutrelEnvironment::set_shadow_rt_half_resolution);
	ClassDB::bind_method(D_METHOD("get_shadow_rt_half_resolution"), &YutrelEnvironment::get_shadow_rt_half_resolution);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "shadow_rt_half_resolution"), "set_shadow_rt_half_resolution", "get_shadow_rt_half_resolution");
	ClassDB::bind_method(D_METHOD("set_shadow_rt_half_resolution_when_upscaling", "enabled"), &YutrelEnvironment::set_shadow_rt_half_resolution_when_upscaling);
	ClassDB::bind_method(D_METHOD("get_shadow_rt_half_resolution_when_upscaling"), &YutrelEnvironment::get_shadow_rt_half_resolution_when_upscaling);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "shadow_rt_half_resolution_when_upscaling"), "set_shadow_rt_half_resolution_when_upscaling", "get_shadow_rt_half_resolution_when_upscaling");
	ClassDB::bind_method(D_METHOD("set_shadow_rt_samples", "samples"), &YutrelEnvironment::set_shadow_rt_samples);
	ClassDB::bind_method(D_METHOD("get_shadow_rt_samples"), &YutrelEnvironment::get_shadow_rt_samples);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shadow_rt_samples", PROPERTY_HINT_RANGE, "1,8,1"), "set_shadow_rt_samples", "get_shadow_rt_samples");

	// =========================================================================
	// Group 4: Global Illumination (39 properties)
	// =========================================================================
	ADD_GROUP("Global Illumination", "gi_");
	ClassDB::bind_method(D_METHOD("set_gi_mode", "mode"), &YutrelEnvironment::set_gi_mode);
	ClassDB::bind_method(D_METHOD("get_gi_mode"), &YutrelEnvironment::get_gi_mode);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "gi_mode", PROPERTY_HINT_ENUM, "Off,DDGI,Lumen,Path Tracing"), "set_gi_mode", "get_gi_mode");

	ADD_SUBGROUP("Lumen Gather", "lumen_");
	ClassDB::bind_method(D_METHOD("set_lumen_indirect_intensity", "value"), &YutrelEnvironment::set_lumen_indirect_intensity);
	ClassDB::bind_method(D_METHOD("get_lumen_indirect_intensity"), &YutrelEnvironment::get_lumen_indirect_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_indirect_intensity", PROPERTY_HINT_RANGE, "0,4,0.01,or_greater"), "set_lumen_indirect_intensity", "get_lumen_indirect_intensity");
	ClassDB::bind_method(D_METHOD("set_lumen_final_gather_quality", "value"), &YutrelEnvironment::set_lumen_final_gather_quality);
	ClassDB::bind_method(D_METHOD("get_lumen_final_gather_quality"), &YutrelEnvironment::get_lumen_final_gather_quality);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_final_gather_quality", PROPERTY_HINT_RANGE, "0.25,2,0.05,or_greater"), "set_lumen_final_gather_quality", "get_lumen_final_gather_quality");
	ClassDB::bind_method(D_METHOD("set_lumen_max_trace_distance", "value"), &YutrelEnvironment::set_lumen_max_trace_distance);
	ClassDB::bind_method(D_METHOD("get_lumen_max_trace_distance"), &YutrelEnvironment::get_lumen_max_trace_distance);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_max_trace_distance", PROPERTY_HINT_RANGE, "0.01,20971.52,0.01,or_greater,suffix:m"), "set_lumen_max_trace_distance", "get_lumen_max_trace_distance");
	ClassDB::bind_method(D_METHOD("set_lumen_diffuse_color_boost", "value"), &YutrelEnvironment::set_lumen_diffuse_color_boost);
	ClassDB::bind_method(D_METHOD("get_lumen_diffuse_color_boost"), &YutrelEnvironment::get_lumen_diffuse_color_boost);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_diffuse_color_boost", PROPERTY_HINT_RANGE, "1,4,0.01"), "set_lumen_diffuse_color_boost", "get_lumen_diffuse_color_boost");
	ClassDB::bind_method(D_METHOD("set_lumen_sky_light_leaking", "value"), &YutrelEnvironment::set_lumen_sky_light_leaking);
	ClassDB::bind_method(D_METHOD("get_lumen_sky_light_leaking"), &YutrelEnvironment::get_lumen_sky_light_leaking);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_sky_light_leaking", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_lumen_sky_light_leaking", "get_lumen_sky_light_leaking");
	ClassDB::bind_method(D_METHOD("set_lumen_screen_traces_enabled", "value"), &YutrelEnvironment::set_lumen_screen_traces_enabled);
	ClassDB::bind_method(D_METHOD("get_lumen_screen_traces_enabled"), &YutrelEnvironment::get_lumen_screen_traces_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_screen_traces_enabled"), "set_lumen_screen_traces_enabled", "get_lumen_screen_traces_enabled");
	ClassDB::bind_method(D_METHOD("set_lumen_short_range_ao_enabled", "value"), &YutrelEnvironment::set_lumen_short_range_ao_enabled);
	ClassDB::bind_method(D_METHOD("get_lumen_short_range_ao_enabled"), &YutrelEnvironment::get_lumen_short_range_ao_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_short_range_ao_enabled"), "set_lumen_short_range_ao_enabled", "get_lumen_short_range_ao_enabled");

	ADD_SUBGROUP("Lumen Reflections", "lumen_reflection_");
	ClassDB::bind_method(D_METHOD("set_lumen_reflection_enabled", "value"), &YutrelEnvironment::set_lumen_reflection_enabled);
	ClassDB::bind_method(D_METHOD("get_lumen_reflection_enabled"), &YutrelEnvironment::get_lumen_reflection_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_reflection_enabled"), "set_lumen_reflection_enabled", "get_lumen_reflection_enabled");
	ClassDB::bind_method(D_METHOD("set_lumen_reflection_max_roughness", "value"), &YutrelEnvironment::set_lumen_reflection_max_roughness);
	ClassDB::bind_method(D_METHOD("get_lumen_reflection_max_roughness"), &YutrelEnvironment::get_lumen_reflection_max_roughness);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_reflection_max_roughness", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_lumen_reflection_max_roughness", "get_lumen_reflection_max_roughness");
	ClassDB::bind_method(D_METHOD("set_lumen_reflection_fade_length", "value"), &YutrelEnvironment::set_lumen_reflection_fade_length);
	ClassDB::bind_method(D_METHOD("get_lumen_reflection_fade_length"), &YutrelEnvironment::get_lumen_reflection_fade_length);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_reflection_fade_length", PROPERTY_HINT_RANGE, "0.001,1,0.001"), "set_lumen_reflection_fade_length", "get_lumen_reflection_fade_length");
	ClassDB::bind_method(D_METHOD("set_lumen_reflection_hit_lighting", "value"), &YutrelEnvironment::set_lumen_reflection_hit_lighting);
	ClassDB::bind_method(D_METHOD("get_lumen_reflection_hit_lighting"), &YutrelEnvironment::get_lumen_reflection_hit_lighting);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_reflection_hit_lighting"), "set_lumen_reflection_hit_lighting", "get_lumen_reflection_hit_lighting");
	ClassDB::bind_method(D_METHOD("set_lumen_reflection_max_bounces", "value"), &YutrelEnvironment::set_lumen_reflection_max_bounces);
	ClassDB::bind_method(D_METHOD("get_lumen_reflection_max_bounces"), &YutrelEnvironment::get_lumen_reflection_max_bounces);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "lumen_reflection_max_bounces", PROPERTY_HINT_RANGE, "1,4,1"), "set_lumen_reflection_max_bounces", "get_lumen_reflection_max_bounces");

	ADD_SUBGROUP("Lumen World Cache", "lumen_world_cache_");
	ClassDB::bind_method(D_METHOD("set_lumen_world_cache_cell_density", "value"), &YutrelEnvironment::set_lumen_world_cache_cell_density);
	ClassDB::bind_method(D_METHOD("get_lumen_world_cache_cell_density"), &YutrelEnvironment::get_lumen_world_cache_cell_density);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_world_cache_cell_density", PROPERTY_HINT_RANGE, "1,63,0.1"), "set_lumen_world_cache_cell_density", "get_lumen_world_cache_cell_density");
	ClassDB::bind_method(D_METHOD("set_lumen_world_cache_path_downsample_factor", "value"), &YutrelEnvironment::set_lumen_world_cache_path_downsample_factor);
	ClassDB::bind_method(D_METHOD("get_lumen_world_cache_path_downsample_factor"), &YutrelEnvironment::get_lumen_world_cache_path_downsample_factor);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "lumen_world_cache_path_downsample_factor", PROPERTY_HINT_RANGE, "1,1024,1"), "set_lumen_world_cache_path_downsample_factor", "get_lumen_world_cache_path_downsample_factor");
	ClassDB::bind_method(D_METHOD("set_lumen_world_cache_max_bounces", "value"), &YutrelEnvironment::set_lumen_world_cache_max_bounces);
	ClassDB::bind_method(D_METHOD("get_lumen_world_cache_max_bounces"), &YutrelEnvironment::get_lumen_world_cache_max_bounces);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "lumen_world_cache_max_bounces", PROPERTY_HINT_RANGE, "1,32,1"), "set_lumen_world_cache_max_bounces", "get_lumen_world_cache_max_bounces");
	ClassDB::bind_method(D_METHOD("set_lumen_world_cache_max_entries_log2", "value"), &YutrelEnvironment::set_lumen_world_cache_max_entries_log2);
	ClassDB::bind_method(D_METHOD("get_lumen_world_cache_max_entries_log2"), &YutrelEnvironment::get_lumen_world_cache_max_entries_log2);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "lumen_world_cache_max_entries_log2", PROPERTY_HINT_RANGE, "4,23,1"), "set_lumen_world_cache_max_entries_log2", "get_lumen_world_cache_max_entries_log2");
	ClassDB::bind_method(D_METHOD("set_lumen_world_cache_max_frames_accumulated", "value"), &YutrelEnvironment::set_lumen_world_cache_max_frames_accumulated);
	ClassDB::bind_method(D_METHOD("get_lumen_world_cache_max_frames_accumulated"), &YutrelEnvironment::get_lumen_world_cache_max_frames_accumulated);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "lumen_world_cache_max_frames_accumulated", PROPERTY_HINT_RANGE, "1,255,1"), "set_lumen_world_cache_max_frames_accumulated", "get_lumen_world_cache_max_frames_accumulated");
	ClassDB::bind_method(D_METHOD("set_lumen_world_cache_max_frames_unused", "value"), &YutrelEnvironment::set_lumen_world_cache_max_frames_unused);
	ClassDB::bind_method(D_METHOD("get_lumen_world_cache_max_frames_unused"), &YutrelEnvironment::get_lumen_world_cache_max_frames_unused);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "lumen_world_cache_max_frames_unused", PROPERTY_HINT_RANGE, "1,255,1"), "set_lumen_world_cache_max_frames_unused", "get_lumen_world_cache_max_frames_unused");
	ClassDB::bind_method(D_METHOD("set_lumen_world_cache_max_ray_intensity", "value"), &YutrelEnvironment::set_lumen_world_cache_max_ray_intensity);
	ClassDB::bind_method(D_METHOD("get_lumen_world_cache_max_ray_intensity"), &YutrelEnvironment::get_lumen_world_cache_max_ray_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lumen_world_cache_max_ray_intensity", PROPERTY_HINT_RANGE, "0.01,1000,0.01"), "set_lumen_world_cache_max_ray_intensity", "get_lumen_world_cache_max_ray_intensity");
	ClassDB::bind_method(D_METHOD("set_lumen_world_cache_max_local_light_candidate_samples", "value"), &YutrelEnvironment::set_lumen_world_cache_max_local_light_candidate_samples);
	ClassDB::bind_method(D_METHOD("get_lumen_world_cache_max_local_light_candidate_samples"), &YutrelEnvironment::get_lumen_world_cache_max_local_light_candidate_samples);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "lumen_world_cache_max_local_light_candidate_samples", PROPERTY_HINT_RANGE, "1,256,1"), "set_lumen_world_cache_max_local_light_candidate_samples", "get_lumen_world_cache_max_local_light_candidate_samples");
	ClassDB::bind_method(D_METHOD("set_lumen_world_cache_russian_roulette", "value"), &YutrelEnvironment::set_lumen_world_cache_russian_roulette);
	ClassDB::bind_method(D_METHOD("get_lumen_world_cache_russian_roulette"), &YutrelEnvironment::get_lumen_world_cache_russian_roulette);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_world_cache_russian_roulette"), "set_lumen_world_cache_russian_roulette", "get_lumen_world_cache_russian_roulette");
	ClassDB::bind_method(D_METHOD("set_lumen_world_cache_filter_lookup", "value"), &YutrelEnvironment::set_lumen_world_cache_filter_lookup);
	ClassDB::bind_method(D_METHOD("get_lumen_world_cache_filter_lookup"), &YutrelEnvironment::get_lumen_world_cache_filter_lookup);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_world_cache_filter_lookup"), "set_lumen_world_cache_filter_lookup", "get_lumen_world_cache_filter_lookup");

	ADD_SUBGROUP("Lumen Volumes", "lumen_");
	ClassDB::bind_method(D_METHOD("set_lumen_radiance_cache_enabled", "value"), &YutrelEnvironment::set_lumen_radiance_cache_enabled);
	ClassDB::bind_method(D_METHOD("get_lumen_radiance_cache_enabled"), &YutrelEnvironment::get_lumen_radiance_cache_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_radiance_cache_enabled"), "set_lumen_radiance_cache_enabled", "get_lumen_radiance_cache_enabled");
	ClassDB::bind_method(D_METHOD("set_lumen_translucency_volume_enabled", "value"), &YutrelEnvironment::set_lumen_translucency_volume_enabled);
	ClassDB::bind_method(D_METHOD("get_lumen_translucency_volume_enabled"), &YutrelEnvironment::get_lumen_translucency_volume_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lumen_translucency_volume_enabled"), "set_lumen_translucency_volume_enabled", "get_lumen_translucency_volume_enabled");

	ADD_SUBGROUP("Path Tracing", "pt_");
	ClassDB::bind_method(D_METHOD("set_pt_max_bounces", "value"), &YutrelEnvironment::set_pt_max_bounces);
	ClassDB::bind_method(D_METHOD("get_pt_max_bounces"), &YutrelEnvironment::get_pt_max_bounces);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "pt_max_bounces", PROPERTY_HINT_RANGE, "1,8,1"), "set_pt_max_bounces", "get_pt_max_bounces");
	ClassDB::bind_method(D_METHOD("set_pt_samples_per_pixel", "value"), &YutrelEnvironment::set_pt_samples_per_pixel);
	ClassDB::bind_method(D_METHOD("get_pt_samples_per_pixel"), &YutrelEnvironment::get_pt_samples_per_pixel);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "pt_samples_per_pixel", PROPERTY_HINT_RANGE, "1,8,1"), "set_pt_samples_per_pixel", "get_pt_samples_per_pixel");
	ClassDB::bind_method(D_METHOD("set_pt_accumulate", "enabled"), &YutrelEnvironment::set_pt_accumulate);
	ClassDB::bind_method(D_METHOD("get_pt_accumulate"), &YutrelEnvironment::get_pt_accumulate);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "pt_accumulate"), "set_pt_accumulate", "get_pt_accumulate");
	ClassDB::bind_method(D_METHOD("set_pt_firefly_clamp", "value"), &YutrelEnvironment::set_pt_firefly_clamp);
	ClassDB::bind_method(D_METHOD("get_pt_firefly_clamp"), &YutrelEnvironment::get_pt_firefly_clamp);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "pt_firefly_clamp", PROPERTY_HINT_RANGE, "0,100,0.5,or_greater"), "set_pt_firefly_clamp", "get_pt_firefly_clamp");

	ADD_SUBGROUP("Fallback RTAO", "rtao_");
	ClassDB::bind_method(D_METHOD("set_rtao_enabled", "enabled"), &YutrelEnvironment::set_rtao_enabled);
	ClassDB::bind_method(D_METHOD("get_rtao_enabled"), &YutrelEnvironment::get_rtao_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "rtao_enabled"), "set_rtao_enabled", "get_rtao_enabled");
	ClassDB::bind_method(D_METHOD("set_rtao_half_resolution", "enabled"), &YutrelEnvironment::set_rtao_half_resolution);
	ClassDB::bind_method(D_METHOD("get_rtao_half_resolution"), &YutrelEnvironment::get_rtao_half_resolution);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "rtao_half_resolution"), "set_rtao_half_resolution", "get_rtao_half_resolution");
	ClassDB::bind_method(D_METHOD("set_rtao_radius", "radius"), &YutrelEnvironment::set_rtao_radius);
	ClassDB::bind_method(D_METHOD("get_rtao_radius"), &YutrelEnvironment::get_rtao_radius);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rtao_radius", PROPERTY_HINT_RANGE, "0.05,10.0,0.05,suffix:m"), "set_rtao_radius", "get_rtao_radius");
	ClassDB::bind_method(D_METHOD("set_rtao_intensity", "intensity"), &YutrelEnvironment::set_rtao_intensity);
	ClassDB::bind_method(D_METHOD("get_rtao_intensity"), &YutrelEnvironment::get_rtao_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rtao_intensity", PROPERTY_HINT_RANGE, "0.0,4.0,0.05"), "set_rtao_intensity", "get_rtao_intensity");
	ClassDB::bind_method(D_METHOD("set_rtao_samples", "samples"), &YutrelEnvironment::set_rtao_samples);
	ClassDB::bind_method(D_METHOD("get_rtao_samples"), &YutrelEnvironment::get_rtao_samples);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "rtao_samples", PROPERTY_HINT_RANGE, "1,8,1"), "set_rtao_samples", "get_rtao_samples");

	ADD_SUBGROUP("Fallback RT Reflections", "rt_reflection_");
	ClassDB::bind_method(D_METHOD("set_rt_reflection_enabled", "enabled"), &YutrelEnvironment::set_rt_reflection_enabled);
	ClassDB::bind_method(D_METHOD("get_rt_reflection_enabled"), &YutrelEnvironment::get_rt_reflection_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "rt_reflection_enabled"), "set_rt_reflection_enabled", "get_rt_reflection_enabled");
	ClassDB::bind_method(D_METHOD("set_rt_reflection_half_resolution", "enabled"), &YutrelEnvironment::set_rt_reflection_half_resolution);
	ClassDB::bind_method(D_METHOD("get_rt_reflection_half_resolution"), &YutrelEnvironment::get_rt_reflection_half_resolution);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "rt_reflection_half_resolution"), "set_rt_reflection_half_resolution", "get_rt_reflection_half_resolution");
	ClassDB::bind_method(D_METHOD("set_rt_reflection_max_roughness", "roughness"), &YutrelEnvironment::set_rt_reflection_max_roughness);
	ClassDB::bind_method(D_METHOD("get_rt_reflection_max_roughness"), &YutrelEnvironment::get_rt_reflection_max_roughness);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rt_reflection_max_roughness", PROPERTY_HINT_RANGE, "0.1,1.0,0.05"), "set_rt_reflection_max_roughness", "get_rt_reflection_max_roughness");
	ClassDB::bind_method(D_METHOD("set_rt_reflection_samples", "samples"), &YutrelEnvironment::set_rt_reflection_samples);
	ClassDB::bind_method(D_METHOD("get_rt_reflection_samples"), &YutrelEnvironment::get_rt_reflection_samples);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "rt_reflection_samples", PROPERTY_HINT_RANGE, "1,4,1"), "set_rt_reflection_samples", "get_rt_reflection_samples");

	// EditorInspector splits section paths on '/', so subgroup names must not contain it.
	ADD_SUBGROUP("Forward Water & Glass RT", "forward_rt_");
	ClassDB::bind_method(D_METHOD("set_forward_rt_reflection_rate", "rate"), &YutrelEnvironment::set_forward_rt_reflection_rate);
	ClassDB::bind_method(D_METHOD("get_forward_rt_reflection_rate"), &YutrelEnvironment::get_forward_rt_reflection_rate);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "forward_rt_reflection_rate", PROPERTY_HINT_ENUM, "Auto,Full,Half,Quarter"), "set_forward_rt_reflection_rate", "get_forward_rt_reflection_rate");

	// =========================================================================
	// Group 5: Camera, Exposure & Lens (38 properties)
	// =========================================================================
	ADD_GROUP("Camera, Exposure & Lens", "");
	ADD_SUBGROUP("Exposure", "exposure_");
	ClassDB::bind_method(D_METHOD("set_exposure_multiplier", "exposure"), &YutrelEnvironment::set_exposure_multiplier);
	ClassDB::bind_method(D_METHOD("get_exposure_multiplier"), &YutrelEnvironment::get_exposure_multiplier);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "exposure_multiplier", PROPERTY_HINT_RANGE, "0.0,16.0,0.05,or_greater"), "set_exposure_multiplier", "get_exposure_multiplier");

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

	ADD_SUBGROUP("Bloom", "bloom_");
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

	ADD_SUBGROUP("Depth of Field", "dof_");
	ClassDB::bind_method(D_METHOD("set_dof_enabled", "value"), &YutrelEnvironment::set_dof_enabled);
	ClassDB::bind_method(D_METHOD("get_dof_enabled"), &YutrelEnvironment::get_dof_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "dof_enabled"), "set_dof_enabled", "get_dof_enabled");
	ClassDB::bind_method(D_METHOD("set_dof_focus_distance", "value"), &YutrelEnvironment::set_dof_focus_distance);
	ClassDB::bind_method(D_METHOD("get_dof_focus_distance"), &YutrelEnvironment::get_dof_focus_distance);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "dof_focus_distance", PROPERTY_HINT_RANGE, "0.05,10000.0,0.01,suffix:m"), "set_dof_focus_distance", "get_dof_focus_distance");
	ClassDB::bind_method(D_METHOD("set_dof_fstop", "value"), &YutrelEnvironment::set_dof_fstop);
	ClassDB::bind_method(D_METHOD("get_dof_fstop"), &YutrelEnvironment::get_dof_fstop);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "dof_fstop", PROPERTY_HINT_RANGE, "0.7,32.0,0.01"), "set_dof_fstop", "get_dof_fstop");
	ClassDB::bind_method(D_METHOD("set_dof_sensor_height_mm", "value"), &YutrelEnvironment::set_dof_sensor_height_mm);
	ClassDB::bind_method(D_METHOD("get_dof_sensor_height_mm"), &YutrelEnvironment::get_dof_sensor_height_mm);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "dof_sensor_height_mm", PROPERTY_HINT_RANGE, "4.0,70.0,0.1,suffix:mm"), "set_dof_sensor_height_mm", "get_dof_sensor_height_mm");
	ClassDB::bind_method(D_METHOD("set_dof_max_blur_radius", "value"), &YutrelEnvironment::set_dof_max_blur_radius);
	ClassDB::bind_method(D_METHOD("get_dof_max_blur_radius"), &YutrelEnvironment::get_dof_max_blur_radius);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "dof_max_blur_radius", PROPERTY_HINT_RANGE, "1.0,48.0,0.1,suffix:px"), "set_dof_max_blur_radius", "get_dof_max_blur_radius");
	ClassDB::bind_method(D_METHOD("set_dof_blade_count", "value"), &YutrelEnvironment::set_dof_blade_count);
	ClassDB::bind_method(D_METHOD("get_dof_blade_count"), &YutrelEnvironment::get_dof_blade_count);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "dof_blade_count", PROPERTY_HINT_RANGE, "0,9,1"), "set_dof_blade_count", "get_dof_blade_count");
	ClassDB::bind_method(D_METHOD("set_dof_blade_rotation", "value"), &YutrelEnvironment::set_dof_blade_rotation);
	ClassDB::bind_method(D_METHOD("get_dof_blade_rotation"), &YutrelEnvironment::get_dof_blade_rotation);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "dof_blade_rotation", PROPERTY_HINT_RANGE, "-180.0,180.0,0.1,suffix:°"), "set_dof_blade_rotation", "get_dof_blade_rotation");

	ADD_SUBGROUP("Motion Blur", "motion_blur_");
	ClassDB::bind_method(D_METHOD("set_motion_blur_enabled", "value"), &YutrelEnvironment::set_motion_blur_enabled);
	ClassDB::bind_method(D_METHOD("get_motion_blur_enabled"), &YutrelEnvironment::get_motion_blur_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "motion_blur_enabled"), "set_motion_blur_enabled", "get_motion_blur_enabled");
	ClassDB::bind_method(D_METHOD("set_motion_blur_amount", "value"), &YutrelEnvironment::set_motion_blur_amount);
	ClassDB::bind_method(D_METHOD("get_motion_blur_amount"), &YutrelEnvironment::get_motion_blur_amount);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "motion_blur_amount", PROPERTY_HINT_RANGE, "0.0,2.0,0.01"), "set_motion_blur_amount", "get_motion_blur_amount");
	ClassDB::bind_method(D_METHOD("set_motion_blur_max_velocity_percent", "value"), &YutrelEnvironment::set_motion_blur_max_velocity_percent);
	ClassDB::bind_method(D_METHOD("get_motion_blur_max_velocity_percent"), &YutrelEnvironment::get_motion_blur_max_velocity_percent);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "motion_blur_max_velocity_percent", PROPERTY_HINT_RANGE, "0.5,15.0,0.1,suffix:%"), "set_motion_blur_max_velocity_percent", "get_motion_blur_max_velocity_percent");
	ClassDB::bind_method(D_METHOD("set_motion_blur_sample_count", "value"), &YutrelEnvironment::set_motion_blur_sample_count);
	ClassDB::bind_method(D_METHOD("get_motion_blur_sample_count"), &YutrelEnvironment::get_motion_blur_sample_count);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "motion_blur_sample_count", PROPERTY_HINT_RANGE, "4,16,1"), "set_motion_blur_sample_count", "get_motion_blur_sample_count");

	ADD_SUBGROUP("Lens Flare", "lens_flare_");
	ClassDB::bind_method(D_METHOD("set_lens_flare_enabled", "value"), &YutrelEnvironment::set_lens_flare_enabled);
	ClassDB::bind_method(D_METHOD("get_lens_flare_enabled"), &YutrelEnvironment::get_lens_flare_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lens_flare_enabled"), "set_lens_flare_enabled", "get_lens_flare_enabled");
	ClassDB::bind_method(D_METHOD("set_lens_flare_intensity", "value"), &YutrelEnvironment::set_lens_flare_intensity);
	ClassDB::bind_method(D_METHOD("get_lens_flare_intensity"), &YutrelEnvironment::get_lens_flare_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lens_flare_intensity", PROPERTY_HINT_RANGE, "0.0,4.0,0.01"), "set_lens_flare_intensity", "get_lens_flare_intensity");
	ClassDB::bind_method(D_METHOD("set_lens_flare_threshold", "value"), &YutrelEnvironment::set_lens_flare_threshold);
	ClassDB::bind_method(D_METHOD("get_lens_flare_threshold"), &YutrelEnvironment::get_lens_flare_threshold);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lens_flare_threshold", PROPERTY_HINT_RANGE, "0.0,64.0,0.05"), "set_lens_flare_threshold", "get_lens_flare_threshold");
	ClassDB::bind_method(D_METHOD("set_lens_flare_ghost_count", "value"), &YutrelEnvironment::set_lens_flare_ghost_count);
	ClassDB::bind_method(D_METHOD("get_lens_flare_ghost_count"), &YutrelEnvironment::get_lens_flare_ghost_count);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "lens_flare_ghost_count", PROPERTY_HINT_RANGE, "1,8,1"), "set_lens_flare_ghost_count", "get_lens_flare_ghost_count");
	ClassDB::bind_method(D_METHOD("set_lens_flare_ghost_dispersal", "value"), &YutrelEnvironment::set_lens_flare_ghost_dispersal);
	ClassDB::bind_method(D_METHOD("get_lens_flare_ghost_dispersal"), &YutrelEnvironment::get_lens_flare_ghost_dispersal);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lens_flare_ghost_dispersal", PROPERTY_HINT_RANGE, "0.05,1.0,0.01"), "set_lens_flare_ghost_dispersal", "get_lens_flare_ghost_dispersal");
	ClassDB::bind_method(D_METHOD("set_lens_flare_halo_intensity", "value"), &YutrelEnvironment::set_lens_flare_halo_intensity);
	ClassDB::bind_method(D_METHOD("get_lens_flare_halo_intensity"), &YutrelEnvironment::get_lens_flare_halo_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lens_flare_halo_intensity", PROPERTY_HINT_RANGE, "0.0,2.0,0.01"), "set_lens_flare_halo_intensity", "get_lens_flare_halo_intensity");
	ClassDB::bind_method(D_METHOD("set_lens_flare_halo_radius", "value"), &YutrelEnvironment::set_lens_flare_halo_radius);
	ClassDB::bind_method(D_METHOD("get_lens_flare_halo_radius"), &YutrelEnvironment::get_lens_flare_halo_radius);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lens_flare_halo_radius", PROPERTY_HINT_RANGE, "0.1,0.9,0.01"), "set_lens_flare_halo_radius", "get_lens_flare_halo_radius");
	ClassDB::bind_method(D_METHOD("set_lens_flare_chromatic_shift", "value"), &YutrelEnvironment::set_lens_flare_chromatic_shift);
	ClassDB::bind_method(D_METHOD("get_lens_flare_chromatic_shift"), &YutrelEnvironment::get_lens_flare_chromatic_shift);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lens_flare_chromatic_shift", PROPERTY_HINT_RANGE, "0.0,0.1,0.001"), "set_lens_flare_chromatic_shift", "get_lens_flare_chromatic_shift");

	ADD_SUBGROUP("Lens & Film", "lens_");
	ClassDB::bind_method(D_METHOD("set_lens_chromatic_aberration", "value"), &YutrelEnvironment::set_lens_chromatic_aberration);
	ClassDB::bind_method(D_METHOD("get_lens_chromatic_aberration"), &YutrelEnvironment::get_lens_chromatic_aberration);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lens_chromatic_aberration", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_lens_chromatic_aberration", "get_lens_chromatic_aberration");
	ClassDB::bind_method(D_METHOD("set_lens_vignette_intensity", "value"), &YutrelEnvironment::set_lens_vignette_intensity);
	ClassDB::bind_method(D_METHOD("get_lens_vignette_intensity"), &YutrelEnvironment::get_lens_vignette_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lens_vignette_intensity", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_lens_vignette_intensity", "get_lens_vignette_intensity");
	ClassDB::bind_method(D_METHOD("set_lens_vignette_smoothness", "value"), &YutrelEnvironment::set_lens_vignette_smoothness);
	ClassDB::bind_method(D_METHOD("get_lens_vignette_smoothness"), &YutrelEnvironment::get_lens_vignette_smoothness);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lens_vignette_smoothness", PROPERTY_HINT_RANGE, "0.05,1.0,0.01"), "set_lens_vignette_smoothness", "get_lens_vignette_smoothness");
	ClassDB::bind_method(D_METHOD("set_lens_film_grain_intensity", "value"), &YutrelEnvironment::set_lens_film_grain_intensity);
	ClassDB::bind_method(D_METHOD("get_lens_film_grain_intensity"), &YutrelEnvironment::get_lens_film_grain_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lens_film_grain_intensity", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_lens_film_grain_intensity", "get_lens_film_grain_intensity");
	ClassDB::bind_method(D_METHOD("set_lens_film_grain_size", "value"), &YutrelEnvironment::set_lens_film_grain_size);
	ClassDB::bind_method(D_METHOD("get_lens_film_grain_size"), &YutrelEnvironment::get_lens_film_grain_size);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lens_film_grain_size", PROPERTY_HINT_RANGE, "0.5,4.0,0.05"), "set_lens_film_grain_size", "get_lens_film_grain_size");

	// =========================================================================
	// Group 6: Color Grading & Output (15 properties)
	// =========================================================================
	ADD_GROUP("Color Grading & Output", "");
	ADD_SUBGROUP("Tone Mapping & White Balance", "grading_");
	ClassDB::bind_method(D_METHOD("set_grading_tone_mapping", "tone_mapping"), &YutrelEnvironment::set_grading_tone_mapping);
	ClassDB::bind_method(D_METHOD("get_grading_tone_mapping"), &YutrelEnvironment::get_grading_tone_mapping);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "grading_tone_mapping", PROPERTY_HINT_ENUM, "AgX:0,AgX Punchy:1,ACES:2,ACES (Narkowicz):4,None:3"), "set_grading_tone_mapping", "get_grading_tone_mapping");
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

	ADD_SUBGROUP("External 3D LUT", "grading_");
	ClassDB::bind_method(D_METHOD("set_grading_lut", "value"), &YutrelEnvironment::set_grading_lut);
	ClassDB::bind_method(D_METHOD("get_grading_lut"), &YutrelEnvironment::get_grading_lut);
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "grading_lut", PROPERTY_HINT_RESOURCE_TYPE, "Texture2D"), "set_grading_lut", "get_grading_lut");
	ClassDB::bind_method(D_METHOD("set_grading_lut_intensity", "value"), &YutrelEnvironment::set_grading_lut_intensity);
	ClassDB::bind_method(D_METHOD("get_grading_lut_intensity"), &YutrelEnvironment::get_grading_lut_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "grading_lut_intensity", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_grading_lut_intensity", "get_grading_lut_intensity");

	ADD_SUBGROUP("Subject Grading LUT", "subject_grading_");
	ClassDB::bind_method(D_METHOD("set_subject_grading_lut", "value"), &YutrelEnvironment::set_subject_grading_lut);
	ClassDB::bind_method(D_METHOD("get_subject_grading_lut"), &YutrelEnvironment::get_subject_grading_lut);
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "subject_grading_lut", PROPERTY_HINT_RESOURCE_TYPE, "Texture2D,Texture3D"), "set_subject_grading_lut", "get_subject_grading_lut");
	ClassDB::bind_method(D_METHOD("set_subject_grading_lut_intensity", "value"), &YutrelEnvironment::set_subject_grading_lut_intensity);
	ClassDB::bind_method(D_METHOD("get_subject_grading_lut_intensity"), &YutrelEnvironment::get_subject_grading_lut_intensity);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "subject_grading_lut_intensity", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_subject_grading_lut_intensity", "get_subject_grading_lut_intensity");
	ClassDB::bind_method(D_METHOD("set_subject_grading_shaper", "shaper"), &YutrelEnvironment::set_subject_grading_shaper);
	ClassDB::bind_method(D_METHOD("get_subject_grading_shaper"), &YutrelEnvironment::get_subject_grading_shaper);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "subject_grading_shaper", PROPERTY_HINT_ENUM, "Tonemapped sRGB:0,Linear HDR Log2:1"), "set_subject_grading_shaper", "get_subject_grading_shaper");
	ClassDB::bind_method(D_METHOD("set_subject_grading_log_min_ev", "value"), &YutrelEnvironment::set_subject_grading_log_min_ev);
	ClassDB::bind_method(D_METHOD("get_subject_grading_log_min_ev"), &YutrelEnvironment::get_subject_grading_log_min_ev);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "subject_grading_log_min_ev", PROPERTY_HINT_RANGE, "-24.0,0.0,0.001,or_less,or_greater,suffix:EV"), "set_subject_grading_log_min_ev", "get_subject_grading_log_min_ev");
	ClassDB::bind_method(D_METHOD("set_subject_grading_log_max_ev", "value"), &YutrelEnvironment::set_subject_grading_log_max_ev);
	ClassDB::bind_method(D_METHOD("get_subject_grading_log_max_ev"), &YutrelEnvironment::get_subject_grading_log_max_ev);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "subject_grading_log_max_ev", PROPERTY_HINT_RANGE, "0.0,24.0,0.001,or_less,or_greater,suffix:EV"), "set_subject_grading_log_max_ev", "get_subject_grading_log_max_ev");

	ADD_SUBGROUP("Upscaling", "upscaler_");
	ClassDB::bind_method(D_METHOD("set_upscaler_mode", "value"), &YutrelEnvironment::set_upscaler_mode);
	ClassDB::bind_method(D_METHOD("get_upscaler_mode"), &YutrelEnvironment::get_upscaler_mode);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "upscaler_mode", PROPERTY_HINT_ENUM, "Off,FSR 2,DLSS"), "set_upscaler_mode", "get_upscaler_mode");
	ClassDB::bind_method(D_METHOD("set_upscaler_quality", "value"), &YutrelEnvironment::set_upscaler_quality);
	ClassDB::bind_method(D_METHOD("get_upscaler_quality"), &YutrelEnvironment::get_upscaler_quality);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "upscaler_quality", PROPERTY_HINT_ENUM, "Native AA,Quality,Balanced,Performance"), "set_upscaler_quality", "get_upscaler_quality");
	ClassDB::bind_method(D_METHOD("set_upscaler_sharpness", "value"), &YutrelEnvironment::set_upscaler_sharpness);
	ClassDB::bind_method(D_METHOD("get_upscaler_sharpness"), &YutrelEnvironment::get_upscaler_sharpness);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "upscaler_sharpness", PROPERTY_HINT_RANGE, "0.0,1.0,0.05"), "set_upscaler_sharpness", "get_upscaler_sharpness");
	ClassDB::bind_method(D_METHOD("set_upscaler_dlss_ray_reconstruction", "enabled"), &YutrelEnvironment::set_upscaler_dlss_ray_reconstruction);
	ClassDB::bind_method(D_METHOD("get_upscaler_dlss_ray_reconstruction"), &YutrelEnvironment::get_upscaler_dlss_ray_reconstruction);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "upscaler_dlss_ray_reconstruction"), "set_upscaler_dlss_ray_reconstruction", "get_upscaler_dlss_ray_reconstruction");

	ADD_SUBGROUP("Output", "output_");
	ClassDB::bind_method(D_METHOD("set_output_debanding_enabled", "value"), &YutrelEnvironment::set_output_debanding_enabled);
	ClassDB::bind_method(D_METHOD("get_output_debanding_enabled"), &YutrelEnvironment::get_output_debanding_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "output_debanding_enabled"), "set_output_debanding_enabled", "get_output_debanding_enabled");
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
			yutrel::EnvironmentSettings::erase(internal_environment->get_rid());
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
	const SkyMode sky_mode = get_sky_mode();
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
		if (!settings.atmosphere.sun_disc_enabled && (name == SNAME("atmosphere_sun_disc_scale") || name == SNAME("atmosphere_sun_disc_intensity"))) {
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
	if (sky_mode != SKY_MODE_ATMOSPHERE && name.string().begins_with("atmosphere_")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}

	if (!settings.clouds.enabled && name.string().begins_with("cloud_") && name != SNAME("cloud_enabled")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}
	if (!settings.clouds.temporal_reprojection && name == SNAME("cloud_temporal_blend_weight")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}
	if (!settings.clouds.shadow_enabled && (name == SNAME("cloud_shadow_strength") || name == SNAME("cloud_shadow_extent_km"))) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}

	if (!settings.fog.enabled) {
		if (name.string().begins_with("fog_") && name != SNAME("fog_enabled")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	} else {
		if (settings.fog.secondary.density <= 0.0f &&
				(name == SNAME("fog_secondary_height_falloff") || name == SNAME("fog_secondary_height_offset"))) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
		if (!settings.fog.volumetric_enabled) {
			if (name.string().begins_with("fog_volumetric_") && name != SNAME("fog_volumetric_enabled")) {
				p_property.usage &= ~PROPERTY_USAGE_EDITOR;
			}
		} else {
			if (!settings.fog.volumetric_temporal_reprojection && name == SNAME("fog_volumetric_temporal_history_weight")) {
				p_property.usage &= ~PROPERTY_USAGE_EDITOR;
			}
			if (fog_volumetric_heightmap.is_null() &&
					(name == SNAME("fog_volumetric_heightmap_world_min_xz") ||
							name == SNAME("fog_volumetric_heightmap_world_max_xz") ||
							name == SNAME("fog_volumetric_heightmap_scale") ||
							name == SNAME("fog_volumetric_heightmap_offset"))) {
				p_property.usage &= ~PROPERTY_USAGE_EDITOR;
			}
		}
	}

	const GIMode gi_mode = get_gi_mode();
	const ShadowMode shadow_mode = get_shadow_mode();
	if (gi_mode == GI_MODE_PATH_TRACING) {
		if (name.string().begins_with("shadow_")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	} else if (name == SNAME("shadow_rt_half_resolution_when_upscaling")) {
		if (shadow_mode == SHADOW_MODE_CSM || !settings.shadow_rt_half_resolution) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	} else if (shadow_mode == SHADOW_MODE_CSM) {
		if (name == SNAME("shadow_rt_half_resolution") || name == SNAME("shadow_rt_samples")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	} else if (name == SNAME("shadow_resolution")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}

	if (gi_mode == GI_MODE_LUMEN) {
		if (name.string().begins_with("rtao_") || name.string().begins_with("rt_reflection_") || name.string().begins_with("pt_")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		} else if (!settings.lumen.reflections_enabled && name.string().begins_with("lumen_reflection_") && name != SNAME("lumen_reflection_enabled")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	} else if (gi_mode == GI_MODE_PATH_TRACING) {
		if (name.string().begins_with("lumen_") || name.string().begins_with("rtao_") || name.string().begins_with("rt_reflection_") || name == SNAME("forward_rt_reflection_rate")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	} else {
		if (name.string().begins_with("lumen_") || name.string().begins_with("pt_")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		} else if (!settings.rtao_enabled && name.string().begins_with("rtao_") && name != SNAME("rtao_enabled")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		} else if (!settings.rt_reflection_enabled && name.string().begins_with("rt_reflection_") && name != SNAME("rt_reflection_enabled")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	}

	const UpscalerMode upscaler_mode = get_upscaler_mode();
	if (upscaler_mode == UPSCALER_MODE_OFF) {
		if (name == SNAME("upscaler_quality") || name == SNAME("upscaler_sharpness") || name == SNAME("upscaler_dlss_ray_reconstruction")) {
			p_property.usage &= ~PROPERTY_USAGE_EDITOR;
		}
	} else if (upscaler_mode != UPSCALER_MODE_FSR2 && name == SNAME("upscaler_sharpness")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	} else if (upscaler_mode != UPSCALER_MODE_DLSS && name == SNAME("upscaler_dlss_ray_reconstruction")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}

	if (settings.auto_exposure_enabled) {
		if (name == SNAME("exposure_multiplier")) {
			p_property.usage |= PROPERTY_USAGE_READ_ONLY;
		}
	} else if (name.string().begins_with("auto_exposure_") && name != SNAME("auto_exposure_enabled")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}

	if (!settings.bloom_enabled && name.string().begins_with("bloom_") && name != SNAME("bloom_enabled")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}

	if (!settings.dof.enabled && name.string().begins_with("dof_") && name != SNAME("dof_enabled")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}

	if (!settings.motion_blur.enabled && name.string().begins_with("motion_blur_") && name != SNAME("motion_blur_enabled")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}

	if (!settings.lens_effects.flare_enabled && name.string().begins_with("lens_flare_") && name != SNAME("lens_flare_enabled")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}
	if (settings.vignette_intensity <= 0.0f && name == SNAME("lens_vignette_smoothness")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}
	if (settings.lens_effects.film_grain_intensity <= 0.0f && name == SNAME("lens_film_grain_size")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}

	if (grading_lut.is_null() && name == SNAME("grading_lut_intensity")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}
	if (subject_grading_lut.is_null() && name.string().begins_with("subject_grading_") && name != SNAME("subject_grading_lut")) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	} else if (settings.subject_grading_shaper != yutrel::SubjectGradingShaper::LINEAR_HDR_LOG2 &&
			(name == SNAME("subject_grading_log_min_ev") || name == SNAME("subject_grading_log_max_ev"))) {
		p_property.usage &= ~PROPERTY_USAGE_EDITOR;
	}
}

void YutrelEnvironment::set_upscaler_mode(UpscalerMode p_value) {
	ERR_FAIL_COND(p_value < UPSCALER_MODE_OFF || p_value > UPSCALER_MODE_DLSS);
	if (get_upscaler_mode() == p_value) {
		return;
	}
	settings.upscaler_mode = yutrel::UpscalerMode(p_value);
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_upscaler_quality(UpscalerQuality p_value) {
	ERR_FAIL_COND(p_value < UPSCALER_QUALITY_NATIVE_AA || p_value > UPSCALER_QUALITY_PERFORMANCE);
	settings.upscaler_quality = yutrel::UpscalerQuality(p_value);
	_publish_settings();
}

void YutrelEnvironment::set_upscaler_sharpness(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.upscaler_sharpness = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_upscaler_dlss_ray_reconstruction(bool p_enabled) {
	if (settings.dlss_ray_reconstruction == p_enabled) {
		return;
	}
	settings.dlss_ray_reconstruction = p_enabled;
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
	if (get_shadow_mode() == p_mode) {
		return;
	}
	settings.shadow_mode = yutrel::ShadowMode(p_mode);
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_shadow_rt_half_resolution(bool p_enabled) {
	if (settings.shadow_rt_half_resolution == p_enabled) {
		return;
	}
	settings.shadow_rt_half_resolution = p_enabled;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_shadow_rt_half_resolution_when_upscaling(bool p_enabled) {
	settings.shadow_rt_half_resolution_when_upscaling = p_enabled;
	_publish_settings();
}

void YutrelEnvironment::set_shadow_rt_samples(int p_samples) {
	settings.shadow_rt_samples = CLAMP(p_samples, 1, 8);
	_publish_settings();
}

void YutrelEnvironment::set_shadow_resolution(int p_resolution) {
	ERR_FAIL_COND(p_resolution != 1024 && p_resolution != 2048 && p_resolution != 4096);
	settings.shadow_resolution = p_resolution;
	_publish_settings();
}

void YutrelEnvironment::set_sky_mode(SkyMode p_mode) {
	ERR_FAIL_COND(p_mode < SKY_MODE_CONSTANT_COLOR || p_mode > SKY_MODE_CUSTOM_SHADER);
	if (get_sky_mode() == p_mode) {
		return;
	}
	settings.sky_mode = yutrel::SkyMode(p_mode);
	notify_property_list_changed();
	update_configuration_warnings();
	_publish_settings();
}

void YutrelEnvironment::set_sky_color(const Color &p_color) {
	ERR_FAIL_COND(!Math::is_finite(p_color.r) || !Math::is_finite(p_color.g) || !Math::is_finite(p_color.b) || !Math::is_finite(p_color.a));
	authoring.sky_color = p_color;
	settings.linear_sky_color = p_color.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::_sky_texture_changed() {
	++settings.sky_texture_revision;
	_publish_settings();
}

void YutrelEnvironment::set_sky_texture(const Ref<Texture2D> &p_texture) {
	if (sky_texture == p_texture) {
		return;
	}
	const bool had_texture = sky_texture.is_valid();
	if (sky_texture.is_valid()) {
		sky_texture->disconnect_changed(callable_mp(this, &YutrelEnvironment::_sky_texture_changed));
	}
	sky_texture = p_texture;
	if (sky_texture.is_valid()) {
		sky_texture->connect_changed(callable_mp(this, &YutrelEnvironment::_sky_texture_changed));
	}
	if (had_texture != sky_texture.is_valid()) {
		notify_property_list_changed();
	}
	_sky_texture_changed();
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
	if (get_sky_custom_ibl_update() == p_mode) {
		return;
	}
	settings.sky_custom_ibl_update = yutrel::SkyCustomIBLUpdateMode(p_mode);
	_publish_settings();
}

void YutrelEnvironment::set_sky_intensity(float p_intensity) {
	ERR_FAIL_COND(!Math::is_finite(p_intensity) || p_intensity < 0.0f);
	settings.sky_intensity = p_intensity;
	_publish_settings();
}

void YutrelEnvironment::set_sky_rotation(float p_degrees) {
	ERR_FAIL_COND(!Math::is_finite(p_degrees));
	authoring.sky_rotation_degrees = p_degrees;
	settings.sky_rotation_radians = Math::deg_to_rad(p_degrees);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_planet_radius_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.planet_radius_km = MAX(p_value, 100.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_height_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.atmosphere_height_km = MAX(p_value, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_altitude_offset_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.altitude_offset_km = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_ground_albedo(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	authoring.atmosphere_ground_albedo = Color(CLAMP(p_value.r, 0.0f, 1.0f), CLAMP(p_value.g, 0.0f, 1.0f), CLAMP(p_value.b, 0.0f, 1.0f));
	settings.atmosphere.linear_ground_albedo = authoring.atmosphere_ground_albedo.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_rayleigh_scattering(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	authoring.atmosphere_rayleigh_scattering = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	settings.atmosphere.linear_rayleigh_scattering = authoring.atmosphere_rayleigh_scattering.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_rayleigh_scattering_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.rayleigh_scattering_scale = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_rayleigh_scale_height_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.rayleigh_scale_height_km = MAX(p_value, 0.05f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_mie_scattering(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	authoring.atmosphere_mie_scattering = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	settings.atmosphere.linear_mie_scattering = authoring.atmosphere_mie_scattering.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_mie_scattering_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.mie_scattering_scale = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_mie_absorption(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	authoring.atmosphere_mie_absorption = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	settings.atmosphere.linear_mie_absorption = authoring.atmosphere_mie_absorption.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_mie_absorption_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.mie_absorption_scale = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_mie_anisotropy(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.mie_anisotropy = CLAMP(p_value, 0.0f, 0.999f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_mie_scale_height_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.mie_scale_height_km = MAX(p_value, 0.05f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_ozone_absorption(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	authoring.atmosphere_ozone_absorption = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	settings.atmosphere.linear_ozone_absorption = authoring.atmosphere_ozone_absorption.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_ozone_absorption_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.ozone_absorption_scale = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_ozone_tent_center_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.ozone_tent_center_km = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_ozone_tent_width_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.ozone_tent_width_km = MAX(p_value, 0.1f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_multi_scattering_factor(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.multi_scattering_factor = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_sky_luminance_factor(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	authoring.atmosphere_sky_luminance_factor = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	settings.atmosphere.linear_sky_luminance_factor = authoring.atmosphere_sky_luminance_factor.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_sun_disc_enabled(bool p_value) {
	if (settings.atmosphere.sun_disc_enabled == p_value) {
		return;
	}
	settings.atmosphere.sun_disc_enabled = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_sun_disc_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.sun_disc_scale = CLAMP(p_value, 0.05f, 20.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_sun_disc_intensity(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.sun_disc_intensity = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_aerial_perspective_view_distance_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.aerial_perspective_view_distance_scale = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_aerial_perspective_start_depth_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.aerial_perspective_start_depth_km = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_atmosphere_aerial_perspective_max_distance_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.atmosphere.aerial_perspective_max_distance_km = MAX(p_value, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_enabled(bool p_value) {
	if (settings.clouds.enabled == p_value) {
		return;
	}
	settings.clouds.enabled = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_cloud_layer_bottom_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.layer_bottom_km = CLAMP(p_value, 0.1f, 20.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_layer_height_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.layer_height_km = CLAMP(p_value, 0.2f, 20.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_coverage(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.coverage = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_type(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.type = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_density(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.density = CLAMP(p_value, 0.0f, 0.5f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_erosion_strength(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.erosion_strength = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_shape_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.shape_scale = CLAMP(p_value, 0.1f, 10.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_detail_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.detail_scale = CLAMP(p_value, 0.1f, 10.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_albedo(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b));
	authoring.cloud_albedo = Color(CLAMP(p_value.r, 0.0f, 1.0f), CLAMP(p_value.g, 0.0f, 1.0f), CLAMP(p_value.b, 0.0f, 1.0f));
	settings.clouds.linear_albedo = authoring.cloud_albedo.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::set_cloud_multi_scattering_contribution(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.multi_scattering_contribution = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_multi_scattering_occlusion(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.multi_scattering_occlusion = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_multi_scattering_eccentricity(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.multi_scattering_eccentricity = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_phase_g1(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.phase_g1 = CLAMP(p_value, 0.0f, 0.95f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_phase_g2(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.phase_g2 = CLAMP(p_value, -0.95f, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_phase_blend(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.phase_blend = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_powder_strength(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.powder_strength = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_ambient_intensity(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.ambient_intensity = CLAMP(p_value, 0.0f, 4.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_ground_bounce_intensity(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.ground_bounce_intensity = CLAMP(p_value, 0.0f, 2.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_wind_velocity(const Vector2 &p_value) {
	ERR_FAIL_COND(!p_value.is_finite());
	settings.clouds.wind_velocity = p_value;
	_publish_settings();
}

void YutrelEnvironment::_cloud_weather_map_changed() {
	++settings.clouds.weather_map_revision;
	_publish_settings();
}

void YutrelEnvironment::set_cloud_weather_map(const Ref<Texture2D> &p_value) {
	if (cloud_weather_map == p_value) {
		return;
	}
	if (cloud_weather_map.is_valid()) {
		cloud_weather_map->disconnect_changed(callable_mp(this, &YutrelEnvironment::_cloud_weather_map_changed));
	}
	cloud_weather_map = p_value;
	if (cloud_weather_map.is_valid()) {
		cloud_weather_map->connect_changed(callable_mp(this, &YutrelEnvironment::_cloud_weather_map_changed));
	}
	_cloud_weather_map_changed();
}

void YutrelEnvironment::set_cloud_weather_scale_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.weather_scale_km = CLAMP(p_value, 2.0f, 200.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_max_trace_distance_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.max_trace_distance_km = CLAMP(p_value, 10.0f, 400.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_tracing_resolution(CloudTraceResolution p_value) {
	ERR_FAIL_COND(p_value < CLOUD_TRACE_QUARTER || p_value > CLOUD_TRACE_FULL);
	settings.clouds.tracing_resolution = yutrel::CloudTraceResolution(p_value);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_temporal_reprojection(bool p_value) {
	if (settings.clouds.temporal_reprojection == p_value) {
		return;
	}
	settings.clouds.temporal_reprojection = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_cloud_temporal_blend_weight(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.temporal_blend_weight = CLAMP(p_value, 0.0f, 0.98f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_reflection_enabled(bool p_value) {
	settings.clouds.reflection_enabled = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_cloud_shadow_enabled(bool p_value) {
	if (settings.clouds.shadow_enabled == p_value) {
		return;
	}
	settings.clouds.shadow_enabled = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_cloud_shadow_strength(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.shadow_strength = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_shadow_extent_km(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.shadow_extent_km = CLAMP(p_value, 2.0f, 100.0f);
	_publish_settings();
}

void YutrelEnvironment::set_cloud_aerial_perspective_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.clouds.aerial_perspective_scale = CLAMP(p_value, 0.0f, 2.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_enabled(bool p_value) {
	if (settings.fog.enabled == p_value) {
		return;
	}
	settings.fog.enabled = p_value;
	notify_property_list_changed();
	update_configuration_warnings();
	_publish_settings();
}

void YutrelEnvironment::set_fog_density(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.primary.density = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_height_falloff(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.primary.height_falloff = MAX(p_value, 0.0001f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_height_offset(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.primary.height_offset = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_fog_secondary_density(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	const bool was_active = settings.fog.secondary.density > 0.0f;
	settings.fog.secondary.density = MAX(p_value, 0.0f);
	if (was_active != (settings.fog.secondary.density > 0.0f)) {
		notify_property_list_changed();
	}
	_publish_settings();
}

void YutrelEnvironment::set_fog_secondary_height_falloff(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.secondary.height_falloff = MAX(p_value, 0.0001f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_secondary_height_offset(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.secondary.height_offset = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_fog_inscattering_color(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b) || !Math::is_finite(p_value.a));
	authoring.fog_inscattering_color = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	settings.fog.linear_inscattering_color = authoring.fog_inscattering_color.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::set_fog_directional_inscattering_color(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b) || !Math::is_finite(p_value.a));
	authoring.fog_directional_inscattering_color = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	settings.fog.linear_directional_inscattering_color = authoring.fog_directional_inscattering_color.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::set_fog_directional_inscattering_exponent(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.directional_inscattering_exponent = MAX(p_value, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_directional_inscattering_start_distance(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.directional_inscattering_start_distance = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_start_distance(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.start_distance = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_max_opacity(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.max_opacity = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_cutoff_distance(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.cutoff_distance = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_affects_sky(bool p_value) {
	settings.fog.fog_affects_sky = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_enabled(bool p_value) {
	if (settings.fog.volumetric_enabled == p_value) {
		return;
	}
	settings.fog.volumetric_enabled = p_value;
	notify_property_list_changed();
	update_configuration_warnings();
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_colored_transmittance(bool p_value) {
	settings.fog.volumetric_colored_transmittance = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_grid_pixel_size(int p_value) {
	settings.fog.volumetric_grid_pixel_size = CLAMP(p_value, 4, 16);
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_depth_slices(int p_value) {
	settings.fog.volumetric_depth_slices = CLAMP(p_value, 16, 256);
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_view_distance(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.volumetric_view_distance = MAX(p_value, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_depth_distribution_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.volumetric_depth_distribution_scale = CLAMP(p_value, 1.0f, 512.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_temporal_reprojection(bool p_value) {
	if (settings.fog.volumetric_temporal_reprojection == p_value) {
		return;
	}
	settings.fog.volumetric_temporal_reprojection = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_temporal_history_weight(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.volumetric_temporal_history_weight = CLAMP(p_value, 0.0f, 0.98f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_albedo(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b) || !Math::is_finite(p_value.a));
	authoring.fog_volumetric_albedo = Color(CLAMP(p_value.r, 0.0f, 1.0f), CLAMP(p_value.g, 0.0f, 1.0f), CLAMP(p_value.b, 0.0f, 1.0f));
	settings.fog.linear_volumetric_albedo = authoring.fog_volumetric_albedo.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_absorption_color(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b) || !Math::is_finite(p_value.a));
	authoring.fog_volumetric_absorption_color = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	settings.fog.linear_volumetric_absorption_color = authoring.fog_volumetric_absorption_color.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_extinction_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.volumetric_extinction_scale = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_emissive(const Color &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b) || !Math::is_finite(p_value.a));
	authoring.fog_volumetric_emissive = Color(MAX(p_value.r, 0.0f), MAX(p_value.g, 0.0f), MAX(p_value.b, 0.0f));
	settings.fog.linear_volumetric_emissive = authoring.fog_volumetric_emissive.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_scattering_distribution(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.volumetric_scattering_distribution = CLAMP(p_value, -0.95f, 0.95f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_directional_intensity(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.volumetric_directional_intensity = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_local_light_intensity(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.volumetric_local_light_intensity = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_indirect_intensity(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.volumetric_indirect_intensity = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_noise_intensity(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.volumetric_noise_intensity = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_noise_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.volumetric_noise_scale = MAX(p_value, 0.0001f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_noise_wind_velocity(const Vector3 &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.x) || !Math::is_finite(p_value.y) || !Math::is_finite(p_value.z));
	settings.fog.volumetric_noise_wind_velocity = p_value;
	_publish_settings();
}

void YutrelEnvironment::_fog_volumetric_heightmap_changed() {
	++settings.fog.volumetric_heightmap_revision;
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_heightmap(const Ref<Texture2D> &p_value) {
	if (fog_volumetric_heightmap == p_value) {
		return;
	}
	const bool had = fog_volumetric_heightmap.is_valid();
	if (fog_volumetric_heightmap.is_valid()) {
		fog_volumetric_heightmap->disconnect_changed(callable_mp(this, &YutrelEnvironment::_fog_volumetric_heightmap_changed));
	}
	fog_volumetric_heightmap = p_value;
	if (fog_volumetric_heightmap.is_valid()) {
		fog_volumetric_heightmap->connect_changed(callable_mp(this, &YutrelEnvironment::_fog_volumetric_heightmap_changed));
	}
	if (had != fog_volumetric_heightmap.is_valid()) {
		notify_property_list_changed();
	}
	_fog_volumetric_heightmap_changed();
}

void YutrelEnvironment::set_fog_volumetric_heightmap_world_min_xz(const Vector2 &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.x) || !Math::is_finite(p_value.y));
	settings.fog.volumetric_heightmap_world_min_xz = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_heightmap_world_max_xz(const Vector2 &p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value.x) || !Math::is_finite(p_value.y));
	settings.fog.volumetric_heightmap_world_max_xz = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_heightmap_scale(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.volumetric_heightmap_scale = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_heightmap_offset(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.fog.volumetric_heightmap_offset = p_value;
	_publish_settings();
}

void YutrelEnvironment::_fog_volumetric_material_changed() {
	update_configuration_warnings();
	_publish_settings();
}

void YutrelEnvironment::set_fog_volumetric_material(const Ref<YutrelMaterial> &p_value) {
	if (fog_volumetric_material == p_value) {
		return;
	}
	if (fog_volumetric_material.is_valid()) {
		fog_volumetric_material->disconnect_changed(callable_mp(this, &YutrelEnvironment::_fog_volumetric_material_changed));
	}
	fog_volumetric_material = p_value;
	if (fog_volumetric_material.is_valid()) {
		fog_volumetric_material->connect_changed(callable_mp(this, &YutrelEnvironment::_fog_volumetric_material_changed));
	}
	update_configuration_warnings();
	_publish_settings();
}

void YutrelEnvironment::set_grading_tone_mapping(ToneMapping p_tone_mapping) {
	ERR_FAIL_COND(p_tone_mapping < TONE_MAPPING_AGX || p_tone_mapping > TONE_MAPPING_ACES_NARKOWICZ);
	settings.tone_mapping = yutrel::ToneMappingMode(p_tone_mapping);
	_publish_settings();
}

void YutrelEnvironment::set_exposure_multiplier(float p_exposure) {
	ERR_FAIL_COND(!Math::is_finite(p_exposure) || p_exposure < 0.0f);
	settings.exposure = p_exposure;
	_publish_settings();
}

void YutrelEnvironment::set_gi_mode(GIMode p_mode) {
	ERR_FAIL_COND(p_mode < GI_MODE_OFF || p_mode > GI_MODE_PATH_TRACING);
	if (get_gi_mode() == p_mode) {
		return;
	}
	settings.gi_mode = yutrel::GIMode(p_mode);
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_pt_max_bounces(int p_value) {
	settings.path_tracing.max_bounces = CLAMP(p_value, 1, 8);
	_publish_settings();
}

void YutrelEnvironment::set_pt_samples_per_pixel(int p_value) {
	settings.path_tracing.samples_per_pixel = CLAMP(p_value, 1, 8);
	_publish_settings();
}

void YutrelEnvironment::set_pt_accumulate(bool p_enabled) {
	settings.path_tracing.accumulate = p_enabled;
	_publish_settings();
}

void YutrelEnvironment::set_pt_firefly_clamp(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value) || p_value < 0.0f);
	settings.path_tracing.firefly_clamp = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_world_cache_cell_density(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.lumen.world_cache_cell_density = CLAMP(p_value, 1.0f, 63.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_world_cache_path_downsample_factor(int p_value) {
	settings.lumen.world_cache_path_downsample_factor = CLAMP(p_value, 1, 1024);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_world_cache_max_bounces(int p_value) {
	settings.lumen.world_cache_max_bounces = CLAMP(p_value, 1, 32);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_world_cache_max_entries_log2(int p_value) {
	settings.lumen.world_cache_max_entries_log2 = CLAMP(p_value, 4, 23);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_world_cache_max_frames_accumulated(int p_value) {
	settings.lumen.world_cache_max_frames_accumulated = CLAMP(p_value, 1, 255);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_world_cache_max_frames_unused(int p_value) {
	settings.lumen.world_cache_max_frames_unused = CLAMP(p_value, 1, 255);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_world_cache_max_ray_intensity(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.lumen.world_cache_max_ray_intensity = CLAMP(p_value, 0.01f, 1000.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_world_cache_max_local_light_candidate_samples(int p_value) {
	settings.lumen.world_cache_max_local_light_candidate_samples = CLAMP(p_value, 1, 256);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_world_cache_russian_roulette(bool p_value) {
	settings.lumen.world_cache_russian_roulette = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_world_cache_filter_lookup(bool p_value) {
	settings.lumen.world_cache_filter_lookup = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_max_trace_distance(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.lumen.max_trace_distance = MAX(p_value, 0.01f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_final_gather_quality(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.lumen.final_gather_quality = MAX(p_value, 0.25f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_radiance_cache_enabled(bool p_value) {
	settings.lumen.radiance_cache_enabled = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_translucency_volume_enabled(bool p_value) {
	settings.lumen.translucency_volume_enabled = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_screen_traces_enabled(bool p_value) {
	settings.lumen.screen_traces_enabled = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_short_range_ao_enabled(bool p_value) {
	settings.lumen.short_range_ao_enabled = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_reflection_enabled(bool p_value) {
	if (settings.lumen.reflections_enabled == p_value) {
		return;
	}
	settings.lumen.reflections_enabled = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_lumen_reflection_max_roughness(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.lumen.reflection_max_roughness = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_reflection_fade_length(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.lumen.reflection_fade_length = CLAMP(p_value, 0.001f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_reflection_hit_lighting(bool p_value) {
	settings.lumen.reflection_hit_lighting = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_lumen_reflection_max_bounces(int p_value) {
	settings.lumen.reflection_max_bounces = CLAMP(p_value, 1, 4);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_diffuse_color_boost(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.lumen.diffuse_color_boost = CLAMP(p_value, 1.0f, 4.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_indirect_intensity(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.lumen.indirect_intensity = MAX(p_value, 0.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lumen_sky_light_leaking(float p_value) {
	ERR_FAIL_COND(!Math::is_finite(p_value));
	settings.lumen.sky_light_leaking = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_rtao_enabled(bool p_enabled) {
	if (settings.rtao_enabled == p_enabled) {
		return;
	}
	settings.rtao_enabled = p_enabled;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_rtao_half_resolution(bool p_enabled) {
	settings.rtao_half_resolution = p_enabled;
	_publish_settings();
}

void YutrelEnvironment::set_rtao_radius(float p_radius) {
	ERR_FAIL_COND(!Math::is_finite(p_radius));
	settings.rtao_radius = CLAMP(p_radius, 0.05f, 10.0f);
	_publish_settings();
}

void YutrelEnvironment::set_rtao_intensity(float p_intensity) {
	ERR_FAIL_COND(!Math::is_finite(p_intensity));
	settings.rtao_intensity = CLAMP(p_intensity, 0.0f, 4.0f);
	_publish_settings();
}

void YutrelEnvironment::set_rtao_samples(int p_samples) {
	settings.rtao_samples = CLAMP(p_samples, 1, 8);
	_publish_settings();
}

void YutrelEnvironment::set_rt_reflection_enabled(bool p_enabled) {
	if (settings.rt_reflection_enabled == p_enabled) {
		return;
	}
	settings.rt_reflection_enabled = p_enabled;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_rt_reflection_half_resolution(bool p_enabled) {
	settings.rt_reflection_half_resolution = p_enabled;
	_publish_settings();
}

void YutrelEnvironment::set_rt_reflection_max_roughness(float p_roughness) {
	ERR_FAIL_COND(!Math::is_finite(p_roughness));
	settings.rt_reflection_max_roughness = CLAMP(p_roughness, 0.1f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_rt_reflection_samples(int p_samples) {
	settings.rt_reflection_samples = CLAMP(p_samples, 1, 4);
	_publish_settings();
}

void YutrelEnvironment::set_forward_rt_reflection_rate(ForwardRTReflectionRate p_rate) {
	ERR_FAIL_COND(p_rate < FORWARD_RT_REFLECTION_RATE_AUTO || p_rate > FORWARD_RT_REFLECTION_RATE_QUARTER);
	if (get_forward_rt_reflection_rate() == p_rate) {
		return;
	}
	settings.forward_rt_reflection_rate = yutrel::ForwardRTReflectionRate(p_rate);
	_publish_settings();
}

void YutrelEnvironment::set_lens_vignette_intensity(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	const bool was_active = settings.vignette_intensity > 0.0f;
	settings.vignette_intensity = CLAMP(p_value, 0.0f, 1.0f);
	if (was_active != (settings.vignette_intensity > 0.0f)) {
		notify_property_list_changed();
	}
	_publish_settings();
}

void YutrelEnvironment::set_lens_vignette_smoothness(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.vignette_smoothness = CLAMP(p_value, 0.05f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_output_debanding_enabled(bool p_value) {
	settings.debanding_enabled = p_value;
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_enabled(bool p_value) {
	if (settings.auto_exposure_enabled == p_value) {
		return;
	}
	settings.auto_exposure_enabled = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_min_ev(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.auto_exposure_min_ev = CLAMP(p_value, -12.0f, 12.0f);
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_max_ev(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.auto_exposure_max_ev = CLAMP(p_value, -12.0f, 12.0f);
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_compensation(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.auto_exposure_compensation = CLAMP(p_value, -8.0f, 8.0f);
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_low_percent(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.auto_exposure_low_percent = CLAMP(p_value, 0.0f, 99.0f);
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_high_percent(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.auto_exposure_high_percent = CLAMP(p_value, 1.0f, 100.0f);
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_speed_up(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.auto_exposure_speed_up = CLAMP(p_value, 0.01f, 20.0f);
	_publish_settings();
}

void YutrelEnvironment::set_auto_exposure_speed_down(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.auto_exposure_speed_down = CLAMP(p_value, 0.01f, 20.0f);
	_publish_settings();
}

void YutrelEnvironment::set_bloom_enabled(bool p_value) {
	if (settings.bloom_enabled == p_value) {
		return;
	}
	settings.bloom_enabled = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_bloom_intensity(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.bloom_intensity = CLAMP(p_value, 0.0f, 4.0f);
	_publish_settings();
}

void YutrelEnvironment::set_bloom_threshold(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.bloom_threshold = CLAMP(p_value, 0.0f, 64.0f);
	_publish_settings();
}

void YutrelEnvironment::set_bloom_soft_knee(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.bloom_soft_knee = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_bloom_scatter(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.bloom_scatter = CLAMP(p_value, 0.05f, 0.95f);
	_publish_settings();
}

void YutrelEnvironment::set_dof_enabled(bool p_value) {
	if (settings.dof.enabled == p_value) {
		return;
	}
	settings.dof.enabled = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_dof_focus_distance(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.dof.focus_distance = CLAMP(p_value, 0.05f, 10000.0f);
	_publish_settings();
}

void YutrelEnvironment::set_dof_fstop(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.dof.fstop = CLAMP(p_value, 0.7f, 32.0f);
	_publish_settings();
}

void YutrelEnvironment::set_dof_sensor_height_mm(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.dof.sensor_height_mm = CLAMP(p_value, 4.0f, 70.0f);
	_publish_settings();
}

void YutrelEnvironment::set_dof_max_blur_radius(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.dof.max_blur_radius = CLAMP(p_value, 1.0f, 48.0f);
	_publish_settings();
}

void YutrelEnvironment::set_dof_blade_count(int p_value) {
	settings.dof.blade_count = CLAMP(p_value, 0, 9);
	_publish_settings();
}

void YutrelEnvironment::set_dof_blade_rotation(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.dof.blade_rotation = CLAMP(p_value, -180.0f, 180.0f);
	_publish_settings();
}

void YutrelEnvironment::set_motion_blur_enabled(bool p_value) {
	if (settings.motion_blur.enabled == p_value) {
		return;
	}
	settings.motion_blur.enabled = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_motion_blur_amount(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.motion_blur.amount = CLAMP(p_value, 0.0f, 2.0f);
	_publish_settings();
}

void YutrelEnvironment::set_motion_blur_max_velocity_percent(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.motion_blur.max_velocity_percent = CLAMP(p_value, 0.5f, 15.0f);
	_publish_settings();
}

void YutrelEnvironment::set_motion_blur_sample_count(int p_value) {
	settings.motion_blur.sample_count = CLAMP(p_value, 4, 16);
	_publish_settings();
}

void YutrelEnvironment::set_lens_flare_enabled(bool p_value) {
	if (settings.lens_effects.flare_enabled == p_value) {
		return;
	}
	settings.lens_effects.flare_enabled = p_value;
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_lens_flare_intensity(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.lens_effects.flare_intensity = CLAMP(p_value, 0.0f, 4.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lens_flare_threshold(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.lens_effects.flare_threshold = CLAMP(p_value, 0.0f, 64.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lens_flare_ghost_count(int p_value) {
	settings.lens_effects.flare_ghost_count = CLAMP(p_value, 1, 8);
	_publish_settings();
}

void YutrelEnvironment::set_lens_flare_ghost_dispersal(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.lens_effects.flare_ghost_dispersal = CLAMP(p_value, 0.05f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lens_flare_halo_intensity(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.lens_effects.flare_halo_intensity = CLAMP(p_value, 0.0f, 2.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lens_flare_halo_radius(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.lens_effects.flare_halo_radius = CLAMP(p_value, 0.1f, 0.9f);
	_publish_settings();
}

void YutrelEnvironment::set_lens_flare_chromatic_shift(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.lens_effects.flare_chromatic_shift = CLAMP(p_value, 0.0f, 0.1f);
	_publish_settings();
}

void YutrelEnvironment::set_lens_chromatic_aberration(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.lens_effects.chromatic_aberration = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_lens_film_grain_intensity(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	const bool was_active = settings.lens_effects.film_grain_intensity > 0.0f;
	settings.lens_effects.film_grain_intensity = CLAMP(p_value, 0.0f, 1.0f);
	if (was_active != (settings.lens_effects.film_grain_intensity > 0.0f)) {
		notify_property_list_changed();
	}
	_publish_settings();
}

void YutrelEnvironment::set_lens_film_grain_size(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.lens_effects.film_grain_size = CLAMP(p_value, 0.5f, 4.0f);
	_publish_settings();
}

void YutrelEnvironment::set_grading_temperature(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.grading_temperature = CLAMP(p_value, -1.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_grading_tint(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.grading_tint = CLAMP(p_value, -1.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_grading_contrast(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.grading_contrast = CLAMP(p_value, 0.0f, 2.0f);
	_publish_settings();
}

void YutrelEnvironment::set_grading_saturation(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.grading_saturation = CLAMP(p_value, 0.0f, 2.0f);
	_publish_settings();
}

void YutrelEnvironment::set_grading_shadows(const Color &p_value) {
	if (!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b) || !Math::is_finite(p_value.a)) {
		return;
	}
	authoring.grading_shadows = Color(CLAMP(p_value.r, 0.0f, 1.0f), CLAMP(p_value.g, 0.0f, 1.0f), CLAMP(p_value.b, 0.0f, 1.0f));
	settings.grading_shadows = authoring.grading_shadows.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::set_grading_midtones(const Color &p_value) {
	if (!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b) || !Math::is_finite(p_value.a)) {
		return;
	}
	authoring.grading_midtones = Color(CLAMP(p_value.r, 0.0f, 1.0f), CLAMP(p_value.g, 0.0f, 1.0f), CLAMP(p_value.b, 0.0f, 1.0f));
	settings.grading_midtones = authoring.grading_midtones.srgb_to_linear();
	_publish_settings();
}

void YutrelEnvironment::set_grading_highlights(const Color &p_value) {
	if (!Math::is_finite(p_value.r) || !Math::is_finite(p_value.g) || !Math::is_finite(p_value.b) || !Math::is_finite(p_value.a)) {
		return;
	}
	authoring.grading_highlights = Color(CLAMP(p_value.r, 0.0f, 1.0f), CLAMP(p_value.g, 0.0f, 1.0f), CLAMP(p_value.b, 0.0f, 1.0f));
	settings.grading_highlights = authoring.grading_highlights.srgb_to_linear();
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
	settings.grading_lut_intensity = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::_grading_lut_changed() {
	++settings.grading_lut_revision;
	_publish_settings();
}

void YutrelEnvironment::set_subject_grading_lut(const Ref<Texture> &p_value) {
	if (subject_grading_lut == p_value) {
		return;
	}
	if (p_value.is_valid() && Object::cast_to<Texture2D>(p_value.ptr()) == nullptr && Object::cast_to<Texture3D>(p_value.ptr()) == nullptr) {
		ERR_FAIL_MSG("YutrelEnvironment.subject_grading_lut must be a Texture2D (N*N x N strip) or Texture3D (N x N x N volume).");
	}
	const bool had_lut = subject_grading_lut.is_valid();
	if (subject_grading_lut.is_valid()) {
		subject_grading_lut->disconnect_changed(callable_mp(this, &YutrelEnvironment::_subject_grading_lut_changed));
	}
	subject_grading_lut = p_value;
	if (subject_grading_lut.is_valid()) {
		subject_grading_lut->connect_changed(callable_mp(this, &YutrelEnvironment::_subject_grading_lut_changed));
	}
	if (had_lut != subject_grading_lut.is_valid()) {
		notify_property_list_changed();
	}
	_subject_grading_lut_changed();
}

void YutrelEnvironment::set_subject_grading_lut_intensity(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.subject_grading_lut_intensity = CLAMP(p_value, 0.0f, 1.0f);
	_publish_settings();
}

void YutrelEnvironment::set_subject_grading_shaper(SubjectGradingShaper p_shaper) {
	ERR_FAIL_COND(p_shaper < SUBJECT_GRADING_SHAPER_TONEMAPPED_SRGB || p_shaper > SUBJECT_GRADING_SHAPER_LINEAR_HDR_LOG2);
	if (get_subject_grading_shaper() == p_shaper) {
		return;
	}
	settings.subject_grading_shaper = yutrel::SubjectGradingShaper(p_shaper);
	notify_property_list_changed();
	_publish_settings();
}

void YutrelEnvironment::set_subject_grading_log_min_ev(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.subject_grading_log_min_ev = CLAMP(p_value, -64.0f, 64.0f);
	_publish_settings();
}

void YutrelEnvironment::set_subject_grading_log_max_ev(float p_value) {
	if (!Math::is_finite(p_value)) {
		return;
	}
	settings.subject_grading_log_max_ev = CLAMP(p_value, -64.0f, 64.0f);
	_publish_settings();
}

void YutrelEnvironment::_subject_grading_lut_changed() {
	++settings.subject_grading_lut_revision;
	_publish_settings();
}

void YutrelEnvironment::_publish_settings() {
	if (world.is_null() || internal_environment.is_null()) {
		return;
	}
	settings.sky_texture_rid = sky_texture.is_valid() ? sky_texture->get_rid() : RID();
	settings.sky_material_rid = sky_material.is_valid() ? sky_material->get_rid() : RID();
	settings.clouds.weather_map_rid = cloud_weather_map.is_valid() ? cloud_weather_map->get_rid() : RID();
	settings.fog.volumetric_heightmap_rid = fog_volumetric_heightmap.is_valid() ? fog_volumetric_heightmap->get_rid() : RID();
	settings.fog.volumetric_material_rid = fog_volumetric_material.is_valid() ? fog_volumetric_material->get_rid() : RID();
	settings.grading_lut_rid = grading_lut.is_valid() ? grading_lut->get_rid() : RID();
	settings.subject_grading_lut_rid = subject_grading_lut.is_valid() ? subject_grading_lut->get_rid() : RID();
	yutrel::EnvironmentSettings::set(internal_environment->get_rid(), settings);
	RenderingServerDefault::redraw_request();
}

void YutrelEnvironment::_world_changed() {
	const Ref<Environment> current = world->get_environment();
	if (current.is_null() || !yutrel::EnvironmentSettings::has(current->get_rid())) {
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
	if (get_sky_mode() == SKY_MODE_CUSTOM_SHADER) {
		if (sky_material.is_null()) {
			warnings.push_back(RTR("Sky Mode is set to Custom Shader, but no sky_material is assigned (falling back to sky_color)."));
		} else if (!sky_material->is_sky()) {
			warnings.push_back(RTR("Assigned sky_material does not use a @domain(sky) shader (falling back to sky_color)."));
		}
	}
	if (settings.fog.enabled && settings.fog.volumetric_enabled && fog_volumetric_material.is_valid() && !fog_volumetric_material->is_volumetric_fog()) {
		warnings.push_back(RTR("Assigned fog_volumetric_material does not use a @domain(volumetric_fog) shader (falling back to built-in medium)."));
	}
	return warnings;
}

void YutrelEnvironment::set_viewport_debug_view(RID p_viewport, DebugViewMode p_mode) {
	ERR_FAIL_COND(!p_viewport.is_valid());
	ERR_FAIL_COND(int(p_mode) < 0 || int(p_mode) >= int(yutrel::DebugViewMode::MAX));
	RenderingServer *rs = RenderingServer::get_singleton();
	ERR_FAIL_NULL(rs);
	const RID target = rs->viewport_get_render_target(p_viewport);
	ERR_FAIL_COND(!target.is_valid());
	if (p_mode == DEBUG_VIEW_FINAL) {
		yutrel::ViewportSettings::erase(target);
	} else {
		yutrel::ViewportSettings::set(target, { yutrel::DebugViewMode(p_mode) });
	}
	RenderingServerDefault::redraw_request();
}

YutrelEnvironment::DebugViewMode YutrelEnvironment::get_viewport_debug_view(RID p_viewport) {
	if (!p_viewport.is_valid()) {
		return DEBUG_VIEW_FINAL;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	if (!rs) {
		return DEBUG_VIEW_FINAL;
	}
	const RID target = rs->viewport_get_render_target(p_viewport);
	if (!target.is_valid()) {
		return DEBUG_VIEW_FINAL;
	}
	return DebugViewMode(yutrel::ViewportSettings::get(target).debug_view);
}

YutrelEnvironment::~YutrelEnvironment() {
	if (cloud_weather_map.is_valid()) {
		cloud_weather_map->disconnect_changed(callable_mp(this, &YutrelEnvironment::_cloud_weather_map_changed));
	}
	if (sky_texture.is_valid()) {
		sky_texture->disconnect_changed(callable_mp(this, &YutrelEnvironment::_sky_texture_changed));
	}
	if (sky_material.is_valid()) {
		sky_material->disconnect_changed(callable_mp(this, &YutrelEnvironment::_sky_material_changed));
	}
	if (fog_volumetric_heightmap.is_valid()) {
		fog_volumetric_heightmap->disconnect_changed(callable_mp(this, &YutrelEnvironment::_fog_volumetric_heightmap_changed));
	}
	if (fog_volumetric_material.is_valid()) {
		fog_volumetric_material->disconnect_changed(callable_mp(this, &YutrelEnvironment::_fog_volumetric_material_changed));
	}
	if (grading_lut.is_valid()) {
		grading_lut->disconnect_changed(callable_mp(this, &YutrelEnvironment::_grading_lut_changed));
	}
	if (subject_grading_lut.is_valid()) {
		subject_grading_lut->disconnect_changed(callable_mp(this, &YutrelEnvironment::_subject_grading_lut_changed));
	}
}
