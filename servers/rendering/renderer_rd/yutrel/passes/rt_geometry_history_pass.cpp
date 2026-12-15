/**************************************************************************/
/*  rt_geometry_history_pass.cpp                                          */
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

#include "rt_geometry_history_pass.h"

#include "screen_space_compute.h"

#include "servers/rendering/rendering_server_globals.h"

namespace yutrel {

using namespace ScreenSpaceCompute;

void RTGeometryHistoryPass::Tier::clear() {
	for (RID *rid : { &surface[0], &surface[1], &velocity }) {
		if (rid->is_valid()) {
			RD::get_singleton()->free_rid(*rid);
			*rid = RID();
		}
	}
	prev_frame_buffer.uninit();
	active_prev_frame_buffer = RID();
	full_size = Size2i();
	work_size = Size2i();
	slot = 0;
	has_history = false;
	prepared = false;
}

bool RTGeometryHistoryPass::Tier::ensure_size(Size2i p_full_size, bool p_half_res, bool p_write_velocity) {
	const Size2i size = p_half_res ? (p_full_size + Size2i(1, 1)) / 2 : p_full_size;
	if (full_size == p_full_size && work_size == size && surface[0].is_valid()) {
		return true;
	}
	clear();
	work_size = size;
	for (RID &image : surface) {
		image = create_image(work_size, RD::DATA_FORMAT_R32G32_UINT, "Yutrel RT Geometry Surface");
	}
	if (p_write_velocity) {
		velocity = create_image(work_size, RD::DATA_FORMAT_R16G16_SFLOAT, "Yutrel Half-Res Velocity");
	}
	prev_frame_buffer.set_uniform_size(0, sizeof(FrameData));
	if (surface[0].is_null() || surface[1].is_null() || (p_write_velocity && velocity.is_null())) {
		clear();
		return false;
	}
	full_size = p_full_size;
	return true;
}

void RTGeometryHistoryPass::Tier::finish_frame(const FrameData &p_frame) {
	has_history = prepared;
	if (prepared) {
		prev_frame = p_frame;
		slot = 1 - slot;
		prepared = false;
	}
}

void RTGeometryHistoryPass::History::finish_frame(const FrameData &p_frame) {
	for (Tier *tier : { &half, &full, &shadow }) {
		if (!tier->prepared && tier->surface[0].is_valid()) {
			tier->clear();
		} else {
			tier->finish_frame(p_frame);
		}
	}
}

void RTGeometryHistoryPass::History::invalidate() {
	for (Tier *tier : { &half, &full, &shadow }) {
		tier->has_history = false;
		tier->prepared = false;
	}
}

void RTGeometryHistoryPass::History::clear() {
	half.clear();
	full.clear();
	shadow.clear();
}

RTGeometryHistoryPass::~RTGeometryHistoryPass() {
	if (dummy_velocity.is_valid()) {
		RD::get_singleton()->free_rid(dummy_velocity);
	}
}

RTGeometryHistoryPass::View RTGeometryHistoryPass::prepare(History &r_history, bool p_half_res, const SceneTextures &p_targets, RID p_frame_buffer, const FrameData &p_frame, bool p_shadow) {
	Tier &tier = p_shadow ? r_history.shadow : (p_half_res ? r_history.half : r_history.full);
	// Shadow reprojection needs the original device-Z velocity too.
	const bool write_velocity = p_half_res && !p_shadow;
	const Size2i full_size = p_targets.region.size;
	const uint32_t pixel_scale = p_half_res ? 2 : 1;
	if (!tier.prepared || tier.full_size != full_size) {
		ERR_FAIL_COND_V(!shader.prepare("common/rt_geometry_prepare.slang", nullptr, 0), View());
		const Color color(0.45, 0.6, 0.7);
		const char *name = p_shadow ? (p_half_res ? "Yutrel Half-Res Shadow Geometry" : "Yutrel Full-Res Shadow Geometry")
									: (p_half_res ? "Yutrel Half-Res Depth/Normal" : "Yutrel Full-Res Depth/Normal");
		const ScopedGpuLabel label(Span<char>(name, strlen(name)), color);
		RENDER_TIMESTAMP(name);
		ERR_FAIL_COND_V(!tier.ensure_size(full_size, p_half_res, write_velocity), View());
		if (!write_velocity && dummy_velocity.is_null()) {
			dummy_velocity = create_image(Size2i(1, 1), RD::DATA_FORMAT_R16G16_SFLOAT, "Yutrel RT Geometry Unused Velocity");
			ERR_FAIL_COND_V(dummy_velocity.is_null(), View());
		}

		using Uniform = RD::Uniform;
		const Uniform uniforms[] = {
			Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.gbuffer_b),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_targets.scene_depth),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_targets.velocity),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 4, tier.surface[tier.slot]),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 5, write_velocity ? tier.velocity : dummy_velocity),
		};
		const uint64_t version = shader.shader.get_version();
		const bool prev_history_valid = tier.has_history && tier.shader_version == version;
		tier.prev_frame_buffer.prepare_for_upload();
		tier.prev_frame_buffer.upload(0, prev_history_valid ? &tier.prev_frame : &p_frame, sizeof(p_frame));
		tier.active_prev_frame_buffer = tier.prev_frame_buffer._get(0);
		ERR_FAIL_COND_V(tier.active_prev_frame_buffer.is_null(), View());
		struct PrepareParams {
			Size2i full_size;
			uint32_t pixel_scale, write_velocity, geometric;
		};
		static_assert(sizeof(PrepareParams) == 20);
		dispatch_push("RT Geometry Prepare", shader.pipeline, uniforms, PrepareParams{ full_size, pixel_scale, write_velocity, p_shadow }, tier.work_size, RID(), color);
		tier.has_history = prev_history_valid;
		tier.shader_version = version;
		tier.prepared = true;
	}
	return { tier.surface[tier.slot], tier.surface[1 - tier.slot], write_velocity ? tier.velocity : p_targets.velocity, tier.active_prev_frame_buffer,
		tier.has_history ? &tier.prev_frame : &p_frame, tier.work_size, pixel_scale, tier.shader_version, tier.has_history };
}

} // namespace yutrel
