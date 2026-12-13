/**************************************************************************/
/*  lumen_scene_lighting.cpp                                            */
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

#include "lumen_scene_lighting.h"

#include "lumen_scene.h"
#include "lumen_surface_cache.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/yutrel/light_snapshot.h"
#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"
#include "servers/rendering/renderer_rd/yutrel/passes/light_function_pass.h"
#include "servers/rendering/renderer_rd/yutrel/ray_tracing_scene.h"

namespace yutrel {

namespace {

enum LightFlags : uint32_t {
	HAS_MASK = 1,
	STANDALONE = 2,
	CAST_SHADOWS = 4,
};

struct alignas(16) PackedLight {
	LocalLightData light;
	uint32_t light_type, flags;
	float spot_sin_outer;
	uint32_t padding;
};
static_assert(sizeof(PackedLight) == 112);
static_assert(offsetof(PackedLight, light_type) == sizeof(LocalLightData));

struct InfluenceSphere {
	float x, y, z, radius;
};
static_assert(sizeof(InfluenceSphere) == 16);

struct alignas(16) PriorityViewGPU {
	float planes[5][4];
	float camera[4];
};
static_assert(alignof(PriorityViewGPU) == 16);
static_assert(sizeof(PriorityViewGPU) == 96);
static_assert(offsetof(PriorityViewGPU, planes) == 0);
static_assert(offsetof(PriorityViewGPU, camera) == 80);

struct alignas(16) PriorityUniformsGPU {
	PriorityViewGPU views[LumenConstants::MAX_LIGHTING_PRIORITY_VIEWS];
	uint32_t view_count, feedback_capacity, page_count, frame;
	uint32_t max_tiles[2], indirect_history_valid, padding;
};
static_assert(alignof(PriorityUniformsGPU) == 16);
static_assert(sizeof(PriorityUniformsGPU) == 800);
static_assert(offsetof(PriorityUniformsGPU, views) == 0);
static_assert(offsetof(PriorityUniformsGPU, view_count) == 768);
static_assert(offsetof(PriorityUniformsGPU, feedback_capacity) == 772);
static_assert(offsetof(PriorityUniformsGPU, page_count) == 776);
static_assert(offsetof(PriorityUniformsGPU, frame) == 780);
static_assert(offsetof(PriorityUniformsGPU, max_tiles) == 784);
static_assert(offsetof(PriorityUniformsGPU, indirect_history_valid) == 792);
static_assert(offsetof(PriorityUniformsGPU, padding) == 796);

PriorityUniformsGPU make_priority_params(const LumenScene &p_scene, const FrameData &p_frame, uint32_t p_feedback_capacity,
		uint32_t p_direct_tiles, uint32_t p_indirect_tiles, bool p_indirect_history_valid) {
	PriorityUniformsGPU params = {};
	auto add_view = [&](const LumenScene::ActiveView &p_view) {
		PriorityViewGPU &view = params.views[params.view_count++];
		memcpy(view.planes, p_view.frustum_planes, sizeof(view.planes));
		for (int axis = 0; axis < 3; ++axis) {
			view.camera[axis] = p_view.origin[axis];
		}
	};
	const LocalVector<LumenScene::ActiveView> &views = p_scene.get_active_views();
	for (uint32_t i = views.size(); i > 0 && params.view_count < LumenConstants::MAX_LIGHTING_PRIORITY_VIEWS; --i) {
		add_view(views[i - 1]);
	}
	if (views.is_empty()) {
		add_view(LumenScene::ActiveView(p_frame));
	}
	params.feedback_capacity = p_feedback_capacity;
	params.page_count = p_scene.page_count();
	params.frame = p_scene.get_update_frame_index();
	params.max_tiles[0] = p_direct_tiles;
	params.max_tiles[1] = p_indirect_tiles;
	params.indirect_history_valid = p_indirect_history_valid;
	return params;
}

struct CombineParams {
	float error[3];
	uint32_t frame;
};

CombineParams combine_params(const LumenSurfaceCache &p_cache, uint32_t p_frame_index) {
	CombineParams params = { { 1.0f / 1024, 1.0f / 1024, 1.0f / 1024 }, p_frame_index };
	if (p_cache.uses_packed_lighting()) {
		params.error[0] = params.error[1] = 1.0f / 64;
		params.error[2] = 1.0f / 32;
	}
	return params;
}

struct Dispatch {
	uint32_t groups = 0;
	RID args;
	uint32_t offset = 0;

	Dispatch(uint32_t p_groups) : groups(p_groups) {}
	Dispatch(const LumenLightingBuffer &p_args, uint32_t p_index) :
			args(p_args.rid), offset(p_index * uint32_t(sizeof(LumenDispatchIndirectArgs))) {}
};

RD::Uniform buffer(uint32_t p_binding, RID p_buffer) {
	return RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, p_binding, p_buffer);
}

RD::Uniform texture(uint32_t p_binding, RID p_texture) {
	return RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, p_binding, p_texture);
}

} // namespace

LumenLightingBuffer::~LumenLightingBuffer() {
	if (rid.is_valid()) {
		RD::get_singleton()->free_rid(rid);
	}
}

bool LumenLightingBuffer::ensure(uint32_t p_bytes, bool p_indirect) {
	p_bytes = MAX(4u, p_bytes);
	if (p_bytes <= capacity) {
		return true;
	}
	RD *rd = RD::get_singleton();
	const uint32_t size = Math::next_power_of_2(p_bytes);
	const RID next = rd->storage_buffer_create(size, {}, p_indirect ? RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT : 0);
	ERR_FAIL_COND_V(next.is_null(), false);
	if (rid.is_valid()) {
		rd->free_rid(rid);
	}
	rid = next;
	capacity = size;
	return true;
}

bool LumenCardUpdateContext::prepare(uint32_t p_atlas_size, uint32_t p_factor, uint32_t p_pages) {
	update_factor = CLAMP(p_factor, 1u, 1024u);
	const float scale = 1.0f / Math::sqrt(float(update_factor));
	const uint32_t side = uint32_t(p_atlas_size * scale + 0.5f);
	const uint32_t tile_size = LumenConstants::CARD_TILE_SIZE;
	const uint32_t width = MAX(((side + tile_size - 1) / tile_size) * tile_size, LumenConstants::PHYSICAL_PAGE_SIZE);
	update_atlas_size = Size2i(width, width);
	max_update_tiles = (width / tile_size) * (width / tile_size);
	return page_count.ensure(4) && page_indices.ensure(4 * p_pages) && dispatch_args.ensure(2 * sizeof(LumenDispatchIndirectArgs), true);
}

bool LumenSceneLighting::prepare_buffers(uint32_t p_tiles, uint32_t p_lights, uint32_t p_shadowed) {
	const uint32_t slots = 3 + p_lights;
	// The lists cannot contain more entries than either the page budget or the mapped atlas.
	const uint32_t light_tile_capacity = MAX(1u, p_tiles * MIN(LumenConstants::MAX_LIGHTS_PER_CARD_TILE, p_lights));
	const uint32_t trace_capacity = MAX(1u, p_tiles * MIN(LumenConstants::MAX_LIGHTS_PER_CARD_TILE, p_shadowed) * 64);
	return histogram.ensure(2 * 16 * 4) && max_bucket.ensure(16) && tile_allocators.ensure(16) &&
			card_count.ensure(4) && card_tiles.ensure(p_tiles * 4) && card_args.ensure(24, true) && depth_ranges.ensure(p_tiles * 4) &&
			light_count.ensure(4) && light_tiles.ensure(light_tile_capacity * 8) && slot_counts.ensure(slots * 4) &&
			slot_offsets.ensure(slots * 4) && slot_args.ensure(slots * 12, true) && light_args.ensure(24, true) &&
			per_card_allocator.ensure(4) && offset_num_per_tile.ensure(p_tiles * 4) && compact_counts.ensure(slots * 4) &&
			compact_tiles.ensure(light_tile_capacity * 8) && lights_per_tile.ensure(light_tile_capacity * 8) &&
			masks.ensure(light_tile_capacity * 64) && trace_count.ensure(4) && traces.ensure(trace_capacity * 4) && trace_args.ensure(12, true);
}

bool LumenSceneLighting::prepare_shaders() {
	RD *rd = RD::get_singleton();
	const bool wave_max = (rd->limit_get(RD::LIMIT_SUBGROUP_IN_SHADERS) & RD::SHADER_STAGE_COMPUTE_BIT) &&
			(rd->limit_get(RD::LIMIT_SUBGROUP_OPERATIONS) & RD::SUBGROUP_ARITHMETIC_BIT);
	const char *paths[PASS_COUNT] = {
		"lumen/lumen_clear_update_context.slang", "lumen/lumen_update_histogram.slang", "lumen/lumen_select_update_bucket.slang",
		"lumen/lumen_build_update_list.slang", "lumen/lumen_page_args.slang", "lumen/lumen_splice_tiles.slang",
		"lumen/lumen_tile_args.slang", "lumen/lumen_tile_depth_ranges.slang",
		"lumen/lumen_build_light_tiles.slang",
		"lumen/lumen_light_tile_offsets.slang", "lumen/lumen_light_tile_args.slang", "lumen/lumen_compact_light_tiles.slang",
		"lumen/lumen_shadow_mask.slang", "lumen/lumen_shadow_trace_args.slang", "lumen/lumen_shadow_hwrt.slang",
		"lumen/lumen_batch_direct.slang", "lumen/lumen_combine_lighting.slang"
	};
	for (int i = 0; i < PASS_COUNT; ++i) {
		const char *entry = i == BUILD_LIGHT_TILES ? (wave_max ? "BuildLightTilesCS" : "BuildLightTilesSharedCS") : nullptr;
		if (!shaders[i].prepare(paths[i], entry, 0)) {
			return false;
		}
	}
	return true;
}

bool LumenSceneLighting::gather_lights(const IndirectLightingInputs &p_inputs, LocalVector<uint32_t> &r_shadow_slots, uint32_t &r_shadowed) {
	const LightSnapshot &snapshot = p_inputs.light_snapshot;
	LocalVector<PackedLight> lights;
	LocalVector<InfluenceSphere> spheres;
	lights.reserve(snapshot.get_directional_count() + snapshot.get_local_count());
	spheres.reserve(snapshot.get_directional_count() + snapshot.get_local_count());
	r_shadowed = 0;
	for (const auto &sun : snapshot.directional_lights) {
		PackedLight light = {};
		memcpy(light.light.direction, sun.params.direction, sizeof(light.light.direction));
		memcpy(light.light.radiance, sun.params.radiance, sizeof(light.light.radiance));
		light.light.shadow_opacity = sun.shadow_opacity;
		light.flags = STANDALONE;
		const bool has_light_function = p_inputs.light_function_pass && p_inputs.material_system &&
				p_inputs.light_function_pass->is_valid_light_function(sun.light_function_material, *p_inputs.material_system);
		if (sun.shadow_enabled || has_light_function) {
			light.flags |= HAS_MASK;
			if (sun.shadow_enabled) {
				light.flags |= CAST_SHADOWS;
				++r_shadowed;
			}
			r_shadow_slots.push_back(3 + lights.size());
		}
		lights.push_back(light);
		spheres.push_back({ 0, 0, 0, 1e30f });
	}
	// Slots 0..2 batch omni, spot and rect masks. Standalone lights start at slot 3.
	bool local_slots[3] = {};
	for (const auto &local : snapshot.local_lights) {
		PackedLight light = {};
		light.light = local;
		const bool spot = (local.flags & LocalLightData::IS_SPOT) != 0;
		light.light_type = (local.flags & LocalLightData::IS_RECT) ? 3 : (spot ? 2 : 1);
		light.spot_sin_outer = spot ? Math::sqrt(MAX(0.0f, 1.0f - local.spot_cos_outer * local.spot_cos_outer)) : 0.0f;
		if (local.flags & LocalLightData::HAS_SHADOW) {
			light.flags = HAS_MASK | CAST_SHADOWS;
			local_slots[light.light_type - 1] = true;
			++r_shadowed;
		}
		lights.push_back(light);
		spheres.push_back({ local.position[0], local.position[1], local.position[2], local.get_influence_radius() });
	}
	for (uint32_t slot = 0; slot < 3; ++slot) {
		if (local_slots[slot]) {
			r_shadow_slots.push_back(slot);
		}
	}
	if (lights.is_empty()) {
		lights.push_back({});
		spheres.push_back({});
	}
	return packed_lights.upload(lights, "Lumen Packed Lights") && influence_spheres.upload(spheres, "Lumen Light Influence Spheres");
}

bool LumenSceneLighting::render(const IndirectLightingInputs &p_inputs, LumenScene &p_scene, const LumenSurfaceCache &p_cache, bool p_radiosity_enabled, bool p_indirect_history_valid) {
	const uint32_t pages = p_scene.page_count();
	const uint32_t atlas_size = p_scene.get_atlas_size();
	const float speed = CLAMP(p_inputs.environment.lumen.scene_lighting_update_speed, 0.5f, 16.0f);
	auto &direct = direct_update_context;
	auto &indirect = indirect_update_context;
	const uint32_t num_lights = p_inputs.light_snapshot.get_directional_count() + p_inputs.light_snapshot.get_local_count();
	const uint32_t num_slots = num_lights + 3;
	LocalVector<uint32_t> shadow_slots;
	uint32_t shadowed;
	if (!direct.prepare(atlas_size, uint32_t(Math::round(LumenConstants::DIRECT_LIGHTING_UPDATE_FACTOR / speed)), pages) ||
			!indirect.prepare(atlas_size, uint32_t(Math::round(LumenConstants::RADIOSITY_UPDATE_FACTOR / speed)), pages) ||
			!gather_lights(p_inputs, shadow_slots, shadowed) || !prepare_buffers(MIN(direct.max_update_tiles, p_scene.get_mapped_tile_count()), num_lights, shadowed) ||
			!prepare_shaders()) {
		return false;
	}
	RD *rd = RD::get_singleton();
	if (black_indirect.is_null()) {
		const ScopedGpuLabel init_label("Lumen Scene Lighting Fallback Init");
		RD::TextureFormat format;
		format.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
		format.width = format.height = 1;
		format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		black_indirect = rd->texture_create(format, {}, { Vector<uint8_t>{ 0, 0, 0, 0 } });
		ERR_FAIL_COND_V(black_indirect.is_null(), false);
		rd->set_resource_name(black_indirect, "Lumen Black Indirect Lighting");
	}

	LocalVector<RD::Uniform> pass_uniforms[PASS_COUNT];
	auto bind = [&](Pass p_pass, LocalVector<RD::Uniform> &&p_uniforms) {
		pass_uniforms[p_pass] = std::move(p_uniforms);
	};
	const RID page_buffer = p_scene.get_page_buffer();
	const RID cards = p_scene.get_card_buffer();
	const RID state = p_scene.get_page_lighting_state_buffer();
	const RD::Uniform scene_params(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 2, p_scene.get_uniform_buffer());
	const RID albedo = p_cache.get_atlas(LumenSurfaceCache::ALBEDO);
	const RID emissive = p_cache.get_atlas(LumenSurfaceCache::EMISSIVE);
	const RID depth = p_cache.get_atlas(LumenSurfaceCache::DEPTH);
	const RID lights = packed_lights.get_buffer();
	const RID history = p_cache.get_tile_shadow_history();
	const auto &feedback = p_scene.get_feedback();
	// The feedback stream is optional and may still have last frame's smaller capacity.
	const RID last_used = feedback.get_last_used(true).is_valid() ? feedback.get_last_used(true) : card_count.rid;

	if (priority_uniform_buffer.get_size(0) == 0) {
		priority_uniform_buffer.set_uniform_size(0, sizeof(PriorityUniformsGPU));
	}
	const PriorityUniformsGPU priority = make_priority_params(p_scene, p_inputs.frame, feedback.get_page_capacity(),
			direct.max_update_tiles, p_radiosity_enabled ? indirect.max_update_tiles : 0, p_indirect_history_valid);
	priority_uniform_buffer.prepare_for_upload();
	priority_uniform_buffer.upload(0, &priority, sizeof(priority));
	const RID active_priority_ubo = priority_uniform_buffer._get(0);
	ERR_FAIL_COND_V(active_priority_ubo.is_null(), false);

	bind(CLEAR_CONTEXT, { buffer(0, direct.page_count.rid), buffer(1, indirect.page_count.rid), buffer(2, histogram.rid),
			buffer(3, max_bucket.rid), buffer(4, tile_allocators.rid) });
	bind(BUILD_HISTOGRAM, { buffer(0, page_buffer), buffer(1, cards), buffer(2, state), buffer(3, last_used), buffer(4, histogram.rid),
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 5, active_priority_ubo) });
	bind(SELECT_BUCKET, { buffer(0, histogram.rid), buffer(1, max_bucket.rid) });
	bind(BUILD_PAGE_LIST, { buffer(0, page_buffer), buffer(1, cards), buffer(2, state), buffer(3, last_used),
			buffer(4, max_bucket.rid), buffer(5, tile_allocators.rid), buffer(6, direct.page_count.rid), buffer(7, indirect.page_count.rid),
			buffer(8, direct.page_indices.rid), buffer(9, indirect.page_indices.rid), RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 10, active_priority_ubo) });
	bind(PAGE_ARGS, { buffer(0, direct.page_count.rid), buffer(1, indirect.page_count.rid),
			buffer(2, direct.dispatch_args.rid), buffer(3, indirect.dispatch_args.rid) });
	bind(SPLICE_TILES, { buffer(0, direct.page_count.rid), buffer(1, direct.page_indices.rid), buffer(2, page_buffer),
			buffer(3, card_count.rid), buffer(4, card_tiles.rid) });
	bind(CARD_TILE_ARGS, { buffer(0, card_count.rid), buffer(1, card_args.rid) });
	bind(DEPTH_RANGES, { buffer(0, card_count.rid), buffer(1, card_tiles.rid), buffer(2, page_buffer), texture(3, depth), buffer(4, depth_ranges.rid) });
	bind(BUILD_LIGHT_TILES, { buffer(0, card_count.rid), buffer(1, card_tiles.rid), buffer(2, page_buffer), buffer(3, cards),
			buffer(4, depth_ranges.rid), buffer(5, influence_spheres.get_buffer()), buffer(6, lights), buffer(7, light_count.rid),
			buffer(8, light_tiles.rid), buffer(9, slot_counts.rid), buffer(10, per_card_allocator.rid), buffer(11, offset_num_per_tile.rid) });
	bind(LIGHT_OFFSETS, { buffer(0, slot_counts.rid), buffer(1, slot_offsets.rid) });
	bind(LIGHT_ARGS, { buffer(0, light_count.rid), buffer(1, slot_counts.rid), buffer(2, light_args.rid), buffer(3, slot_args.rid) });
	bind(COMPACT_TILES, { buffer(0, light_count.rid), buffer(1, light_tiles.rid), buffer(2, slot_offsets.rid), buffer(3, compact_counts.rid),
			buffer(4, card_tiles.rid), buffer(5, offset_num_per_tile.rid), buffer(6, compact_tiles.rid), buffer(7, lights_per_tile.rid) });

	auto bind_surface = [&](Pass p_pass, const LocalVector<RD::Uniform> &p_extra) {
		LocalVector<RD::Uniform> uniforms = { buffer(0, page_buffer), buffer(1, cards), scene_params, texture(3, depth),
			texture(4, p_cache.get_atlas(LumenSurfaceCache::NORMAL)), texture(5, albedo), texture(6, emissive), buffer(7, lights) };
		for (const RD::Uniform &uniform : p_extra) {
			uniforms.push_back(uniform);
		}
		bind(p_pass, std::move(uniforms));
	};
	bind_surface(SHADOW_MASK, { buffer(8, slot_counts.rid), buffer(9, slot_offsets.rid), buffer(10, compact_tiles.rid), buffer(11, history),
			buffer(12, state), buffer(13, masks.rid), buffer(14, trace_count.rid), buffer(15, traces.rid) });
	bind(SHADOW_ARGS, { buffer(0, trace_count.rid), buffer(1, trace_args.rid) });
	bind_surface(SHADOW_HWRT, { buffer(8, trace_count.rid), buffer(9, traces.rid), buffer(10, compact_tiles.rid), buffer(11, masks.rid) });
	const RID trilinear = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	bind_surface(BATCH_DIRECT, { buffer(8, card_count.rid), buffer(9, card_tiles.rid), buffer(10, offset_num_per_tile.rid), buffer(11, lights_per_tile.rid),
			buffer(12, masks.rid), buffer(13, state), buffer(14, history), RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 15, p_cache.get_direct_lighting()),
			texture(16, p_inputs.light_snapshot.area_light_atlas), RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 17, trilinear) });
	const RID rt_set = p_inputs.rt_scene.get_uniform_set(shaders[SHADOW_HWRT].shader.get_shader());
	ERR_FAIL_COND_V(rt_set.is_null(), false);
	const ScopedGpuLabel label("Lumen Scene Lighting");
	for (const auto *allocator : { &card_count, &light_count, &per_card_allocator, &trace_count }) {
		ERR_FAIL_COND_V(rd->buffer_clear(allocator->rid, 0, 4) != OK, false);
	}
	ERR_FAIL_COND_V(rd->buffer_clear(slot_counts.rid, 0, num_slots * 4) != OK || rd->buffer_clear(compact_counts.rid, 0, num_slots * 4) != OK, false);

	// Separate compute lists give RD the read/write/indirect dependencies for each stage.
	auto dispatch = [&](Pass p_pass, Dispatch p_dispatch, const void *p_params = nullptr, uint32_t p_size = 0) {
		const ScopedGpuLabel dispatch_label(shaders[p_pass].dispatch_label.span());
		const auto list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, shaders[p_pass].pipeline);
		rd->compute_list_push_descriptors(list, pass_uniforms[p_pass], 0);
		if (p_pass == SHADOW_HWRT) {
			rd->compute_list_bind_uniform_set(list, rt_set, 1);
		}
		if (p_size) {
			rd->compute_list_set_push_constant(list, p_params, p_size);
		}
		if (p_dispatch.args.is_valid()) {
			rd->compute_list_dispatch_indirect(list, p_dispatch.args, p_dispatch.offset);
		} else {
			rd->compute_list_dispatch(list, p_dispatch.groups, 1, 1);
		}
		rd->compute_list_end();
	};
	const uint32_t page_groups = MAX(1u, (pages + 63) / 64);
	dispatch(CLEAR_CONTEXT, 1);
	dispatch(BUILD_HISTOGRAM, page_groups);
	dispatch(SELECT_BUCKET, 2, priority.max_tiles, sizeof(priority.max_tiles));
	dispatch(BUILD_PAGE_LIST, page_groups);
	dispatch(PAGE_ARGS, 1);
	dispatch(SPLICE_TILES, { direct.dispatch_args, 1 });
	dispatch(CARD_TILE_ARGS, 1);
	dispatch(DEPTH_RANGES, { card_args, 1 }, &atlas_size, sizeof(atlas_size));
	dispatch(BUILD_LIGHT_TILES, { card_args, 1 }, &num_lights, sizeof(num_lights));
	dispatch(LIGHT_OFFSETS, 1, &num_slots, sizeof(num_slots));
	dispatch(LIGHT_ARGS, (num_slots + 63) / 64, &num_slots, sizeof(num_slots));
	dispatch(COMPACT_TILES, { light_args, 1 });
	for (uint32_t slot : shadow_slots) {
		dispatch(SHADOW_MASK, { slot_args, slot }, &slot, sizeof(slot));
	}
	dispatch(SHADOW_ARGS, 1);
	dispatch(SHADOW_HWRT, { trace_args, 0 }, &p_inputs.environment.lumen.max_trace_distance, sizeof(float));
	if (p_inputs.light_function_pass && p_inputs.material_system) {
		const auto &dir_lights = p_inputs.light_snapshot.directional_lights;
		for (uint32_t i = 0; i < dir_lights.size(); ++i) {
			const DirectionalLightItem &sun = dir_lights[i];
			if (!sun.light_function_material.is_valid()) {
				continue;
			}
			LightFunctionPass::LumenInputs lf;
			lf.pages = page_buffer;
			lf.cards = cards;
			lf.scene_uniforms = p_scene.get_uniform_buffer();
			lf.depths = depth;
			lf.normals = p_cache.get_atlas(LumenSurfaceCache::NORMAL);
			lf.albedo = albedo;
			lf.emissive = emissive;
			lf.lights = lights;
			lf.slot_counts = slot_counts.rid;
			lf.slot_offsets = slot_offsets.rid;
			lf.compact_tiles = compact_tiles.rid;
			lf.shadow_masks = masks.rid;
			lf.slot_args = slot_args.rid;
			lf.slot = 3u + i;
			lf.slot_args_offset = lf.slot * uint32_t(sizeof(LumenDispatchIndirectArgs));
			lf.camera_pos = Vector3(p_inputs.frame.camera_position[0], p_inputs.frame.camera_position[1], p_inputs.frame.camera_position[2]);
			lf.time = p_inputs.frame.time;
			lf.frame_index = p_inputs.frame.frame_index;
			p_inputs.light_function_pass->render_lumen(lf, sun.light_function_material, *p_inputs.material_system);
		}
	}
	const float direct_error[3] = { 1.0f / 1024, 1.0f / 1024, 1.0f / 1024 };
	dispatch(BATCH_DIRECT, { card_args, 1 }, direct_error, sizeof(direct_error));
	return combine_lighting(card_count.rid, card_tiles.rid, card_args.rid, p_scene, p_cache,
			p_radiosity_enabled ? p_cache.get_indirect_lighting() : black_indirect, p_inputs.frame.frame_index);
}

bool LumenSceneLighting::combine_lighting(RID p_card_count, RID p_card_tiles, RID p_card_args, const LumenScene &p_scene, const LumenSurfaceCache &p_cache, RID p_indirect_tex, uint32_t p_frame_index) {
	const RID sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RD::Uniform uniforms[] = {
		buffer(0, p_card_count), buffer(1, p_card_tiles), buffer(2, p_scene.get_page_buffer()), RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 3, p_scene.get_uniform_buffer()),
		texture(4, p_cache.get_atlas(LumenSurfaceCache::ALBEDO)), texture(5, p_cache.get_atlas(LumenSurfaceCache::EMISSIVE)),
		texture(6, p_cache.get_direct_lighting()), texture(7, p_indirect_tex),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 8, sampler), RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, p_cache.get_final_lighting()),
	};
	const CombineParams params = combine_params(p_cache, p_frame_index);
	RD *rd = RD::get_singleton();
	const ScopedGpuLabel dispatch_label(shaders[COMBINE].dispatch_label.span());
	const auto list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, shaders[COMBINE].pipeline);
	rd->compute_list_push_descriptors(list, uniforms, 0);
	rd->compute_list_set_push_constant(list, &params, sizeof(params));
	rd->compute_list_dispatch_indirect(list, p_card_args, sizeof(LumenDispatchIndirectArgs));
	rd->compute_list_end();
	return true;
}

LumenSceneLighting::~LumenSceneLighting() {
	priority_uniform_buffer.uninit();
	if (black_indirect.is_valid()) {
		RD::get_singleton()->free_rid(black_indirect);
	}
}

} // namespace yutrel
