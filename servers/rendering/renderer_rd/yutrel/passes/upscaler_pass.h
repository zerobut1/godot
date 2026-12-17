/**************************************************************************/
/*  upscaler_pass.h                                                       */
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

#include "core/math/projection.h"
#include "core/math/transform_3d.h"
#include "core/math/vector2.h"
#include "core/math/vector2i.h"
#include "servers/rendering/renderer_rd/yutrel/environment_settings.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"

namespace RendererRD {
class FSR2Effect;
class FSR2Context;
} // namespace RendererRD

namespace YutrelDLSS {
struct Context;
} // namespace YutrelDLSS

namespace yutrel {

// All backends receive linear HDR, reverse-Z depth and backwards unjittered UV motion.
class UpscalerPass {
	RendererRD::FSR2Effect *fsr2 = nullptr;
	ComputePipeline rr_guides_shader;
	ComputePipeline alpha_upscale_shader;

public:
	struct History {
	private:
		friend class UpscalerPass;
		RendererRD::FSR2Context *fsr2_context = nullptr;
		YutrelDLSS::Context *dlss_context = nullptr;
		Size2i render_size, display_size;
		Size2i rr_guide_size;
		RID rr_diffuse_albedo;
		RID rr_specular_albedo;
		RID rr_normals_roughness;
		RID rr_specular_hit_distance;
		RID alpha_history[2];
		Size2i alpha_history_size;
		uint32_t alpha_ping = 0;
		bool alpha_history_valid = false;
		RID exposure_texture;
		float exposure = 0;

		void clear_rr_guides();
		bool ensure_rr_guides(Size2i p_size);
		void clear_alpha_history();
		bool ensure_alpha_history(Size2i p_size);

	public:
		void clear();
		~History() { clear(); }
	};

	struct Camera {
		Projection projection, prev_projection;
		Transform3D transform, prev_transform;
		Vector2 jitter_px;
		float z_near, z_far;
		double time_step;
		bool reset;
		float pre_exposure = 1.0f;
		bool flip_y = true;
	};

	struct RayReconstructionInputs {
		bool enabled = false;
		RID frame_buffer;
		RID dfg_lut;
		RID specular_hit_texture;
		bool specular_hit_in_alpha = false;
	};

	~UpscalerPass();
	static bool is_dlss_available();
	static bool is_dlss_ray_reconstruction_available();
	static float get_render_scale(UpscalerQuality p_quality);
	static Size2i get_render_size(Size2i p_display_size, UpscalerMode p_mode, UpscalerQuality p_quality, bool p_ray_reconstruction = false);
	static bool is_size_supported(Size2i p_render_size, Size2i p_display_size, UpscalerMode p_mode);
	static uint32_t get_phase_count(Size2i p_render_size, Size2i p_display_size);
	static Vector2 get_jitter(uint32_t p_index, uint32_t p_phases);
	bool render(History &r_history, const SceneTextures &p_targets, const Camera &p_camera,
			const EnvironmentSettings &p_environment, bool p_has_transparency, RID p_exposure_override = RID(),
			const RayReconstructionInputs &p_rr_inputs = {}, bool p_upscale_alpha = false);
};

} // namespace yutrel
