/**************************************************************************/
/*  yutrel_offscreen_capture.h                                            */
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

#include "yutrel_geometry_batch.h"

#include "core/math/projection.h"

namespace RendererSceneRenderImplementation {

struct YutrelSceneInstanceSnapshot;

struct YutrelCaptureView {
	float view_projection[4][4] = {}; // Rows, as consumed by mul_4x4.
	float viewport_rect[4] = {}; // x, y, width, height in atlas pixels.
	uint32_t user_data = 0;
	uint32_t padding[3] = {};
};

static_assert(sizeof(YutrelCaptureView) == 96);
static_assert(offsetof(YutrelCaptureView, view_projection) == 0);
static_assert(offsetof(YutrelCaptureView, viewport_rect) == 64);
static_assert(offsetof(YutrelCaptureView, user_data) == 80);
static_assert(offsetof(YutrelCaptureView, padding) == 84);

class YutrelOffscreenCaptureBatch : private YutrelGeometryBatch {
public:
	struct Config {
		const char *shader_path = nullptr; // Defaults to offscreen_surface_capture.slang.
		uint32_t color_attachment_count = 3;
		bool enable_depth_test = true;
		bool enable_depth_write = true;
		RD::CompareOperator depth_compare = RD::COMPARE_OP_GREATER_OR_EQUAL;
		bool specialize_alpha_scissor = true;
		RD::PipelineColorBlendState blend_state; // Empty attachments select disabled blending.
	};

	bool prepare(const Config &p_config);
	void clear();
	using YutrelGeometryBatch::has_draws;
	uint32_t get_view_count() const { return views.size(); }
	uint32_t get_draw_count() const { return draws.size(); }

	static Projection build_ortho_view_projection(const Transform3D &p_camera_transform, Vector2 p_half_extents, float p_z_near, float p_z_far, bool p_reverse_z = true);
	// View IDs remain valid until clear(). Invalid atlas rectangles return UINT32_MAX.
	uint32_t add_view(const Projection &p_view_projection, const Rect2i &p_viewport, bool p_camera_mirrored = false, uint32_t p_user_data = 0);
	// Returns true if at least one surface was queued. Mesh surfaces and material resources must live through render().
	bool add_instance(uint32_t p_view_id, const RenderGeometryInstanceBase &p_instance, YutrelMaterialBridge &p_bridge, bool p_include_transparent = false);
	bool add_instance(uint32_t p_view_id, const YutrelSceneInstanceSnapshot &p_snapshot, YutrelMaterialBridge &p_bridge, bool p_include_transparent = false);

	bool render(RID p_framebuffer, BitField<RD::DrawFlags> p_clear_flags, const Vector<Color> &p_clear_colors, float p_clear_depth = 0.0f, Span<char> p_label = "Yutrel Offscreen Capture", const Color &p_label_color = Color(0.45f, 0.75f, 0.55f));

	YutrelOffscreenCaptureBatch() : YutrelGeometryBatch(OFFSCREEN) {}

private:
	struct ViewRegion {
		Rect2i viewport;
		bool camera_mirrored = false;
	};

	struct ByViewPipelineMaterial {
		bool operator()(const DrawItem &a, const DrawItem &b) const {
			if (a.view_id != b.view_id) {
				return a.view_id < b.view_id;
			}
			if (a.pipeline != b.pipeline) {
				return a.pipeline.get_id() < b.pipeline.get_id();
			}
			if (a.material.id != b.material.id) {
				return a.material.id < b.material.id;
			}
			return a.instance_id < b.instance_id;
		}
	};

	Config pipeline_config;
	LocalVector<YutrelCaptureView> views;
	LocalVector<ViewRegion> view_regions;
	YutrelStorageBuffer view_buffer;

	bool _resolve_capture_draws(RID p_framebuffer);
};

} // namespace RendererSceneRenderImplementation
