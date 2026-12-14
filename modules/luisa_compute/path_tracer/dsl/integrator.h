/**************************************************************************/
/*  integrator.h                                                          */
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

#include <luisa/runtime/bindless_array.h>
#include <luisa/runtime/device.h>
#include <luisa/runtime/rtx/accel.h>
#include <luisa/runtime/shader.h>

#include "../types.h"

namespace luisa_pt {

using PTShader = luisa::compute::Shader2D<
		luisa::compute::Accel, // 0: tlas
		luisa::compute::Buffer<LcRTVertex>, // 1: vertices
		luisa::compute::Buffer<LcRTVertex>, // 2: dynamic_vertices
		luisa::compute::Buffer<uint32_t>, // 3: indices
		luisa::compute::Buffer<LcRTInstance>, // 4: instances
		luisa::compute::Buffer<LcRTSurface>, // 5: surfaces
		luisa::compute::Buffer<LcMaterialData>, // 6: materials
		luisa::compute::Buffer<LcRTMaterialTextures>, // 7: material_textures
		luisa::compute::BindlessArray, // 8: textures
		luisa::compute::Buffer<LcDirectionalLight>, // 9: dir_lights
		luisa::compute::Buffer<LcLocalLight>, // 10: local_lights
		luisa::compute::Image<float>, // 11: sky_equirect
		luisa::compute::Image<uint32_t>, // 12: curr_surface (R32G32_UINT)
		luisa::compute::Image<float>, // 13: gbuffer_a (RGBA8_SRGB)
		luisa::compute::Image<float>, // 14: gbuffer_b (RGBA16_UNORM)
		luisa::compute::Image<float>, // 15: gbuffer_c (RGBA8_UNORM)
		luisa::compute::Image<float>, // 16: scene_color (RGBA16F, read-write)
		luisa::compute::Image<float>, // 17: subsurface_diffuse (RGBA16F, write)
		luisa::compute::Image<float>, // 18: specular_hit_dist (R16F, write)
		luisa::compute::Image<float>, // 19: accum_img (RGBA32F, read-write)
		luisa::compute::Image<float>, // 20: area_light_atlas
		luisa::compute::Image<float>, // 21: gbuffer_d (RGBA8_UNORM)
		luisa::compute::Image<float>, // 22: dfg_lut (RG16F)
		luisa::compute::Buffer<LcSubsurfaceProfile>, // 23: sss_profiles
		luisa::compute::Buffer<float>, // 24: sky_cdf
		luisa::compute::Image<float>, // 25: blue_noise (RGBA8_UNORM)
		LcPTParams>; // 26: params

PTShader compile_pt_shader(luisa::compute::Device &p_device, bool p_progressive, bool p_single_sample = false);

} // namespace luisa_pt
