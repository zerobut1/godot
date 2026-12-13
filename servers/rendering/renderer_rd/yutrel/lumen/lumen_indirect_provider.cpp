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

#include "lumen_blue_noise.h"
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
#include "servers/rendering/renderer_rd/yutrel/light_snapshot.h"
#include "servers/rendering/renderer_rd/yutrel/passes/ibl_pass.h"
#include "servers/rendering/renderer_rd/yutrel/ray_tracing_scene.h"
#include "servers/rendering/rendering_server_globals.h"

#ifdef DEV_ENABLED
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#endif

namespace yutrel {

namespace {

using Uniform = RD::Uniform;
using TextureStorage = RendererRD::TextureStorage;

static_assert(LumenSettings{}.surface_cache_atlas_size == LumenConstants::DEFAULT_ATLAS_SIZE);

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
	SkyParams sky;
	float prefilter_max_mip;
	float indirect_intensity;
	float reflection_max_roughness;
	float reflection_fade_length;
	uint32_t use_screen_probe_gather;
	uint32_t use_short_range_ao;
	uint32_t use_lumen_reflections;
	uint32_t sp_view_size[2];
	uint32_t sp_atlas_size[2];
	uint32_t sp_downsample_factor;
	uint32_t sp_frame_index_mod8;
};
static_assert(sizeof(LumenCompositeParams) == 64);
static_assert(offsetof(LumenCompositeParams, prefilter_max_mip) == 12);
static_assert(offsetof(LumenCompositeParams, reflection_fade_length) == 24);
static_assert(offsetof(LumenCompositeParams, use_screen_probe_gather) == 28);
static_assert(offsetof(LumenCompositeParams, use_short_range_ao) == 32);
static_assert(offsetof(LumenCompositeParams, use_lumen_reflections) == 36);
static_assert(offsetof(LumenCompositeParams, sp_view_size) == 40);
static_assert(offsetof(LumenCompositeParams, sp_atlas_size) == 48);
static_assert(offsetof(LumenCompositeParams, sp_downsample_factor) == 56);
static_assert(offsetof(LumenCompositeParams, sp_frame_index_mod8) == 60);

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
	constexpr uint32_t surface_mask = 2; // MASK_SURFACE in ray_tracing_scene.cpp.
	for (const auto &instance : p_inputs.rt_scene.get_snapshot().instances) {
		if (!instance.active || instance.is_dynamic_skinned || !(instance.ray_mask & surface_mask) || cache.get_version(instance.mesh_rid)) {
			continue;
		}
		const RID mesh = instance.mesh_rid;
		const auto *data = cache.get_or_build(mesh, *p_inputs.material_system, {}, &p_inputs.rt_scene);
		if (!data || cache.get_version(mesh) != 1 || LumenMeshCardsBuilder::serialize(*data).is_empty() ||
				cache.get_or_build(mesh, *p_inputs.material_system, {}, &p_inputs.rt_scene) != data || cache.get_version(mesh) != 1) {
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
	const bool live_scene_ready = p_inputs.material_system && p_inputs.rt_ready && p_inputs.render_data.instances &&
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
	blue_noise = std::make_unique<LumenBlueNoise>();
	ViewportSettings::register_debug_view_section(TTRC("Lumen"), LUMEN_DEBUG_VIEWS);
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
	ShaderProgram cache_view_shader;
	PipelineCacheRD cache_view_pipeline;
	LightingPipeline composite[2];
	WorldGIBindings inactive;

	bool render_surface_cache_view(const IndirectLightingInputs &p_inputs) {
		if (!cache_ready || !p_inputs.rt_ready || !RayTracingScene::is_supported(7)) {
			return false;
		}
		if (refresh_shader(cache_view_shader, "lumen/lumen_visualize.slang", false, {}, 0)) {
			cache_view_pipeline.setup(cache_view_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, RD::PipelineColorBlendState::create_disabled());
		}
		const RID shader = cache_view_shader.get_shader();
		ERR_FAIL_COND_V(shader.is_null(), false);
		const auto &targets = p_inputs.targets;
		LumenSurfaceCacheFeedback &feedback = lumen_scene.get_feedback();
		if (!feedback.begin(targets.region.size, lumen_scene.page_count())) {
			return false;
		}
		const Uniform view_uniforms[] = {
			Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_inputs.frame_buffer),
			Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, feedback.get_allocator()),
			Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, feedback.get_feedback()),
			Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, feedback.get_last_used(false)),
			Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, feedback.get_last_used(true)),
		};
		const RID rt_set = p_inputs.rt_scene.get_uniform_set(shader);
		const RID cache_set = surface_cache.get_read_uniform_set(shader, lumen_scene);
		ERR_FAIL_COND_V(rt_set.is_null() || cache_set.is_null(), false);
		const CacheViewParams params = { targets.region, targets.output_region, uint32_t(p_inputs.debug_view), targets.output_linear, 1, feedback.get_params(lumen_scene.get_update_frame_index()) };
		draw_fullscreen_push("Lumen Surface Cache Visualize", Color(0.55, 0.7, 0.9), targets.output_region, targets.output_framebuffer,
				cache_view_pipeline, view_uniforms, &params, sizeof(params), false, rt_set, cache_set);
		return feedback.submit(lumen_scene.get_card_mapping_generation());
	}

	WorldGIBindings get_inactive_bindings() {
		if (inactive.uniform_buffer.is_valid() && inactive.textures[0].is_valid()) {
			return inactive;
		}
		const ScopedGpuLabel init_label("Lumen Fallback Init");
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

Ref<LumenIndirectProvider::SharedResources> LumenIndirectProvider::_acquire_scenario_world(const SharedWorldKey &p_world_key) {
	for (auto it = scenario_worlds.begin(); it;) {
		auto entry = it;
		++it;
		if (entry->key != p_world_key && (!entry->value.is_valid() || !ObjectDB::get_instance(entry->value))) {
			scenario_worlds.remove(entry);
		}
	}
	return acquire_indirect_resources<SharedResources>(scenario_worlds[p_world_key]);
}

struct LumenIndirectProvider::Resources : public RefCounted {
	SharedWorldKey bound_world;
	RID bound_scenario;
	Ref<SharedResources> shared;
	LumenRadianceCache radiance_cache;
	LumenScreenProbeGather screen_probe_gather;
	LumenShortRangeAO short_range_ao;
	LumenReflections reflections;
	LumenTranslucencyVolume translucency_volume;
	bool has_prev_global_lighting = false;
	float prev_sky_brightness = 0.0f;
	float prev_dir_brightness = 0.0f;
	SkyMode prev_sky_mode = SkyMode::CONSTANT_COLOR;
	uint64_t prev_panorama_hash = 0;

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
	if ((p_inputs.has_transparent_draws || p_inputs.wants_volumetric_indirect) && p_inputs.is_lighting_view() && p_inputs.environment.lumen.translucency_volume_enabled) {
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
	const RayTracingScene::WorldKey rt_world_key = RayTracingScene::get_world_key(p_inputs.render_data);
	const SharedWorldKey shared_key = {
		rt_world_key.first,
		rt_world_key.second,
		p_inputs.environment.lumen.surface_cache_atlas_size,
		p_inputs.environment.lumen.surface_cache_compress,
	};
	if (lighting) {
		if (history.resources.is_null()) {
			history.resources.instantiate();
		}
		Resources &view = *history.resources.ptr();
		if (view.shared.is_null() || view.bound_world != shared_key) {
			if (view.shared.is_valid()) {
				view.shared->lumen_scene.unregister_view(uint64_t(view.get_instance_id()));
				view.disable_gather();
				view.radiance_cache.disable();
				view.translucency_volume.disable();
				view.shared.unref();
			}
			view.shared = _acquire_scenario_world(shared_key);
			view.bound_world = shared_key;
			view.bound_scenario = RayTracingScene::get_scenario(p_inputs.render_data);
			view.has_prev_global_lighting = false;
		}
	} else if (history.resources.is_null() || history.resources->bound_world != shared_key) {
		history.clear();
		return outputs;
	}

	IndirectLightingInputs lumen_inputs = p_inputs;
	if (lighting) {
		lumen_inputs.blue_noise = blue_noise->get_texture();
		ERR_FAIL_COND_V(lumen_inputs.blue_noise.is_null(), outputs);
	}
	outputs.transparent_indirect = history.resources->prepare(lumen_inputs, lighting, *mesh_cards_cache);
	if (history.resources->reflections.is_ready()) {
		outputs.specular_hit_distance = history.resources->reflections.get_specular_hit_distance();
		outputs.specular_hit_in_alpha = false;
	}
	LumenScreenProbeGather &gather = history.resources->screen_probe_gather;
	const bool use_spg = gather.has_indirect_lighting();
	const bool use_refl = use_spg && history.resources->reflections.is_ready();
	const bool use_srao = use_spg && gather.should_apply_short_range_ao_in_composite();
	if (use_spg) {
		outputs.forward_indirect.diffuse_indirect = gather.get_diffuse_indirect();
		outputs.forward_indirect.rough_specular_indirect = gather.get_rough_specular_indirect();
		outputs.forward_indirect.use_lumen_diffuse = true;
		outputs.forward_indirect.indirect_intensity = p_inputs.environment.lumen.indirect_intensity;
		outputs.forward_indirect.reflection_max_roughness = p_inputs.environment.lumen.reflection_max_roughness;
		outputs.forward_indirect.reflection_fade_length = p_inputs.environment.lumen.reflection_fade_length;
	}
	if (use_refl) {
		outputs.forward_indirect.specular_indirect = history.resources->reflections.get_specular_indirect();
		outputs.forward_indirect.use_lumen_specular = true;
	}
	if (use_srao) {
		outputs.forward_indirect.short_range_ao = gather.get_short_range_ao();
		outputs.forward_indirect.use_lumen_srao = true;
	}
	if (p_inputs.has_transparent_draws && p_inputs.is_lighting_view() && !outputs.transparent_indirect.is_valid()) {
		outputs.world_gi = history.resources->shared->get_inactive_bindings();
	}
	return outputs;
}

TransparentIndirectExtension LumenIndirectProvider::Resources::prepare(const IndirectLightingInputs &p_inputs, bool p_lighting, LumenMeshCardsCache &p_mesh_cards_cache) {
	SharedResources &resources = *shared.ptr();
	LumenScreenProbeGather &gather = screen_probe_gather;
	const bool radiance_cache_enabled = p_inputs.environment.lumen.radiance_cache_enabled && RayTracingScene::is_supported(8);
	if (!radiance_cache_enabled || (!p_lighting && p_inputs.reset)) {
		radiance_cache.disable();
	}
	const bool want_translucency = (p_inputs.has_transparent_draws || p_inputs.wants_volumetric_indirect) && p_inputs.is_lighting_view() && p_inputs.environment.lumen.translucency_volume_enabled;
	if (!want_translucency) {
		translucency_volume.disable();
	}
	const bool radiosity_enabled = p_inputs.environment.lumen.radiosity_enabled && RayTracingScene::is_supported(8);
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
	if (!p_inputs.rt_ready || !p_inputs.material_system) {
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
			RENDER_TIMESTAMP("Yutrel Lumen Surface Cache");
			resources.lumen_scene.update(p_inputs, p_mesh_cards_cache, view_id);
			resources.cache_ready = resources.surface_cache.update_and_capture(p_inputs, resources.lumen_scene);
			if (resources.cache_ready) {
				RENDER_TIMESTAMP("Yutrel Lumen Scene Lighting");
				resources.cache_ready = (!radiosity_enabled || resources.radiosity.prepare(resources.surface_cache, resources.lumen_scene.get_atlas_size())) &&
						resources.scene_lighting.render(p_inputs, resources.lumen_scene, resources.surface_cache, radiosity_enabled, resources.radiosity.is_history_valid());
				if (resources.cache_ready && radiosity_enabled) {
					RENDER_TIMESTAMP("Yutrel Lumen Radiosity");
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
	if (resources.cache_ready && RayTracingScene::is_supported(8)) {
		// Match UE 5.8.4 LumenSceneRendering.cpp:2489-2538: detect global sky/directional lighting cuts (>4x or <0.25x)
		// and invalidate SPG, Radiance Cache, Reflections, and Translucency Volume history immediately.
		float sky_brightness = 0.0f;
		// A moving cloud layer changes the IBL every frame, even over a fixed
		// panorama. Only replacing or editing the panorama is an HDRI cut.
		const uint64_t panorama_hash = p_inputs.ibl_ready && p_inputs.environment.sky_mode == SkyMode::HDRI ?
				hash_djb2_one_64(p_inputs.environment.sky_texture_rid.get_id(), p_inputs.environment.sky_texture_revision) : 0;
		if (p_inputs.ibl_ready) {
			const float sky_intensity = MAX(p_inputs.sky_params.intensity, 0.0f);
			if (p_inputs.environment.sky_mode == SkyMode::CONSTANT_COLOR) {
				const Color &c = p_inputs.environment.linear_sky_color;
				sky_brightness = sky_intensity * MAX(c.r, MAX(c.g, MAX(c.b, 0.0f)));
			} else {
				sky_brightness = sky_intensity;
			}
		}
		float dir_brightness = 0.0f;
		for (const DirectionalLightItem &dl : p_inputs.light_snapshot.directional_lights) {
			dir_brightness = MAX(dir_brightness, MAX(dl.params.radiance[0], MAX(dl.params.radiance[1], MAX(dl.params.radiance[2], 0.0f))));
		}
		bool global_lighting_cut = false;
		if (has_prev_global_lighting) {
			const float sky_ratio = MAX(prev_sky_brightness, 1e-5f) / MAX(sky_brightness, 1e-5f);
			const float dir_ratio = MAX(prev_dir_brightness, 1e-5f) / MAX(dir_brightness, 1e-5f);
			// Mode switches and HDRI texture changes force an immediate cut; smooth ATMOSPHERE
			// sun movement relies on the >4x / <0.25x brightness cut above so Time-of-Day stays stable.
			const bool sky_content_changed = p_inputs.environment.sky_mode != prev_sky_mode || panorama_hash != prev_panorama_hash;
			if (sky_ratio > 4.0f || sky_ratio < 0.25f || dir_ratio > 4.0f || dir_ratio < 0.25f || sky_content_changed) {
				global_lighting_cut = true;
			}
		}
		has_prev_global_lighting = true;
		prev_sky_brightness = sky_brightness;
		prev_dir_brightness = dir_brightness;
		prev_sky_mode = p_inputs.environment.sky_mode;
		prev_panorama_hash = panorama_hash;

		IndirectLightingInputs view_inputs = p_inputs;
		if (global_lighting_cut) {
			view_inputs.reset = true;
		}

		const bool tv_prepared = want_translucency && translucency_volume.prepare_frame(view_inputs, resources.surface_cache);
		bool gathered = gather.trace(view_inputs, resources.lumen_scene, resources.surface_cache, radiance_cache, radiance_cache_enabled, tv_prepared ? &translucency_volume : nullptr);
		if (gathered) {
			gathered = gather.filter(view_inputs, resources.surface_cache);
		} else if (radiance_cache_enabled && !gather.has_updated_radiance_cache()) {
			RENDER_TIMESTAMP("Yutrel Lumen Radiance Cache");
			const bool updated = radiance_cache.begin_mark(view_inputs, resources.lumen_scene, resources.surface_cache) && radiance_cache.mark_from_depth(view_inputs) &&
					(!tv_prepared || translucency_volume.mark_radiance_probes(view_inputs, radiance_cache)) &&
					radiance_cache.update_after_mark(view_inputs, resources.lumen_scene, resources.surface_cache);
			if (!updated) {
				radiance_cache.disable();
			}
		}
		if (gathered) {
			RID raw_short_range_ao;
			Size2i raw_srao_size;
			uint32_t raw_srao_downsample = 1;
			if (view_inputs.environment.lumen.short_range_ao_enabled) {
				RENDER_TIMESTAMP("Yutrel Lumen Short Range AO");
				if (short_range_ao.compute(view_inputs, gather.get_outputs()->downsample_factor, LumenConstants::SRAO_DOWNSAMPLE_FACTOR)) {
					raw_short_range_ao = short_range_ao.get_raw_bent_normal();
					raw_srao_size = short_range_ao.get_raw_size();
					raw_srao_downsample = short_range_ao.get_downsample_factor();
				} else {
					short_range_ao.disable();
				}
			} else {
				short_range_ao.disable();
			}
			gathered = gather.integrate_and_temporal(view_inputs, resources.surface_cache, raw_short_range_ao, false, raw_srao_size, raw_srao_downsample);
		}
		if (!gathered) {
			disable_gather();
		}
		const auto &settings = view_inputs.environment.lumen;
		if ((tv_prepared && !view_inputs.has_opaque_draws) || !settings.reflections_enabled || settings.reflection_max_roughness <= 0.0f ||
				!reflections.render(view_inputs, resources.lumen_scene, resources.surface_cache, radiance_cache,
						radiance_cache_enabled && radiance_cache.is_history_valid(), !is_surface_cache_view(view_inputs.debug_view),
						view_inputs.bypass_reflection_denoiser)) {
			reflections.disable();
		}
		const bool rc_ready = radiance_cache_enabled && radiance_cache.is_history_valid();
		if (tv_prepared) {
			RENDER_TIMESTAMP("Yutrel Lumen Translucency Volume");
			if (translucency_volume.render(view_inputs, resources.lumen_scene, resources.surface_cache, radiance_cache, rc_ready)) {
				return translucency_volume.get_transparent_indirect(radiance_cache, rc_ready, resources.lumen_scene);
			}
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
	const SceneTextures &targets = p_inputs.targets;
	const bool split = targets.sss_lighting_framebuffer.is_valid();
	const RID shader = resources.composite[split].prepare("lumen/lumen_composite.slang", split, nullptr, true, "vertex_main", 0);
	ERR_FAIL_COND(shader.is_null());
	TextureStorage *textures = TextureStorage::get_singleton();
	const RID black = textures->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	const RID sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	// SPG can composite emissive and bounced lighting while the sky bake is unavailable.
	const RID sky = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_prefilter_cubemap() : textures->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_CUBEMAP_BLACK);
	const RID sky_sh = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_sh_buffer() : gather.get_outputs()->brdf_pdf_sh;
	const RID short_range_ao = use_srao ? gather.get_short_range_ao() : gather.get_inactive_short_range_ao();
	ERR_FAIL_COND(short_range_ao.is_null());
	const LumenScreenProbeGather::Outputs *spg_outputs = use_spg ? gather.get_outputs() : nullptr;
	const RID sp_probe_pos = (spg_outputs && spg_outputs->screen_probe_world_position.is_valid()) ? spg_outputs->screen_probe_world_position : black;
	const RID sp_sh_ambient = (spg_outputs && gather.get_sh_ambient().is_valid()) ? gather.get_sh_ambient() : black;
	const RID sp_sh_directional = (spg_outputs && gather.get_sh_directional().is_valid()) ? gather.get_sh_directional() : black;
	const Uniform composite_uniforms[] = {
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
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 14, targets.gbuffer_d),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 15, sp_probe_pos),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 16, sp_sh_ambient),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 17, sp_sh_directional),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 18, use_spg ? gather.get_backface_diffuse_indirect() : black),
	};
	const LumenSettings &settings = p_inputs.environment.lumen;
	const LumenCompositeParams params = {
		p_inputs.sky_params,
		IBLPass::get_prefilter_max_mip(),
		settings.indirect_intensity,
		settings.reflection_max_roughness,
		settings.reflection_fade_length,
		use_spg,
		use_srao,
		use_refl,
		{ spg_outputs ? uint32_t(spg_outputs->view_size.x) : 0u, spg_outputs ? uint32_t(spg_outputs->view_size.y) : 0u },
		{ spg_outputs ? uint32_t(spg_outputs->atlas_size.x) : 0u, spg_outputs ? uint32_t(spg_outputs->atlas_size.y) : 0u },
		spg_outputs ? spg_outputs->downsample_factor : 0u,
		p_inputs.frame.frame_index & 7u,
	};
	RENDER_TIMESTAMP("Yutrel Lumen Composite");
	draw_fullscreen_push("Yutrel Lumen Composite", Color(0.25, 0.7, 0.85), targets.region, targets.get_lighting_framebuffer(), resources.composite[split].pipeline, composite_uniforms, &params, sizeof(params));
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

} // namespace yutrel
