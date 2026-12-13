/**************************************************************************/
/*  volumetric_fog_pass.cpp                                               */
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

#include "volumetric_fog_pass.h"

#include "csm_shadow_pass.h"
#include "ibl_pass.h"
#include "local_light_pass.h"
#include "sky_atmosphere_pass.h"
#include "volumetric_cloud_pass.h"

#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/lumen/lumen_translucency_volume.h"
#include "servers/rendering/renderer_rd/yutrel/material_settings.h"
#include "servers/rendering/renderer_rd/yutrel/ray_tracing_scene.h"
#include "servers/rendering/rendering_server_globals.h"

#include <cmath>
#include <cstring>

namespace yutrel {

namespace {

using Uniform = RD::Uniform;

uint32_t float_to_bits(float p_v) {
	uint32_t bits = 0;
	memcpy(&bits, &p_v, sizeof(bits));
	return bits;
}

Vector<uint8_t> make_rgba16f_texel(uint16_t p_r, uint16_t p_g, uint16_t p_b, uint16_t p_a) {
	Vector<uint8_t> data;
	data.resize(8);
	uint16_t v[4] = { p_r, p_g, p_b, p_a };
	memcpy(data.ptrw(), v, sizeof(v));
	return data;
}

void store_projection_rows(const Projection &p_proj, float r_dst[4][4]) {
	for (int row = 0; row < 4; ++row) {
		for (int col = 0; col < 4; ++col) {
			r_dst[row][col] = p_proj.columns[col][row];
		}
	}
}

void store_transform_3x4(const Transform3D &p_xform, float r_dst[3][4]) {
	for (int row = 0; row < 3; ++row) {
		r_dst[row][0] = p_xform.basis.rows[row].x;
		r_dst[row][1] = p_xform.basis.rows[row].y;
		r_dst[row][2] = p_xform.basis.rows[row].z;
		r_dst[row][3] = p_xform.origin[row];
	}
}

RID create_3d_tex(RD::DataFormat p_format, uint32_t p_w, uint32_t p_h, uint32_t p_d, uint32_t p_usage, const char *p_name) {
	RD *rd = RD::get_singleton();
	RD::TextureFormat fmt;
	fmt.texture_type = RD::TEXTURE_TYPE_3D;
	fmt.format = p_format;
	fmt.width = p_w;
	fmt.height = p_h;
	fmt.depth = p_d;
	fmt.usage_bits = p_usage;
	RID rid = rd->texture_create(fmt, {});
	if (rid.is_valid()) {
		rd->set_resource_name(rid, p_name);
	}
	return rid;
}

} // namespace

void VolumetricFogPass::History::clear() {
	if (RD *rd = RD::get_singleton()) {
		const RID rids[] = {
			vbuffer_a,
			vbuffer_b,
			vbuffer_c,
			vbuffer_emissive,
			light_function_3d,
			scatter_history[0],
			scatter_history[1],
			integrated_inscatter,
			integrated_transmittance,
		};
		for (const RID rid : rids) {
			if (rid.is_valid()) {
				rd->free_rid(rid);
			}
		}
	}
	vbuffer_a = RID();
	vbuffer_b = RID();
	vbuffer_c = RID();
	vbuffer_emissive = RID();
	light_function_3d = RID();
	scatter_history[0] = RID();
	scatter_history[1] = RID();
	integrated_inscatter = RID();
	integrated_transmittance = RID();
	width = height = depth = 0;
	colored_transmittance = false;
	has_light_function = false;
	ping = 0;
	valid = false;
}

bool VolumetricFogPass::History::ensure(uint32_t p_w, uint32_t p_h, uint32_t p_d, bool p_colored, bool p_need_lf, bool p_packed_rgb) {
	if (width == p_w && height == p_h && depth == p_d && colored_transmittance == p_colored &&
			vbuffer_a.is_valid() && integrated_inscatter.is_valid() && (!p_need_lf || light_function_3d.is_valid())) {
		return true;
	}
	if (width != p_w || height != p_h || depth != p_d || colored_transmittance != p_colored) {
		clear();
	}

	const uint32_t usage = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
	const RD::DataFormat packed_rgb = p_packed_rgb ? RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32 : RD::DATA_FORMAT_R16G16B16A16_SFLOAT;

	if (vbuffer_a.is_null()) {
		vbuffer_a = create_3d_tex(RD::DATA_FORMAT_R16G16B16A16_SFLOAT, p_w, p_h, p_d, usage, "Yutrel VolFog VBufferA");
		vbuffer_b = create_3d_tex(RD::DATA_FORMAT_R16G16B16A16_SFLOAT, p_w, p_h, p_d, usage, "Yutrel VolFog VBufferB");
		vbuffer_c = create_3d_tex(RD::DATA_FORMAT_R16G16B16A16_SFLOAT, p_w, p_h, p_d, usage, "Yutrel VolFog VBufferC");
		vbuffer_emissive = create_3d_tex(packed_rgb, p_w, p_h, p_d, usage, "Yutrel VolFog VBufferEmissive");
		ERR_FAIL_COND_V(vbuffer_a.is_null() || vbuffer_b.is_null() || vbuffer_c.is_null() || vbuffer_emissive.is_null(), false);

		// Always use FP16 RGBA16F for lighting radiance history (.rgb = premultiplied lit_rad, .a = valid).
		// Medium extinction, scattering, and emissive stay exact & unblended in vbuffer_a/b/c/emissive.
		scatter_history[0] = create_3d_tex(RD::DATA_FORMAT_R16G16B16A16_SFLOAT, p_w, p_h, p_d, usage, "Yutrel VolFog LightHist0");
		scatter_history[1] = create_3d_tex(RD::DATA_FORMAT_R16G16B16A16_SFLOAT, p_w, p_h, p_d, usage, "Yutrel VolFog LightHist1");
		const RD::DataFormat integrated_fmt = p_colored ? packed_rgb : RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		integrated_inscatter = create_3d_tex(integrated_fmt, p_w, p_h, p_d, usage, "Yutrel VolFog IntegratedInscatter");
		ERR_FAIL_COND_V(scatter_history[0].is_null() || scatter_history[1].is_null() || integrated_inscatter.is_null(), false);

		if (p_colored) {
			integrated_transmittance = create_3d_tex(RD::DATA_FORMAT_R8G8B8A8_UNORM, p_w, p_h, p_d, usage, "Yutrel VolFog IntegratedTransmittance");
			ERR_FAIL_COND_V(integrated_transmittance.is_null(), false);
		}
	}

	if (p_need_lf && light_function_3d.is_null()) {
		light_function_3d = create_3d_tex(RD::DATA_FORMAT_R16_SFLOAT, p_w, p_h, p_d, usage, "Yutrel VolFog LightFunction 3D");
		ERR_FAIL_COND_V(light_function_3d.is_null(), false);
	}

	width = p_w;
	height = p_h;
	depth = p_d;
	colored_transmittance = p_colored;
	has_light_function = light_function_3d.is_valid();
	return true;
}

VolumetricFogPass::~VolumetricFogPass() {
	for (const KeyValue<RID, CachedMaterialBuffer *> &kv : material_buffers) {
		if (kv.value) {
			memdelete(kv.value);
		}
	}
	material_buffers.clear();
	if (RD *rd = RD::get_singleton()) {
		const RID rids[] = {
			dummy_heightmap_2d,
			dummy_cloud_shadow,
			dummy_hzb_2d,
			dummy_sampled_black_3d,
			dummy_sampled_white_3d,
			dummy_sampled_r16f_white_3d,
			dummy_storage_rgba8_3d,
			dummy_storage_rgba16f_3d,
			dummy_sh_buffer,
			dummy_world_gi_ubo,
			dummy_ddgi_rgba_array,
			dummy_ddgi_rg_array,
			dummy_lumen_tv_ubo,
			dummy_csm_buffer,
			dummy_csm_array,
			dummy_comparison_sampler,
			dummy_local_lights_ssbo,
			dummy_cluster_grid,
			dummy_cluster_indices,
			dummy_cluster_params_ubo,
			linear_clamp_sampler,
		};
		for (const RID rid : rids) {
			if (rid.is_valid()) {
				rd->free_rid(rid);
			}
		}
	}
}

void VolumetricFogPass::begin_frame() {
	custom_programs.evict_stale();
	for (auto it = material_buffers.begin(); it;) {
		const auto cur = it;
		++it;
		MaterialSettings settings;
		if (!MaterialSettings::get(cur->key, settings)) {
			if (cur->value) {
				memdelete(cur->value);
			}
			material_buffers.remove(cur);
		}
	}
}

bool VolumetricFogPass::_initialize_dummies() {
	if (linear_clamp_sampler.is_valid()) {
		return true;
	}
	const ScopedGpuLabel init_label("Yutrel VolumetricFog Init");
	RD *rd = RD::get_singleton();
	packed_rgb_supported = rd->texture_is_format_supported_for_usage(RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32,
			RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT);

	{
		RD::TextureFormat fmt;
		fmt.texture_type = RD::TEXTURE_TYPE_2D;
		fmt.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
		fmt.width = 1;
		fmt.height = 1;
		fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		dummy_heightmap_2d = rd->texture_create(fmt, {}, { Vector<uint8_t>{ 0, 0, 0, 255 } });
		ERR_FAIL_COND_V(dummy_heightmap_2d.is_null(), false);
		dummy_cloud_shadow = rd->texture_create(fmt, {}, { Vector<uint8_t>{ 255, 255, 255, 255 } });
		ERR_FAIL_COND_V(dummy_cloud_shadow.is_null(), false);
		rd->set_resource_name(dummy_cloud_shadow, "Yutrel VolFog White Cloud Shadow");
	}
	{
		RD::TextureFormat fmt;
		fmt.texture_type = RD::TEXTURE_TYPE_2D;
		fmt.format = RD::DATA_FORMAT_R16_SFLOAT;
		fmt.width = 1;
		fmt.height = 1;
		fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		Vector<uint8_t> zero_f16;
		zero_f16.resize(2);
		zero_f16.fill(0);
		dummy_hzb_2d = rd->texture_create(fmt, {}, { zero_f16 });
		ERR_FAIL_COND_V(dummy_hzb_2d.is_null(), false);
	}
	{
		RD::TextureFormat fmt;
		fmt.texture_type = RD::TEXTURE_TYPE_3D;
		fmt.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		fmt.width = fmt.height = fmt.depth = 1;
		fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		dummy_sampled_black_3d = rd->texture_create(fmt, {}, { make_rgba16f_texel(0x0000, 0x0000, 0x0000, 0x0000) });
		dummy_sampled_white_3d = rd->texture_create(fmt, {}, { make_rgba16f_texel(0x3C00, 0x3C00, 0x3C00, 0x3C00) });
		ERR_FAIL_COND_V(dummy_sampled_black_3d.is_null() || dummy_sampled_white_3d.is_null(), false);
	}
	{
		RD::TextureFormat fmt;
		fmt.texture_type = RD::TEXTURE_TYPE_3D;
		fmt.format = RD::DATA_FORMAT_R16_SFLOAT;
		fmt.width = fmt.height = fmt.depth = 1;
		fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		Vector<uint8_t> one_f16;
		one_f16.resize(2);
		uint16_t one = 0x3C00;
		memcpy(one_f16.ptrw(), &one, 2);
		dummy_sampled_r16f_white_3d = rd->texture_create(fmt, {}, { one_f16 });
		ERR_FAIL_COND_V(dummy_sampled_r16f_white_3d.is_null(), false);
	}
	{
		dummy_storage_rgba8_3d = create_3d_tex(RD::DATA_FORMAT_R8G8B8A8_UNORM, 1, 1, 1,
				RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT, "Yutrel VolFog Dummy Storage RGBA8");
		dummy_storage_rgba16f_3d = create_3d_tex(RD::DATA_FORMAT_R16G16B16A16_SFLOAT, 1, 1, 1,
				RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT, "Yutrel VolFog Dummy Storage RGBA16F");
		ERR_FAIL_COND_V(dummy_storage_rgba8_3d.is_null() || dummy_storage_rgba16f_3d.is_null(), false);
	}
	{
		Vector<uint8_t> zeros;
		zeros.resize(9 * 16);
		zeros.fill(0);
		dummy_sh_buffer = rd->storage_buffer_create(zeros.size(), zeros);
		ERR_FAIL_COND_V(dummy_sh_buffer.is_null(), false);
	}
	{
		Vector<uint8_t> zeros;
		zeros.resize(WorldGIBindings::UNIFORM_BUFFER_SIZE);
		zeros.fill(0);
		dummy_world_gi_ubo = rd->uniform_buffer_create(zeros.size(), zeros);
		ERR_FAIL_COND_V(dummy_world_gi_ubo.is_null(), false);

		RD::TextureFormat fmt;
		fmt.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
		fmt.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		fmt.width = 1;
		fmt.height = 1;
		fmt.array_layers = 1;
		fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		dummy_ddgi_rgba_array = rd->texture_create(fmt, {}, { make_rgba16f_texel(0, 0, 0, 0) });

		fmt.format = RD::DATA_FORMAT_R16G16_SFLOAT;
		Vector<uint8_t> zero4;
		zero4.resize(4);
		zero4.fill(0);
		dummy_ddgi_rg_array = rd->texture_create(fmt, {}, { zero4 });
		ERR_FAIL_COND_V(dummy_ddgi_rgba_array.is_null() || dummy_ddgi_rg_array.is_null(), false);
	}
	{
		Vector<uint8_t> zeros;
		zeros.resize(sizeof(LumenTranslucencySampleUniformsGPU));
		zeros.fill(0);
		dummy_lumen_tv_ubo = rd->uniform_buffer_create(zeros.size(), zeros);
		ERR_FAIL_COND_V(dummy_lumen_tv_ubo.is_null(), false);
	}
	{
		// CSMShadowData is 352 bytes; allocate 512 bytes zeroed for safe dummy.
		Vector<uint8_t> zeros;
		zeros.resize(512);
		zeros.fill(0);
		dummy_csm_buffer = rd->storage_buffer_create(zeros.size(), zeros);
		ERR_FAIL_COND_V(dummy_csm_buffer.is_null(), false);
	}
	{
		RD::TextureFormat fmt;
		fmt.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
		fmt.format = RD::DATA_FORMAT_D32_SFLOAT;
		fmt.width = 1;
		fmt.height = 1;
		fmt.array_layers = 1;
		fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
		dummy_csm_array = rd->texture_create(fmt, {});
		ERR_FAIL_COND_V(dummy_csm_array.is_null(), false);
	}
	{
		RD::SamplerState cmp;
		cmp.mag_filter = RD::SAMPLER_FILTER_LINEAR;
		cmp.min_filter = RD::SAMPLER_FILTER_LINEAR;
		cmp.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		cmp.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		cmp.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		cmp.enable_compare = true;
		cmp.compare_op = RD::COMPARE_OP_GREATER_OR_EQUAL;
		dummy_comparison_sampler = rd->sampler_create(cmp);
		ERR_FAIL_COND_V(dummy_comparison_sampler.is_null(), false);
	}
	{
		Vector<uint8_t> zero_light;
		zero_light.resize(sizeof(LocalLightData));
		zero_light.fill(0);
		dummy_local_lights_ssbo = rd->storage_buffer_create(sizeof(LocalLightData), zero_light);
		dummy_cluster_grid = rd->storage_buffer_create(16, zero_light.slice(0, 16));
		dummy_cluster_indices = rd->storage_buffer_create(16, zero_light.slice(0, 16));
		Vector<uint8_t> z256;
		z256.resize(256);
		z256.fill(0);
		dummy_cluster_params_ubo = rd->uniform_buffer_create(256, z256);
		ERR_FAIL_COND_V(dummy_local_lights_ssbo.is_null() || dummy_cluster_grid.is_null() ||
				dummy_cluster_indices.is_null() || dummy_cluster_params_ubo.is_null(), false);
	}
	{
		RD::SamplerState s;
		s.mag_filter = RD::SAMPLER_FILTER_LINEAR;
		s.min_filter = RD::SAMPLER_FILTER_LINEAR;
		s.mip_filter = RD::SAMPLER_FILTER_NEAREST;
		s.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		s.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		s.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		linear_clamp_sampler = rd->sampler_create(s);
		ERR_FAIL_COND_V(linear_clamp_sampler.is_null(), false);
	}
	return true;
}

bool VolumetricFogPass::_prepare_custom_material(RID p_material_rid, MaterialSystem &p_bridge,
		CustomShaderProgram *&r_program, RID &r_param_buffer) {
	if (p_material_rid.is_null()) {
		return false;
	}
	MaterialSystem::Material material;
	if (!p_bridge.get_material(p_material_rid, material, false, false, true) || !material.is_volumetric_fog()) {
		return false;
	}
	CustomShaderProgram *program = custom_programs.get_or_compile(material.custom_shader_rid, material.custom_shader_version, CustomPass::VOLUMETRIC_FOG_SETUP);
	if (!program || program->get_compute_pipeline().is_null()) {
		return false;
	}

	RID param_buffer;
	const uint32_t param_size = uint32_t(material.custom_ubo_bytes.size());
	if (param_size > 0) {
		CachedMaterialBuffer *&entry = material_buffers[p_material_rid];
		if (!entry) {
			entry = memnew(CachedMaterialBuffer);
		}
		const uint64_t cur_tex_gen = p_bridge.get_bindless_texture_generation();
		const uint64_t cur_arr_gen = p_bridge.get_bindless_texture_array_generation();
		const uint64_t cur_t3d_gen = p_bridge.get_bindless_texture_3d_generation();
		if (entry->buffer.get_buffer().is_null() || entry->revision != material.revision ||
				entry->shader_version != material.custom_shader_version ||
				entry->tex_gen != cur_tex_gen || entry->arr_gen != cur_arr_gen || entry->t3d_gen != cur_t3d_gen) {
			LocalVector<uint8_t> packed;
			packed.resize_uninitialized(param_size);
			memcpy(packed.ptr(), material.custom_ubo_bytes.ptr(), param_size);
			for (const CustomTextureBinding &tex : material.custom_textures) {
				if (tex.param_offset + sizeof(uint32_t) > param_size) {
					continue;
				}
				const uint32_t handle = p_bridge.resolve_custom_texture(tex);
				memcpy(packed.ptr() + tex.param_offset, &handle, sizeof(uint32_t));
			}
			if (!entry->buffer.upload(packed, "Yutrel VolumetricFog Params")) {
				return false;
			}
			entry->revision = material.revision;
			entry->shader_version = material.custom_shader_version;
			entry->tex_gen = p_bridge.get_bindless_texture_generation();
			entry->arr_gen = p_bridge.get_bindless_texture_array_generation();
			entry->t3d_gen = p_bridge.get_bindless_texture_3d_generation();
		}
		param_buffer = entry->buffer.get_buffer();
	}

	r_program = program;
	r_param_buffer = param_buffer;
	return true;
}

bool VolumetricFogPass::prepare_and_render(const RenderInputs &p_inputs, History &r_history, FogPass &r_fog_pass) {
	if (!r_fog_pass.ensure_resources()) {
		return false;
	}
	const FogSettings &fog = p_inputs.environment.fog;
	if (!fog.enabled) {
		r_history.clear();
		r_fog_pass.update_disabled();
		return false;
	}

	const RenderSceneDataRD *scene = p_inputs.render_data.scene_data;
	ERR_FAIL_NULL_V(scene, false);

	// Unjittered inverse VP + depth_params for exact froxel world reconstruction.
	Projection correction;
	correction.set_depth_correction(scene->flip_y);
	const Projection proj = correction * scene->cam_projection;
	const Projection unjittered_vp = proj * Projection(scene->cam_transform.affine_inverse());
	const Projection unjittered_inv_vp = unjittered_vp.inverse();

	FogUniformsGPU gpu = {};
	store_projection_rows(unjittered_inv_vp, gpu.unjittered_inv_view_projection);
	if (r_history.valid) {
		memcpy(gpu.prev_unjittered_view_projection, r_history.prev_unjittered_vp, sizeof(gpu.prev_unjittered_view_projection));
		memcpy(gpu.prev_camera_forward, r_history.prev_camera_forward, sizeof(gpu.prev_camera_forward));
		memcpy(gpu.prev_camera_position, r_history.prev_camera_position, sizeof(gpu.prev_camera_position));
		memcpy(gpu.prev_froxel_depth_params, r_history.prev_froxel_depth_params, sizeof(gpu.prev_froxel_depth_params));
	} else {
		store_projection_rows(unjittered_vp, gpu.prev_unjittered_view_projection);
		memcpy(gpu.prev_camera_forward, p_inputs.frame.camera_forward, sizeof(gpu.prev_camera_forward));
		memcpy(gpu.prev_camera_position, p_inputs.frame.camera_position, sizeof(gpu.prev_camera_position));
	}
	gpu.depth_params[0] = proj.columns[2][2];
	gpu.depth_params[1] = proj.columns[3][2];
	gpu.depth_params[2] = proj.columns[2][3];
	gpu.depth_params[3] = proj.columns[3][3];

	gpu.layer0[0] = MAX(fog.primary.density, 0.0f);
	gpu.layer0[1] = MAX(fog.primary.height_falloff, 0.0001f);
	gpu.layer0[2] = fog.primary.height_offset;
	gpu.layer0[3] = MAX(fog.start_distance, 0.0f);

	gpu.layer1[0] = MAX(fog.secondary.density, 0.0f);
	gpu.layer1[1] = MAX(fog.secondary.height_falloff, 0.0001f);
	gpu.layer1[2] = fog.secondary.height_offset;
	gpu.layer1[3] = MAX(fog.cutoff_distance, 0.0f);

	gpu.inscattering_color[0] = MAX(fog.linear_inscattering_color.r, 0.0f);
	gpu.inscattering_color[1] = MAX(fog.linear_inscattering_color.g, 0.0f);
	gpu.inscattering_color[2] = MAX(fog.linear_inscattering_color.b, 0.0f);
	gpu.inscattering_color[3] = CLAMP(fog.max_opacity, 0.0f, 1.0f);

	gpu.directional_inscattering[0] = MAX(fog.linear_directional_inscattering_color.r, 0.0f);
	gpu.directional_inscattering[1] = MAX(fog.linear_directional_inscattering_color.g, 0.0f);
	gpu.directional_inscattering[2] = MAX(fog.linear_directional_inscattering_color.b, 0.0f);
	gpu.directional_inscattering[3] = MAX(fog.directional_inscattering_exponent, 1.0f);

	uint32_t flags = FOG_FLAG_ENABLED;
	if (fog.fog_affects_sky) {
		flags |= FOG_FLAG_AFFECTS_SKY;
	}

	const DirectionalLightItem *primary_sun = nullptr;
	if (!p_inputs.light_snapshot.directional_lights.is_empty()) {
		primary_sun = &p_inputs.light_snapshot.directional_lights[0];
		flags |= FOG_FLAG_HAS_SUN;
		gpu.sun_dir_and_dir_start[0] = primary_sun->params.direction[0];
		gpu.sun_dir_and_dir_start[1] = primary_sun->params.direction[1];
		gpu.sun_dir_and_dir_start[2] = primary_sun->params.direction[2];
		gpu.sun_radiance_and_sky[0] = primary_sun->params.radiance[0];
		gpu.sun_radiance_and_sky[1] = primary_sun->params.radiance[1];
		gpu.sun_radiance_and_sky[2] = primary_sun->params.radiance[2];
		gpu.counts_and_ids[1] = 0xFFFFFFFFu;
		gpu.counts_and_ids[2] = float_to_bits(primary_sun->shadow_enabled ? primary_sun->shadow_opacity : 0.0f);
	} else {
		gpu.counts_and_ids[1] = 0xFFFFFFFFu;
		gpu.counts_and_ids[2] = float_to_bits(0.0f);
	}
	gpu.sun_dir_and_dir_start[3] = MAX(fog.directional_inscattering_start_distance, 0.0f);
	gpu.sun_radiance_and_sky[3] = p_inputs.sky_params.intensity;

	// Aerial Perspective parameters (folded into FogPass when SkyAtmosphere is active).
	RID ap_3d;
	if (p_inputs.atmosphere_ready && p_inputs.want_aerial_perspective && p_inputs.atmosphere_pass) {
		const SkyAtmosphereSettings &atmo = p_inputs.environment.atmosphere;
		if (atmo.aerial_perspective_view_distance_scale > 0.0f && p_inputs.atmosphere_pass->get_aerial_perspective_lut().is_valid()) {
			flags |= FOG_FLAG_AP_ENABLED;
			ap_3d = p_inputs.atmosphere_pass->get_aerial_perspective_lut();
			constexpr float AP_DEPTH = 32.0f;
			const float max_dist_km = MAX(atmo.aerial_perspective_max_distance_km, 1.0f);
			const float slice_len_km = max_dist_km / AP_DEPTH;
			gpu.heightmap_params[2] = MAX(atmo.aerial_perspective_start_depth_km, 0.0f);
			gpu.heightmap_params[3] = atmo.aerial_perspective_view_distance_scale;
			gpu.ap_depth_params[0] = AP_DEPTH;
			gpu.ap_depth_params[1] = 1.0f / AP_DEPTH;
			gpu.ap_depth_params[2] = slice_len_km;
			gpu.ap_depth_params[3] = 1.0f / slice_len_km;
		}
	}

	gpu.noise_and_sky_rot[1] = p_inputs.sky_params.sin_rot;
	gpu.noise_and_sky_rot[2] = p_inputs.sky_params.cos_rot;
	gpu.noise_and_sky_rot[3] = p_inputs.frame.time;
	gpu.counts_and_ids[3] = p_inputs.frame.frame_index;

	if (!fog.volumetric_enabled) {
		r_history.clear();
		gpu.grid_size_flags[3] = flags;
		r_fog_pass.update_uniforms(gpu, RID(), RID(), ap_3d, false);
		return true;
	}

	if (!_initialize_dummies()) {
		gpu.grid_size_flags[3] = flags;
		r_fog_pass.update_uniforms(gpu, RID(), RID(), ap_3d, false);
		return true;
	}

	const uint32_t px_size = uint32_t(CLAMP(fog.volumetric_grid_pixel_size, 4, 16));
	const uint32_t grid_w = MAX(1u, uint32_t(Math::division_round_up(p_inputs.targets.region.size.x, int(px_size))));
	const uint32_t grid_h = MAX(1u, uint32_t(Math::division_round_up(p_inputs.targets.region.size.y, int(px_size))));
	const uint32_t grid_d = uint32_t(CLAMP(fog.volumetric_depth_slices, 16, 256));
	const bool colored = fog.volumetric_colored_transmittance;

	const bool want_lf = primary_sun && primary_sun->light_function_material.is_valid() && p_inputs.light_function_pass && p_inputs.material_system &&
			p_inputs.light_function_pass->is_valid_light_function(primary_sun->light_function_material, *p_inputs.material_system);

	if (!r_history.ensure(grid_w, grid_h, grid_d, colored, want_lf, packed_rgb_supported)) {
		gpu.grid_size_flags[3] = flags;
		r_fog_pass.update_uniforms(gpu, RID(), RID(), ap_3d, false);
		return true;
	}

	if (p_inputs.reset) {
		r_history.valid = false;
	}

	const float z_near = MAX(p_inputs.frame.z_near, 0.05f);
	const float view_dist = MAX(fog.volumetric_view_distance, z_near + 1.0f);
	const float dist_scale = CLAMP(fog.volumetric_depth_distribution_scale, 1.0f, 512.0f);
	const float exp_k = std::log2(1.0f + dist_scale);
	const float inv_denom = 1.0f / dist_scale;

	gpu.grid_size_flags[0] = grid_w;
	gpu.grid_size_flags[1] = grid_h;
	gpu.grid_size_flags[2] = grid_d;
	gpu.inv_grid_size_dist_scale[0] = 1.0f / float(grid_w);
	gpu.inv_grid_size_dist_scale[1] = 1.0f / float(grid_h);
	gpu.inv_grid_size_dist_scale[2] = 1.0f / float(grid_d);
	gpu.inv_grid_size_dist_scale[3] = dist_scale;

	gpu.froxel_depth_params[0] = z_near;
	gpu.froxel_depth_params[1] = view_dist;
	gpu.froxel_depth_params[2] = exp_k;
	gpu.froxel_depth_params[3] = inv_denom;
	if (!r_history.valid) {
		memcpy(gpu.prev_froxel_depth_params, gpu.froxel_depth_params, sizeof(gpu.prev_froxel_depth_params));
	}

	gpu.volumetric_albedo_ext[0] = CLAMP(fog.linear_volumetric_albedo.r, 0.0f, 1.0f);
	gpu.volumetric_albedo_ext[1] = CLAMP(fog.linear_volumetric_albedo.g, 0.0f, 1.0f);
	gpu.volumetric_albedo_ext[2] = CLAMP(fog.linear_volumetric_albedo.b, 0.0f, 1.0f);
	gpu.volumetric_albedo_ext[3] = MAX(fog.volumetric_extinction_scale, 0.0f);

	gpu.volumetric_absorption_g[0] = MAX(fog.linear_volumetric_absorption_color.r, 0.0f);
	gpu.volumetric_absorption_g[1] = MAX(fog.linear_volumetric_absorption_color.g, 0.0f);
	gpu.volumetric_absorption_g[2] = MAX(fog.linear_volumetric_absorption_color.b, 0.0f);
	gpu.volumetric_absorption_g[3] = CLAMP(fog.volumetric_scattering_distribution, -0.95f, 0.95f);

	gpu.volumetric_emissive_hist[0] = MAX(fog.linear_volumetric_emissive.r, 0.0f);
	gpu.volumetric_emissive_hist[1] = MAX(fog.linear_volumetric_emissive.g, 0.0f);
	gpu.volumetric_emissive_hist[2] = MAX(fog.linear_volumetric_emissive.b, 0.0f);
	gpu.volumetric_emissive_hist[3] = fog.volumetric_temporal_reprojection ? CLAMP(fog.volumetric_temporal_history_weight, 0.0f, 0.98f) : 0.0f;

	gpu.volumetric_intensities[0] = MAX(fog.volumetric_directional_intensity, 0.0f);
	gpu.volumetric_intensities[1] = MAX(fog.volumetric_local_light_intensity, 0.0f);
	gpu.volumetric_intensities[2] = MAX(fog.volumetric_indirect_intensity, 0.0f);
	gpu.volumetric_intensities[3] = p_inputs.frame.delta_time;

	gpu.noise_params[0] = fog.volumetric_noise_wind_velocity.x;
	gpu.noise_params[1] = fog.volumetric_noise_wind_velocity.y;
	gpu.noise_params[2] = fog.volumetric_noise_wind_velocity.z;
	gpu.noise_params[3] = MAX(fog.volumetric_noise_scale, 0.0001f);
	gpu.noise_and_sky_rot[0] = CLAMP(fog.volumetric_noise_intensity, 0.0f, 1.0f);

	RID heightmap_rd = dummy_heightmap_2d;
	if (fog.volumetric_heightmap_rid.is_valid()) {
		const RID resolved = RendererRD::TextureStorage::get_singleton()->texture_get_rd_texture(fog.volumetric_heightmap_rid, false);
		if (resolved.is_valid()) {
			heightmap_rd = resolved;
			flags |= FOG_FLAG_HAS_HEIGHTMAP;
			const Vector2 extent = fog.volumetric_heightmap_world_max_xz - fog.volumetric_heightmap_world_min_xz;
			gpu.heightmap_bounds[0] = fog.volumetric_heightmap_world_min_xz.x;
			gpu.heightmap_bounds[1] = fog.volumetric_heightmap_world_min_xz.y;
			gpu.heightmap_bounds[2] = Math::abs(extent.x) > 1e-4f ? (1.0f / extent.x) : 0.0f;
			gpu.heightmap_bounds[3] = Math::abs(extent.y) > 1e-4f ? (1.0f / extent.y) : 0.0f;
			gpu.heightmap_params[0] = fog.volumetric_heightmap_scale;
			gpu.heightmap_params[1] = fog.volumetric_heightmap_offset;
		}
	}

	// Upload local YutrelFogVolume SSBO (always upload >= 1 entry so SSBO is valid).
	const uint32_t vol_count = MIN(uint32_t(p_inputs.volumes.size()), FogVolumeSettings::MAX_ACTIVE_VOLUMES);
	LocalVector<FogVolumeGPU> gpu_volumes;
	gpu_volumes.resize(MAX(vol_count, 1u));
	if (vol_count == 0) {
		gpu_volumes[0] = {};
	} else {
		for (uint32_t i = 0; i < vol_count; ++i) {
			const FogVolumeSettings &src = p_inputs.volumes[i];
			FogVolumeGPU &dst = gpu_volumes[i];
			store_transform_3x4(src.world_to_local, dst.world_to_local);
			dst.albedo_density[0] = CLAMP(src.linear_albedo.r, 0.0f, 1.0f);
			dst.albedo_density[1] = CLAMP(src.linear_albedo.g, 0.0f, 1.0f);
			dst.albedo_density[2] = CLAMP(src.linear_albedo.b, 0.0f, 1.0f);
			dst.albedo_density[3] = MAX(src.density, 0.0f);
			dst.absorption_ext_scale[0] = MAX(src.linear_absorption_color.r, 0.0f);
			dst.absorption_ext_scale[1] = MAX(src.linear_absorption_color.g, 0.0f);
			dst.absorption_ext_scale[2] = MAX(src.linear_absorption_color.b, 0.0f);
			dst.absorption_ext_scale[3] = MAX(src.extinction_scale, 0.0f);
			dst.emissive_phase_g[0] = MAX(src.linear_emissive.r, 0.0f);
			dst.emissive_phase_g[1] = MAX(src.linear_emissive.g, 0.0f);
			dst.emissive_phase_g[2] = MAX(src.linear_emissive.b, 0.0f);
			dst.emissive_phase_g[3] = CLAMP(src.scattering_distribution, -0.95f, 0.95f);
			dst.height_and_weights[0] = MAX(src.height_falloff, 0.0f);
			dst.height_and_weights[1] = src.height_offset;
			dst.height_and_weights[2] = MAX(src.main_light_scale, 0.0f);
			dst.height_and_weights[3] = CLAMP(src.light_function_weight, 0.0f, 1.0f);
			dst.shape_and_params[0] = uint32_t(src.shape);
			dst.shape_and_params[1] = uint32_t(src.blend_mode);
			dst.shape_and_params[2] = float_to_bits(CLAMP(src.edge_fade, 0.0f, 1.0f));
			dst.shape_and_params[3] = float_to_bits(CLAMP(src.noise_strength, 0.0f, 1.0f));
		}
	}
	if (!volume_buffer.upload(gpu_volumes, "Yutrel VolumetricFog Volumes SSBO")) {
		gpu.grid_size_flags[3] = flags;
		r_fog_pass.update_uniforms(gpu, RID(), RID(), ap_3d, false);
		return true;
	}
	gpu.counts_and_ids[0] = vol_count;

	flags |= FOG_FLAG_VOLUMETRIC_ENABLED;
	if (colored) {
		flags |= FOG_FLAG_COLORED_TRANSMITTANCE;
	}
	if (r_history.valid && fog.volumetric_temporal_reprojection) {
		flags |= FOG_FLAG_TEMPORAL_VALID;
	}
	const bool use_rt_shadows = p_inputs.rt_ready && p_inputs.rt_scene && p_inputs.rt_scene->has_tlas() &&
			p_inputs.environment.shadow_mode == ShadowMode::RAY_TRACED;
	bool uploaded_csm = false;
	if (use_rt_shadows) {
		flags |= FOG_FLAG_HAS_RT_SHADOWS;
	} else if (p_inputs.has_csm && primary_sun && primary_sun->shadow.cascade_count > 0 && p_inputs.csm_pass && p_inputs.csm_pass->get_depth_array().is_valid()) {
		LocalVector<CSMShadowData> csm_one;
		csm_one.push_back(primary_sun->shadow);
		if (csm_shadow_buffer.upload(csm_one, "Yutrel VolumetricFog CSM")) {
			flags |= FOG_FLAG_HAS_CSM;
			gpu.counts_and_ids[1] = 0u;
			uploaded_csm = true;
		}
	}
	if (p_inputs.has_local_clusters && p_inputs.local_light_pass && !p_inputs.local_light_pass->get_lights().is_empty()) {
		flags |= FOG_FLAG_HAS_LOCAL_LIGHTS;
	}
	if (p_inputs.ibl_ready && p_inputs.ibl_pass && p_inputs.ibl_pass->get_sh_buffer().is_valid()) {
		flags |= FOG_FLAG_HAS_IBL;
	}

	// Resolve Lumen Translucency Volume bindings (bindings 20, 21, 22 from TransparentIndirectExtension).
	RID lumen_tv_ubo = dummy_lumen_tv_ubo;
	RID lumen_tv_sh0 = dummy_sampled_black_3d;
	RID lumen_tv_sh1 = dummy_sampled_black_3d;
	if (p_inputs.indirect.transparent_indirect.is_valid()) {
		for (const RD::Uniform &u : p_inputs.indirect.transparent_indirect.uniforms) {
			if (u.get_id_count() == 0) {
				continue;
			}
			if (u.binding == 20) {
				lumen_tv_ubo = u.get_id(0);
			} else if (u.binding == 21) {
				lumen_tv_sh0 = u.get_id(0);
			} else if (u.binding == 22) {
				lumen_tv_sh1 = u.get_id(0);
			}
		}
		if (lumen_tv_ubo != dummy_lumen_tv_ubo && lumen_tv_sh0 != dummy_sampled_black_3d && lumen_tv_sh1 != dummy_sampled_black_3d) {
			flags |= FOG_FLAG_HAS_LUMEN_TV;
		}
	}
	if ((flags & FOG_FLAG_HAS_LUMEN_TV) == 0u && p_inputs.indirect.world_gi.is_active()) {
		flags |= FOG_FLAG_HAS_DDGI;
	}

	// Check LightFunction volumetric pass readiness before locking flags & UBO.
	bool lf_ready = false;
	if (want_lf && r_history.light_function_3d.is_valid()) {
		flags |= FOG_FLAG_HAS_LIGHT_FUNCTION;
	}

	const bool has_hzb = p_inputs.hzb.is_valid() && p_inputs.hzb.view_size == p_inputs.targets.region.size;
	const RID furthest_hzb = has_hzb ? p_inputs.hzb.furthest_hzb : dummy_hzb_2d;
	if (has_hzb) {
		flags |= FOG_FLAG_HAS_HZB;
		gpu.hzb_params[0] = uint32_t(p_inputs.hzb.hzb_size.x);
		gpu.hzb_params[1] = uint32_t(p_inputs.hzb.hzb_size.y);
		gpu.hzb_params[2] = p_inputs.hzb.mip_count;
		gpu.hzb_params[3] = p_inputs.require_full_depth_medium ? 1u : 0u;
	}

	gpu.grid_size_flags[3] = flags;
	r_fog_pass.update_uniforms(gpu, r_history.integrated_inscatter, colored ? r_history.integrated_transmittance : RID(), ap_3d, colored);

	const ScopedGpuLabel total_label("Yutrel VolumetricFogPass", Color(0.45, 0.72, 0.90));
	RD *rd = RD::get_singleton();
	const uint32_t groups_x = (grid_w + 3u) / 4u;
	const uint32_t groups_y = (grid_h + 3u) / 4u;
	const uint32_t groups_z = (grid_d + 3u) / 4u;

	// Stage 0 (optional): Directional LightFunction evaluation on 3D froxel grid.
	if (want_lf && r_history.light_function_3d.is_valid()) {
		RENDER_TIMESTAMP("Yutrel Volumetric Fog LightFunc");
		LightFunctionPass::VolumetricInputs lf_in;
		lf_in.frame_buffer = p_inputs.frame_buffer;
		lf_in.fog_uniforms = r_fog_pass.get_uniforms_buffer();
		lf_in.blue_noise = p_inputs.blue_noise;
		lf_in.furthest_hzb = furthest_hzb;
		lf_in.output_3d = r_history.light_function_3d;
		lf_in.grid_w = grid_w;
		lf_in.grid_h = grid_h;
		lf_in.grid_d = grid_d;
		memcpy(lf_in.light_dir, primary_sun->params.direction, sizeof(lf_in.light_dir));
		lf_ready = p_inputs.light_function_pass->render_volumetric(lf_in, primary_sun->light_function_material, *p_inputs.material_system);
	}
	if ((flags & FOG_FLAG_HAS_LIGHT_FUNCTION) != 0u && !lf_ready) {
		flags &= ~FOG_FLAG_HAS_LIGHT_FUNCTION;
		gpu.grid_size_flags[3] = flags;
		r_fog_pass.update_uniforms(gpu, r_history.integrated_inscatter, colored ? r_history.integrated_transmittance : RID(), ap_3d, colored);
	}

	// Stage 1: Material Setup (either @domain(volumetric_fog) custom shader or built-in).
	RENDER_TIMESTAMP("Yutrel Volumetric Fog Setup");
	{
		CustomShaderProgram *custom_program = nullptr;
		RID custom_param_buffer;
		const bool use_custom = fog.volumetric_material_rid.is_valid() && p_inputs.material_system &&
				_prepare_custom_material(fog.volumetric_material_rid, *p_inputs.material_system, custom_program, custom_param_buffer);

		const LocalVector<Uniform> setup_uniforms = {
			Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_inputs.frame_buffer),
			Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, r_fog_pass.get_uniforms_buffer()),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_inputs.blue_noise),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, heightmap_rd),
			Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, volume_buffer.get_buffer()),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 5, r_history.vbuffer_a),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 6, r_history.vbuffer_b),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 7, r_history.vbuffer_c),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 8, r_history.vbuffer_emissive),
			Uniform(RD::UNIFORM_TYPE_SAMPLER, 9, p_inputs.material_system ? p_inputs.material_system->get_material_sampler() : linear_clamp_sampler),
			Uniform(RD::UNIFORM_TYPE_SAMPLER, 10, linear_clamp_sampler),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 11, furthest_hzb),
		};

		if (use_custom) {
			const RID set0 = custom_program->uniform_set(0, setup_uniforms);
			const RID set1 = custom_program->material_set(custom_param_buffer, *p_inputs.material_system);
			if (set0.is_valid()) {
				const ScopedGpuLabel label("VolumetricFog Setup (Custom)", Color(0.5, 0.8, 0.95));
				const RD::ComputeListID list = rd->compute_list_begin();
				rd->compute_list_bind_compute_pipeline(list, custom_program->get_compute_pipeline());
				rd->compute_list_bind_uniform_set(list, set0, 0);
				if (set1.is_valid()) {
					rd->compute_list_bind_uniform_set(list, set1, 1);
				}
				rd->compute_list_dispatch(list, groups_x, groups_y, groups_z);
				rd->compute_list_end();
			}
		} else if (builtin_setup_shader.prepare("volumetric_fog_setup.slang")) {
			const RID set0 = UniformSetCacheRD::get_singleton()->get_cache_vec(builtin_setup_shader.shader.get_shader(), 0, setup_uniforms);
			if (set0.is_valid()) {
				const ScopedGpuLabel label("VolumetricFog Setup", Color(0.5, 0.8, 0.95));
				const RD::ComputeListID list = rd->compute_list_begin();
				rd->compute_list_bind_compute_pipeline(list, builtin_setup_shader.pipeline);
				rd->compute_list_bind_uniform_set(list, set0, 0);
				rd->compute_list_dispatch(list, groups_x, groups_y, groups_z);
				rd->compute_list_end();
			}
		}
	}

	// Stage 2: Lighting Injection + Irradiance-Only Temporal Reprojection.
	RENDER_TIMESTAMP("Yutrel Volumetric Fog Light");
	const uint32_t curr_slot = r_history.ping;
	const uint32_t prev_slot = curr_slot ^ 1u;
	{
		ComputePipeline &active_light_shader = use_rt_shadows ? light_rt_shader : light_shader;
		const char *shader_name = use_rt_shadows ? "volumetric_fog_light_rt.slang" : "volumetric_fog_light.slang";
		if (active_light_shader.prepare(shader_name)) {
			const RID shader = active_light_shader.shader.get_shader();
			const RID hist_scatter = r_history.valid ? r_history.scatter_history[prev_slot] : dummy_sampled_black_3d;
			const RID lf_tex = lf_ready ? r_history.light_function_3d : dummy_sampled_r16f_white_3d;
			const RID ibl_sh = ((flags & FOG_FLAG_HAS_IBL) != 0u) ? p_inputs.ibl_pass->get_sh_buffer() : dummy_sh_buffer;
			const RID csm_buf = uploaded_csm ? csm_shadow_buffer.get_buffer() : dummy_csm_buffer;
			const RID csm_arr = uploaded_csm ? p_inputs.csm_pass->get_depth_array() : dummy_csm_array;
			const RID cmp_smp = p_inputs.csm_comparison_sampler.is_valid() ? p_inputs.csm_comparison_sampler : dummy_comparison_sampler;

			const WorldGIBindings &wgi = p_inputs.indirect.world_gi;
			LocalVector<Uniform> set0_uniforms;
			set0_uniforms.reserve(24);
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_inputs.frame_buffer));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, r_fog_pass.get_uniforms_buffer()));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_inputs.blue_noise));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, r_history.vbuffer_a));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, r_history.vbuffer_b));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, r_history.vbuffer_c));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, lf_tex));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, hist_scatter));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_IMAGE, 8, r_history.scatter_history[curr_slot]));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, ibl_sh));
			if (wgi.uniform_buffer.is_valid() && wgi.textures[0].is_valid() && wgi.textures[1].is_valid() && wgi.textures[2].is_valid()) {
				wgi.append_uniforms(set0_uniforms, 10); // bindings 10, 11, 12, 13
			} else {
				set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 10, dummy_world_gi_ubo));
				set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 11, dummy_ddgi_rgba_array));
				set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 12, dummy_ddgi_rg_array));
				set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 13, dummy_ddgi_rgba_array));
			}
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 14, lumen_tv_ubo));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 15, lumen_tv_sh0));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 16, lumen_tv_sh1));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 17, csm_buf));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 18, csm_arr));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_SAMPLER, 19, p_inputs.material_system ? p_inputs.material_system->get_linear_clamp_sampler() : linear_clamp_sampler));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_SAMPLER, 20, cmp_smp));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 21, furthest_hzb));
			const CloudShadowProjection cloud_projection = p_inputs.clouds ? p_inputs.clouds->get_shadow_projection() : CloudShadowProjection{};
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 22, p_inputs.clouds ? p_inputs.clouds->get_shadow_map() : dummy_cloud_shadow));
			set0_uniforms.push_back(Uniform(RD::UNIFORM_TYPE_TEXTURE, 23, p_inputs.light_snapshot.area_light_atlas));

			const RID set0 = UniformSetCacheRD::get_singleton()->get_cache_vec(shader, 0, set0_uniforms);
			RID set1;
			if ((flags & FOG_FLAG_HAS_LOCAL_LIGHTS) != 0u) {
				set1 = p_inputs.local_light_pass->get_clustered_set(shader, 1);
			} else {
				const LocalVector<Uniform> dummy_cluster = {
					Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, dummy_local_lights_ssbo),
					Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, dummy_cluster_grid),
					Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, dummy_cluster_indices),
					Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 3, dummy_cluster_params_ubo),
				};
				set1 = UniformSetCacheRD::get_singleton()->get_cache_vec(shader, 1, dummy_cluster);
			}
			RID set2;
			if (use_rt_shadows) {
				set2 = p_inputs.rt_scene->get_uniform_set(shader, 2);
			}

			if (set0.is_valid() && set1.is_valid() && (!use_rt_shadows || set2.is_valid())) {
				const ScopedGpuLabel label(use_rt_shadows ? Span<char>("VolumetricFog Light (HWRT)") : Span<char>("VolumetricFog Light"), Color(0.55, 0.78, 0.98));
				const RD::ComputeListID list = rd->compute_list_begin();
				rd->compute_list_bind_compute_pipeline(list, active_light_shader.pipeline);
				rd->compute_list_bind_uniform_set(list, set0, 0);
				rd->compute_list_bind_uniform_set(list, set1, 1);
				if (use_rt_shadows) {
					rd->compute_list_bind_uniform_set(list, set2, 2);
				}
				rd->compute_list_set_push_constant(list, &cloud_projection, sizeof(cloud_projection));
				rd->compute_list_dispatch(list, groups_x, groups_y, groups_z);
				rd->compute_list_end();
			}
		}
	}

	// Stage 3: Front-to-back raymarch integration along Z (combines filtered lighting radiance with exact Setup medium).
	RENDER_TIMESTAMP("Yutrel Volumetric Fog Integrate");
	if (integrate_shader.prepare("volumetric_fog_integrate.slang")) {
		const RID shader = integrate_shader.shader.get_shader();
		const RID out_trans = (colored && r_history.integrated_transmittance.is_valid()) ? r_history.integrated_transmittance : dummy_storage_rgba8_3d;

		const LocalVector<Uniform> integrate_uniforms = {
			Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_inputs.frame_buffer),
			Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, r_fog_pass.get_uniforms_buffer()),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, r_history.scatter_history[curr_slot]),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, r_history.vbuffer_a),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, r_history.vbuffer_b),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, r_history.vbuffer_c),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, r_history.vbuffer_emissive),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 7, r_history.integrated_inscatter),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 8, out_trans),
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 9, furthest_hzb),
		};
		const RID set0 = UniformSetCacheRD::get_singleton()->get_cache_vec(shader, 0, integrate_uniforms);
		if (set0.is_valid()) {
			const ScopedGpuLabel label("VolumetricFog Integrate", Color(0.4, 0.65, 0.88));
			const RD::ComputeListID list = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(list, integrate_shader.pipeline);
			rd->compute_list_bind_uniform_set(list, set0, 0);
			rd->compute_list_dispatch(list, (grid_w + 7u) / 8u, (grid_h + 7u) / 8u, 1u);
			rd->compute_list_end();
		}
	}

	// Save temporal history metadata for next frame.
	store_projection_rows(unjittered_vp, r_history.prev_unjittered_vp);
	memcpy(r_history.prev_camera_forward, p_inputs.frame.camera_forward, sizeof(r_history.prev_camera_forward));
	memcpy(r_history.prev_camera_position, p_inputs.frame.camera_position, sizeof(r_history.prev_camera_position));
	memcpy(r_history.prev_froxel_depth_params, gpu.froxel_depth_params, sizeof(r_history.prev_froxel_depth_params));
	r_history.ping = prev_slot;
	r_history.valid = true;

	return true;
}

} // namespace yutrel
