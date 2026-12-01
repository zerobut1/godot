/**************************************************************************/
/*  yutrel_light_snapshot.h                                               */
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

#include "csm_shadow_data.h"

#include "core/templates/local_vector.h"
#include "servers/rendering/rendering_device.h"

namespace RendererSceneRenderImplementation {

struct DirectionalLightParams {
	float direction[4] = {}; // xyz points toward the light, w is its angular radius in radians.
	float radiance[3] = {};
	uint32_t has_shadow = 0;
};
static_assert(sizeof(DirectionalLightParams) == 32);

struct YutrelForwardDirectionalLight {
	float direction[3] = {};
	float shadow_opacity = 0.0f;
	float radiance[3] = {};
	uint32_t shadow_index = UINT32_MAX;
};
static_assert(sizeof(YutrelForwardDirectionalLight) == 32);

struct DirectionalLightItem {
	RID instance;
	DirectionalLightParams params;
	CSMShadowData shadow;
	bool shadow_enabled = false;
	float shadow_opacity = 1.0f;
};

struct alignas(16) YutrelLocalLightData {
	enum Flags {
		IS_SPOT = 1,
		HAS_SHADOW = 2,
	};

	float position[3], inv_range;
	float radiance[3], attenuation;
	float direction[3], spot_cos_outer;
	float spot_attenuation, shadow_opacity, range;
	uint32_t flags;
};
static_assert(sizeof(YutrelLocalLightData) == 64);

// A frame view of the uploaded records. The direct pass can subsequently resolve its own shadow masks.
struct YutrelLightSnapshot {
	LocalVector<DirectionalLightItem> directional_lights;
	Span<YutrelLocalLightData> local_lights;
	RID directional_buffer;
	RID local_buffer;
	uint64_t directional_hash = 0;
	uint64_t local_hash = 0;
	uint64_t combined_hash = 0;
	bool has_shadowed_local_lights = false;

	uint32_t get_directional_count() const { return directional_lights.size(); }
	uint32_t get_local_count() const { return uint32_t(local_lights.size()); }
	Span<DirectionalLightItem> get_directional_lights() const { return directional_lights; }
	Span<YutrelLocalLightData> get_local_lights() const { return local_lights; }
	RD::Uniform directional_uniform(uint32_t p_binding) const { return RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, p_binding, directional_buffer); }
	RD::Uniform local_uniform(uint32_t p_binding = 16) const { return RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, p_binding, local_buffer); }
};

} // namespace RendererSceneRenderImplementation
