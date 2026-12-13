/**************************************************************************/
/*  ibl_pass.h                                                            */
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

#include "core/templates/local_vector.h"
#include "servers/rendering/renderer_rd/pipeline_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/environment_settings.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"
#include "servers/rendering/renderer_rd/yutrel/world_gi.h"

#include <array>

namespace yutrel {

class CustomSkyPass;
class SkyAtmospherePass;
class VolumetricCloudPass;
class MaterialSystem;

class IBLPass {
	static constexpr uint32_t SOURCE_SIZE = 512;
	static constexpr uint32_t SOURCE_MIPS = 10;
	static constexpr uint32_t CLOUD_SIZE = SOURCE_SIZE / 2;
	static constexpr uint32_t PREFILTER_SIZE = 256;
	static constexpr uint32_t PREFILTER_MIPS = 7;
	static constexpr uint32_t SH_SOURCE_MIP = 3;

	struct BakeKey {
		SkyMode mode = SkyMode::CONSTANT_COLOR;
		Color color;
		RID panorama;
		uint64_t panorama_revision = 0;
		uint64_t atmosphere_hash = 0;
		uint64_t custom_sky_hash = 0;
		uint64_t cloud_hash = 0;
		std::array<uint64_t, 5> shader_versions = {};

		bool operator==(const BakeKey &p_other) const {
			return mode == p_other.mode && color == p_other.color && panorama == p_other.panorama &&
					panorama_revision == p_other.panorama_revision &&
					atmosphere_hash == p_other.atmosphere_hash && custom_sky_hash == p_other.custom_sky_hash &&
					cloud_hash == p_other.cloud_hash && shader_versions == p_other.shader_versions;
		}
	};

	struct Cube {
		RID texture;
		LocalVector<RID> faces;

		~Cube();
		bool initialize(uint32_t p_size, uint32_t p_mips, const char *p_name);
		RID face(uint32_t p_mip, uint32_t p_face) const { return faces[p_mip * 6 + p_face]; }
	};

	LightingPipeline lighting[2];
	ComputePipeline equirect;
	ComputePipeline cube_to_equirect;
	ComputePipeline composite_clouds;
	ComputePipeline downsample;
	ComputePipeline prefilter;
	ComputePipeline convolve_sh;
	Cube source;
	Cube clear_sky;
	Cube cloud_layer;
	Cube filtered;
	RID panorama_sampler;
	RID cube_sampler;
	RID sh_source_view;
	RID sh_buffer;
	RID sh_partial_sums;
	RID source_equirect;
	uint64_t equirect_bake_version = 0;
	BakeKey baked_key;
	bool baked = false;
	uint64_t bake_version = 0;

	bool _initialize_resources();
	bool _bake(const BakeKey &p_key, const SkyAtmospherePass *p_atmosphere, const CustomSkyPass *p_custom_sky, MaterialSystem *p_bridge, const VolumetricCloudPass *p_clouds);

public:
	~IBLPass();

	bool prepare_environment(const EnvironmentSettings &p_environment, const SkyAtmospherePass *p_atmosphere = nullptr,
			const CustomSkyPass *p_custom_sky = nullptr, MaterialSystem *p_bridge = nullptr, const VolumetricCloudPass *p_clouds = nullptr);
	RID get_source_cubemap() const { return baked ? source.texture : RID(); }
	RID get_skybox_cubemap() const {
		// The main view composites its own depth-aware clouds after drawing the background.
		return baked && baked_key.cloud_hash && (baked_key.mode == SkyMode::HDRI || baked_key.mode == SkyMode::CONSTANT_COLOR) ? clear_sky.texture : get_source_cubemap();
	}
	RID get_source_equirect();
	uint64_t get_bake_version() const { return bake_version; }
	// The shared cubemap can be rebaked when switching between editor worlds.
	// Use its inputs for convergence so an unrelated viewport cannot restart it.
	uint64_t get_bake_input_hash() const {
		uint64_t hash = hash_murmur3_buffer(&baked_key.color, sizeof(Color), uint32_t(baked_key.mode));
		hash = hash_djb2_one_64(baked_key.panorama.get_id(), hash);
		hash = hash_djb2_one_64(baked_key.panorama_revision, hash);
		hash = hash_djb2_one_64(baked_key.atmosphere_hash, hash);
		hash = hash_djb2_one_64(baked_key.custom_sky_hash, hash);
		if (baked_key.cloud_hash) {
			hash = hash_djb2_one_64(baked_key.cloud_hash, hash);
		}
		for (uint64_t version : baked_key.shader_versions) {
			hash = hash_djb2_one_64(version, hash);
		}
		return hash;
	}
	RID get_prefilter_cubemap() const { return filtered.texture; }
	RID get_sh_buffer() const { return sh_buffer; }
	static constexpr float get_prefilter_max_mip() { return PREFILTER_MIPS - 1.0f; }
	RID get_cube_sampler() const { return cube_sampler; }

	void render(const SceneTextures &p_targets, RID p_frame_buffer, RID p_dfg_lut, const SkyParams &p_sky, const WorldGIBindings &p_world_gi, float p_max_roughness, bool p_indirect_only);
};

} // namespace yutrel
