/**************************************************************************/
/*  local_light_pass.h                                                    */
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

#include "servers/rendering/renderer_rd/yutrel/light_snapshot.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"

class RenderDataRD;

namespace yutrel {

class RayTracingScene;

class LocalLightPass {
	DynamicStorageBuffer local_light_buffer;
	LocalVector<LocalLightData> collected_lights;
	ComputePipeline cluster_build, complex_classify;
	LightingPipeline standard_lighting[2], complex_lighting[2], rt_standard_lighting[2], rt_complex_lighting[2];
	RID grid, indices, params_buffer, complex_tile_list, complex_indirect_args;
	RID ltc_matrix, ltc_amplitude, ltc_sheen;
	uint32_t punctual_count = 0;
	uint32_t complex_tile_capacity = 0;
	uint64_t light_hash = 0;
	bool shadowed = false;

	void append_light(RID p_instance, uint32_t p_layers);

public:
	static constexpr uint32_t RT_SAMPLED_IMAGES = 11; // Four G-buffers, depth, DFG, STBN, three LTC LUTs and the atlas.

	~LocalLightPass();
	bool collect(const RenderDataRD &p_data);
	bool build_clusters(const RenderDataRD &p_data, const Rect2i &p_region, const Projection &p_projection);
	void render(const SceneTextures &p_targets, RID p_frame_buffer, RID p_dfg_lut, RID p_stbn, RayTracingScene *p_scene, bool p_clear, uint32_t p_visible_shading_models);
	LocalVector<RD::Uniform> get_clustered_uniforms() const;
	RID get_clustered_set(RID p_shader, uint32_t p_set_index) const;
	RD::Uniform light_uniform() const { return RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 16, local_light_buffer.get_buffer()); }
	const LocalVector<LocalLightData> &get_lights() const { return collected_lights; }
	RID get_buffer() const { return local_light_buffer.get_buffer(); }
	uint64_t get_hash() const { return light_hash; }
	RID get_area_light_atlas() const;
	bool has_rect_lights() const { return collected_lights.size() > punctual_count; }
	bool has_shadows() const { return shadowed; }
};

} // namespace yutrel
