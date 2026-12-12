/**************************************************************************/
/*  directional_light_pass.h                                              */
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

#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_light_snapshot.h"

class RenderDataRD;

namespace RendererSceneRenderImplementation {

struct AtmosphereSunLight {
	Vector3 direction = Vector3(0.32f, 0.72f, -0.61f).normalized();
	Color illuminance = Color(float(Math::PI), float(Math::PI), float(Math::PI));
	float angular_radius_rad = Math::deg_to_rad(0.545f * 0.5f);
	bool from_scene_light = false;
};

class DirectionalLightPass {
	DynamicStorageBuffer directional_light_buffer;
	LightingPipeline lighting[2];
	YutrelShaderProgram dfg_shader;
	RID dfg_lut;
	uint64_t dfg_baked_version = 0;

	bool _bake_dfg_lut();

public:
	~DirectionalLightPass();

	bool prepare(bool p_split);
	void initialize_dfg_lut();
	bool prepare_dfg_lut();
	RID get_dfg_lut() const { return dfg_lut; }

	static LocalVector<DirectionalLightItem> collect(const RenderDataRD &p_data);
	static AtmosphereSunLight collect_atmosphere_sun(const RenderDataRD &p_data);
	bool upload_lights(const LocalVector<DirectionalLightItem> &p_lights, uint64_t &r_hash);
	RID get_buffer() const { return directional_light_buffer.get_buffer(); }
	void render(const SceneTextures &p_targets, RID p_frame_buffer, const DirectionalLightParams &p_light, RID p_mask, bool p_clear);
};

} // namespace RendererSceneRenderImplementation
