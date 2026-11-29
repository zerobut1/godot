/**************************************************************************/
/*  lumen_indirect_provider.cpp                                           */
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

#include "lumen_indirect_provider.h"

#include "lumen_constants.h"
#include "lumen_radiance_cache.h"
#include "lumen_radiosity.h"
#include "lumen_reflections.h"
#include "lumen_scene.h"
#include "lumen_scene_lighting.h"
#include "lumen_screen_probe_gather.h"
#include "lumen_short_range_ao.h"
#include "lumen_surface_cache.h"
#include "lumen_translucency_volume.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/passes/ibl_pass.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_light_snapshot.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_rt_scene.h"

#ifdef DEV_ENABLED
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#endif

namespace RendererSceneRenderImplementation {

namespace {

using Uniform = RD::Uniform;
using TextureStorage = RendererRD::TextureStorage;

static_assert(YutrelLumenSettings{}.surface_cache_atlas_size == LumenConstants::DEFAULT_ATLAS_SIZE);

static constexpr DebugViewDescriptor LUMEN_DEBUG_VIEWS[] = {
	{ DebugViewMode::LUMEN_OVERVIEW, TTRC("Overview"), TTRC("2x2 overview of Surface Cache Albedo, Normal, Mesh Cards, and Final Lighting.") },
	{ DebugViewMode::LUMEN_SURFACE_CACHE_ALBEDO, TTRC("Surface Cache Albedo"), TTRC("Shows albedo captured in the Lumen Surface Cache (magenta: missing card, yellow: missing mesh cards).") },
	{ DebugViewMode::LUMEN_SURFACE_CACHE_NORMAL, TTRC("Surface Cache Normal"), TTRC("Shows world-space normals captured in the Lumen Surface Cache.") },
	{ DebugViewMode::LUMEN_SURFACE_CACHE_EMISSIVE, TTRC("Surface Cache Emissive"), TTRC("Shows tone-mapped emissive radiance captured in the Lumen Surface Cache.") },
	{ DebugViewMode::LUMEN_SURFACE_CACHE_DIRECT, TTRC("Surface Cache Direct"), TTRC("Shows tone-mapped direct lighting computed on Lumen Surface Cache cards.") },
	{ DebugViewMode::LUMEN_SURFACE_CACHE_INDIRECT, TTRC("Surface Cache Indirect"), TTRC("Shows tone-mapped multi-bounce radiosity lighting on Lumen Surface Cache cards.") },
	{ DebugViewMode::LUMEN_SURFACE_CACHE_FINAL, TTRC("Surface Cache Final"), TTRC("Shows tone-mapped combined direct, indirect, and emissive lighting in the Lumen Surface Cache.") },
	{ DebugViewMode::LUMEN_MESH_CARDS, TTRC("Mesh Cards"), TTRC("Color-codes individual Lumen Mesh Cards and overlays their physical tile grid.") },
	{ DebugViewMode::LUMEN_SCREEN_PROBES, TTRC("Screen Probes"), TTRC("Shows interpolated Screen Probe irradiance with adaptive probe placements highlighted.") },
	{ DebugViewMode::LUMEN_RADIANCE_CACHE, TTRC("Radiance Cache"), TTRC("Visualizes active world-space Radiance Cache probes as directional radiance spheres.") },
	{ DebugViewMode::LUMEN_SHORT_RANGE_AO, TTRC("Short Range AO"), TTRC("Shows screen-space horizon-searched Short Range Ambient Occlusion.") },
	{ DebugViewMode::LUMEN_REFLECTIONS, TTRC("Reflections"), TTRC("Shows tone-mapped Lumen Reflections specular radiance within the roughness fade range.") },
};

struct LumenCompositeParams {
	YutrelSkyParams sky;
	float prefilter_max_mip;
	float indirect_intensity;
	float reflection_max_roughness;
	float reflection_fade_length;
	uint32_t use_screen_probe_gather;
	uint32_t use_short_range_ao;
	uint32_t use_lumen_reflections;
};
static_assert(sizeof(LumenCompositeParams) == 40);
static_assert(offsetof(LumenCompositeParams, prefilter_max_mip) == 12);
static_assert(offsetof(LumenCompositeParams, reflection_fade_length) == 24);
static_assert(offsetof(LumenCompositeParams, use_screen_probe_gather) == 28);
static_assert(offsetof(LumenCompositeParams, use_short_range_ao) == 32);
static_assert(offsetof(LumenCompositeParams, use_lumen_reflections) == 36);

struct CacheViewParams {
	Rect2i region;
	Rect2i output_region;
	uint32_t mode;
	uint32_t output_linear;
	uint32_t hi_res;
	LumenSurfaceCacheFeedback::Params feedback;
};
static_assert(sizeof(CacheViewParams) == 68);
static_assert(offsetof(CacheViewParams, mode) == 32);

bool is_surface_cache_view(DebugViewMode p_mode) {
	return p_mode >= DebugViewMode::LUMEN_OVERVIEW && p_mode <= DebugViewMode::LUMEN_MESH_CARDS;
}

#ifdef DEV_ENABLED
bool check_live_mesh_cache(const IndirectLightingInputs &p_inputs, String &r_report) {
	LumenMeshCardsCache cache(false);
	uint32_t empty_meshes = 0;
	constexpr uint32_t surface_mask = 2; // MASK_SURFACE in yutrel_rt_scene.cpp.
	for (const auto &instance : p_inputs.rt_scene.get_snapshot().instances) {
		if (!instance.active || !(instance.ray_mask & surface_mask) || cache.get_version(instance.mesh_rid)) {
			continue;
		}
		const RID mesh = instance.mesh_rid;
		const auto *data = cache.get_or_build(mesh, *p_inputs.material_bridge, {}, &p_inputs.rt_scene);
		if (!data || cache.get_version(mesh) != 1 || LumenMeshCardsBuilder::serialize(*data).is_empty() ||
				cache.get_or_build(mesh, *p_inputs.material_bridge, {}, &p_inputs.rt_scene) != data || cache.get_version(mesh) != 1) {
			r_report = "Live mesh cache build or reuse failed for RID " + itos(mesh.get_id());
			return false;
		}
		// This mesh-only query exercises the base materials, including meshes with no eligible surfaces.
		if (data->cards.is_empty()) {
			++empty_meshes;
		}
	}
	r_report += ", live meshes " + itos(cache.get_cached_count()) + " (" + itos(empty_meshes) + " without eligible triangles)";
	return true;
}

void run_l1_self_tests(const IndirectLightingInputs &p_inputs, bool &r_pending) {
	static String report;
	const bool live_scene_ready = p_inputs.material_bridge && p_inputs.rt_ready && p_inputs.render_data.instances &&
			p_inputs.render_data.instances->size() && p_inputs.rt_scene.get_snapshot().active_instance_count;
	if (report.is_empty()) {
		if (!LumenMeshCardsBuilder::run_self_tests(report)) {
			ERR_PRINT("L1 SELF TEST FAIL: " + report);
			r_pending = false;
			return;
		}
		if (!live_scene_ready) {
			print_line("L1 SELF TEST PASS: " + report + " (CPU fixtures)");
		}
	}
	// The editor can prepare an empty viewport before the first live scene.
	if (live_scene_ready) {
		if (check_live_mesh_cache(p_inputs, report)) {
			print_line("L1 SELF TEST PASS: " + report);
		} else {
			ERR_PRINT("L1 SELF TEST FAIL: " + report);
		}
		r_pending = false;
	}
}
#endif

} // namespace

LumenIndirectProvider::LumenIndirectProvider() {
	GLOBAL_DEF("rendering/yutrel/lumen/mesh_cards_disk_cache", true);
	mesh_cards_cache = std::make_unique<LumenMeshCardsCache>();
	YutrelViewportSettings::register_debug_view_section(TTRC("Lumen"), LUMEN_DEBUG_VIEWS);
}

bool LumenIndirectProvider::handles_debug_view(DebugViewMode p_mode) const {
	for (const DebugViewDescriptor &view : LUMEN_DEBUG_VIEWS) {
		if (view.mode == p_mode) {
			return true;
		}
	}
	return false;
}

LumenIndirectProvider::~LumenIndirectProvider() = default;

struct LumenIndirectProvider::SharedResources : public RefCounted {
	struct WorldUpdateKey {
		uint64_t frame = UINT64_MAX;
		RID scenario;
		uint64_t rt_revision = UINT64_MAX;
		int atlas_size = 0;
		bool compress = false;
		bool radiosity_enabled = false;
		uint64_t light_hash = 0;
		uint64_t sky_hash = 0;
		float diffuse_color_boost = 0.0f;
		float max_trace_distance = 0.0f;
		float update_speed = 0.0f;

		bool operator==(const WorldUpdateKey &p_other) const {
			return frame == p_other.frame && scenario == p_other.scenario && rt_revision == p_other.rt_revision &&
					atlas_size == p_other.atlas_size && compress == p_other.compress &&
					radiosity_enabled == p_other.radiosity_enabled && light_hash == p_other.light_hash &&
					sky_hash == p_other.sky_hash && diffuse_color_boost == p_other.diffuse_color_boost &&
					max_trace_distance == p_other.max_trace_distance && update_speed == p_other.update_speed;
		}
	};

	LumenScene lumen_scene;
	LumenSurfaceCache surface_cache;
	LumenSceneLighting scene_lighting;
	LumenRadiosity radiosity;
	bool cache_ready = false;
	WorldUpdateKey last_world_update;
	YutrelShaderProgram cache_view_shader;
	PipelineCacheRD cache_view_pipeline;
	YutrelShaderProgram composite_shader;
	PipelineCacheRD composite_pipeline;
	WorldGIBindings inactive;

	bool render_surface_cache_view(const IndirectLightingInputs &p_inputs) {
		if (!cache_ready || !p_inputs.rt_ready || !YutrelRayTracingScene::is_supported(7)) {
			return false;
		}
		if (refresh_shader(cache_view_shader, "lumen/lumen_visualize.slang")) {
			cache_view_pipeline.setup(cache_view_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, RD::PipelineColorBlendState::create_disabled());
		}
		const RID shader = cache_view_shader.get_shader();
		ERR_FAIL_COND_V(shader.is_null(), false);
		const auto &targets = p_inputs.targets;
		LumenSurfaceCacheFeedback &feedback = lumen_scene.get_feedback();
		if (!feedback.begin(targets.region.size, lumen_scene.page_count())) {
			return false;
		}
		const RID sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
		const RID set = UniformSetCacheRD::get_singleton()->get_cache(shader, 0,
				Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_inputs.frame_buffer),
				Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, lumen_scene.get_uniform_buffer()),
				Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, lumen_scene.get_mesh_buffer()),
				Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, lumen_scene.get_card_buffer()),
				Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, lumen_scene.get_page_buffer()),
				Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, lumen_scene.get_table_buffer()),
				Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, lumen_scene.get_instance_buffer()),
				Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, surface_cache.get_atlas(LumenSurfaceCache::ALBEDO)),
				Uniform(RD::UNIFORM_TYPE_TEXTURE, 8, surface_cache.get_atlas(LumenSurfaceCache::NORMAL)),
				Uniform(RD::UNIFORM_TYPE_TEXTURE, 9, surface_cache.get_atlas(LumenSurfaceCache::EMISSIVE)),
				Uniform(RD::UNIFORM_TYPE_TEXTURE, 10, surface_cache.get_atlas(LumenSurfaceCache::DEPTH)),
				Uniform(RD::UNIFORM_TYPE_SAMPLER, 11, sampler),
				Uniform(RD::UNIFORM_TYPE_TEXTURE, 12, surface_cache.get_direct_lighting()),
				Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 13, feedback.get_allocator()),
				Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 14, feedback.get_feedback()),
				Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 15, feedback.get_last_used(false)),
				Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 16, feedback.get_last_used(true)),
				Uniform(RD::UNIFORM_TYPE_TEXTURE, 17, surface_cache.get_final_lighting()),
				Uniform(RD::UNIFORM_TYPE_TEXTURE, 18, surface_cache.get_indirect_lighting()));
		const RID rt_set = p_inputs.rt_scene.get_uniform_set(shader);
		ERR_FAIL_COND_V(set.is_null() || rt_set.is_null(), false);
		const CacheViewParams params = { targets.region, targets.output_region, uint32_t(p_inputs.debug_view), targets.output_linear, 1, feedback.get_params(lumen_scene.get_update_frame_index()) };
		draw_fullscreen("Lumen Surface Cache Visualize", Color(0.55, 0.7, 0.9), targets.output_region, targets.output_framebuffer,
				cache_view_pipeline, set, &params, sizeof(params), false, rt_set);
		return feedback.submit();
	}

	WorldGIBindings get_inactive_bindings() {
		RD *rd = RD::get_singleton();
		if (inactive.uniform_buffer.is_null()) {
			Vector<uint8_t> zero;
			zero.resize(WorldGIBindings::UNIFORM_BUFFER_SIZE);
			zero.fill(0);
			inactive.uniform_buffer = rd->uniform_buffer_create(WorldGIBindings::UNIFORM_BUFFER_SIZE, zero);
			ERR_FAIL_COND_V(inactive.uniform_buffer.is_null(), WorldGIBindings());
			rd->set_resource_name(inactive.uniform_buffer, "Lumen Inactive World GI");
		}
		if (inactive.textures[0].is_null()) {
			RD::TextureFormat format;
			format.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
			format.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
			format.width = format.height = format.array_layers = 1;
			format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
			const RID atlas = rd->texture_create(format, {}, { Vector<uint8_t>{ 0, 0, 0, 0 } });
			ERR_FAIL_COND_V(atlas.is_null(), WorldGIBindings());
			rd->set_resource_name(atlas, "Lumen Inactive World GI Atlas");
			for (RID &texture : inactive.textures) {
				texture = atlas;
			}
		}
		return inactive;
	}

	~SharedResources() override {
		for (RID rid : { inactive.uniform_buffer, inactive.textures[0] }) {
			if (rid.is_valid()) {
				RD::get_singleton()->free_rid(rid);
			}
		}
	}
};

Ref<LumenIndirectProvider::SharedResources> LumenIndirectProvider::_acquire_scenario_world(RID p_scenario) {
	for (auto it = scenario_worlds.begin(); it;) {
		auto entry = it;
		++it;
		if (entry->key != p_scenario && (!entry->value.is_valid() || !ObjectDB::get_instance(entry->value))) {
			scenario_worlds.remove(entry);
		}
	}
	return acquire_indirect_resources<SharedResources>(scenario_worlds[p_scenario]);
}

struct LumenIndirectProvider::Resources : public RefCounted {
	RID bound_scenario;
	Ref<SharedResources> shared;
	LumenRadianceCache radiance_cache;
	LumenScreenProbeGather screen_probe_gather;
	LumenShortRangeAO short_range_ao;
	LumenReflections reflections;
	LumenTranslucencyVolume translucency_volume;

	TransparentIndirectExtension prepare(const IndirectLightingInputs &p_inputs, bool p_lighting, LumenMeshCardsCache &p_mesh_cards_cache);

	~Resources() override {
		if (shared.is_valid()) {
			shared->lumen_scene.unregister_view(uint64_t(get_instance_id()));
		}
	}

	void disable_gather() {
		screen_probe_gather.disable();
		short_range_ao.disable();
		reflections.disable();
	}
};

std::unique_ptr<IndirectLightingProvider::History> LumenIndirectProvider::create_history() const {
	return std::make_unique<History>();
}

LumenIndirectProvider::History::~History() = default;

void LumenIndirectProvider::History::begin_frame(const IndirectLightingInputs &p_inputs) {
	if (p_inputs.debug_view == DebugViewMode::PATH_TRACER) {
		clear();
	}
}

void LumenIndirectProvider::History::clear() {
	resources.unref();
}

IndirectLightingRequirements LumenIndirectProvider::get_requirements(const IndirectLightingInputs &p_inputs) const {
	const bool lighting = p_inputs.is_lighting_view() || handles_debug_view(p_inputs.debug_view);
	IndirectLightingRequirements requirements;
	requirements.rt_scene = requirements.sky = requirements.hzb = requirements.frame_history = lighting;
	if (p_inputs.has_transparent_draws && p_inputs.is_lighting_view() && p_inputs.environment.lumen.translucency_volume_enabled) {
		requirements.transparent_rt_textures = LumenTranslucencyVolume::RT_SAMPLED_IMAGES;
	}
	return requirements;
}

IndirectLightingOutputs LumenIndirectProvider::prepare_indirect(IndirectLightingProvider::History &r_history, const IndirectLightingInputs &p_inputs,
		const IndirectLightingRequirements &p_requirements, IndirectGeometryPreparer) {
#ifdef DEV_ENABLED
	static bool self_tests_pending = OS::get_singleton()->get_environment("YUTREL_LUMEN_L1_SELF_TEST") == "1";
	if (unlikely(self_tests_pending)) {
		run_l1_self_tests(p_inputs, self_tests_pending);
	}
#endif
	IndirectLightingOutputs outputs;
	// The generic viewport debug shader always binds these two screen-space textures.
	outputs.ao_texture = TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	outputs.rt_reflection_texture = TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_TRANSPARENT);
	History &history = static_cast<History &>(r_history);
	const bool lighting = p_requirements.needs_rt_scene();
	const RID scenario = YutrelRayTracingScene::get_scenario(p_inputs.render_data);
	if (lighting) {
		if (history.resources.is_null()) {
			history.resources.instantiate();
		}
		Resources &view = *history.resources.ptr();
		if (view.shared.is_null() || view.bound_scenario != scenario) {
			if (view.shared.is_valid()) {
				view.shared->lumen_scene.unregister_view(uint64_t(view.get_instance_id()));
				view.disable_gather();
				view.radiance_cache.disable();
				view.translucency_volume.disable();
				view.shared.unref();
			}
			view.shared = _acquire_scenario_world(scenario);
			view.bound_scenario = scenario;
		}
	} else if (history.resources.is_null() || history.resources->bound_scenario != scenario) {
		history.clear();
		return outputs;
	}

	outputs.transparent_indirect = history.resources->prepare(p_inputs, lighting, *mesh_cards_cache);
	if (p_inputs.has_transparent_draws && p_inputs.is_lighting_view() && !outputs.transparent_indirect.is_valid()) {
		outputs.world_gi = history.resources->shared->get_inactive_bindings();
	}
	return outputs;
}

TransparentIndirectExtension LumenIndirectProvider::Resources::prepare(const IndirectLightingInputs &p_inputs, bool p_lighting, LumenMeshCardsCache &p_mesh_cards_cache) {
	SharedResources &resources = *shared.ptr();
	LumenScreenProbeGather &gather = screen_probe_gather;
	const bool radiance_cache_enabled = p_inputs.environment.lumen.radiance_cache_enabled && YutrelRayTracingScene::is_supported(8);
	if (!radiance_cache_enabled || (!p_lighting && p_inputs.reset)) {
		radiance_cache.disable();
	}
	const bool want_translucency = p_inputs.has_transparent_draws && p_inputs.is_lighting_view() && p_inputs.environment.lumen.translucency_volume_enabled;
	if (!want_translucency) {
		translucency_volume.disable();
	}
	const bool radiosity_enabled = p_inputs.environment.lumen.radiosity_enabled && YutrelRayTracingScene::is_supported(8);
	if (!radiosity_enabled && !resources.radiosity.disable(resources.surface_cache)) {
		disable_gather();
		radiance_cache.disable();
		resources.cache_ready = false;
		resources.last_world_update = {};
		translucency_volume.disable();
		return {};
	}
	if (!p_lighting) {
		if (p_inputs.reset) {
			disable_gather();
		} else if (!p_inputs.environment.lumen.reflections_enabled || p_inputs.environment.lumen.reflection_max_roughness <= 0.0f) {
			reflections.disable();
		}
		return {};
	}
	const uint64_t view_id = uint64_t(get_instance_id());
	const uint64_t engine_frame = RendererCompositor::get_singleton()->get_frame_number();
	const bool is_new_view = resources.lumen_scene.register_view(view_id, bound_scenario, p_inputs, engine_frame);
	if (!p_inputs.rt_ready || !p_inputs.material_bridge) {
		resources.cache_ready = false;
		resources.last_world_update = {};
	} else {
		uint64_t sky_hash = hash_djb2_one_64(p_inputs.ibl_ready ? p_inputs.ibl_pass.get_bake_input_hash() : 0);
		sky_hash = rt_hash_bytes(sky_hash, &p_inputs.sky_params, sizeof(p_inputs.sky_params));
		const SharedResources::WorldUpdateKey world_key = {
			engine_frame,
			bound_scenario,
			p_inputs.rt_scene.get_snapshot().delta.revision,
			p_inputs.environment.lumen.surface_cache_atlas_size,
			p_inputs.environment.lumen.surface_cache_compress,
			radiosity_enabled,
			p_inputs.light_snapshot.combined_hash,
			sky_hash,
			p_inputs.environment.lumen.diffuse_color_boost,
			p_inputs.environment.lumen.max_trace_distance,
			p_inputs.environment.lumen.scene_lighting_update_speed,
		};
		const bool reuse_world_update = resources.cache_ready && !is_new_view && bound_scenario.is_valid() && world_key == resources.last_world_update;
		if (!reuse_world_update) {
			resources.cache_ready = false;
			resources.lumen_scene.update(p_inputs, p_mesh_cards_cache, view_id);
			resources.cache_ready = resources.surface_cache.update_and_capture(p_inputs, resources.lumen_scene);
			if (resources.cache_ready) {
				resources.cache_ready = (!radiosity_enabled || resources.radiosity.prepare(resources.surface_cache, resources.lumen_scene.get_atlas_size())) &&
						resources.scene_lighting.render(p_inputs, resources.lumen_scene, resources.surface_cache, radiosity_enabled, resources.radiosity.is_history_valid());
				if (resources.cache_ready && radiosity_enabled) {
					resources.cache_ready = resources.radiosity.render(p_inputs, resources.lumen_scene, resources.surface_cache, resources.scene_lighting);
				}
			}
			if (resources.cache_ready) {
				resources.last_world_update = world_key;
			} else {
				resources.last_world_update = {};
				resources.lumen_scene.invalidate_cache();
			}
		}
	}
	if (resources.cache_ready && YutrelRayTracingScene::is_supported(8)) {
		const bool tv_prepared = want_translucency && translucency_volume.prepare_frame(p_inputs, resources.surface_cache);
		bool gathered = gather.trace(p_inputs, resources.lumen_scene, resources.surface_cache, radiance_cache, radiance_cache_enabled, tv_prepared ? &translucency_volume : nullptr);
		if (gathered) {
			gathered = gather.filter(p_inputs, resources.surface_cache);
		} else if (radiance_cache_enabled && !gather.has_updated_radiance_cache()) {
			const bool updated = radiance_cache.begin_mark(p_inputs, resources.lumen_scene, resources.surface_cache) && radiance_cache.mark_from_depth(p_inputs) &&
					(!tv_prepared || translucency_volume.mark_radiance_probes(p_inputs, radiance_cache)) &&
					radiance_cache.update_after_mark(p_inputs, resources.lumen_scene, resources.surface_cache);
			if (!updated) {
				radiance_cache.disable();
			}
		}
		if (gathered) {
			RID raw_short_range_ao;
			if (p_inputs.environment.lumen.short_range_ao_enabled && short_range_ao.compute(p_inputs, gather.get_outputs()->downsample_factor)) {
				raw_short_range_ao = short_range_ao.get_raw_bent_normal();
			} else {
				short_range_ao.disable();
			}
			gathered = gather.integrate_and_temporal(p_inputs, resources.surface_cache, raw_short_range_ao, false);
		}
		if (!gathered) {
			disable_gather();
		}
		const auto &settings = p_inputs.environment.lumen;
		if ((tv_prepared && !p_inputs.has_opaque_draws) || !settings.reflections_enabled || settings.reflection_max_roughness <= 0.0f ||
				!reflections.render(p_inputs, resources.lumen_scene, resources.surface_cache, radiance_cache,
						radiance_cache_enabled && radiance_cache.is_history_valid(), !is_surface_cache_view(p_inputs.debug_view))) {
			reflections.disable();
		}
		const bool rc_ready = radiance_cache_enabled && radiance_cache.is_history_valid();
		if (tv_prepared && translucency_volume.render(p_inputs, resources.lumen_scene, resources.surface_cache, radiance_cache, rc_ready)) {
			return translucency_volume.get_transparent_indirect(radiance_cache, rc_ready, resources.lumen_scene);
		}
	} else {
		translucency_volume.disable();
		disable_gather();
		radiance_cache.disable();
	}
	return {};
}

void LumenIndirectProvider::composite_opaque(const IndirectLightingProvider::History &p_history, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &) {
	const History &history = static_cast<const History &>(p_history);
	if (history.resources.is_null() || !p_inputs.has_opaque_draws ||
			(!p_inputs.is_lighting_view() && !handles_debug_view(p_inputs.debug_view))) {
		return;
	}
	SharedResources &resources = *history.resources->shared.ptr();
	LumenScreenProbeGather &gather = history.resources->screen_probe_gather;
	const bool use_spg = gather.has_indirect_lighting();
	const LumenReflections &reflections = history.resources->reflections;
	const bool use_refl = use_spg && reflections.is_ready();
	const bool use_srao = use_spg && gather.should_apply_short_range_ao_in_composite();
	if (!use_spg && !p_inputs.ibl_ready) {
		return;
	}
	if (refresh_shader(resources.composite_shader, "lumen/lumen_composite.slang")) {
		RD::PipelineColorBlendState blend = RD::PipelineColorBlendState::create_disabled();
		auto &attachment = blend.attachments.write[0];
		attachment.enable_blend = true;
		attachment.src_color_blend_factor = RD::BLEND_FACTOR_ONE;
		attachment.dst_color_blend_factor = RD::BLEND_FACTOR_ONE;
		attachment.write_a = false;
		resources.composite_pipeline.setup(resources.composite_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, blend);
	}
	const RID shader = resources.composite_shader.get_shader();
	ERR_FAIL_COND(shader.is_null());
	const YutrelPipelineTargets &targets = p_inputs.targets;
	TextureStorage *textures = TextureStorage::get_singleton();
	const RID black = textures->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	const RID sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	// SPG can composite emissive and bounced lighting while the sky bake is unavailable.
	const RID sky = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_prefilter_cubemap() : textures->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_CUBEMAP_BLACK);
	const RID sky_sh = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_sh_buffer() : gather.get_outputs()->brdf_pdf_sh;
	const RID short_range_ao = use_srao ? gather.get_short_range_ao() : gather.get_inactive_short_range_ao();
	ERR_FAIL_COND(short_range_ao.is_null());
	const RID set = UniformSetCacheRD::get_singleton()->get_cache(shader, 0,
			Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_inputs.frame_buffer),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, targets.gbuffer_a),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, targets.gbuffer_b),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, targets.gbuffer_c),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, targets.scene_depth),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_inputs.dfg_lut),
			Uniform(RD::UNIFORM_TYPE_SAMPLER, 6, sampler),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, sky),
			Uniform(RD::UNIFORM_TYPE_SAMPLER, 8, p_inputs.ibl_ready ? p_inputs.ibl_pass.get_cube_sampler() : sampler),
			Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, sky_sh),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 10, use_spg ? gather.get_diffuse_indirect() : black),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 11, use_spg ? gather.get_rough_specular_indirect() : black),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 12, short_range_ao),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 13, use_refl ? reflections.get_specular_indirect() : black),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 14, targets.gbuffer_d));
	const YutrelLumenSettings &settings = p_inputs.environment.lumen;
	const LumenCompositeParams params = { p_inputs.sky_params, IBLPass::get_prefilter_max_mip(), settings.indirect_intensity, settings.reflection_max_roughness, settings.reflection_fade_length, use_spg, use_srao, use_refl };
	draw_fullscreen("Yutrel Lumen Composite", Color(0.25, 0.7, 0.85), targets.region, targets.lighting_framebuffer, resources.composite_pipeline, set, &params, sizeof(params));
}

bool LumenIndirectProvider::render_debug_view(const IndirectLightingProvider::History &p_history, const IndirectLightingInputs &p_inputs) {
	const History &history = static_cast<const History &>(p_history);
	if (!handles_debug_view(p_inputs.debug_view) || history.resources.is_null()) {
		return false;
	}
	SharedResources &resources = *history.resources->shared.ptr();
	if (p_inputs.debug_view == DebugViewMode::LUMEN_REFLECTIONS) {
		return history.resources->reflections.render_debug_view(p_inputs);
	}
	if (p_inputs.debug_view == DebugViewMode::LUMEN_SCREEN_PROBES) {
		return resources.cache_ready && history.resources->screen_probe_gather.render_debug_view(p_inputs);
	}
	if (p_inputs.debug_view == DebugViewMode::LUMEN_SHORT_RANGE_AO) {
		LumenScreenProbeGather &gather = history.resources->screen_probe_gather;
		if (!resources.cache_ready || !gather.has_indirect_lighting()) {
			return false;
		}
		const bool enabled = gather.has_short_range_ao();
		const RID bent_normal = enabled ? gather.get_short_range_ao() : gather.get_inactive_short_range_ao();
		ERR_FAIL_COND_V(bent_normal.is_null(), false);
		return history.resources->short_range_ao.render_debug_view(p_inputs, bent_normal, enabled);
	}
	if (p_inputs.debug_view == DebugViewMode::LUMEN_RADIANCE_CACHE) {
		return resources.cache_ready && history.resources->radiance_cache.render_debug_view(p_inputs);
	}
	if (is_surface_cache_view(p_inputs.debug_view)) {
		return resources.render_surface_cache_view(p_inputs);
	}
	return false;
}

void LumenIndirectProvider::draw_debug_overlay(const IndirectLightingProvider::History &, const IndirectLightingInputs &, const IndirectLightingOutputs &) {
	// Card and probe overlays become available with their respective caches.
}

} // namespace RendererSceneRenderImplementation
