/**************************************************************************/
/*  dof_pass.cpp                                                          */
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

#include "dof_pass.h"

#include "screen_space_compute.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/rendering_server_globals.h"

namespace yutrel {

void DepthOfFieldPass::History::clear() {
	if (size == Size2i()) {
		return;
	}
	for (RID *image : { &coc_full, &near_source, &far_source, &source_alpha, &near_coc, &dilate_temp, &near_bokeh, &far_bokeh, &bokeh_alpha, &output }) {
		if (image->is_valid()) {
			RD::get_singleton()->free_rid(*image);
			*image = RID();
		}
	}
	size = Size2i();
}

bool DepthOfFieldPass::History::allocate(Size2i p_size) {
	if (size == p_size) {
		return true;
	}
	clear();
	size = p_size;
	const Size2i half_size = (size + Size2i(1, 1)) / 2;
	using ScreenSpaceCompute::create_image;
	coc_full = create_image(size, RD::DATA_FORMAT_R16_SFLOAT, "Yutrel DOF CoC");
	near_source = create_image(half_size, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, "Yutrel DOF Near Source");
	far_source = create_image(half_size, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, "Yutrel DOF Far Source");
	source_alpha = create_image(half_size, RD::DATA_FORMAT_R16G16_SFLOAT, "Yutrel DOF Source Alpha");
	near_coc = create_image(half_size, RD::DATA_FORMAT_R16_SFLOAT, "Yutrel DOF Near CoC");
	dilate_temp = create_image(half_size, RD::DATA_FORMAT_R16_SFLOAT, "Yutrel DOF Dilation");
	near_bokeh = create_image(half_size, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, "Yutrel DOF Near Bokeh");
	far_bokeh = create_image(half_size, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, "Yutrel DOF Far Bokeh");
	bokeh_alpha = create_image(half_size, RD::DATA_FORMAT_R16G16_SFLOAT, "Yutrel DOF Bokeh Alpha");
	output = create_image(size, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, "Yutrel DOF Output");
	if (coc_full.is_null() || near_source.is_null() || far_source.is_null() || source_alpha.is_null() || near_coc.is_null() ||
			dilate_temp.is_null() || near_bokeh.is_null() || far_bokeh.is_null() || bokeh_alpha.is_null() || output.is_null()) {
		clear();
		return false;
	}
	return true;
}

RID DepthOfFieldPass::render(History &h, RID p_hdr, Rect2i p_hdr_region, const SceneTextures &p_targets, RID p_frame_buffer, const DepthOfFieldSettings &p_settings) {
	ERR_FAIL_COND_V(!coc.prepare("post/dof_coc.slang", nullptr, 0) || !setup.prepare("post/dof_setup.slang", nullptr, 0) ||
					!dilate.prepare("post/dof_dilate.slang", nullptr, 0) || !gather.prepare("post/dof_gather.slang", nullptr, 0) ||
					!combine.prepare("post/dof_combine.slang", nullptr, 0),
			RID());
	ERR_FAIL_COND_V(!h.allocate(p_hdr_region.size), RID());
	RENDER_TIMESTAMP("Yutrel Depth of Field");
	const ScopedGpuLabel pass_label("Yutrel Depth of Field", Color(0.6, 0.8, 1.0));
	using Uniform = RD::Uniform;
	using ScreenSpaceCompute::dispatch_push;
	const Size2i half_size = (h.size + Size2i(1, 1)) / 2;
	const float max_radius = CLAMP(p_settings.max_blur_radius * (h.size.y / 1080.0f), 1.0f, 96.0f);
	struct CocParams {
		Size2i size, render_size;
		float focus_distance, fstop, sensor_height_mm, max_radius;
	};
	static_assert(sizeof(CocParams) == 32);
	const CocParams coc_params = { h.size, p_targets.region.size, p_settings.focus_distance, p_settings.fstop, p_settings.sensor_height_mm, max_radius };
	const Uniform coc_uniforms[] = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.scene_depth),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 2, h.coc_full),
	};
	dispatch_push("DOF Circle of Confusion", coc.pipeline, coc_uniforms, coc_params, h.size);

	const Uniform hdr(RD::UNIFORM_TYPE_TEXTURE, 0, p_hdr);
	const Uniform coc_texture(RD::UNIFORM_TYPE_TEXTURE, 1, h.coc_full);
	const Uniform setup_uniforms[] = {
		hdr,
		coc_texture,
		Uniform(RD::UNIFORM_TYPE_IMAGE, 2, h.near_source),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 3, h.far_source),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 4, h.near_coc),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 5, h.source_alpha),
	};
	static_assert(sizeof(Rect2i) == 16);
	dispatch_push("DOF Near and Far Setup", setup.pipeline, setup_uniforms, p_hdr_region, half_size);

	struct DilateParams {
		Size2i axis;
		int32_t radius;
		uint32_t pad = 0;
	};
	static_assert(sizeof(DilateParams) == 16);
	const int radius = int(Math::ceil(max_radius * 0.5f));
	const Uniform horizontal[] = {
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, h.near_coc),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 1, h.dilate_temp),
	};
	const Uniform vertical[] = {
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, h.dilate_temp),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 1, h.near_coc),
	};
	dispatch_push("DOF Dilate Horizontal", dilate.pipeline, horizontal, DilateParams{ Size2i(1, 0), radius }, half_size);
	dispatch_push("DOF Dilate Vertical", dilate.pipeline, vertical, DilateParams{ Size2i(0, 1), radius }, half_size);

	struct GatherParams {
		int32_t blade_count;
		float rotation;
	};
	static_assert(sizeof(GatherParams) == 8);
	const GatherParams gather_params = { p_settings.blade_count, Math::deg_to_rad(p_settings.blade_rotation) };
	const Uniform sampler(RD::UNIFORM_TYPE_SAMPLER, 4, RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED));
	const Uniform gather_uniforms[] = {
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, h.near_source),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, h.far_source),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, h.near_coc),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 3, h.near_bokeh),
		sampler,
		Uniform(RD::UNIFORM_TYPE_IMAGE, 5, h.far_bokeh),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, h.source_alpha),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 7, h.bokeh_alpha),
	};
	dispatch_push("DOF Diaphragm Gather", gather.pipeline, gather_uniforms, gather_params, half_size);

	const Uniform combine_uniforms[] = {
		hdr,
		coc_texture,
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, h.near_bokeh),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, h.far_bokeh),
		sampler,
		Uniform(RD::UNIFORM_TYPE_IMAGE, 5, h.output),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, h.bokeh_alpha),
	};
	dispatch_push("DOF Recombine", combine.pipeline, combine_uniforms, p_hdr_region, h.size);
	return h.output;
}

} // namespace yutrel
