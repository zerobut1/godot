/**************************************************************************/
/*  lens_flare_pass.cpp                                                   */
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

#include "lens_flare_pass.h"

#include "screen_space_compute.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/rendering_server_globals.h"

namespace yutrel {

void LensFlarePass::History::clear() {
	if (prefilter.is_valid()) {
		RD::get_singleton()->free_rid(prefilter);
		prefilter = RID();
	}
	if (flare.is_valid()) {
		RD::get_singleton()->free_rid(flare);
		flare = RID();
	}
	size = Size2i();
}

bool LensFlarePass::History::allocate(Size2i p_size) {
	if (size == p_size) {
		return true;
	}
	clear();
	prefilter = ScreenSpaceCompute::create_image(p_size, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, "Yutrel Flare Prefilter");
	flare = ScreenSpaceCompute::create_image(p_size, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, "Yutrel Flare Output");
	if (prefilter.is_null() || flare.is_null()) {
		clear();
		return false;
	}
	size = p_size;
	return true;
}

RID LensFlarePass::render(History &h, RID p_hdr, Rect2i p_hdr_region, RID p_exposure, const EnvironmentSettings &p_environment) {
	ERR_FAIL_COND_V(!prefilter.prepare("post/lens_flare_prefilter.slang", nullptr, 0) ||
					!generate.prepare("post/lens_flare_generate.slang", nullptr, 0) ||
					!blur.prepare("post/lens_flare_blur.slang", nullptr, 0),
			RID());
	const Size2i size = ((p_hdr_region.size + Size2i(3, 3)) / 4).max(Size2i(1, 1));
	ERR_FAIL_COND_V(!h.allocate(size), RID());
	RENDER_TIMESTAMP("Yutrel Lens Flare");
	const ScopedGpuLabel pass_label("Yutrel Lens Flare", Color(1.0, 0.75, 0.4));
	using Uniform = RD::Uniform;
	using ScreenSpaceCompute::dispatch_push;
	const LensEffectsSettings &lens = p_environment.lens_effects;
	struct PrefilterParams {
		Rect2i region;
		float exposure, threshold;
		uint32_t use_auto_exposure, pad;
	};
	static_assert(sizeof(PrefilterParams) == 32);
	const PrefilterParams params = { p_hdr_region, p_environment.exposure, lens.flare_threshold, p_exposure.is_valid(), 0 };
	const RID exposure = p_exposure.is_valid() ? p_exposure : RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	const Uniform prefilter_uniforms[] = {
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, p_hdr),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 1, h.prefilter),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, exposure),
	};
	dispatch_push("Lens Flare Prefilter", prefilter.pipeline, prefilter_uniforms, params, size);

	// Softly pre-blur the quarter-res highlight source before projecting ghosts
	// and halo so sharp architectural edges melt into smooth optical bokeh orbs.
	static_assert(sizeof(Size2i) == 8);
	const Uniform pre_blur_h[] = {
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, h.prefilter),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 1, h.flare),
	};
	const Uniform pre_blur_v[] = {
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, h.flare),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 1, h.prefilter),
	};
	// Resolution-scaled pre-blur keeps bokeh orb angular size consistent from 320p to 4K.
	const int s1 = MAX(1, size.y / 270);
	const int s2 = MAX(1, size.y / 135);
	dispatch_push("Lens Flare Source Blur H", blur.pipeline, pre_blur_h, Size2i(s1, 0), size);
	dispatch_push("Lens Flare Source Blur V", blur.pipeline, pre_blur_v, Size2i(0, s1), size);
	dispatch_push("Lens Flare Source Blur Wide H", blur.pipeline, pre_blur_h, Size2i(s2, 0), size);
	dispatch_push("Lens Flare Source Blur Wide V", blur.pipeline, pre_blur_v, Size2i(0, s2), size);

	struct GenerateParams {
		float aspect, dispersal, halo_intensity, halo_radius, chromatic_shift;
		int32_t ghost_count;
	};
	static_assert(sizeof(GenerateParams) == 24);
	const GenerateParams optics = { float(p_hdr_region.size.x) / p_hdr_region.size.y, lens.flare_ghost_dispersal,
		lens.flare_halo_intensity, lens.flare_halo_radius, lens.flare_chromatic_shift, lens.flare_ghost_count };
	const Uniform generate_uniforms[] = {
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, h.prefilter),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 1, h.flare),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 2, RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED)),
	};
	dispatch_push("Lens Flare Ghosts and Halo", generate.pipeline, generate_uniforms, optics, size);

	// The prefilter is dead after generation. Reuse both quarter-size
	// images for the separable blur, ending in the same flare texture.
	const Uniform horizontal[] = {
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, h.flare),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 1, h.prefilter),
	};
	const Uniform vertical[] = {
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, h.prefilter),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 1, h.flare),
	};
	dispatch_push("Lens Flare Blur Horizontal", blur.pipeline, horizontal, Size2i(1, 0), size);
	dispatch_push("Lens Flare Blur Vertical", blur.pipeline, vertical, Size2i(0, 1), size);
	return h.flare;
}

} // namespace yutrel
