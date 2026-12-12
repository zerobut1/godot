/**************************************************************************/
/*  lumen_radiosity.h                                                     */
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

#include "lumen_scene_lighting.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"

namespace RendererSceneRenderImplementation {

class LumenRadiosity {
	enum Pass { BUILD_TILES, INDIRECT_ARGS, HWRT, SPATIAL_FILTER, CONVERT_SH, INTEGRATE, PASS_COUNT };
	ComputePipeline shaders[PASS_COUNT];
	LumenLightingBuffer card_count, card_tiles, card_args;
	LumenLightingBuffer probe_count, probe_tiles, probe_args;
	RID trace_radiance_atlas, filtered_trace_radiance_atlas;
	RID probe_sh_red_atlas, probe_sh_green_atlas, probe_sh_blue_atlas;
	uint64_t cache_generation = 0;
	bool history_valid = false;

	void free_atlases();
	bool prepare_dispatch(uint32_t p_max_tiles);

public:
	bool prepare(const LumenSurfaceCache &p_cache, uint32_t p_atlas_size);
	bool disable(const LumenSurfaceCache &p_cache);
	bool is_history_valid() const { return history_valid; }
	bool render(const IndirectLightingInputs &p_inputs, const LumenScene &p_scene, const LumenSurfaceCache &p_cache, LumenSceneLighting &p_lighting);
	~LumenRadiosity();
};

} // namespace RendererSceneRenderImplementation
