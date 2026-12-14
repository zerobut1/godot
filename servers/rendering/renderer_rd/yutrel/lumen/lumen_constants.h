/**************************************************************************/
/*  lumen_constants.h                                                     */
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

#include <cstdint>

namespace yutrel::LumenConstants {

// UE 5.8.4 Epic settings. Keep in sync with lumen_common.slang.
// World units
constexpr float UE_TO_METERS = 0.01f;
constexpr float METERS_TO_UE = 100.0f;

// World-space radiance cache
constexpr uint32_t RC_NUM_CLIPMAPS = 4;
constexpr uint32_t RC_CLIPMAP_GRID_RES = 48;
constexpr float RC_CLIPMAP0_HALF_EXTENT_M = 25.0f;
constexpr uint32_t RC_PROBE_RESOLUTION = 32;
constexpr uint32_t RC_FINAL_PROBE_BORDER = 1;
constexpr uint32_t RC_FINAL_PROBE_RESOLUTION = 34;
constexpr uint32_t RC_ATLAS_PROBES_X = 128;
constexpr uint32_t RC_ATLAS_PROBES_Y = 128;
constexpr uint32_t RC_TRACE_BUDGET_EPIC = 150;
constexpr uint32_t RC_UNUSED_PROBE_FRAMES = 8;

// Translucency GI volume
constexpr uint32_t TV_GRID_PIXEL_SIZE = 32;
constexpr uint32_t TV_GRID_PIXEL_SIZE_SHIFT = 5;
constexpr float TV_GRID_LOG_Z_SCALE_M = 1.0f;
constexpr float TV_GRID_LOG_Z_OFFSET = 1.0f;
constexpr float TV_GRID_Z_SCALE = 4.0f;
constexpr float TV_END_DISTANCE_M = 80.0f;
constexpr uint32_t TV_OCT_RESOLUTION = 3;
constexpr uint32_t TV_SPATIAL_FILTER_SAMPLE_COUNT = 3;
constexpr float TV_SPATIAL_FILTER_STD_DEV = 5.0f;
constexpr float TV_TEMPORAL_HISTORY_WEIGHT = 0.9f;
constexpr uint32_t TV_TEMPORAL_MAX_RAY_DIRECTIONS = 8;
constexpr float TV_DEPTH_BUFFER_OFFSET = 0.5f;
constexpr float TV_DEPTH_BUFFER_OFFSET_THRESHOLD = 1.0f;
constexpr float TV_MAX_RAY_INTENSITY = 20.0f;
constexpr uint32_t TV_RC_CLIPMAP_BIAS = 3;

// Screen probe gather
constexpr uint32_t SPG_DOWNSAMPLE_FACTOR = 16;
constexpr uint32_t SPG_OCT_RESOLUTION = 8;
constexpr float SPG_ADAPTIVE_ALLOCATION_FRACTION = 0.5f;
constexpr uint32_t SPG_SPATIAL_FILTER_PASSES = 3;
constexpr uint32_t SPG_TEMPORAL_MAX_FRAMES = 10;
constexpr uint32_t SPG_SCREEN_TRACE_ITERATIONS = 50;
constexpr float SPG_SCREEN_TRACE_DEPTH_THICKNESS = 0.02f;
constexpr uint32_t SPG_SCREEN_TRACE_CERTAINTY_STEPS = 4;
constexpr float SPG_HISTORY_DEPTH_THICKNESS = 0.005f;
constexpr float SPG_ROUGH_DIFFUSE_LERP_THRESHOLD = 0.8f;
constexpr float SPG_PROBE_MAX_HIT_DISTANCE_M = 655.04f;
constexpr float SPG_MAX_RAY_INTENSITY = 10.0f;
constexpr float SPG_SPATIAL_FILTER_MAX_ANGLE_DEG = 10.0f;
constexpr float SPG_SPATIAL_FILTER_POSITION_WEIGHT_SCALE = 1000.0f;
constexpr float SPG_FULL_RES_JITTER_WIDTH = 1.0f;
constexpr float SPG_FULL_RES_JITTER_FADE_DIST_M = 5.0f;
constexpr float SPG_MAX_AO_MULTIBOUNCE_ALBEDO = 0.5f;
constexpr float SPG_TEMPORAL_DISTANCE_THRESHOLD = 0.01f;
constexpr float SPG_TEMPORAL_NORMAL_THRESHOLD_DEG = 45.0f;
constexpr float SPG_TEMPORAL_NORMAL_COS_THRESHOLD = 0.70710678f;
constexpr float SPG_TEMPORAL_FRACTION_MOVING = 0.1f;
constexpr float SPG_TEMPORAL_MAX_FAST_UPDATE = 0.9f;
constexpr float SPG_ROUGH_SPECULAR_MIN_ROUGHNESS = 0.2f;

// Short-range ambient occlusion
constexpr uint32_t SRAO_DOWNSAMPLE_FACTOR = 2;
constexpr uint32_t SRAO_NUM_SLICES = 2;
constexpr uint32_t SRAO_STEPS_PER_SLICE = 3;
constexpr float SRAO_NEIGHBORHOOD_CLAMP_SCALE = 1.0f;
constexpr float SRAO_FOREGROUND_REJECT_DIST_FRACTION = 0.3f;
constexpr float SRAO_FOREGROUND_REJECT_POWER = 1.0f;
constexpr float SRAO_MIN_VISIBILITY = 0.03f;

// Reflections
constexpr uint32_t REFLECTION_TILE_SIZE = 8;
constexpr uint32_t REFLECTION_RESOLVE_SAMPLES = 5;
constexpr uint32_t REFLECTION_TEMPORAL_MAX_FRAMES = 12;
constexpr uint32_t REFLECTION_SPATIAL_SAMPLES = 4;
constexpr float REFLECTION_RC_MIN_ROUGHNESS = 0.2f;
constexpr float REFLECTION_RC_MAX_ROUGHNESS = 0.35f;
constexpr float REFLECTION_RC_MIN_DIST_M = 10.0f;
constexpr float REFLECTION_RC_MAX_DIST_M = 50.0f;
constexpr float REFLECTION_GGX_SAMPLING_BIAS = 0.1f;
constexpr float REFLECTION_MAX_RAY_INTENSITY = 40.0f;
constexpr float REFLECTION_SKYLIGHT_LEAKING_AVERAGE_ALBEDO = 0.25f;
constexpr float REFLECTION_RESOLVE_KERNEL_RADIUS = 8.0f;
constexpr float REFLECTION_DENOISER_TONEMAP_RANGE = 10.0f;
constexpr float REFLECTION_TEMPORAL_CLAMP_SCALE = 1.0f;
constexpr float REFLECTION_HISTORY_DISTANCE_THRESHOLD = 0.03f;
constexpr float REFLECTION_SPATIAL_KERNEL_RADIUS = 8.0f;
constexpr float REFLECTION_SPATIAL_DEPTH_WEIGHT_SCALE = 10000.0f;
constexpr float REFLECTION_SPATIAL_MAX_DISOCCLUSION_FRAMES = 2.0f;
constexpr float REFLECTION_RC_ROUGHNESS_FADE_LENGTH = 0.05f;

} // namespace yutrel::LumenConstants
