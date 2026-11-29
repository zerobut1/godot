/**************************************************************************/
/*  lumen_radiosity.cpp                                                   */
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

#include "lumen_radiosity.h"

#include "lumen_scene.h"
#include "lumen_surface_cache.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/passes/ibl_pass.h"
#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_rt_scene.h"

namespace RendererSceneRenderImplementation {

namespace {

constexpr uint32_t ARG_STRIDE = sizeof(LumenDispatchIndirectArgs);
constexpr uint32_t PROBES_PER_TILE_SIDE = LumenConstants::CARD_TILE_SIZE / LumenConstants::RADIOSITY_PROBE_SPACING;
constexpr uint32_t NUM_TRACES_DIV64 = 0;
constexpr uint32_t THREAD_PER_PROBE = 1;
constexpr uint32_t GROUP_PER_CARD_TILE = 1;

struct TraceParams {
	YutrelSkyParams sky;
	float max_trace_distance;
};
static_assert(sizeof(TraceParams) == 16);

struct RadiosityQuantizationParams {
	float quantization_error[3];
	uint32_t padding;
};
static_assert(sizeof(RadiosityQuantizationParams) == 16);

RD::Uniform buffer(uint32_t p_binding, RID p_buffer) {
	return RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, p_binding, p_buffer);
}

RD::Uniform texture(uint32_t p_binding, RID p_texture) {
	return RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, p_binding, p_texture);
}

RD::Uniform image(uint32_t p_binding, RID p_image) {
	return RD::Uniform(RD::UNIFORM_TYPE_IMAGE, p_binding, p_image);
}

bool create_probe_atlas(RID &r_atlas, uint32_t p_size, RD::DataFormat p_format, bool p_clear, const char *p_name) {
	RD *rd = RD::get_singleton();
	RD::TextureFormat format;
	format.width = format.height = p_size;
	format.format = p_format;
	format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
	if (p_clear) {
		format.usage_bits |= RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
	}
	r_atlas = rd->texture_create(format, {});
	ERR_FAIL_COND_V(r_atlas.is_null(), false);
	rd->set_resource_name(r_atlas, p_name);
	return !p_clear || rd->texture_clear(r_atlas, Color(0, 0, 0, 0), 0, 1, 0, 1) == OK;
}

} // namespace

void LumenRadiosity::free_atlases() {
	for (RID *atlas : { &trace_radiance_atlas, &filtered_trace_radiance_atlas, &probe_sh_red_atlas, &probe_sh_green_atlas, &probe_sh_blue_atlas }) {
		if (atlas->is_valid()) {
			RD::get_singleton()->free_rid(*atlas);
			*atlas = RID();
		}
	}
	cache_generation = 0;
	history_valid = false;
}

LumenRadiosity::~LumenRadiosity() {
	free_atlases();
}

bool LumenRadiosity::disable(const LumenSurfaceCache &p_cache) {
	if (cache_generation != 0) {
		if (!p_cache.clear_indirect_history()) {
			return false;
		}
		free_atlases();
	}
	return true;
}

bool LumenRadiosity::prepare(const LumenSurfaceCache &p_cache, uint32_t p_atlas_size) {
	if (cache_generation == p_cache.get_lighting_generation()) {
		return true;
	}
	free_atlases();
	const uint32_t probe_size = p_atlas_size / LumenConstants::RADIOSITY_PROBE_SPACING;
	const uint32_t trace_size = probe_size * LumenConstants::RADIOSITY_HEMISPHERE_RESOLUTION;
	const RD::DataFormat lighting_format = p_cache.uses_packed_lighting() ? RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32 : RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	if (!create_probe_atlas(trace_radiance_atlas, trace_size, lighting_format, true, "Lumen Radiosity Trace Radiance") ||
			!create_probe_atlas(filtered_trace_radiance_atlas, trace_size, lighting_format, false, "Lumen Radiosity Filtered Trace Radiance") ||
			!create_probe_atlas(probe_sh_red_atlas, probe_size, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, true, "Lumen Radiosity Probe SH Red") ||
			!create_probe_atlas(probe_sh_green_atlas, probe_size, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, true, "Lumen Radiosity Probe SH Green") ||
			!create_probe_atlas(probe_sh_blue_atlas, probe_size, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, true, "Lumen Radiosity Probe SH Blue")) {
		free_atlases();
		return false;
	}
	cache_generation = p_cache.get_lighting_generation();
	return true;
}

bool LumenRadiosity::prepare_dispatch(uint32_t p_max_tiles) {
	const uint32_t max_probes = p_max_tiles * PROBES_PER_TILE_SIDE * PROBES_PER_TILE_SIDE;
	return card_count.ensure(4) && card_tiles.ensure(p_max_tiles * 4) && card_args.ensure(2 * ARG_STRIDE, true) &&
			probe_count.ensure(4) && probe_tiles.ensure(max_probes * 4) && probe_args.ensure(3 * ARG_STRIDE, true) &&
			shaders[BUILD_TILES].prepare("lumen/lumen_radiosity_build_tiles.slang") &&
			shaders[INDIRECT_ARGS].prepare("lumen/lumen_radiosity_indirect_args.slang") &&
			shaders[HWRT].prepare("lumen/lumen_radiosity_hwrt.slang") &&
			shaders[SPATIAL_FILTER].prepare("lumen/lumen_radiosity_spatial_filter.slang") &&
			shaders[CONVERT_SH].prepare("lumen/lumen_radiosity_convert_sh.slang") &&
			shaders[INTEGRATE].prepare("lumen/lumen_radiosity_integrate.slang");
}

bool LumenRadiosity::render(const IndirectLightingInputs &p_inputs, const LumenScene &p_scene, const LumenSurfaceCache &p_cache, LumenSceneLighting &p_lighting) {
	const LumenCardUpdateContext &context = p_lighting.get_indirect_update_context();
	const uint32_t max_tiles = MIN(context.max_update_tiles, p_scene.get_mapped_tile_count());
	if (max_tiles == 0) {
		return true;
	}
	history_valid = false;
	if (!prepare_dispatch(max_tiles)) {
		return false;
	}

	auto *set_cache = UniformSetCacheRD::get_singleton();
	RID sets[PASS_COUNT];
	auto bind_tiles = [&](Pass p_pass, RID p_count, RID p_items, const LocalVector<RD::Uniform> &p_extra) {
		LocalVector<RD::Uniform> uniforms = { buffer(0, p_scene.get_page_buffer()), buffer(1, p_scene.get_card_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 2, p_scene.get_uniform_buffer()), texture(3, p_cache.get_atlas(LumenSurfaceCache::DEPTH)),
			texture(4, p_cache.get_atlas(LumenSurfaceCache::NORMAL)), buffer(5, p_scene.get_page_lighting_state_buffer()),
			buffer(6, p_count), buffer(7, p_items) };
		for (const RD::Uniform &extra : p_extra) {
			uniforms.push_back(extra);
		}
		sets[p_pass] = set_cache->get_cache_vec(shaders[p_pass].shader.get_shader(), 0, uniforms);
	};
	bind_tiles(BUILD_TILES, context.page_count.rid, context.page_indices.rid, { buffer(8, card_count.rid), buffer(9, card_tiles.rid),
			buffer(10, probe_count.rid), buffer(11, probe_tiles.rid) });
	sets[INDIRECT_ARGS] = set_cache->get_cache(shaders[INDIRECT_ARGS].shader.get_shader(), 0,
			buffer(0, card_count.rid), buffer(1, probe_count.rid), buffer(2, card_args.rid), buffer(3, probe_args.rid));

	auto *materials = RendererRD::MaterialStorage::get_singleton();
	const RID point_sampler = materials->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RID sky = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_source_cubemap() : RID();
	const RID cube = sky.is_valid() ? sky : RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_CUBEMAP_BLACK);
	const RID sky_sampler = sky.is_valid() ? p_inputs.ibl_pass.get_cube_sampler() : point_sampler;
	bind_tiles(HWRT, probe_count.rid, probe_tiles.rid, { buffer(8, p_scene.get_mesh_buffer()), buffer(9, p_scene.get_table_buffer()), buffer(10, p_scene.get_instance_buffer()),
			texture(11, p_cache.get_atlas(LumenSurfaceCache::ALBEDO)), texture(12, p_cache.get_atlas(LumenSurfaceCache::EMISSIVE)),
			texture(13, p_cache.get_direct_lighting()), texture(14, p_cache.get_final_lighting()), texture(15, p_cache.get_indirect_lighting()),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 16, point_sampler), texture(17, cube), RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 18, sky_sampler),
			image(19, trace_radiance_atlas) });
	bind_tiles(SPATIAL_FILTER, probe_count.rid, probe_tiles.rid, { texture(8, trace_radiance_atlas), image(9, filtered_trace_radiance_atlas) });
	bind_tiles(CONVERT_SH, probe_count.rid, probe_tiles.rid, { texture(8, filtered_trace_radiance_atlas), image(9, probe_sh_red_atlas),
			image(10, probe_sh_green_atlas), image(11, probe_sh_blue_atlas) });
	bind_tiles(INTEGRATE, card_count.rid, card_tiles.rid, { texture(8, probe_sh_red_atlas), texture(9, probe_sh_green_atlas),
			texture(10, probe_sh_blue_atlas), image(11, p_cache.get_indirect_lighting()), image(12, p_cache.get_radiosity_num_frames()) });
	for (RID set : sets) {
		ERR_FAIL_COND_V(set.is_null(), false);
	}
	const RID rt_set = p_inputs.rt_scene.get_uniform_set(shaders[HWRT].shader.get_shader());
	ERR_FAIL_COND_V(rt_set.is_null(), false);

	const YutrelScopedLabel label("Lumen Card Radiosity");
	RD *rd = RD::get_singleton();
	ERR_FAIL_COND_V(rd->buffer_clear(card_count.rid, 0, 4) != OK || rd->buffer_clear(probe_count.rid, 0, 4) != OK, false);
	const TraceParams trace_params = { p_inputs.sky_params, p_inputs.environment.lumen.max_trace_distance };
	const bool packed = p_cache.uses_packed_lighting();
	const RadiosityQuantizationParams quant_params = {
		{ packed ? 1.0f / 64 : 1.0f / 1024, packed ? 1.0f / 64 : 1.0f / 1024, packed ? 1.0f / 32 : 1.0f / 1024 },
		0
	};
	auto dispatch = [&](Pass p_pass, RID p_args = RID(), uint32_t p_index = 0) {
		const auto list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, shaders[p_pass].pipeline);
		rd->compute_list_bind_uniform_set(list, sets[p_pass], 0);
		if (p_pass == HWRT) {
			rd->compute_list_bind_uniform_set(list, rt_set, 1);
			rd->compute_list_set_push_constant(list, &trace_params, sizeof(trace_params));
		} else if (p_pass == SPATIAL_FILTER || p_pass == INTEGRATE) {
			rd->compute_list_set_push_constant(list, &quant_params, sizeof(quant_params));
		}
		if (p_args.is_valid()) {
			rd->compute_list_dispatch_indirect(list, p_args, p_index * ARG_STRIDE);
		} else {
			rd->compute_list_dispatch(list, 1, 1, 1);
		}
		rd->compute_list_end();
	};
	dispatch(BUILD_TILES, context.dispatch_args.rid, 1);
	dispatch(INDIRECT_ARGS);
	dispatch(HWRT, probe_args.rid, NUM_TRACES_DIV64);
	dispatch(SPATIAL_FILTER, probe_args.rid, NUM_TRACES_DIV64);
	dispatch(CONVERT_SH, probe_args.rid, THREAD_PER_PROBE);
	dispatch(INTEGRATE, card_args.rid, GROUP_PER_CARD_TILE);
	history_valid = p_lighting.combine_lighting(card_count.rid, card_tiles.rid, card_args.rid, p_scene, p_cache, p_cache.get_indirect_lighting(), p_inputs.frame.frame_index);
	return history_valid;
}

} // namespace RendererSceneRenderImplementation
