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
#include "lumen_reflections.h"
#include "lumen_screen_probe_gather.h"
#include "lumen_short_range_ao.h"
#include "lumen_translucency_volume.h"
#include "lumen_world_cache.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/yutrel/light_snapshot.h"
#include "servers/rendering/renderer_rd/yutrel/passes/ibl_pass.h"
#include "servers/rendering/renderer_rd/yutrel/ray_tracing_scene.h"
#include "servers/rendering/rendering_server_globals.h"

namespace yutrel {

namespace {

using Uniform = RD::Uniform;
using TextureStorage = RendererRD::TextureStorage;

static constexpr DebugViewDescriptor LUMEN_DEBUG_VIEWS[] = {
	{ DebugViewMode::LUMEN_OVERVIEW, TTRC("Overview"), TTRC("Shows World Cache lighting. Magenta marks hash collisions and yellow marks missing cells.") },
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
};
static_assert(sizeof(LumenCompositeParams) == 40);
static_assert(offsetof(LumenCompositeParams, prefilter_max_mip) == 12);
static_assert(offsetof(LumenCompositeParams, reflection_fade_length) == 24);
static_assert(offsetof(LumenCompositeParams, use_screen_probe_gather) == 28);
static_assert(offsetof(LumenCompositeParams, use_short_range_ao) == 32);
static_assert(offsetof(LumenCompositeParams, use_lumen_reflections) == 36);

} // namespace

// The render thread prepares each variant lazily. Viewport histories borrow
// these pipelines and can be cleared without discarding compiled shaders.
struct LumenIndirectProvider::Pipelines {
	LumenWorldCache::Pipelines world_cache;
	LumenRadianceCache::Pipelines radiance_cache;
	LumenScreenProbeGather::Pipelines screen_probe_gather;
	LumenShortRangeAO::Pipelines short_range_ao;
	LumenReflections::Pipelines reflections;
	LumenTranslucencyVolume::Pipelines translucency_volume;
	LightingPipeline composite[2];
};

LumenIndirectProvider::LumenIndirectProvider() :
		pipelines(std::make_unique<Pipelines>()),
		blue_noise(std::make_unique<LumenBlueNoise>()) {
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

struct LumenIndirectProvider::Resources : public RefCounted {
	const RayTracingScene::WorldKey bound_world;
	LumenWorldCache world_cache;
	WorldGIBindings inactive;
	bool cache_ready = false;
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

	Resources(Pipelines &p_pipelines, const RayTracingScene::WorldKey &p_world) :
			bound_world(p_world),
			world_cache(p_pipelines.world_cache),
			radiance_cache(p_pipelines.radiance_cache),
			screen_probe_gather(p_pipelines.screen_probe_gather),
			short_range_ao(p_pipelines.short_range_ao),
			reflections(p_pipelines.reflections),
			translucency_volume(p_pipelines.translucency_volume) {}

	TransparentIndirectExtension prepare(const IndirectLightingInputs &p_inputs, bool p_lighting);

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

	~Resources() override {
		for (RID rid : { inactive.uniform_buffer, inactive.textures[0] }) {
			if (rid.is_valid()) {
				RD::get_singleton()->free_rid(rid);
			}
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
	IndirectLightingOutputs outputs;
	// The generic viewport debug shader always binds these two screen-space textures.
	outputs.ao_texture = TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	outputs.rt_reflection_texture = TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_TRANSPARENT);
	History &history = static_cast<History &>(r_history);
	const bool lighting = p_requirements.needs_rt_scene();
	const RayTracingScene::WorldKey rt_world_key = RayTracingScene::get_world_key(p_inputs.render_data);
	// A scenario or visibility-layer change invalidates all per-view histories.
	if (history.resources.is_valid() && history.resources->bound_world != rt_world_key) {
		history.clear();
	}
	if (history.resources.is_null()) {
		if (!lighting) {
			return outputs;
		}
		history.resources.instantiate(*pipelines, rt_world_key);
	}

	IndirectLightingInputs lumen_inputs = p_inputs;
	if (lighting) {
		lumen_inputs.blue_noise = blue_noise->get_texture();
		ERR_FAIL_COND_V(lumen_inputs.blue_noise.is_null(), outputs);
	}
	outputs.transparent_indirect = history.resources->prepare(lumen_inputs, lighting);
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
		outputs.world_gi = history.resources->get_inactive_bindings();
	}
	return outputs;
}

TransparentIndirectExtension LumenIndirectProvider::Resources::prepare(const IndirectLightingInputs &p_inputs, bool p_lighting) {
	LumenScreenProbeGather &gather = screen_probe_gather;
	const bool radiance_cache_enabled = p_inputs.environment.lumen.radiance_cache_enabled && RayTracingScene::is_supported(8);
	if (!radiance_cache_enabled || (!p_lighting && p_inputs.reset)) {
		radiance_cache.disable();
	}
	const bool want_translucency = (p_inputs.has_transparent_draws || p_inputs.wants_volumetric_indirect) && p_inputs.is_lighting_view() && p_inputs.environment.lumen.translucency_volume_enabled;
	if (!want_translucency) {
		translucency_volume.disable();
	}
	if (!p_lighting) {
		if (p_inputs.reset) {
			disable_gather();
		} else if (!p_inputs.environment.lumen.reflections_enabled || p_inputs.environment.lumen.reflection_max_roughness <= 0.0f) {
			reflections.disable();
		}
		return {};
	}

	// A global sky or directional lighting cut (>4x or <0.25x) resets
	// the World Cache and all dependent view histories together.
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

	cache_ready = p_inputs.rt_ready && RayTracingScene::is_supported(8) && world_cache.update(view_inputs);
	if (!cache_ready) {
		translucency_volume.disable();
		disable_gather();
		radiance_cache.disable();
		return {};
	}

	const bool tv_prepared = want_translucency && translucency_volume.prepare_frame(view_inputs, world_cache);
	bool gathered = gather.trace(view_inputs, world_cache, radiance_cache, radiance_cache_enabled, tv_prepared ? &translucency_volume : nullptr);
	if (gathered) {
		gathered = gather.filter(view_inputs);
	} else if (radiance_cache_enabled && !gather.has_updated_radiance_cache()) {
		RENDER_TIMESTAMP("Yutrel Lumen Radiance Cache");
		const bool updated = radiance_cache.begin_mark(view_inputs, world_cache) && radiance_cache.mark_from_depth(view_inputs) &&
				(!tv_prepared || translucency_volume.mark_radiance_probes(view_inputs, radiance_cache)) &&
				radiance_cache.update_after_mark(view_inputs, world_cache);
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
		gathered = gather.integrate_and_temporal(view_inputs, raw_short_range_ao, false, raw_srao_size, raw_srao_downsample);
	}
	if (!gathered) {
		disable_gather();
	}
	const auto &settings = view_inputs.environment.lumen;
	if ((tv_prepared && !view_inputs.has_opaque_draws) || !settings.reflections_enabled || settings.reflection_max_roughness <= 0.0f ||
			!reflections.render(view_inputs, world_cache, radiance_cache,
					radiance_cache_enabled && radiance_cache.is_history_valid(),
					view_inputs.bypass_reflection_denoiser)) {
		reflections.disable();
	}
	const bool rc_ready = radiance_cache_enabled && radiance_cache.is_history_valid();
	if (tv_prepared) {
		RENDER_TIMESTAMP("Yutrel Lumen Translucency Volume");
		if (translucency_volume.render(view_inputs, world_cache, radiance_cache, rc_ready)) {
			return translucency_volume.get_transparent_indirect(radiance_cache, rc_ready);
		}
	}
	return {};
}

void LumenIndirectProvider::composite_opaque(const IndirectLightingProvider::History &p_history, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &) {
	const History &history = static_cast<const History &>(p_history);
	if (history.resources.is_null() || !p_inputs.has_opaque_draws ||
			(!p_inputs.is_lighting_view() && !handles_debug_view(p_inputs.debug_view))) {
		return;
	}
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
	LightingPipeline &composite = pipelines->composite[split];
	const RID shader = composite.prepare("lumen/lumen_composite.slang", split, nullptr, true, "vertex_main", 0);
	ERR_FAIL_COND(shader.is_null());
	TextureStorage *textures = TextureStorage::get_singleton();
	const RID black = textures->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	const RID sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	// SPG can composite emissive and bounced lighting while the sky bake is unavailable.
	const RID sky = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_prefilter_cubemap() : textures->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_CUBEMAP_BLACK);
	const RID sky_sh = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_sh_buffer() : gather.get_outputs()->brdf_pdf_sh;
	const RID short_range_ao = use_srao ? gather.get_short_range_ao() : gather.get_inactive_short_range_ao();
	ERR_FAIL_COND(short_range_ao.is_null());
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
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 15, use_spg ? gather.get_backface_diffuse_indirect() : black),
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
	};
	RENDER_TIMESTAMP("Yutrel Lumen Composite");
	draw_fullscreen_push("Yutrel Lumen Composite", Color(0.25, 0.7, 0.85), targets.region, targets.get_lighting_framebuffer(), composite.pipeline, composite_uniforms, &params, sizeof(params));
}

bool LumenIndirectProvider::render_debug_view(const IndirectLightingProvider::History &p_history, const IndirectLightingInputs &p_inputs) {
	const History &history = static_cast<const History &>(p_history);
	if (!handles_debug_view(p_inputs.debug_view) || history.resources.is_null()) {
		return false;
	}
	Resources &resources = *history.resources.ptr();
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
	if (p_inputs.debug_view == DebugViewMode::LUMEN_OVERVIEW) {
		return resources.cache_ready && resources.world_cache.render_debug_view(p_inputs);
	}
	return false;
}

} // namespace yutrel
