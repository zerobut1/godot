/**************************************************************************/
/*  auto_exposure_pass.h                                                  */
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

#include "core/object/ref_counted.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_environment_settings.h"

namespace RendererSceneRenderImplementation {

class AutoExposurePass {
	ComputePipeline histogram, adapt;
	YutrelShaderProgram debug_shader;
	PipelineCacheRD debug_pipeline;

public:
	struct ReadbackState : public RefCounted {
		GDSOFTCLASS(ReadbackState, RefCounted);

	public:
		Mutex mutex;
		float last_exposure = 0.0f;
		bool has_value = false;
		uint32_t pending = 0;

		static void complete(const PackedByteArray &p_data, Ref<ReadbackState> p_state);
	};

	struct History {
	private:
		friend class AutoExposurePass;
		RID histogram_buffer, exposure_texture;
		Ref<ReadbackState> readback_state;
		bool initialized = false;

	public:
		bool is_ready() const { return initialized; }
		RID get_exposure_texture() const { return is_ready() ? exposure_texture : RID(); }
		float get_last_exposure(float p_fallback) const {
			if (readback_state.is_null()) {
				return p_fallback;
			}
			MutexLock lock(readback_state->mutex);
			return readback_state->has_value ? readback_state->last_exposure : p_fallback;
		}
		void clear();
		~History() { clear(); }
	};

	bool render(History &r_history, RID p_color, Rect2i p_region, const YutrelEnvironmentSettings &p_environment, float p_time_step);
	void draw_debug_overlay(const History &p_history, const SceneTextures &p_targets, const YutrelEnvironmentSettings &p_environment);
};

} // namespace RendererSceneRenderImplementation
