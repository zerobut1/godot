/**************************************************************************/
/*  yutrel_dlss_vulkan.h                                                  */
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

#include "core/math/vector2.h"
#include "core/math/vector2i.h"
#include "core/string/ustring.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"

namespace YutrelDLSS {

enum class Quality : uint8_t {
	NATIVE_AA,
	QUALITY,
	BALANCED,
	PERFORMANCE,
};

struct Context;

struct EvalParams {
	RID color;
	RID depth;
	RID velocity;
	RID bias_current_color_mask;
	RID diffuse_albedo;
	RID specular_albedo;
	RID normals_roughness;
	RID specular_hit_distance;
	RID sss_guide;
	RID output;
	Point2i render_origin;
	Size2i render_size;
	Size2i display_size;
	Quality quality = Quality::NATIVE_AA;
	Vector2 jitter_px;
	float world_to_view[16] = {};
	float view_to_clip[16] = {};
	bool has_matrices = false;
	bool use_ray_reconstruction = false;
	float pre_exposure = 1.0f;
	float delta_time_ms = 16.6667f;
	bool reset = false;
};

// Called by the Vulkan context/device drivers before instance/device creation and before vkDestroyDevice.
void get_required_instance_extensions(LocalVector<CharString> &r_extensions);
void get_required_device_extensions(void *p_vk_instance, void *p_vk_physical_device, LocalVector<CharString> &r_extensions);
void notify_device_destroying(void *p_vk_device);

// Called by Yutrel's UpscalerPass. Safe to call regardless of hardware or build configuration.
bool is_available();
bool is_ray_reconstruction_available();
Size2i get_optimal_render_size(Size2i p_display_size, Quality p_quality, bool p_ray_reconstruction = false);
void destroy_context(Context *&r_context);
bool evaluate(Context *&r_context, const EvalParams &p_params);

} // namespace YutrelDLSS
