/**************************************************************************/
/*  light_function_pass.h                                                 */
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

#include "servers/rendering/renderer_rd/yutrel/custom_shader_program.h"
#include "servers/rendering/renderer_rd/yutrel/light_snapshot.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"

namespace yutrel {

class LightFunctionPass {
	struct CachedMaterialBuffer {
		DynamicStorageBuffer buffer;
		uint64_t revision = 0;
		uint64_t shader_version = 0;
		uint64_t tex_gen = 0;
		uint64_t arr_gen = 0;
		uint64_t t3d_gen = 0;
	};

	CustomPipelineCache programs;
	HashMap<RID, CachedMaterialBuffer *> material_buffers;

	bool _prepare_material(RID p_material_rid, CustomPass p_pass, MaterialSystem &p_bridge, CustomShaderProgram *&r_program, RID &r_param_buffer);

public:
	// Prepared before tracing so a failed material leaves the light unmodulated.
	struct WorldCacheMaterial {
		CustomShaderProgram *program = nullptr;
		RID param_buffer;
		uint32_t light_index = 0;
	};

	struct WorldCacheInputs {
		RID frame_buffer;
		RID cache_uniforms;
		RID queue;
		RID samples;
		RID sums;
		uint32_t groups = 0;
	};

	struct ReflectionInputs {
		RID frame_buffer;
		RID counts;
		RID samples;
		RID indirect_args;
		uint32_t indirect_offset = 0;
		uint32_t max_samples = 0;
		uint32_t max_groups_x = 0;
	};

	struct VolumetricInputs {
		RID frame_buffer;
		RID fog_uniforms;
		RID blue_noise;
		RID furthest_hzb;
		RID output_3d;
		uint32_t grid_w = 0;
		uint32_t grid_h = 0;
		uint32_t grid_d = 0;
		float light_dir[4] = {};
	};

	void begin_frame();
	bool is_valid_light_function(RID p_material_rid, MaterialSystem &p_bridge) const;
	bool render_screen(const SceneTextures &p_targets, RID p_frame_buffer, const DirectionalLightItem &p_light,
			bool p_has_existing_shadow, MaterialSystem &p_bridge);
	bool prepare_world_cache(const DirectionalLightItem &p_light, MaterialSystem &p_bridge, WorldCacheMaterial &r_material);
	bool render_world_cache(const WorldCacheInputs &p_inputs, const WorldCacheMaterial &p_material,
			const DirectionalLightItem &p_light, MaterialSystem &p_bridge);
	bool prepare_reflection(const DirectionalLightItem &p_light, MaterialSystem &p_bridge, WorldCacheMaterial &r_material);
	bool render_reflection(const ReflectionInputs &p_inputs, const WorldCacheMaterial &p_material,
			const DirectionalLightItem &p_light, MaterialSystem &p_bridge);
	bool render_volumetric(const VolumetricInputs &p_volumetric, RID p_material_rid, MaterialSystem &p_bridge);

	~LightFunctionPass();
};

} // namespace yutrel
