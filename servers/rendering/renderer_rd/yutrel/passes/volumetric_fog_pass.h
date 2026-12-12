/**************************************************************************/
/*  volumetric_fog_pass.h                                                 */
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
/*                                                                        */
/**************************************************************************/

#pragma once

#include "fog_pass.h"
#include "hzb_pass.h"
#include "indirect_lighting_provider.h"
#include "light_function_pass.h"

#include "servers/rendering/renderer_rd/yutrel/gpu_types.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/renderer_rd/yutrel/scene_textures.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_custom_material.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_environment_settings.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_fog_volume_settings.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_light_snapshot.h"

namespace RendererSceneRenderImplementation {

class CSMShadowPass;
class IBLPass;
class LocalLightPass;
class SkyAtmospherePass;
class YutrelMaterialBridge;
class YutrelRayTracingScene;

// Must match FogVolumeGPU in fog_common.slang (128 bytes, 8 x 16B).
struct alignas(16) FogVolumeGPU {
	float world_to_local[3][4] = {};
	float albedo_density[4] = {};
	float absorption_ext_scale[4] = {};
	float emissive_phase_g[4] = {};
	float height_and_weights[4] = {};
	uint32_t shape_and_params[4] = {};
};
static_assert(sizeof(FogVolumeGPU) == 128);

class VolumetricFogPass {
	struct CachedMaterialBuffer {
		DynamicStorageBuffer buffer;
		uint64_t revision = 0;
		uint64_t shader_version = 0;
		uint64_t tex_gen = 0;
		uint64_t arr_gen = 0;
		uint64_t t3d_gen = 0;
	};

	ComputePipeline builtin_setup_shader;
	ComputePipeline light_shader;
	ComputePipeline light_rt_shader;
	ComputePipeline integrate_shader;

	YutrelCustomProgramCache custom_programs;
	HashMap<RID, CachedMaterialBuffer *> material_buffers;
	DynamicStorageBuffer volume_buffer;
	DynamicStorageBuffer csm_shadow_buffer;

	// Fallback resources so every descriptor binding is valid even when optional subsystems are off.
	RID dummy_heightmap_2d;
	RID dummy_hzb_2d;
	RID dummy_sampled_black_3d;
	RID dummy_sampled_white_3d;
	RID dummy_sampled_r16f_white_3d;
	RID dummy_storage_rgba8_3d;
	RID dummy_storage_rgba16f_3d;
	RID dummy_sh_buffer;
	RID dummy_world_gi_ubo;
	RID dummy_ddgi_rgba_array;
	RID dummy_ddgi_rg_array;
	RID dummy_lumen_tv_ubo;
	RID dummy_csm_buffer;
	RID dummy_csm_array;
	RID dummy_comparison_sampler;
	RID dummy_local_lights_ssbo;
	RID dummy_cluster_grid;
	RID dummy_cluster_indices;
	RID dummy_cluster_params_ubo;
	RID linear_clamp_sampler;
	bool packed_rgb_supported = false;

	bool _initialize_dummies();
	bool _prepare_custom_material(RID p_material_rid, YutrelMaterialBridge &p_bridge, YutrelCustomProgram *&r_program, RID &r_param_buffer);

public:
	static constexpr uint32_t RT_SAMPLED_IMAGES = 16; // Conservative count for RT descriptor budget when tracing shadows in compute.

	struct History {
		uint32_t width = 0;
		uint32_t height = 0;
		uint32_t depth = 0;
		bool colored_transmittance = false;
		bool has_light_function = false;
		uint32_t ping = 0;
		bool valid = false;

		float prev_unjittered_vp[4][4] = {};
		float prev_camera_forward[4] = {};
		float prev_camera_position[4] = {};
		float prev_froxel_depth_params[4] = {};

		RID vbuffer_a;
		RID vbuffer_b;
		RID vbuffer_c;
		RID vbuffer_emissive;
		RID light_function_3d;
		RID scatter_history[2]; // RGBA16F: (.rgb = premultiplied lit_rad, .a = lit_valid)
		RID integrated_inscatter;
		RID integrated_transmittance;

		~History() { clear(); }
		void clear();
		bool ensure(uint32_t p_w, uint32_t p_h, uint32_t p_d, bool p_colored, bool p_need_lf, bool p_packed_rgb);
	};

	struct RenderInputs {
		const RenderDataRD &render_data;
		const SceneTextures &targets;
		const FrameData &frame;
		RID frame_buffer;
		const YutrelEnvironmentSettings &environment;
		const YutrelLightSnapshot &light_snapshot;
		const YutrelSkyParams &sky_params;
		const IndirectLightingOutputs &indirect;
		const LocalVector<YutrelFogVolumeSettings> &volumes;
		const SkyAtmospherePass *atmosphere_pass = nullptr;
		const IBLPass *ibl_pass = nullptr;
		const LocalLightPass *local_light_pass = nullptr;
		const CSMShadowPass *csm_pass = nullptr;
		YutrelRayTracingScene *rt_scene = nullptr;
		LightFunctionPass *light_function_pass = nullptr;
		YutrelMaterialBridge *material_bridge = nullptr;
		RID blue_noise;
		RID csm_comparison_sampler;
		HZBPass::View hzb;
		bool require_full_depth_medium = false;
		bool ibl_ready = false;
		bool rt_ready = false;
		bool has_csm = false;
		bool has_local_clusters = false;
		bool atmosphere_ready = false;
		bool want_aerial_perspective = false;
		bool reset = false;
	};

	~VolumetricFogPass();

	void begin_frame();

	// Populates FogUniformsGPU (used by both VolumetricFogPass and FogPass) and runs
	// Froxel Volumetric Fog stages when fog.volumetric_enabled is true.
	bool prepare_and_render(const RenderInputs &p_inputs, History &r_history, FogPass &r_fog_pass);
};

} // namespace RendererSceneRenderImplementation
