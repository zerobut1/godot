/**************************************************************************/
/*  local_light_pass.cpp                                                  */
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

#include "local_light_pass.h"

#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_material_bridge.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_rt_scene.h"
#include "servers/rendering/renderer_scene_cull.h"

namespace RendererSceneRenderImplementation {

namespace {

constexpr uint32_t GRID_X = 32, GRID_Y = 18, GRID_Z = 24;
constexpr uint32_t MAX_LIGHTS_PER_CLUSTER = 128;

struct alignas(16) ClusterParams {
	float view_matrix[4][4], inv_projection[4][4];
	uint32_t grid_size[3] = { GRID_X, GRID_Y, GRID_Z };
	uint32_t light_count;
	float z_near, z_far, slice_scale;
	uint32_t is_ortho;
	float viewport_origin[2], inv_viewport_size[2];
};
static_assert(sizeof(ClusterParams) == 176);

void append_light(RID p_instance, uint32_t p_layers, LocalVector<YutrelLocalLightData> &r_items, bool &r_shadowed) {
	auto *lights = RendererRD::LightStorage::get_singleton();
	const RID light = lights->light_instance_get_base_light(p_instance);
	const RSE::LightType type = lights->light_get_type(light);
	if ((type != RSE::LIGHT_OMNI && type != RSE::LIGHT_SPOT) || !(lights->light_get_cull_mask(light) & p_layers)) {
		return;
	}
	const float range = lights->light_get_param(light, RSE::LIGHT_PARAM_RANGE);
	float energy = lights->light_get_param(light, RSE::LIGHT_PARAM_ENERGY) * (lights->light_is_negative(light) ? -1.0f : 1.0f);
	if (RendererSceneRenderRD::get_singleton()->is_using_physical_light_units()) {
		energy *= lights->light_get_param(light, RSE::LIGHT_PARAM_INTENSITY);
		if (type == RSE::LIGHT_OMNI) {
			energy *= 1.0f / (float(Math::PI) * 4.0f);
		} else {
			energy *= 1.0f / float(Math::PI);
		}
	} else {
		energy *= float(Math::PI);
	}
	const Color radiance = lights->light_get_color(light).srgb_to_linear() * energy;
	if (range <= 0 || (radiance.r == 0 && radiance.g == 0 && radiance.b == 0)) {
		return;
	}

	const Transform3D transform = lights->light_instance_get_base_transform(p_instance);
	YutrelLocalLightData item = {};
	item.range = range;
	item.inv_range = 1.0f / range;
	item.attenuation = lights->light_get_param(light, RSE::LIGHT_PARAM_ATTENUATION);
	item.spot_cos_outer = -2.0f;
	for (int i = 0; i < 3; ++i) {
		item.position[i] = transform.origin[i];
		item.radiance[i] = radiance[i];
	}
	if (type == RSE::LIGHT_SPOT) {
		item.flags |= YutrelLocalLightData::IS_SPOT;
		const Vector3 direction = -transform.basis.get_column(2).normalized();
		for (int i = 0; i < 3; ++i) {
			item.direction[i] = direction[i];
		}
		item.spot_cos_outer = Math::cos(Math::deg_to_rad(CLAMP(lights->light_get_param(light, RSE::LIGHT_PARAM_SPOT_ANGLE), 0.01f, 89.9f)));
		item.spot_attenuation = 1.0f / MAX(lights->light_get_param(light, RSE::LIGHT_PARAM_SPOT_ATTENUATION), 0.0001f);
	}
	if (lights->light_has_shadow(light)) {
		item.flags |= YutrelLocalLightData::HAS_SHADOW;
		item.shadow_opacity = lights->light_get_param(light, RSE::LIGHT_PARAM_SHADOW_OPACITY);
		r_shadowed |= item.shadow_opacity > 0;
	}
	r_items.push_back(item);
}

} // namespace

bool LocalLightPass::collect(const RenderDataRD &p_data) {
	collected_lights.clear();
	shadowed = false;
	const uint32_t layers = p_data.scene_data->camera_visible_layers;
	const auto *scenario = RendererSceneCull::singleton->scenario_owner.get_or_null(YutrelRayTracingScene::get_scenario(p_data));
	if (scenario) {
		using CullInstanceData = RendererSceneCull::InstanceData;
		for (uint32_t i = 0; i < scenario->instance_data.size(); ++i) {
			const CullInstanceData &data = scenario->instance_data[i];
			if ((data.flags & CullInstanceData::FLAG_BASE_TYPE_MASK) == RSE::INSTANCE_LIGHT && (data.layer_mask & layers) && data.instance->visible) {
				const uint32_t visibility = data.flags & CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_NEEDS_CHECK;
				if (visibility == CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN || visibility == CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN_CLOSE_RANGE) {
					continue;
				}
				append_light(RID::from_uint64(data.instance_data_rid), layers, collected_lights, shadowed);
			}
		}
	} else if (p_data.lights) {
		for (uint32_t i = 0; i < p_data.lights->size(); ++i) {
			append_light((*p_data.lights)[i], layers, collected_lights, shadowed);
		}
	}
	light_hash = rt_hash_bytes(5381, collected_lights.ptr(), collected_lights.size() * sizeof(YutrelLocalLightData));
	const ScopedGpuLabel upload_label("Yutrel Local Lights Upload", Color(0.95, 0.65, 0.25));
	if (collected_lights.is_empty()) {
		return local_light_buffer.upload<YutrelLocalLightData>({ {} }, "Yutrel Local Lights");
	}
	return local_light_buffer.upload(collected_lights, "Yutrel Local Lights");
}

bool LocalLightPass::build_clusters(const RenderDataRD &p_data, const Rect2i &p_region, const Projection &p_projection) {
	RD *rd = RD::get_singleton();
	constexpr uint32_t cells = GRID_X * GRID_Y * GRID_Z;
	if (grid.is_null()) {
		grid = rd->storage_buffer_create(cells * 2 * sizeof(uint32_t));
		if (grid.is_valid()) {
			rd->set_resource_name(grid, "Yutrel Cluster Grid");
		}
	}
	if (indices.is_null()) {
		indices = rd->storage_buffer_create(cells * MAX_LIGHTS_PER_CLUSTER * sizeof(uint32_t));
		if (indices.is_valid()) {
			rd->set_resource_name(indices, "Yutrel Cluster Indices");
		}
	}
	if (params_buffer.is_null()) {
		params_buffer = rd->uniform_buffer_create(sizeof(ClusterParams));
		if (params_buffer.is_valid()) {
			rd->set_resource_name(params_buffer, "Yutrel Cluster Params UBO");
		}
	}
	ERR_FAIL_COND_V(grid.is_null() || indices.is_null() || params_buffer.is_null(), false);

	const RenderSceneDataRD &scene = *p_data.scene_data;
	const Projection view(scene.cam_transform.affine_inverse());
	const Projection inv_projection = p_projection.inverse();
	ClusterParams params = {};
	for (int row = 0; row < 4; ++row) {
		for (int col = 0; col < 4; ++col) {
			params.view_matrix[row][col] = view.columns[col][row];
			params.inv_projection[row][col] = inv_projection.columns[col][row];
		}
	}
	params.light_count = collected_lights.size();
	params.is_ortho = scene.cam_orthogonal;
	params.z_near = scene.cam_orthogonal ? scene.z_near : MAX(scene.z_near, 0.00001f);
	params.z_far = MAX(scene.z_far, params.z_near + 0.0001f);
	params.slice_scale = GRID_Z / (params.is_ortho ? params.z_far - params.z_near : Math::log(params.z_far / params.z_near));
	for (int axis = 0; axis < 2; ++axis) {
		params.viewport_origin[axis] = p_region.position[axis];
		params.inv_viewport_size[axis] = 1.0f / p_region.size[axis];
	}
	const ScopedGpuLabel pass_label("Yutrel Local Light Cluster", Color(0.95, 0.65, 0.25));
	ERR_FAIL_COND_V(rd->buffer_update(params_buffer, 0, sizeof(params), &params) != OK, false);
	if (collected_lights.is_empty()) {
		return true;
	}
	ERR_FAIL_COND_V(!cluster_build.prepare("cluster_build.slang", nullptr, 0), false);
	const RD::Uniform cluster_uniforms[] = {
		RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, params_buffer),
		light_uniform(),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, grid),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, indices),
	};
	RENDER_TIMESTAMP("Yutrel Local Light Cluster");
	const RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, cluster_build.pipeline);
	rd->compute_list_push_descriptors(list, cluster_uniforms, 0);
	rd->compute_list_dispatch_threads(list, GRID_X, GRID_Y, GRID_Z);
	rd->compute_list_end();
	return true;
}

LocalVector<RD::Uniform> LocalLightPass::get_clustered_uniforms() const {
	return {
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, local_light_buffer.get_buffer()),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, grid),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, indices),
		RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 3, params_buffer),
	};
}

RID LocalLightPass::get_clustered_set(RID p_shader, uint32_t p_set_index) const {
	return UniformSetCacheRD::get_singleton()->get_cache_vec(p_shader, p_set_index, get_clustered_uniforms());
}

void LocalLightPass::render(const SceneTextures &p_targets, RID p_frame_buffer, RID p_dfg_lut, YutrelRayTracingScene *p_scene, bool p_clear, uint32_t p_visible_shading_models) {
	const bool draw_standard = (p_visible_shading_models & YutrelMaterialBridge::shading_model_bit(YutrelMaterialBridge::SHADING_STANDARD)) != 0;
	const bool draw_complex = (p_visible_shading_models & YutrelMaterialBridge::SHADING_COMPLEX_MODELS) != 0;
	RD *rd = RD::get_singleton();
	if (!draw_standard && !draw_complex) {
		if (p_clear) {
			const ScopedGpuLabel clear_label("Yutrel Local Lights Clear");
			rd->draw_list_begin(p_targets.get_lighting_framebuffer(), RD::DRAW_CLEAR_COLOR_0, { Color(0, 0, 0, 0) }, 0.0f, 0, p_targets.region);
			rd->draw_list_end();
		}
		return;
	}
	bool complex_tiled = false;
	if (draw_complex && p_targets.region.has_area() && complex_classify.prepare("local_light_complex_classify.slang", nullptr, 0)) {
		const uint32_t tile_columns = Math::division_round_up(p_targets.region.size.x, 8);
		const uint32_t tile_rows = Math::division_round_up(p_targets.region.size.y, 8);
		const uint64_t tiles = uint64_t(tile_columns) * tile_rows;
		if (tiles > complex_tile_capacity && tiles <= UINT32_MAX / sizeof(uint32_t)) {
			const RID next = rd->storage_buffer_create(uint32_t(tiles * sizeof(uint32_t)));
			if (next.is_valid()) {
				rd->set_resource_name(next, "Yutrel Local Light Complex Tiles");
				if (complex_tile_list.is_valid()) {
					rd->free_rid(complex_tile_list);
				}
				complex_tile_list = next;
				complex_tile_capacity = uint32_t(tiles);
			}
		}
		const uint32_t initial_args[] = { 6u, 0u, 0u, 0u };
		if (complex_indirect_args.is_null()) {
			complex_indirect_args = rd->storage_buffer_create(sizeof(initial_args), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
			if (complex_indirect_args.is_valid()) {
				rd->set_resource_name(complex_indirect_args, "Yutrel Local Light Complex Draw Args");
			}
		}
		const ScopedGpuLabel classify_label("Yutrel Local Lights Complex Classify", Color(1, 0.7, 0.3));
		if (complex_tile_list.is_valid() && complex_indirect_args.is_valid() &&
				rd->buffer_update(complex_indirect_args, 0, sizeof(initial_args), initial_args) == OK) {
			const RD::Uniform classify_uniforms[] = {
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, p_targets.gbuffer_c),
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, complex_tile_list),
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, complex_indirect_args),
			};
			const Rect2i region = p_targets.region;
			const RD::ComputeListID list = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(list, complex_classify.pipeline);
			rd->compute_list_push_descriptors(list, classify_uniforms, 0);
			rd->compute_list_set_push_constant(list, &region, sizeof(region));
			rd->compute_list_dispatch(list, tile_columns, tile_rows, 1);
			rd->compute_list_end();
			complex_tiled = true;
		}
	}
	const bool split = p_targets.sss_lighting_framebuffer.is_valid();
	const RID sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	auto run_pass = [&](bool p_complex, bool p_clear_pass) {
		const bool tiled = p_complex && complex_tiled;
		const char *vertex_entry = tiled ? "vertex_main_tile" : "vertex_main";
		const char *entry = p_complex
				? (split ? "fragment_main_complex_sss" : "fragment_main_complex")
				: (split ? "fragment_main_standard_sss" : "fragment_main_standard");
		const bool write_sss = p_complex && split;
		LightingPipeline &rt_pipe = p_complex ? rt_complex_lighting[split] : rt_standard_lighting[split];
		LightingPipeline &base_pipe = p_complex ? complex_lighting[split] : standard_lighting[split];
		YutrelRayTracingScene *scene = p_scene;
		RID active;
		if (scene) {
			active = rt_pipe.prepare("local_light_rt.slang", split, entry, write_sss, vertex_entry, 0);
			if (active.is_null()) {
				scene = nullptr;
			}
		}
		if (!scene) {
			active = base_pipe.prepare("local_light.slang", split, entry, write_sss, vertex_entry, 0);
			ERR_FAIL_COND(active.is_null());
		}
		LocalVector<RD::Uniform> uniforms = {
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.gbuffer_a),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_targets.gbuffer_b),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_targets.gbuffer_c),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_targets.scene_depth),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_dfg_lut),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 6, sampler),
		};
		if (p_complex) {
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, p_targets.gbuffer_d));
			if (tiled) {
				uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, complex_tile_list));
			}
		}
		const RID scene_set = scene ? scene->get_uniform_set(active) : RID();
		const RID clustered_set = get_clustered_set(active, 2);
		ERR_FAIL_COND(clustered_set.is_null() || (scene && scene_set.is_null()));
		PipelineCacheRD &pipe = scene ? rt_pipe.pipeline : base_pipe.pipeline;
		if (tiled) {
			const RID fb = p_targets.get_lighting_framebuffer();
			const RID pipeline = pipe.get_render_pipeline(RD::INVALID_FORMAT_ID, rd->framebuffer_get_format(fb));
			ERR_FAIL_COND(pipeline.is_null());
			const ScopedGpuLabel label("Yutrel Local Lights Complex", Color(1, 0.7, 0.3));
			const Vector<Color> clear_colors = p_clear_pass ? Vector<Color>{ Color(0, 0, 0, 0) } : Vector<Color>();
			const RD::DrawListID list = rd->draw_list_begin(fb, p_clear_pass ? RD::DRAW_CLEAR_COLOR_0 : RD::DRAW_DEFAULT_ALL, clear_colors, 0.0f, 0, p_targets.region);
			rd->draw_list_bind_render_pipeline(list, pipeline);
			rd->draw_list_push_descriptors(list, uniforms, 0);
			if (scene_set.is_valid()) {
				rd->draw_list_bind_uniform_set(list, scene_set, 1);
			}
			rd->draw_list_bind_uniform_set(list, clustered_set, 2);
			rd->draw_list_draw_indirect(list, false, complex_indirect_args, 0, 1, 0);
			rd->draw_list_end();
		} else {
			const Span<char> label = p_complex ? Span<char>("Yutrel Local Lights Complex") : Span<char>("Yutrel Local Lights Standard");
			draw_fullscreen_push(label, Color(1, 0.7, 0.3), p_targets.region, p_targets.get_lighting_framebuffer(), pipe, uniforms, nullptr, 0, p_clear_pass, scene_set, clustered_set, 2);
		}
	};
	RENDER_TIMESTAMP("Yutrel Local Lights");
	if (draw_standard) {
		run_pass(false, p_clear);
	}
	if (draw_complex) {
		run_pass(true, p_clear && !draw_standard);
	}
}

LocalLightPass::~LocalLightPass() {
	for (RID buffer : { grid, indices, params_buffer, complex_tile_list, complex_indirect_args }) {
		if (buffer.is_valid()) {
			RD::get_singleton()->free_rid(buffer);
		}
	}
}

} // namespace RendererSceneRenderImplementation
