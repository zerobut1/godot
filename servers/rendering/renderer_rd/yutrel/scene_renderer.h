/**************************************************************************/
/*  scene_renderer.h                                                      */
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

#include "lumen/lumen_blue_noise.h"
#include "lumen/lumen_indirect_provider.h"
#include "material_system.h"
#include "passes/auto_exposure_pass.h"
#include "passes/base_pass.h"
#include "passes/bloom_pass.h"
#include "passes/csm_shadow_pass.h"
#include "passes/custom_sky_pass.h"
#include "passes/debug_view_pass.h"
#include "passes/decal_pass.h"
#include "passes/directional_light_pass.h"
#include "passes/dof_pass.h"
#include "passes/fog_pass.h"
#include "passes/forward_pass.h"
#include "passes/frame_history_pass.h"
#include "passes/hzb_pass.h"
#include "passes/ibl_pass.h"
#include "passes/lens_flare_pass.h"
#include "passes/light_function_pass.h"
#include "passes/local_light_pass.h"
#include "passes/motion_blur_pass.h"
#include "passes/particle_heightfield_pass.h"
#include "passes/particle_pass.h"
#include "passes/path_tracer_pass.h"
#include "passes/rt_geometry_history_pass.h"
#include "passes/rt_shadow_pass.h"
#include "passes/shadow_mask_pass.h"
#include "passes/skinning_pass.h"
#include "passes/sky_atmosphere_pass.h"
#include "passes/skybox_pass.h"
#include "passes/standard_indirect_provider.h"
#include "passes/subsurface_pass.h"
#include "passes/tonemap_pass.h"
#include "passes/transparent_pass.h"
#include "passes/upscaler_pass.h"
#include "passes/volumetric_cloud_pass.h"
#include "passes/volumetric_fog_pass.h"
#include "rd_helpers.h"
#include "scene_textures.h"

#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"

#ifdef TOOLS_ENABLED
#include "passes/editor_gizmo_pass.h"
#endif

namespace yutrel {

struct PipelineState;
struct FrameTemporaries;

class SceneRenderer : public RendererSceneRenderRD {
	class GeometryInstance : public RenderGeometryInstanceBase {
		Data instance_data;
		Transform3D prev_transform;
		Basis cached_normal_basis;
		real_t cached_determinant = 1.0;
		uint64_t prev_transform_change_frame = 0;
		bool has_transform = false;
		bool has_valid_normal_basis = true;
		bool teleported = false;
		mutable GPUScene::InstanceSyncState gpu_sync;

	public:
		GeometryInstance(RID p_base, RSE::InstanceType p_type) {
			data = &instance_data;
			data->base = p_base;
			data->base_type = p_type;
		}

		void set_transform(const Transform3D &p_transform, const AABB &p_aabb, const AABB &p_transformed_aabb) override;
		void reset_motion_vectors() override;
		const Transform3D &get_prev_transform(uint64_t p_current_frame) const {
			return has_transform && prev_transform_change_frame == p_current_frame ? prev_transform : transform;
		}
		real_t get_cached_determinant() const { return cached_determinant; }
		const Basis &get_cached_normal_basis() const { return cached_normal_basis; }
		bool has_cached_transform() const { return has_transform; }
		bool has_cached_valid_normal_basis() const { return has_valid_normal_basis; }
		bool is_teleported_on_frame(uint64_t p_current_frame) const { return teleported && prev_transform_change_frame == p_current_frame; }
		GPUScene::InstanceSyncState &get_gpu_sync() const { return gpu_sync; }

		void _mark_dirty() override { ++gpu_sync.structural_version; }
		void set_use_lightmap(RID p_lightmap_instance, const Rect2 &p_lightmap_uv_scale, int p_lightmap_slice_index) override {}
		void set_lightmap_capture(const Color *p_sh9) override {}
		void clear_light_instances() override {}
		void pair_light_instance(const RID p_light_instance, RSE::LightType p_light_type, uint32_t p_placement_idx) override {}
		void pair_reflection_probe_instances(const RID *p_reflection_probe_instances, uint32_t p_reflection_probe_instance_count) override {}
		void pair_decal_instances(const RID *p_decal_instances, uint32_t p_decal_instance_count) override {}
		void pair_voxel_gi_instances(const RID *p_voxel_gi_instances, uint32_t p_voxel_gi_instance_count) override {}
		void set_softshadow_projector_pairing(bool p_softshadow, bool p_projector) override {}
	};

	MaterialSystem material_system;
	GPUScene gpu_scene;
	SkinningPass skinning_pass;
	ParticlePass particle_pass;
	ParticleHeightfieldPass particle_heightfield_pass;
	RID frame_buffer;
	BasePass base_pass;
	DecalPass decal_pass;
	ForwardPass forward_pass;
	HZBPass hzb_pass;
	ObjectID indirect_frame_passes_id;
	CSMShadowPass csm_shadow_pass;
	ShadowMaskPass shadow_mask_pass;
	LightFunctionPass light_function_pass;
	DirectionalLightPass directional_light_pass;
	LocalLightPass local_light_pass;
	IBLPass ibl_pass;
	SubsurfacePass subsurface_pass;
	CustomSkyPass custom_sky_pass;
	SkyAtmospherePass sky_atmosphere_pass;
	VolumetricCloudPass volumetric_cloud_pass;
	SkyboxPass skybox_pass;
	LumenBlueNoise shared_blue_noise;
	VolumetricFogPass volumetric_fog_pass;
	FogPass fog_pass;
	TransparentPass transparent_pass;
	DepthOfFieldPass dof_pass;
	MotionBlurPass motion_blur_pass;
	AutoExposurePass auto_exposure_pass;
	BloomPass bloom_pass;
	LensFlarePass lens_flare_pass;
	TonemapPass tonemap_pass;
	UpscalerPass upscaler_pass;
	ShaderProgram depth_copy_shader;
	PipelineCacheRD depth_copy_pipeline;
	ComputePipeline scene_depth_copy_shader;
	ComputePipeline scene_color_copy_shader;
	DebugViewPass debug_view_pass;
	RayTracingScene rt_scene;
	PathTracerPass path_tracer_pass;
	StandardIndirectProvider standard_provider;
	LumenIndirectProvider lumen_provider;
	RTGeometryHistoryPass rt_geometry_history_pass;
	RTShadowPass rt_shadow_pass;
	bool runtime_path_tracing = false;
#ifdef TOOLS_ENABLED
	EditorGizmoPass editor_gizmos;
#endif

	bool _prepare_frame_and_inputs(PipelineState &r_state, FrameTemporaries &r_frame);
	bool _upload_directional_lights(FrameTemporaries &r_frame);
	void _render_path_tracer_path(const PipelineState &p_state, FrameTemporaries &r_frame, const Color &p_default_color);
	bool _render_geometry_and_decals(PipelineState &r_state, FrameTemporaries &r_frame, IndirectLightingInputs &r_inputs, const Color &p_default_color);
	bool _render_shadows_and_lighting(PipelineState &r_state, FrameTemporaries &r_frame, IndirectLightingInputs &r_inputs);
	bool _render_atmosphere_and_translucency(const PipelineState &p_state, FrameTemporaries &r_frame, IndirectLightingInputs &r_inputs);
	void _render_post_and_output(const PipelineState &p_state, FrameTemporaries &r_frame, const IndirectLightingInputs &p_inputs);

	IndirectLightingProvider *_select_indirect_provider(EnvironmentSettings &r_environment);
	bool _is_provider_debug_view(DebugViewMode p_mode) const;
	void _copy_output_depth(const SceneTextures &p_targets, Vector2 p_jitter_px);
	bool _copy_scene_depth(const Ref<RenderSceneBuffersRD> &p_buffers, SceneTextures &r_targets);
	bool _copy_scene_color(const Ref<RenderSceneBuffersRD> &p_buffers, SceneTextures &r_targets);
	void _collect_geometry(const RenderDataRD &p_data, bool p_particle_motion = false);
	bool _prepare_targets(FrameTemporaries &r_frame, bool p_enable_upscaler, UpscalerMode p_mode, UpscalerQuality p_quality, bool p_ray_reconstruction) const;
	bool _prepare_passes();
	bool _is_runtime_path_tracing() const;
	static void _on_rd_texture_replaced(RID p_old_texture, RID p_new_texture, void *p_userdata);

protected:
	void setup_render_buffer_data(Ref<RenderSceneBuffersRD> p_render_buffers) override;
	void _render_scene(RenderDataRD *p_render_data, const Color &p_default_color) override;
	void _render_material(const Transform3D &p_cam_transform, const Projection &p_cam_projection, bool p_cam_orthogonal, const PagedArray<RenderGeometryInstance *> &p_instances, RID p_framebuffer, const Rect2i &p_region, float p_exposure_normalization) override {}
	void _render_uv2(const PagedArray<RenderGeometryInstance *> &p_instances, RID p_framebuffer, const Rect2i &p_region) override {}
	void _render_sdfgi(Ref<RenderSceneBuffersRD> p_render_buffers, const Vector3i &p_from, const Vector3i &p_size, const AABB &p_bounds, const PagedArray<RenderGeometryInstance *> &p_instances, const RID &p_albedo_texture, const RID &p_emission_texture, const RID &p_emission_aniso_texture, const RID &p_geom_facing_texture, float p_exposure_normalization) override {}
	void _render_particle_collider_heightfield(RID p_fb, const Transform3D &p_cam_transform, const Projection &p_cam_projection, const PagedArray<RenderGeometryInstance *> &p_instances) override;
	RID _render_buffers_get_normal_texture(Ref<RenderSceneBuffersRD> p_render_buffers) override { return RID(); }
	RID _render_buffers_get_velocity_texture(Ref<RenderSceneBuffersRD> p_render_buffers) override;

public:
	RenderGeometryInstance *geometry_instance_create(RID p_base) override;
	void geometry_instance_free(RenderGeometryInstance *p_geometry_instance) override;
	uint32_t geometry_instance_get_pair_mask() override { return 0; }
	uint32_t get_max_lights_total() override { return 0; }
	uint32_t get_max_lights_per_mesh() override { return 0; }
	void mesh_generate_pipelines(RID p_mesh, bool p_background_compilation) override {}
	uint32_t get_pipeline_compilations(RSE::PipelineSource p_source) override { return 0; }

	void sdfgi_update(const Ref<RenderSceneBuffers> &p_render_buffers, RID p_environment, const Vector3 &p_world_position) override {}
	int sdfgi_get_pending_region_count(const Ref<RenderSceneBuffers> &p_render_buffers) const override { return 0; }
	AABB sdfgi_get_pending_region_bounds(const Ref<RenderSceneBuffers> &p_render_buffers, int p_region) const override { return AABB(); }
	uint32_t sdfgi_get_pending_region_cascade(const Ref<RenderSceneBuffers> &p_render_buffers, int p_region) const override { return 0; }
	void environment_set_ssao_quality(RSE::EnvironmentSSAOQuality p_quality, bool p_half_size, float p_adaptive_target, int p_blur_passes, float p_fadeout_from, float p_fadeout_to) override {}
	void environment_set_ssil_quality(RSE::EnvironmentSSILQuality p_quality, bool p_half_size, float p_adaptive_target, int p_blur_passes, float p_fadeout_from, float p_fadeout_to) override {}
	void environment_set_ssr_half_size(bool p_half_size) override {}
	void environment_set_ssr_roughness_quality(RSE::EnvironmentSSRRoughnessQuality p_quality) override {}
	void sub_surface_scattering_set_quality(RSE::SubSurfaceScatteringQuality p_quality) override {}
	void sub_surface_scattering_set_scale(float p_scale, float p_depth_scale) override {}
	void base_uniforms_changed() override {}
	bool is_dynamic_gi_supported() const override { return false; }
	bool is_volumetric_supported() const override { return false; }
	bool is_vrs_supported() const override { return false; }
	bool _render_buffers_can_be_storage() override { return false; }
	bool is_positional_shadow_culling_needed() const override { return false; }
	bool is_directional_shadow_culling_needed(RID p_environment, const Ref<RenderSceneBuffers> &p_render_buffers) const override;
	bool is_reflection_probe_supported() const override { return false; }

	void enable_features(BitField<FeatureBits> p_feature_bits) override {}
	String get_name() const override { return "Yutrel"; }

	SceneRenderer();
	~SceneRenderer();
};

} // namespace yutrel
