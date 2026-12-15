/**************************************************************************/
/*  ibl_pass.cpp                                                          */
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

#include "ibl_pass.h"

#include "core/string/print_string.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/yutrel/passes/custom_sky_pass.h"
#include "servers/rendering/renderer_rd/yutrel/passes/sky_atmosphere_pass.h"
#include "servers/rendering/renderer_rd/yutrel/passes/volumetric_cloud_pass.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"
#include "servers/rendering/rendering_server_globals.h"
#include "servers/rendering/storage/utilities.h"

namespace yutrel {

namespace {

using Uniform = RD::Uniform;

struct EquirectParams {
	float color[3];
	uint32_t use_panorama;
	uint32_t face;
	uint32_t size;
};

struct PrefilterParams {
	uint32_t face;
	uint32_t size;
	float mip_fraction;
	float source_texel_solid_angle;
	uint32_t sample_count;
};

struct SHParams {
	uint32_t reduce;
	uint32_t face_size;
};

struct IBLParams {
	SkyParams sky;
	float max_mip;
	uint32_t indirect_only;
	float fade_start, max_roughness;
};

static_assert(sizeof(EquirectParams) == 24);
static_assert(sizeof(PrefilterParams) == 20);
static_assert(sizeof(SHParams) == 8);
static_assert(sizeof(IBLParams) == 28);

template <typename Params>
bool dispatch(RID p_pipeline, VectorView<RD::Uniform> p_uniforms, const Params &p_params, uint32_t p_x, uint32_t p_y, uint32_t p_z = 1) {
	RD *rd = RD::get_singleton();
	// Separate lists let RD track dependencies between mip writes and subsequent reads.
	const RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, p_pipeline);
	rd->compute_list_push_descriptors(list, p_uniforms, 0);
	rd->compute_list_set_push_constant(list, &p_params, sizeof(p_params));
	rd->compute_list_dispatch_threads(list, p_x, p_y, p_z);
	rd->compute_list_end();
	return true;
}

} // namespace

IBLPass::Cube::~Cube() {
	if (texture.is_valid()) {
		// RD also frees all dependent face views.
		RD::get_singleton()->free_rid(texture);
	}
}

bool IBLPass::Cube::initialize(uint32_t p_size, uint32_t p_mips, const char *p_name) {
	RD *rd = RD::get_singleton();
	if (texture.is_null()) {
		RD::TextureFormat format;
		format.width = p_size;
		format.height = p_size;
		format.array_layers = 6;
		format.mipmaps = p_mips;
		format.texture_type = RD::TEXTURE_TYPE_CUBE;
		format.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
		texture = rd->texture_create(format, {});
		ERR_FAIL_COND_V(texture.is_null(), false);
		rd->set_resource_name(texture, p_name);
	}

	// RenderingDevice only allows 2D_ARRAY slices of 2D_ARRAY parents. Each 2D
	// face view writes into the same cube image, with no copy to a second texture.
	while (faces.size() < p_mips * 6) {
		const uint32_t index = faces.size();
		const RID view = rd->texture_create_shared_from_slice({}, texture, index % 6, index / 6);
		ERR_FAIL_COND_V(view.is_null(), false);
		faces.push_back(view);
	}
	return true;
}

IBLPass::~IBLPass() {
	RD *rd = RD::get_singleton();
	for (const RID rid : { source_equirect, sh_partial_sums, sh_buffer, sh_source_view, cube_sampler, panorama_sampler }) {
		if (rid.is_valid()) {
			rd->free_rid(rid);
		}
	}
}

bool IBLPass::_initialize_resources() {
	RD *rd = RD::get_singleton();
	if (!source.initialize(SOURCE_SIZE, SOURCE_MIPS, "Yutrel IBL source cubemap") ||
			!filtered.initialize(PREFILTER_SIZE, PREFILTER_MIPS, "Yutrel IBL prefiltered cubemap")) {
		return false;
	}

	if (cube_sampler.is_null()) {
		RD::SamplerState state;
		state.mag_filter = RD::SAMPLER_FILTER_LINEAR;
		state.min_filter = RD::SAMPLER_FILTER_LINEAR;
		state.mip_filter = RD::SAMPLER_FILTER_LINEAR;
		cube_sampler = rd->sampler_create(state);
		ERR_FAIL_COND_V(cube_sampler.is_null(), false);
	}
	if (panorama_sampler.is_null()) {
		RD::SamplerState state;
		state.mag_filter = RD::SAMPLER_FILTER_LINEAR;
		state.min_filter = RD::SAMPLER_FILTER_LINEAR;
		state.repeat_u = RD::SAMPLER_REPEAT_MODE_REPEAT;
		panorama_sampler = rd->sampler_create(state);
		ERR_FAIL_COND_V(panorama_sampler.is_null(), false);
	}
	if (sh_source_view.is_null()) {
		sh_source_view = rd->texture_create_shared_from_slice({}, source.texture, 0, SH_SOURCE_MIP, 1, RD::TEXTURE_SLICE_CUBEMAP);
		ERR_FAIL_COND_V(sh_source_view.is_null(), false);
	}
	constexpr uint32_t sh_bytes = 9 * 4 * sizeof(float);
	if (sh_buffer.is_null()) {
		sh_buffer = rd->storage_buffer_create(sh_bytes);
		ERR_FAIL_COND_V(sh_buffer.is_null(), false);
		rd->set_resource_name(sh_buffer, "Yutrel IBL SH3");
	}
	if (sh_partial_sums.is_null()) {
		constexpr uint32_t tiles_per_row = (SOURCE_SIZE >> SH_SOURCE_MIP) / 8;
		sh_partial_sums = rd->storage_buffer_create(sh_bytes * 6 * tiles_per_row * tiles_per_row);
		ERR_FAIL_COND_V(sh_partial_sums.is_null(), false);
	}
	return true;
}

bool IBLPass::prepare_environment(const EnvironmentSettings &p_environment, const SkyAtmospherePass *p_atmosphere,
		const CustomSkyPass *p_custom_sky, MaterialSystem *p_bridge, const VolumetricCloudPass *p_clouds) {
	// Poll all bake shaders independently, including imported Slang modules.
	const bool equirect_ready = equirect.prepare("sky_clouds/ibl_equirect_to_cube.slang", nullptr, 0);
	const bool downsample_ready = downsample.prepare("sky_clouds/ibl_downsample_cube.slang", nullptr, 0);
	const bool prefilter_ready = prefilter.prepare("sky_clouds/ibl_prefilter_specular.slang", nullptr, 0);
	const bool sh_ready = convolve_sh.prepare("sky_clouds/ibl_convolve_sh.slang", nullptr, 0);
	const bool clouds_ready = !p_clouds || composite_clouds.prepare("sky_clouds/volumetric_cloud_cube_composite.slang", nullptr, 0);
	lighting[0].prepare("sky_clouds/ibl.slang", false, nullptr, true, "vertex_main", 0);
	if (lighting[1].shader.is_loaded()) {
		lighting[1].prepare("sky_clouds/ibl.slang", true, nullptr, true, "vertex_main", 0);
	}
	if (!equirect_ready || !downsample_ready || !prefilter_ready || !sh_ready || !clouds_ready) {
		return false;
	}

	SkyMode effective_mode = p_environment.sky_mode;
	RID panorama;
	uint64_t atmosphere_hash = 0;
	uint64_t custom_sky_hash = 0;
	if (effective_mode == SkyMode::HDRI) {
		// SDR color textures have a hardware sRGB view. Floating point HDR textures
		// use the original format and are already linear.
		panorama = RendererRD::TextureStorage::get_singleton()->texture_get_rd_texture(p_environment.sky_texture_rid, true);
		RD *rd = RD::get_singleton();
		if (panorama.is_valid() && (!rd->texture_is_valid(panorama) || rd->texture_get_format(panorama).texture_type != RD::TEXTURE_TYPE_2D)) {
			panorama = RID();
		}
	} else if (effective_mode == SkyMode::ATMOSPHERE) {
		if (!p_atmosphere || !p_atmosphere->is_ready()) {
			return false;
		}
		atmosphere_hash = p_atmosphere->get_ibl_bake_hash();
	} else if (effective_mode == SkyMode::CUSTOM_SHADER) {
		if (p_custom_sky && p_custom_sky->is_ready() && p_bridge) {
			custom_sky_hash = p_custom_sky->get_ibl_bake_hash();
		} else {
			// Fall back cleanly to constant sky_color when no valid @domain(sky) material is bound.
			effective_mode = SkyMode::CONSTANT_COLOR;
		}
	}

	const BakeKey key = {
		effective_mode,
		p_environment.linear_sky_color,
		panorama,
		effective_mode == SkyMode::HDRI ? p_environment.sky_texture_revision : 0,
		atmosphere_hash,
		custom_sky_hash,
		p_clouds ? p_clouds->get_ibl_bake_hash() : 0,
		{ equirect.shader.get_version(), downsample.shader.get_version(), prefilter.shader.get_version(), convolve_sh.shader.get_version(), p_clouds ? composite_clouds.shader.get_version() : 0 },
	};
	if (baked && key == baked_key) {
		return true;
	}
	if (!_initialize_resources() || (p_clouds && !cloud_layer.initialize(CLOUD_SIZE, 1, "Yutrel IBL Cloud Layer"))) {
		return false;
	}

	RD *rd = RD::get_singleton();
	RENDER_TIMESTAMP("> Yutrel IBL Bake");
	RENDER_TIMESTAMP("Yutrel IBL Sky Capture");
	rd->draw_command_begin_label("Yutrel IBL Bake", Color(0.35, 0.6, 0.85));
	baked = _bake(key, p_atmosphere, p_custom_sky, p_bridge, p_clouds);
	rd->draw_command_end_label();
	RENDER_TIMESTAMP("< Yutrel IBL Bake");
	if (baked) {
		baked_key = key;
		++bake_version;
		print_verbose("Yutrel: baked IBL.");
	}
	return baked;
}

bool IBLPass::_bake(const BakeKey &p_key, const SkyAtmospherePass *p_atmosphere, const CustomSkyPass *p_custom_sky, MaterialSystem *p_bridge, const VolumetricCloudPass *p_clouds) {
	const Color label_color(0.35, 0.6, 0.85);
	if (p_key.mode == SkyMode::ATMOSPHERE) {
		if (!p_atmosphere || !p_atmosphere->bake_to_cubemap(source.faces, SOURCE_SIZE)) {
			return false;
		}
	} else if (p_key.mode == SkyMode::CUSTOM_SHADER) {
		if (!p_custom_sky || !p_bridge || !p_custom_sky->bake_to_cubemap(source.faces, SOURCE_SIZE, *p_bridge)) {
			return false;
		}
	} else {
		const bool use_panorama = p_key.panorama.is_valid();
		const RID panorama = use_panorama ? p_key.panorama : RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
		const Color color = p_key.color;
		const ScopedGpuLabel stage_label("IBL Equirect to Cube", label_color);
		// SkyboxPass samples mip zero directly. Keep a separate clear background only
		// when adding clouds to a panorama/constant sky, and reuse it across wind updates.
		const bool refresh_background = p_clouds && (!baked || !baked_key.cloud_hash || baked_key.mode != p_key.mode ||
				baked_key.color != p_key.color || baked_key.panorama != p_key.panorama || baked_key.panorama_revision != p_key.panorama_revision ||
				baked_key.shader_versions[0] != p_key.shader_versions[0]);
		if (refresh_background && !clear_sky.initialize(SOURCE_SIZE, 1, "Yutrel Clear Skybox")) {
			return false;
		}
		for (uint32_t face = 0; face < 6; face++) {
			Uniform uniforms[] = {
				Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, panorama),
				Uniform(RD::UNIFORM_TYPE_SAMPLER, 1, panorama_sampler),
				Uniform(RD::UNIFORM_TYPE_IMAGE, 2, source.face(0, face)),
			};
			const EquirectParams params = { { color.r, color.g, color.b }, use_panorama, face, SOURCE_SIZE };
			if (!dispatch(equirect.pipeline, uniforms, params, SOURCE_SIZE, SOURCE_SIZE)) {
				return false;
			}
			if (refresh_background) {
				uniforms[2] = Uniform(RD::UNIFORM_TYPE_IMAGE, 2, clear_sky.face(0, face));
				dispatch(equirect.pipeline, uniforms, params, SOURCE_SIZE, SOURCE_SIZE);
			}
		}
	}

	if (p_clouds) {
		// All six faces use one atmosphere and advection time. Finish the
		// half-width cloud cube before any cross-face reads. The full-size
		// source, its mips, GGX and SH are then ready in the same frame.
		if (!p_clouds->capture_to_cubemap(cloud_layer.faces, CLOUD_SIZE)) {
			return false;
		}
		RENDER_TIMESTAMP("Yutrel IBL Cloud Composite");
		const ScopedGpuLabel stage_label("IBL Cloud Composite", label_color);
		for (uint32_t face = 0; face < 6; ++face) {
			const Uniform uniforms[] = {
				Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, cloud_layer.texture),
				Uniform(RD::UNIFORM_TYPE_SAMPLER, 1, cube_sampler),
				Uniform(RD::UNIFORM_TYPE_IMAGE, 2, source.face(0, face)),
			};
			const uint32_t params[] = { face, SOURCE_SIZE };
			dispatch(composite_clouds.pipeline, uniforms, params, SOURCE_SIZE, SOURCE_SIZE);
		}
	}

	RENDER_TIMESTAMP("Yutrel IBL Downsample");
	{
		const ScopedGpuLabel stage_label("IBL Downsample Cube", label_color);
		for (uint32_t mip = 1; mip < SOURCE_MIPS; mip++) {
			const uint32_t size = SOURCE_SIZE >> mip;
			for (uint32_t face = 0; face < 6; face++) {
				const Uniform uniforms[] = {
					Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, source.face(mip - 1, face)),
					Uniform(RD::UNIFORM_TYPE_IMAGE, 1, source.face(mip, face)),
				};
				if (!dispatch(downsample.pipeline, uniforms, size, size, size)) {
					return false;
				}
			}
		}
	}

	constexpr float texel_solid_angle = 4.0f * Math::PI / (6.0f * SOURCE_SIZE * SOURCE_SIZE);
	RENDER_TIMESTAMP("Yutrel IBL Prefilter");
	{
		const ScopedGpuLabel stage_label("IBL Prefilter Specular", label_color);
		for (uint32_t mip = 0; mip < PREFILTER_MIPS; mip++) {
			const uint32_t size = PREFILTER_SIZE >> mip;
			const float mip_fraction = float(mip) / (PREFILTER_MIPS - 1);
			// The two narrowest non-mirror lobes sample an already band-limited
			// cloud layer. Keep the full sequence for the wider lobes.
			const uint32_t samples = p_clouds && mip <= 2 ? 32u : 128u;
			for (uint32_t face = 0; face < 6; face++) {
				const Uniform uniforms[] = {
					Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, source.texture),
					Uniform(RD::UNIFORM_TYPE_SAMPLER, 1, cube_sampler),
					Uniform(RD::UNIFORM_TYPE_IMAGE, 2, filtered.face(mip, face)),
				};
				const PrefilterParams params = { face, size, mip_fraction, texel_solid_angle, samples };
				if (!dispatch(prefilter.pipeline, uniforms, params, size, size)) {
					return false;
				}
			}
		}
	}

	RENDER_TIMESTAMP("Yutrel IBL Convolve SH");
	const ScopedGpuLabel stage_label("IBL Convolve SH", label_color);
	const RID point = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const Uniform sh_uniforms[] = {
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, sh_source_view),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 1, point),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, sh_partial_sums),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, sh_buffer),
	};
	constexpr uint32_t sh_size = SOURCE_SIZE >> SH_SOURCE_MIP;
	return dispatch(convolve_sh.pipeline, sh_uniforms, SHParams{ 0, sh_size }, sh_size, sh_size, 6) &&
			dispatch(convolve_sh.pipeline, sh_uniforms, SHParams{ 1, sh_size }, 9 * 8, 8);
}

RID IBLPass::get_source_equirect() {
	if (!baked || source.texture.is_null() || cube_sampler.is_null()) {
		return RID();
	}
	if (!cube_to_equirect.prepare("sky_clouds/ibl_cube_to_equirect.slang", nullptr, 0)) {
		return RID();
	}
	constexpr uint32_t EQUIRECT_W = 1024;
	constexpr uint32_t EQUIRECT_H = 512;
	RD *rd = RD::get_singleton();
	if (source_equirect.is_null()) {
		RD::TextureFormat fmt;
		fmt.width = EQUIRECT_W;
		fmt.height = EQUIRECT_H;
		fmt.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		fmt.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
		source_equirect = rd->texture_create(fmt, {});
		ERR_FAIL_COND_V(source_equirect.is_null(), RID());
		rd->set_resource_name(source_equirect, "Yutrel IBL Source Equirect");
		equirect_bake_version = 0;
	}
	const uint64_t target_version = hash_djb2_one_64(cube_to_equirect.shader.get_version(), bake_version);
	if (equirect_bake_version != target_version) {
		const ScopedGpuLabel stage_label("IBL Cube to Equirect", Color(0.35, 0.6, 0.85));
		const Uniform uniforms[] = {
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, source.texture),
			Uniform(RD::UNIFORM_TYPE_SAMPLER, 1, cube_sampler),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 2, source_equirect),
		};
		struct EquirectOutParams {
			uint32_t width;
			uint32_t height;
		};
		if (!dispatch(cube_to_equirect.pipeline, uniforms, EquirectOutParams{ EQUIRECT_W, EQUIRECT_H }, EQUIRECT_W, EQUIRECT_H)) {
			return RID();
		}
		equirect_bake_version = target_version;
	}
	return source_equirect;
}

void IBLPass::render(const SceneTextures &p_targets, RID p_frame_buffer, RID p_dfg_lut, const SkyParams &p_sky, const WorldGIBindings &p_world_gi, float p_max_roughness, bool p_indirect_only) {
	if (!baked) {
		return;
	}
	const bool split = p_targets.sss_lighting_framebuffer.is_valid();
	const RID shader = lighting[split].prepare("sky_clouds/ibl.slang", split, nullptr, true, "vertex_main", 0);
	ERR_FAIL_COND(shader.is_null());

	const RID linear_clamp = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	LocalVector<Uniform> uniforms = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.gbuffer_a),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_targets.gbuffer_b),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_targets.gbuffer_c),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_targets.scene_depth),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_dfg_lut),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 6, linear_clamp),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, filtered.texture),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 8, cube_sampler),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, sh_buffer),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 14, p_targets.ao_texture),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 15, p_targets.rt_reflection_texture),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 16, p_targets.gbuffer_d),
	};
	p_world_gi.append_uniforms(uniforms, 10);
	const IBLParams params = { p_sky, get_prefilter_max_mip(), p_indirect_only, 0.75f * p_max_roughness, p_max_roughness };
	draw_fullscreen_push("Yutrel IBLPass", Color(0.25, 0.7, 0.85), p_targets.region, p_targets.get_lighting_framebuffer(), lighting[split].pipeline, uniforms, &params, sizeof(params));
}

} // namespace yutrel
