/**************************************************************************/
/*  subsurface_pass.cpp                                                   */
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

#include "subsurface_pass.h"

#include "local_light_pass.h"
#include "screen_space_compute.h"

#include "servers/rendering/renderer_rd/yutrel/ray_tracing_scene.h"
#include "servers/rendering/renderer_rd/yutrel/subsurface_profile_registry.h"
#include "servers/rendering/rendering_server_globals.h"

namespace yutrel {

SubsurfacePass::~SubsurfacePass() {
	for (RID buffer : { tile_list, indirect_args, profile_table }) {
		if (buffer.is_valid()) {
			RD::get_singleton()->free_rid(buffer);
		}
	}
}

void SubsurfacePass::render(const SceneTextures &p_targets, RID p_frame_buffer, const Options &p_options,
		const LightSnapshot &p_lights, RID p_linear_clamp,
		const LocalLightPass *p_local_lights, RayTracingScene *p_rt_scene) {
	const bool write_guide = p_targets.sss_guide.is_valid();
	ComputePipeline &blur = write_guide ? burley_with_guide : burley;
	ERR_FAIL_COND(!classify.prepare("lighting/subsurface_classify.slang", nullptr, 0) ||
			!blur.prepare("lighting/subsurface_burley.slang", write_guide ? "compute_main_guide" : "compute_main", 0));
	RD *rd = RD::get_singleton();
	const Rect2i region = p_targets.region;
	ERR_FAIL_COND(!region.has_area());
	const uint32_t tile_columns = Math::division_round_up(region.size.x, 8);
	const uint32_t tile_rows = Math::division_round_up(region.size.y, 8);
	// Each listed tile becomes one X workgroup. Batch large views on devices whose
	// dispatch limit is 65535. Neighbors can still be sampled across batch boundaries.
	const uint32_t rows_per_batch = MIN(uint64_t(tile_rows), rd->limit_get(RD::LIMIT_MAX_COMPUTE_WORKGROUP_COUNT_X) / tile_columns);
	ERR_FAIL_COND(rows_per_batch == 0);
	const uint64_t tiles = uint64_t(tile_columns) * rows_per_batch;
	if (tiles > tile_capacity) {
		ERR_FAIL_COND(tiles > UINT32_MAX / sizeof(Vector2i));
		const RID next = rd->storage_buffer_create(tiles * sizeof(Vector2i));
		ERR_FAIL_COND(next.is_null());
		rd->set_resource_name(next, "Yutrel Subsurface Tile List");
		if (tile_list.is_valid()) {
			rd->free_rid(tile_list);
		}
		tile_list = next;
		tile_capacity = tiles;
	}
	const uint32_t initial_args[] = { 0, 1, 1 };
	if (indirect_args.is_null()) {
		indirect_args = rd->storage_buffer_create(sizeof(initial_args), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
		ERR_FAIL_COND(indirect_args.is_null());
		rd->set_resource_name(indirect_args, "Yutrel Subsurface Dispatch Args");
	}
	if (profile_table.is_null()) {
		profile_table = rd->storage_buffer_create(SubsurfaceProfileRegistry::SLOT_COUNT * sizeof(SubsurfaceProfileGPU));
		ERR_FAIL_COND(profile_table.is_null());
		rd->set_resource_name(profile_table, "Yutrel Subsurface Profiles");
	}
	if (uploaded_revision != SubsurfaceProfileRegistry::get_revision()) {
		SubsurfaceProfileGPU profiles[SubsurfaceProfileRegistry::SLOT_COUNT];
		const uint64_t revision = SubsurfaceProfileRegistry::copy_table(profiles);
		const ScopedGpuLabel upload_label("Yutrel Subsurface Profile Upload");
		ERR_FAIL_COND(rd->buffer_update(profile_table, 0, sizeof(profiles), profiles) != OK);
		uploaded_revision = revision;
	}

	using Uniform = RD::Uniform;
	const Uniform classify_uniforms[] = {
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, p_targets.gbuffer_c),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.scene_depth),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, tile_list),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, indirect_args),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_targets.gbuffer_d),
	};
	const Uniform burley_uniforms[] = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.gbuffer_a),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_targets.gbuffer_c),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_targets.gbuffer_d),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_targets.scene_depth),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_targets.sss_diffuse),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, tile_list),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, profile_table),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 8, p_targets.scene_color),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 9, p_targets.gbuffer_b),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 10, p_targets.sss_guide),
	};
	const VectorView<Uniform> blur_bindings(burley_uniforms, std::size(burley_uniforms) - (write_guide ? 0 : 1));

	RID trans_rt_set, trans_clustered_set;
	const bool run_transmission = p_rt_scene && p_local_lights && p_lights.directional_buffer.is_valid() &&
			(p_lights.get_directional_count() > 0 || p_lights.get_local_count() > 0) &&
			SubsurfaceProfileRegistry::has_transmission() &&
			transmission.prepare("lighting/subsurface_transmission.slang", nullptr, 0);
	const Uniform trans_uniforms[] = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.gbuffer_a),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_targets.gbuffer_b),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_targets.gbuffer_c),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_targets.gbuffer_d),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_targets.scene_depth),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, tile_list),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, profile_table),
		p_lights.directional_uniform(8),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 9, p_targets.sss_diffuse),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 10, p_lights.area_light_atlas),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 11, p_linear_clamp),
	};
	if (run_transmission) {
		const RID trans_shader = transmission.shader.get_shader();
		trans_rt_set = p_rt_scene->get_uniform_set(trans_shader);
		trans_clustered_set = p_local_lights->get_clustered_set(trans_shader, 2);
	}
	const bool transmission_ready = run_transmission && trans_rt_set.is_valid() && trans_clustered_set.is_valid();

	struct ClassifyParams {
		Rect2i region;
		uint32_t first_tile_row;
	};
	struct TransmissionParams {
		Rect2i region;
		uint32_t directional_count;
		uint32_t use_coverage;
		uint32_t neutral_albedo;
	};
	struct BurleyParams {
		Rect2i region;
		uint32_t temporal_jitter;
		uint32_t use_coverage;
		uint32_t neutral_albedo;
	};
	static_assert(sizeof(ClassifyParams) == 20 && sizeof(TransmissionParams) == 28 && sizeof(BurleyParams) == 28);
	const TransmissionParams trans_params = { region, p_lights.get_directional_count(), p_options.use_coverage, p_options.neutral_albedo };
	const BurleyParams burley_params = { region, p_options.temporal_jitter, p_options.use_coverage, p_options.neutral_albedo };
	const Color label_color(0.95f, 0.45f, 0.35f);
	const ScopedGpuLabel pass_label("Yutrel Subsurface", label_color);
	const bool multi_batch = tile_rows > rows_per_batch;
	if (transmission_ready && multi_batch) {
		// Complete transmission writes across all batches before Burley reads cross-batch neighbors.
		for (uint32_t row = 0; row < tile_rows; row += rows_per_batch) {
			const ClassifyParams classify_params = { region, row };
			const Size2i batch_size(region.size.x, MIN(rows_per_batch, tile_rows - row) * 8);
			ERR_FAIL_COND(rd->buffer_update(indirect_args, 0, sizeof(initial_args), initial_args) != OK);
			RENDER_TIMESTAMP("Yutrel SSS Classify");
			ScreenSpaceCompute::dispatch_push("Subsurface Classify", classify.pipeline, classify_uniforms, classify_params, batch_size, RID(), label_color);

			RENDER_TIMESTAMP("Yutrel SSS Transmission");
			const ScopedGpuLabel trans_label("Subsurface Transmission", label_color);
			const RD::ComputeListID list = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(list, transmission.pipeline);
			rd->compute_list_push_descriptors(list, trans_uniforms, 0);
			rd->compute_list_bind_uniform_set(list, trans_rt_set, 1);
			rd->compute_list_bind_uniform_set(list, trans_clustered_set, 2);
			rd->compute_list_set_push_constant(list, &trans_params, sizeof(trans_params));
			rd->compute_list_dispatch_indirect(list, indirect_args, 0);
			rd->compute_list_end();
		}
	}

	for (uint32_t row = 0; row < tile_rows; row += rows_per_batch) {
		const ClassifyParams classify_params = { region, row };
		const Size2i batch_size(region.size.x, MIN(rows_per_batch, tile_rows - row) * 8);
		ERR_FAIL_COND(rd->buffer_update(indirect_args, 0, sizeof(initial_args), initial_args) != OK);
		RENDER_TIMESTAMP("Yutrel SSS Classify");
		ScreenSpaceCompute::dispatch_push("Subsurface Classify", classify.pipeline, classify_uniforms, classify_params, batch_size, RID(), label_color);

		if (transmission_ready && !multi_batch) {
			RENDER_TIMESTAMP("Yutrel SSS Transmission");
			const ScopedGpuLabel trans_label("Subsurface Transmission", label_color);
			const RD::ComputeListID list = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(list, transmission.pipeline);
			rd->compute_list_push_descriptors(list, trans_uniforms, 0);
			rd->compute_list_bind_uniform_set(list, trans_rt_set, 1);
			rd->compute_list_bind_uniform_set(list, trans_clustered_set, 2);
			rd->compute_list_set_push_constant(list, &trans_params, sizeof(trans_params));
			rd->compute_list_dispatch_indirect(list, indirect_args, 0);
			rd->compute_list_end();
		}

		// Separate lists expose both the tile-list read and the indirect-command read to RD.
		RENDER_TIMESTAMP("Yutrel SSS Burley");
		const ScopedGpuLabel blur_label("Subsurface Burley", label_color);
		const RD::ComputeListID list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, blur.pipeline);
		rd->compute_list_push_descriptors(list, blur_bindings, 0);
		rd->compute_list_set_push_constant(list, &burley_params, sizeof(burley_params));
		rd->compute_list_dispatch_indirect(list, indirect_args, 0);
		rd->compute_list_end();
	}
}

} // namespace yutrel
