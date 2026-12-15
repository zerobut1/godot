/**************************************************************************/
/*  scene_renderer.cpp                                                    */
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

#include "scene_renderer.h"

#include "fog_volume_settings.h"
#include "gpu_types.h"
#include "material_settings.h"
#include "rd_helpers.h"
#include "scene_textures.h"
#include "subsurface_profile_registry.h"
#include "viewport_settings.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/string/print_string.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_rd/framebuffer_cache_rd.h"
#ifdef TOOLS_ENABLED
#include "servers/display/display_server.h"
#include "servers/rendering/rendering_server_default.h"
#endif
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/utilities.h"
#include "servers/rendering/renderer_viewport.h"
#include "servers/rendering/rendering_server_globals.h"

namespace yutrel {

namespace {

// The last viewport using these passes releases their compute shaders and pipelines.
struct IndirectFramePasses : public RefCounted {
	FrameHistoryPass frame_history_pass;
};

class YutrelRenderBufferData : public RenderBufferCustomDataRD {
	GDCLASS(YutrelRenderBufferData, RenderBufferCustomDataRD);

public:
	RID path_tracer_accum;
	Ref<IndirectFramePasses> indirect_frame_passes;
	FrameHistoryPass::History frame_history;
	HZBPass::History hzb_history;
	IndirectLightingProvider *active_indirect_provider = nullptr;
	std::unique_ptr<IndirectLightingProvider::History> indirect_history;
	RTGeometryHistoryPass::History rt_geometry_history;
	RTShadowPass::History rt_shadow_history;
	VolumetricCloudPass::History volumetric_cloud_history;
	VolumetricFogPass::History volumetric_fog_history;
	uint64_t pt_state_hash = 0;
	uint32_t pt_sample_count = 0;

	DepthOfFieldPass::History dof_history;
	MotionBlurPass::History motion_blur_history;
	AutoExposurePass::History auto_exposure_history;
	BloomPass::History bloom_history;
	LensFlarePass::History lens_flare_history;
	TonemapPass::LutCache grading_lut;
	UpscalerPass::History upscaler_history;
	bool has_prev_camera = false;
	bool has_prev_hzb = false;
	bool prev_orthogonal = false;
	bool prev_upscaler_active = false;
	bool has_sss_targets = false;
	Projection prev_vp;
	Projection prev_unjittered_vp;
	Projection prev_inv_vp;
	RID owner_viewport;
	RID prev_camera;
	RID prev_scenario;
	uint32_t prev_camera_layers = UINT32_MAX;
	Vector3 prev_camera_pos;
	float prev_exposure = 1.0f;
	float prev_time = 0.0f;
	uint32_t frame_index = 0;
	Transform3D prev_cam_transform;
	Projection prev_cam_projection;
	Vector2 prev_jitter_uv;
	Rect2i prev_region;
	Size2i prev_render_size;
	DebugViewMode prev_view = DebugViewMode::FINAL;
	UpscalerMode prev_mode = UpscalerMode::OFF;
	UpscalerQuality prev_quality = UpscalerQuality::NATIVE_AA;
	bool prev_dlss_rr = false;
	uint32_t jitter_index = 0;
#ifdef TOOLS_ENABLED
	uint32_t converged_frames = 0;
	uint64_t prev_scene_hash = 0;
#endif

	void configure(RenderSceneBuffersRD *p_buffers) override {}

	void release_sss_targets(RenderSceneBuffersRD *p_buffers) {
		if (has_sss_targets) {
			p_buffers->clear_context(SNAME("YutrelSSS"));
			has_sss_targets = false;
		}
	}

	const RendererViewport::Viewport *get_viewport(const RenderSceneBuffersRD *p_buffers) {
		const RendererViewport::Viewport *owner = RSG::viewport->viewport_owner.get_or_null(owner_viewport);
		if (owner && owner->render_buffers.ptr() == p_buffers) {
			return owner;
		}
		for (const RendererViewport::Viewport *viewport : RSG::viewport->active_viewports) {
			if (viewport->render_buffers.ptr() == p_buffers) {
				owner_viewport = viewport->self;
				return viewport;
			}
		}
		return nullptr;
	}

	void free_data() override {
		// RenderSceneBuffersRD releases all named render- and display-size textures.
		has_prev_camera = false;
		has_prev_hzb = false;
		has_sss_targets = false;
		prev_render_size = Size2i();
		jitter_index = 0;
		frame_index = 0;
		prev_time = 0.0f;
		owner_viewport = RID();
		prev_camera_layers = UINT32_MAX;
		frame_history.clear();
		hzb_history.clear();
		indirect_frame_passes.unref();
		dof_history.clear();
		motion_blur_history.clear();
		auto_exposure_history.clear();
		bloom_history.clear();
		lens_flare_history.clear();
		grading_lut.clear();
		upscaler_history.clear();
		path_tracer_accum = RID();
		pt_sample_count = 0;
		pt_state_hash = 0;
		if (indirect_history) {
			indirect_history->clear();
			indirect_history.reset();
		}
		active_indirect_provider = nullptr;
		rt_geometry_history.clear();
		rt_shadow_history.clear();
		volumetric_cloud_history.clear();
		volumetric_fog_history.clear();
	}
};

bool prepare_opaque_framebuffers(SceneTextures &r_targets) {
	ERR_FAIL_COND_V_MSG(RD::get_singleton()->limit_get(RD::LIMIT_MAX_FRAMEBUFFER_COLOR_ATTACHMENTS) < 6, false,
			"Yutrel requires at least 6 framebuffer color attachments.");
	auto *framebuffers = FramebufferCacheRD::get_singleton();
	r_targets.base_framebuffer = framebuffers->get_cache(r_targets.scene_color, r_targets.gbuffer_a, r_targets.gbuffer_b, r_targets.gbuffer_c, r_targets.gbuffer_d, r_targets.velocity, r_targets.scene_depth);
	r_targets.decal_framebuffer = framebuffers->get_cache(r_targets.scene_color, r_targets.gbuffer_a, r_targets.gbuffer_b, r_targets.gbuffer_c, r_targets.scene_depth);
	r_targets.forward_framebuffer = framebuffers->get_cache(r_targets.scene_color, r_targets.scene_depth);
	r_targets.lighting_framebuffer = framebuffers->get_cache(r_targets.scene_color);
	return r_targets.base_framebuffer.is_valid() && r_targets.decal_framebuffer.is_valid() && r_targets.forward_framebuffer.is_valid() && r_targets.lighting_framebuffer.is_valid();
}

} // namespace

void SceneRenderer::setup_render_buffer_data(Ref<RenderSceneBuffersRD> p_render_buffers) {
	p_render_buffers->set_custom_data(SNAME("Yutrel"), Ref<YutrelRenderBufferData>(memnew(YutrelRenderBufferData)));
}

static FrameData build_frame_data(const RenderSceneDataRD &scene, const Rect2i &p_region, const Projection &p_projection, const Projection &vp, const Projection &inv_vp,
		const Projection &unjittered, Vector2 jitter_uv, float p_exposure, const YutrelRenderBufferData &p_previous, bool p_reset, bool p_history_valid, bool p_has_temporal_aa) {
	FrameData frame;
	const Projection &prev_unjittered = p_reset ? unjittered : p_previous.prev_unjittered_vp;
	const Vector2 prev_jitter_uv = p_reset ? jitter_uv : p_previous.prev_jitter_uv;
	const Projection &prev_inv_vp = p_history_valid ? p_previous.prev_inv_vp : inv_vp;
	const Vector3 &prev_camera_pos = p_history_valid ? p_previous.prev_camera_pos : scene.cam_transform.origin;
	for (int row = 0; row < 4; row++) {
		for (int column = 0; column < 4; column++) {
			frame.unjittered_view_projection[row][column] = unjittered.columns[column][row];
			frame.prev_unjittered_view_projection[row][column] = prev_unjittered.columns[column][row];
			frame.view_projection[row][column] = vp.columns[column][row];
			frame.inv_view_projection[row][column] = inv_vp.columns[column][row];
			frame.prev_inv_view_projection[row][column] = prev_inv_vp.columns[column][row];
			frame.projection[row][column] = p_projection.columns[column][row];
		}
	}
	const Vector3 to_camera = scene.cam_transform.basis.get_column(2).normalized();
	for (int axis = 0; axis < 3; axis++) {
		frame.camera_position[axis] = scene.cam_transform.origin[axis];
		frame.prev_camera_position[axis] = prev_camera_pos[axis];
		frame.camera_forward[axis] = to_camera[axis];
	}
	frame.camera_position[3] = p_has_temporal_aa ? 1.0f : 0.0f;
	frame.camera_forward[3] = scene.cam_orthogonal;
	frame.jitter_uv[0] = jitter_uv.x;
	frame.jitter_uv[1] = jitter_uv.y;
	frame.prev_jitter_uv[0] = prev_jitter_uv.x;
	frame.prev_jitter_uv[1] = prev_jitter_uv.y;
	frame.viewport_origin[0] = p_region.position.x;
	frame.viewport_origin[1] = p_region.position.y;
	frame.inv_viewport_size[0] = 1.0f / p_region.size.x;
	frame.inv_viewport_size[1] = 1.0f / p_region.size.y;
	frame.frame_index = p_previous.frame_index;
	frame.history_valid = p_history_valid;
	frame.z_near = scene.z_near;
	frame.z_far = scene.z_far;
	// Scene color is physical linear HDR, so both pre-exposures retain their 1.0 defaults.
	frame.exposure = MAX(p_exposure, 1e-4f);
	frame.prev_exposure = p_history_valid ? p_previous.prev_exposure : frame.exposure;
	frame.time = scene.time;
	frame.delta_time = scene.time_step;
	frame.prev_time = p_history_valid ? p_previous.prev_time : frame.time;

	return frame;
}

void SceneRenderer::GeometryInstance::set_transform(const Transform3D &p_transform, const AABB &p_aabb, const AABB &p_transformed_aabb) {
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	if (!has_transform || frame != prev_transform_change_frame) {
		prev_transform = has_transform ? transform : p_transform;
		teleported = !has_transform;
	} else if (teleported) {
		prev_transform = p_transform;
	}
	prev_transform_change_frame = frame;
	has_transform = true;
	cached_determinant = p_transform.basis.determinant();
	has_valid_normal_basis = Math::is_finite(cached_determinant) && cached_determinant != 0;
	if (has_valid_normal_basis) {
		cached_normal_basis = p_transform.basis.inverse().transposed();
	}
	++gpu_sync.transform_version;
	RenderGeometryInstanceBase::set_transform(p_transform, p_aabb, p_transformed_aabb);
}

void SceneRenderer::GeometryInstance::reset_motion_vectors() {
	prev_transform = transform;
	teleported = true;
	prev_transform_change_frame = RSG::rasterizer->get_frame_number();
	++gpu_sync.transform_version;
}

void SceneRenderer::_render_particle_collider_heightfield(RID p_fb, const Transform3D &p_cam_transform, const Projection &p_cam_projection, const PagedArray<RenderGeometryInstance *> &p_instances) {
	particle_heightfield_pass.render(p_fb, p_cam_transform, p_cam_projection, p_instances, gpu_scene, material_system, float(time), float(time_step));
}

void SceneRenderer::_collect_geometry(const RenderDataRD &p_data, bool p_particle_motion) {
	forward_pass.clear();
	decal_pass.clear();
#ifdef TOOLS_ENABLED
	editor_gizmos.clear();
	const bool editor_view = Engine::get_singleton()->is_editor_hint();
	constexpr uint32_t scene_layer_mask = (1u << 20) - 1;
#endif
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	const Transform3D &camera = p_data.scene_data->cam_transform;
	const bool camera_mirrored = camera.basis.determinant() < 0;
	const Vector3 camera_forward = camera.basis.get_column(2).normalized();
	const Vector3 camera_up = camera.basis.get_column(1).normalized();
	gpu_scene.begin_view(frame, camera_mirrored, camera.origin, camera_forward, material_system, camera_up);
	particle_pass.begin_view(frame, gpu_scene.get_geometry_pool(), p_data.render_buffers->get_render_target(), p_particle_motion);
	if (!p_data.instances) {
		return;
	}

	const bool collect_forward = MaterialSettings::has_forward_materials();
	const bool collect_decal = MaterialSettings::has_decal_materials();
	for (uint32_t i = 0; i < p_data.instances->size(); i++) {
		const auto &instance = *static_cast<const GeometryInstance *>((*p_data.instances)[i]);
#ifdef TOOLS_ENABLED
		if (editor_view && !(instance.layer_mask & scene_layer_mask)) {
			editor_gizmos.add(instance, p_data.scene_data->cam_transform);
			continue;
		}
#endif
		const bool teleported = instance.is_teleported_on_frame(frame);
		if (instance.has_cached_transform()) {
			if (!instance.has_cached_valid_normal_basis()) {
				continue;
			}
			const real_t det = instance.get_cached_determinant();
			const Transform3D &prev_transform = instance.get_prev_transform(frame);
			gpu_scene.add_instance(instance, instance.get_gpu_sync(), prev_transform, &instance.get_cached_normal_basis(), &det, material_system, teleported);
			if (collect_forward) {
				forward_pass.add(instance, camera_mirrored, gpu_scene, &skinning_pass, material_system, camera.origin, camera_forward, prev_transform, &instance.get_cached_normal_basis(), &det, teleported, camera_up);
			}
			if (collect_decal) {
				decal_pass.add(instance, camera_mirrored, gpu_scene, &skinning_pass, material_system, &instance.get_cached_normal_basis(), &det, teleported);
			}
		} else {
			const Transform3D &prev_transform = instance.get_prev_transform(frame);
			gpu_scene.add_instance(instance, instance.get_gpu_sync(), prev_transform, nullptr, nullptr, material_system, teleported);
			if (collect_forward) {
				forward_pass.add(instance, camera_mirrored, gpu_scene, &skinning_pass, material_system, camera.origin, camera_forward, prev_transform, nullptr, nullptr, teleported, camera_up);
			}
			if (collect_decal) {
				decal_pass.add(instance, camera_mirrored, gpu_scene, &skinning_pass, material_system, nullptr, nullptr, teleported);
			}
		}
	}
}

RID SceneRenderer::_render_buffers_get_velocity_texture(Ref<RenderSceneBuffersRD> p_buffers) {
	return p_buffers->has_texture(SNAME("Yutrel"), SNAME("Velocity")) ? p_buffers->get_texture(SNAME("Yutrel"), SNAME("Velocity")) : RID();
}

void SceneRenderer::_copy_output_depth(const SceneTextures &p_targets, Vector2 p_jitter_px) {
	if (refresh_shader(depth_copy_shader, "depth_copy.slang", false, {}, 0)) {
		RD::PipelineDepthStencilState depth;
		depth.enable_depth_test = true;
		depth.enable_depth_write = true;
		depth.depth_compare_operator = RD::COMPARE_OP_ALWAYS;
		depth_copy_pipeline.setup(depth_copy_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, depth, RD::PipelineColorBlendState::create_disabled(0));
	}
	ERR_FAIL_COND(depth_copy_shader.get_shader().is_null());
	const RID fb = FramebufferCacheRD::get_singleton()->get_cache(p_targets.output_depth);
	const RD::Uniform depth_uniform(RD::UNIFORM_TYPE_TEXTURE, 0, p_targets.scene_depth);
	const Vector2 scale = Vector2(p_targets.region.size) / Vector2(p_targets.output_region.size);
	const float params[] = { float(scale.x), float(scale.y), float(p_jitter_px.x), float(p_jitter_px.y) };
	draw_fullscreen_push("Yutrel Display Depth Copy", Color(0.3, 0.4, 0.7), p_targets.output_region, fb, depth_copy_pipeline, VectorView<RD::Uniform>(&depth_uniform, 1), params, sizeof(params));
}

bool SceneRenderer::_copy_scene_depth(const Ref<RenderSceneBuffersRD> &p_buffers, SceneTextures &r_targets) {
	ERR_FAIL_COND_V(!scene_depth_copy_shader.prepare("scene_depth_copy.slang", nullptr, 0), false);
	const Size2i render_size = RD::get_singleton()->texture_get_format(r_targets.scene_depth).width > 0
			? Size2i(RD::get_singleton()->texture_get_format(r_targets.scene_depth).width, RD::get_singleton()->texture_get_format(r_targets.scene_depth).height)
			: r_targets.region.size;
	r_targets.scene_depth_copy = p_buffers->create_texture(SNAME("Yutrel"), SNAME("SceneDepthCopy"), RD::DATA_FORMAT_R32_SFLOAT,
			RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT, RD::TEXTURE_SAMPLES_1, render_size);
	ERR_FAIL_COND_V(r_targets.scene_depth_copy.is_null(), false);
	const RD::Uniform copy_uniforms[] = {
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, r_targets.scene_depth),
		RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 1, r_targets.scene_depth_copy),
	};
	const uint32_t params[4] = {
		uint32_t(r_targets.region.position.x),
		uint32_t(r_targets.region.position.y),
		uint32_t(r_targets.region.size.x),
		uint32_t(r_targets.region.size.y),
	};
	RD *rd = RD::get_singleton();
	const ScopedGpuLabel label("Yutrel Scene Depth Copy", Color(0.3, 0.45, 0.7));
	const RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, scene_depth_copy_shader.pipeline);
	rd->compute_list_push_descriptors(list, copy_uniforms, 0);
	rd->compute_list_set_push_constant(list, params, sizeof(params));
	rd->compute_list_dispatch(list, (r_targets.region.size.x + 7) / 8, (r_targets.region.size.y + 7) / 8, 1);
	rd->compute_list_end();
	return true;
}

bool SceneRenderer::_copy_scene_color(const Ref<RenderSceneBuffersRD> &p_buffers, SceneTextures &r_targets) {
	ERR_FAIL_COND_V(!scene_color_copy_shader.prepare("scene_color_copy.slang", nullptr, 0), false);
	const RD::TextureFormat fmt = RD::get_singleton()->texture_get_format(r_targets.scene_color);
	const Size2i render_size = fmt.width > 0 ? Size2i(fmt.width, fmt.height) : r_targets.region.size;
	r_targets.scene_color_copy = p_buffers->create_texture(SNAME("Yutrel"), SNAME("SceneColorCopy"), RD::DATA_FORMAT_R16G16B16A16_SFLOAT,
			RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT, RD::TEXTURE_SAMPLES_1, render_size);
	ERR_FAIL_COND_V(r_targets.scene_color_copy.is_null(), false);
	const RD::Uniform copy_uniforms[] = {
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, r_targets.scene_color),
		RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 1, r_targets.scene_color_copy),
	};
	const uint32_t params[4] = {
		uint32_t(r_targets.region.position.x),
		uint32_t(r_targets.region.position.y),
		uint32_t(r_targets.region.size.x),
		uint32_t(r_targets.region.size.y),
	};
	RD *rd = RD::get_singleton();
	const ScopedGpuLabel label("Yutrel Scene Color Copy", Color(0.25, 0.6, 0.8));
	const RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, scene_color_copy_shader.pipeline);
	rd->compute_list_push_descriptors(list, copy_uniforms, 0);
	rd->compute_list_set_push_constant(list, params, sizeof(params));
	rd->compute_list_dispatch(list, (r_targets.region.size.x + 7) / 8, (r_targets.region.size.y + 7) / 8, 1);
	rd->compute_list_end();
	return true;
}

bool SceneRenderer::_prepare_passes() {
	// Poll the shared passes even when another pass is unavailable.
	const bool mask_ready = shadow_mask_pass.prepare();
	const bool gpu_scene_ready = gpu_scene.prepare();
	const bool base_ready = base_pass.prepare();
	skybox_pass.prepare();
	const bool transparent_ready = transparent_pass.prepare();
	const bool output_ready = tonemap_pass.prepare();
	const bool debug_ready = debug_view_pass.prepare();
	const bool dfg_ready = directional_light_pass.prepare_dfg_lut();
	const bool fog_ready = fog_pass.ensure_resources();
	return mask_ready && gpu_scene_ready && base_ready && transparent_ready && output_ready && debug_ready && dfg_ready && fog_ready;
}

IndirectLightingProvider *SceneRenderer::_select_indirect_provider(EnvironmentSettings &r_environment) {
	if (r_environment.gi_mode == GIMode::PATH_TRACING) {
		IndirectLightingProvider *ext = ExternalIndirectProviderRegistry::get_path_tracer_provider();
		if (ext && RayTracingScene::is_supported(0)) {
			return ext;
		}
		WARN_PRINT_ONCE("Yutrel Path Tracing GI mode requires the optional LuisaCompute runtime and hardware ray queries. Falling back to GI Off.");
		r_environment.gi_mode = GIMode::OFF;
	}
	if (r_environment.gi_mode == GIMode::LUMEN) {
		if (RayTracingScene::is_supported(0)) {
			return &lumen_provider;
		}
		WARN_PRINT_ONCE("Yutrel Lumen requires ray queries and a 2048-image material table. Falling back to GI Off.");
		r_environment.gi_mode = GIMode::OFF;
	}
	return &standard_provider;
}

bool SceneRenderer::_is_provider_debug_view(DebugViewMode p_mode) const {
	IndirectLightingProvider *ext = ExternalIndirectProviderRegistry::get_path_tracer_provider();
	return standard_provider.handles_debug_view(p_mode) || lumen_provider.handles_debug_view(p_mode) || (ext && ext->handles_debug_view(p_mode));
}

// Feature selection is refined after visibility collection and the provider's requirements query.
struct PipelineState {
	DebugViewMode debug_view = DebugViewMode::FINAL;
	IndirectLightingProvider *active_provider = nullptr;
	IndirectLightingRequirements indirect_requirements;
	bool rt_surface_debug = false;
	bool auto_exposure_debug = false;
	bool upscaler_active = false;
	bool dlss_rr_active = false;
	bool reset_history = false;
	bool atmosphere_mode = false;
	bool custom_sky_mode = false;
	bool clouds_active = false;

	bool draw_probes = false;
	bool indirect_only = false;
	bool final_view = false;
	bool lighting_only = false;
	bool fog_active = false;
	bool fog_volumetric_active = false;
	bool provider_debug = false;
	bool any_provider_debug = false;

	bool draw_lighting = false;
	bool sss_active = false;
	bool draw_forward_opaque = false;
	bool draw_forward_pre_transparent = false;
	bool draw_forward_transparent = false;
	bool draw_transparent = false;
	bool draw_sky = false;
	bool needs_frame_history = false;

	bool debug_mask = false;
	bool debug_cascades = false;
	bool transparent_rt_supported = false;
	bool want_rt_shadow = false;
	bool has_shadow_light = false;
	bool needs_rt_shadow = false;
	bool transparent_local_rt = false;
	bool want_aerial_perspective = false;
};

// Owned by one _render_scene call. Persistent viewport histories stay in the render buffers.
struct FrameTemporaries {
	RenderDataRD &render_data;
	RD *rd = RD::get_singleton();
	Ref<YutrelRenderBufferData> custom;
	SceneTextures targets;
	EnvironmentSettings environment;
	FrameData frame_data;
	RID scenario;
	Projection projection;
	Projection vp;
	Projection prev_vp_for_hzb;
	bool prev_hzb_valid = false;
	UpscalerPass::Camera camera = {};
	Vector2 jitter_uv;
	uint32_t phases = 1;
#ifdef TOOLS_ENABLED
	bool stationary_camera = false;
#endif

	LocalVector<DirectionalLightItem> lights;
	LightSnapshot light_snapshot;
	AtmosphereSunLight atmosphere_sun;
	SkyParams sky_params = {};
	LocalVector<FogVolumeSettings> fog_volumes;
	uint64_t fog_volumes_revision = 0;
	IndirectLightingOutputs indirect_outputs;
	RayTracingScene *forward_rt = nullptr;
	bool atmosphere_ready = false;
	bool custom_sky_ready = false;
	bool clouds_ready = false;
	bool clouds_shadow_ready = false;
	bool local_clusters_built = false;
	bool provider_debug_drawn = false;
	bool primary_shadow = false;

	explicit FrameTemporaries(RenderDataRD &p_render_data) :
			render_data(p_render_data) {}
};

void SceneRenderer::_render_scene(RenderDataRD *p_render_data, const Color &p_default_color) {
	ERR_FAIL_NULL(p_render_data);
	if (p_render_data->reflection_probe.is_valid()) {
		return;
	}
	ERR_FAIL_COND(p_render_data->render_buffers.is_null());
	ERR_FAIL_NULL(p_render_data->scene_data);

	PipelineState state;
	FrameTemporaries temporaries(*p_render_data);
	if (!_prepare_frame_and_inputs(state, temporaries)) {
		return;
	}

	material_system.begin_frame();
	skinning_pass.begin_frame(RSG::rasterizer->get_frame_number());
	light_function_pass.begin_frame();
	custom_sky_pass.begin_frame();
	volumetric_fog_pass.begin_frame();

	// Keep the provider's borrowed inputs alive through the final debug overlay.
	IndirectLightingInputs indirect_inputs = {
		*p_render_data,
		temporaries.targets,
		frame_buffer,
		temporaries.frame_data,
		temporaries.environment,
		state.debug_view,
		temporaries.light_snapshot,
		ibl_pass,
		temporaries.sky_params,
		rt_scene,
		state.reset_history,
		&material_system,
		&light_function_pass,
	};
	indirect_inputs.bypass_reflection_denoiser = state.dlss_rr_active;

	const Ref<YutrelRenderBufferData> &custom = temporaries.custom;
	if (custom->active_indirect_provider != state.active_provider || !custom->indirect_history) {
		if (custom->indirect_history) {
			custom->indirect_history->clear();
		}
		custom->active_indirect_provider = state.active_provider;
		custom->indirect_history = state.active_provider->create_history();
	}
	custom->indirect_history->begin_frame(indirect_inputs);

	if (state.debug_view == DebugViewMode::PATH_TRACER) {
		_render_path_tracer_path(state, temporaries, p_default_color);
		return;
	}

	if (!_render_geometry_and_decals(state, temporaries, indirect_inputs, p_default_color)) {
		return;
	}
	if (!_render_shadows_and_lighting(state, temporaries, indirect_inputs)) {
		return;
	}
	if (!_render_atmosphere_and_translucency(state, temporaries, indirect_inputs)) {
		return;
	}
	_render_post_and_output(state, temporaries, indirect_inputs);
}

bool SceneRenderer::_prepare_targets(FrameTemporaries &r_frame, bool p_enable_upscaler, UpscalerMode p_mode, UpscalerQuality p_quality, bool p_ray_reconstruction) const {
	const RenderDataRD &p_data = r_frame.render_data;
	SceneTextures &r_targets = r_frame.targets;
	const Ref<YutrelRenderBufferData> &custom = r_frame.custom;
	ERR_FAIL_COND_V(custom.is_null(), false);
	const Ref<RenderSceneBuffersRD> &buffers = p_data.render_buffers;
	auto *textures = RendererRD::TextureStorage::get_singleton();
	r_targets.render_target = buffers->get_render_target();
	ERR_FAIL_COND_V(r_targets.render_target.is_null(), false);
	const Size2i size = buffers->get_target_size();
	if (size.x <= 0 || size.y <= 0) {
		return false;
	}
	if (buffers->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED || textures->render_target_get_msaa(r_targets.render_target) != RSE::VIEWPORT_MSAA_DISABLED) {
		WARN_PRINT_ONCE("Yutrel requires MSAA to be disabled.");
		return false;
	}
	if (buffers->get_view_count() != 1 || p_data.scene_data->get_view_count() != 1 || buffers->get_use_taa()) {
		WARN_PRINT_ONCE("Yutrel requires a single view with TAA disabled.");
		return false;
	}
	if (buffers->get_internal_size() != size || textures->render_target_get_size(r_targets.render_target) != size) {
		WARN_PRINT_ONCE("Yutrel requires equal internal and output sizes.");
		return false;
	}

	const Rect2i full_region(Point2i(), size);
	r_targets.output_region = p_data.render_region == Rect2i() ? full_region : p_data.render_region.intersection(full_region);
	if (!r_targets.output_region.has_area()) {
		return false;
	}
	const bool active = p_enable_upscaler && r_targets.output_region == full_region;
	const Size2i render_size = active ? UpscalerPass::get_render_size(size, p_mode, p_quality, p_ray_reconstruction) : size;
	r_targets.region = active ? Rect2i(Point2i(), render_size) : r_targets.output_region;
	const StringName &scope = SNAME("Yutrel");
	if (custom->prev_render_size != render_size) {
		buffers->clear_context(scope);
		buffers->clear_context(SNAME("YutrelPathTracer"));
		custom->release_sss_targets(buffers.ptr());
		custom->path_tracer_accum = RID();
		custom->pt_sample_count = 0;
	}
	constexpr uint32_t usage = RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
	const auto texture = [&](const StringName &p_name, RD::DataFormat p_format, uint32_t p_usage) {
		return buffers->create_texture(scope, p_name, p_format, p_usage, RD::TEXTURE_SAMPLES_1, render_size);
	};
	r_targets.gbuffer_a = texture(SNAME("GBuffer_A"), RD::DATA_FORMAT_R8G8B8A8_SRGB, usage);
	r_targets.gbuffer_b = texture(SNAME("GBuffer_B"), RD::DATA_FORMAT_R16G16B16A16_UNORM, usage);
	r_targets.gbuffer_c = texture(SNAME("GBuffer_C"), RD::DATA_FORMAT_R8G8B8A8_UNORM, usage);
	r_targets.gbuffer_d = texture(SNAME("GBuffer_D"), RD::DATA_FORMAT_R8G8B8A8_UNORM, usage);
	r_targets.velocity = texture(SNAME("Velocity"), RD::DATA_FORMAT_R16G16B16A16_SFLOAT, usage);
	r_targets.reactive_mask = texture(SNAME("ReactiveMask"), RD::DATA_FORMAT_R8_UNORM, usage | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT);
	r_targets.shadow_mask = texture(SNAME("ShadowMask"), RD::DATA_FORMAT_R16_SFLOAT, usage | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT);
	r_targets.output_depth = buffers->get_depth_texture();
	r_targets.scene_depth = r_targets.output_depth;
	r_targets.scene_color = buffers->get_internal_texture();
	const auto has_stencil = [](RD::DataFormat p_fmt) {
		return p_fmt == RD::DATA_FORMAT_D32_SFLOAT_S8_UINT || p_fmt == RD::DATA_FORMAT_D24_UNORM_S8_UINT || p_fmt == RD::DATA_FORMAT_D16_UNORM_S8_UINT;
	};
	const bool depth_missing_stencil = r_targets.scene_depth.is_valid() && !has_stencil(RD::get_singleton()->texture_get_format(r_targets.scene_depth).format);
	if (size != render_size) {
		r_targets.scene_color = texture(SNAME("SceneColor"), RD::DATA_FORMAT_R16G16B16A16_SFLOAT, usage | RD::TEXTURE_USAGE_STORAGE_BIT);
	}
	if (size != render_size || depth_missing_stencil) {
		constexpr uint32_t depth_usage = RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
		const RD::DataFormat depth_format = RD::get_singleton()->texture_is_format_supported_for_usage(RD::DATA_FORMAT_D32_SFLOAT_S8_UINT, depth_usage)
				? RD::DATA_FORMAT_D32_SFLOAT_S8_UINT
				: RD::DATA_FORMAT_D24_UNORM_S8_UINT;
		r_targets.scene_depth = texture(SNAME("SceneDepth"), depth_format, depth_usage);
	}
	if (active) {
		r_targets.upscaled_color = buffers->create_texture(SNAME("YutrelDisplay"), SNAME("UpscaledColor"), RD::DATA_FORMAT_R16G16B16A16_SFLOAT, usage | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT);
		ERR_FAIL_COND_V(r_targets.upscaled_color.is_null(), false);
	} else if (custom->prev_upscaler_active) {
		custom->upscaler_history.clear();
		buffers->clear_context(SNAME("YutrelDisplay"));
	}
	r_targets.output_color = textures->render_target_get_rd_texture(r_targets.render_target);
	ERR_FAIL_COND_V(r_targets.scene_color.is_null() || r_targets.scene_depth.is_null() || r_targets.output_color.is_null() ||
					r_targets.gbuffer_a.is_null() || r_targets.gbuffer_b.is_null() || r_targets.gbuffer_c.is_null() || r_targets.gbuffer_d.is_null() ||
					r_targets.velocity.is_null() || r_targets.reactive_mask.is_null() || r_targets.shadow_mask.is_null(),
			false);
	ERR_FAIL_COND_V(RD::get_singleton()->texture_get_format(r_targets.scene_color).format != RD::DATA_FORMAT_R16G16B16A16_SFLOAT, false);
	auto *framebuffers = FramebufferCacheRD::get_singleton();
	r_targets.depth_framebuffer = framebuffers->get_cache(r_targets.scene_depth);
	r_targets.output_framebuffer = framebuffers->get_cache(r_targets.output_color);
	r_targets.output_linear = textures->render_target_is_using_hdr(r_targets.render_target);
	return r_targets.depth_framebuffer.is_valid() && r_targets.output_framebuffer.is_valid();
}

bool SceneRenderer::_prepare_frame_and_inputs(PipelineState &r_state, FrameTemporaries &r_frame) {
	RenderDataRD &render_data = r_frame.render_data;
	RD *rd = r_frame.rd;
	SceneTextures &targets = r_frame.targets;
	EnvironmentSettings &environment = r_frame.environment;
	FrameData &frame = r_frame.frame_data;
	LightSnapshot &light_snapshot = r_frame.light_snapshot;

	const RID target = render_data.render_buffers->get_render_target();
	r_state.debug_view = ViewportSettings::get(target, _is_runtime_path_tracing() ? DebugViewMode::PATH_TRACER : DebugViewMode::FINAL).debug_view;
	if (get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_MOTION_VECTORS) {
		r_state.debug_view = DebugViewMode::MOTION_VECTORS;
	}
	if (r_state.debug_view == DebugViewMode::PATH_TRACER && !PathTracerPass::is_supported()) {
		WARN_PRINT_ONCE("Yutrel Path Tracer requires ray queries and non-uniform indexing of 2050 sampled images per stage. Falling back to Final.");
		r_state.debug_view = DebugViewMode::FINAL;
	}
	if (is_rt_surface_debug_view(r_state.debug_view) && !RayTracingScene::is_supported(0)) {
		WARN_PRINT_ONCE("Yutrel RT Surface views require ray queries and a 2048-image material table. Falling back to Final.");
		r_state.debug_view = DebugViewMode::FINAL;
	}
	r_state.rt_surface_debug = is_rt_surface_debug_view(r_state.debug_view);

	environment = EnvironmentSettings::get(render_data.environment);
	// Use the clear-sky path for every consumer, including IBL and fog.
	// Only change the frame snapshot, leaving the user's cloud toggle intact.
	if (environment.clouds.coverage <= 0.0f || environment.clouds.density <= 0.0f) {
		environment.clouds.enabled = false;
	}
	if (environment.upscaler_mode == UpscalerMode::DLSS && !UpscalerPass::is_dlss_available()) {
		WARN_PRINT_ONCE("Yutrel DLSS is unavailable on this device or build. Falling back to FSR 2.");
		environment.upscaler_mode = UpscalerMode::FSR2;
		environment.dlss_ray_reconstruction = false;
	}
	if (environment.upscaler_mode == UpscalerMode::DLSS && environment.dlss_ray_reconstruction && !UpscalerPass::is_dlss_ray_reconstruction_available()) {
		WARN_PRINT_ONCE("Yutrel DLSS Ray Reconstruction is unavailable on this device or build. Falling back to DLSS Super Resolution.");
		environment.dlss_ray_reconstruction = false;
	}
	r_state.active_provider = _select_indirect_provider(environment);
	r_frame.custom = render_data.render_buffers->get_custom_data(SNAME("Yutrel"));
	ERR_FAIL_COND_V(r_frame.custom.is_null(), false);
	const Ref<YutrelRenderBufferData> &custom = r_frame.custom;
	const RenderSceneDataRD &scene = *render_data.scene_data;
	r_state.auto_exposure_debug = r_state.debug_view == DebugViewMode::AUTO_EXPOSURE;
	r_state.draw_probes = r_state.debug_view == DebugViewMode::DDGI_PROBES;
	r_state.indirect_only = r_state.debug_view == DebugViewMode::DDGI_INDIRECT;
	r_state.final_view = r_state.debug_view == DebugViewMode::FINAL || r_state.auto_exposure_debug || r_state.draw_probes;
	const bool pt_accumulate = environment.gi_mode == GIMode::PATH_TRACING && environment.path_tracing.accumulate && r_state.active_provider == ExternalIndirectProviderRegistry::get_path_tracer_provider();
	const bool enable_upscaler = !pt_accumulate && environment.upscaler_mode != UpscalerMode::OFF && (r_state.debug_view == DebugViewMode::FINAL || r_state.auto_exposure_debug) && !scene.cam_orthogonal;
	const bool dlss_rr_want = enable_upscaler && environment.upscaler_mode == UpscalerMode::DLSS && environment.dlss_ray_reconstruction;
	if (!_prepare_targets(r_frame, enable_upscaler, environment.upscaler_mode, environment.upscaler_quality, dlss_rr_want)) {
		return false;
	}
	if (!environment.auto_exposure_enabled && !r_state.auto_exposure_debug) {
		custom->auto_exposure_history.clear();
	}
	if (!environment.bloom_enabled || environment.bloom_intensity <= 0.0f) {
		custom->bloom_history.clear();
	}
	r_state.upscaler_active = targets.upscaled_color.is_valid();
	r_state.dlss_rr_active = r_state.upscaler_active && dlss_rr_want;
	const Size2i render_size = targets.region.size;
	const Size2i display_size = targets.output_region.size;
	const bool special_view = r_state.rt_surface_debug || r_state.debug_view == DebugViewMode::PATH_TRACER;
	const RendererViewport::Viewport *viewport = custom->get_viewport(render_data.render_buffers.ptr());
	const RID viewport_camera = viewport ? viewport->camera : RID();
	r_frame.scenario = viewport ? viewport->scenario : RID();
	const bool scenario_changed = custom->prev_scenario != r_frame.scenario;
	if (scenario_changed) {
		custom->auto_exposure_history.clear();
		custom->volumetric_cloud_history.clear();
		custom->volumetric_fog_history.clear();
	}
	constexpr uint32_t SCENE_LAYER_MASK = (1u << 20) - 1;
	const uint32_t camera_layers = scene.camera_visible_layers & SCENE_LAYER_MASK;
	bool camera_cut = false;
	if (custom->has_prev_camera) {
		// Match UE 5.8.4 SceneVisibility.cpp:287,5490-5495: automatic hard-cut reset on large teleport (>100 m) or rotation (>75 deg).
		constexpr float CAMERA_CUT_DISTANCE_SQ = 100.0f * 100.0f;
		constexpr float CAMERA_CUT_COS_ANGLE = 0.258819045f; // cos(75 deg)
		const Vector3 prev_fwd = custom->prev_cam_transform.basis.get_column(2).normalized();
		const Vector3 curr_fwd = scene.cam_transform.basis.get_column(2).normalized();
		const Vector3 prev_up = custom->prev_cam_transform.basis.get_column(1).normalized();
		const Vector3 curr_up = scene.cam_transform.basis.get_column(1).normalized();
		camera_cut = custom->prev_camera_pos.distance_squared_to(scene.cam_transform.origin) > CAMERA_CUT_DISTANCE_SQ ||
				prev_fwd.dot(curr_fwd) < CAMERA_CUT_COS_ANGLE || prev_up.dot(curr_up) < CAMERA_CUT_COS_ANGLE;
	}
	r_state.reset_history = !custom->has_prev_camera || scenario_changed || camera_cut || custom->prev_camera != viewport_camera || custom->prev_camera_layers != camera_layers ||
			custom->active_indirect_provider != r_state.active_provider || custom->prev_region != targets.region || custom->prev_orthogonal != scene.cam_orthogonal ||
			custom->prev_mode != environment.upscaler_mode || custom->prev_quality != environment.upscaler_quality ||
			custom->prev_dlss_rr != r_state.dlss_rr_active ||
			custom->prev_upscaler_active != r_state.upscaler_active || ((special_view || is_rt_surface_debug_view(custom->prev_view) ||
					custom->prev_view == DebugViewMode::PATH_TRACER) && r_state.debug_view != custom->prev_view);
	const bool history_valid = !r_state.reset_history && !special_view;
	if (!r_state.final_view || !environment.dof.enabled) {
		custom->dof_history.clear();
	}
	if (!r_state.final_view || !history_valid || !environment.motion_blur.enabled || environment.motion_blur.amount <= 0.0f) {
		custom->motion_blur_history.clear();
	}
	if (!r_state.final_view || !environment.lens_effects.flare_enabled || environment.lens_effects.flare_intensity <= 0.0f) {
		custom->lens_flare_history.clear();
	}
	if (!history_valid) {
		custom->frame_history.invalidate();
	}
	if (r_state.reset_history) {
		custom->rt_geometry_history.invalidate();
		custom->jitter_index = 0;
		custom->rt_shadow_history.invalidate();
	}
	if (r_state.debug_view != DebugViewMode::PATH_TRACER && custom->path_tracer_accum.is_valid()) {
		render_data.render_buffers->clear_context(SNAME("YutrelPathTracer"));
		custom->path_tracer_accum = RID();
		custom->pt_sample_count = 0;
		custom->pt_state_hash = 0;
	}
	r_frame.phases = r_state.upscaler_active ? UpscalerPass::get_phase_count(render_size, display_size) : 1;
	const Vector2 jitter_px = r_state.upscaler_active ? UpscalerPass::get_jitter(custom->jitter_index++, r_frame.phases) : Vector2();
	r_frame.jitter_uv = jitter_px / Vector2(render_size);
	Projection correction;
	correction.set_depth_correction(scene.flip_y);
	const Projection view(scene.cam_transform.affine_inverse());
	const Projection unjittered = (correction * scene.cam_projection) * view;
	correction.add_jitter_offset(2 * r_frame.jitter_uv);
	r_frame.projection = correction * scene.cam_projection;
	r_frame.vp = r_frame.projection * view;
	const Projection inv_vp = r_frame.vp.inverse();
	float active_exposure = environment.exposure;
	if (environment.auto_exposure_enabled) {
		const float lo_ev = MIN(environment.auto_exposure_min_ev, environment.auto_exposure_max_ev);
		const float hi_ev = MAX(environment.auto_exposure_min_ev, environment.auto_exposure_max_ev);
		const float fallback_ev = CLAMP(environment.auto_exposure_compensation, lo_ev, hi_ev);
		active_exposure = custom->auto_exposure_history.get_last_exposure(Math::pow(2.0f, fallback_ev));
	}
	frame = build_frame_data(scene, targets.region, r_frame.projection, r_frame.vp, inv_vp, unjittered, r_frame.jitter_uv, active_exposure, *custom.ptr(), r_state.reset_history, history_valid, r_state.upscaler_active);
	r_frame.camera = { scene.cam_projection, r_state.reset_history ? scene.cam_projection : custom->prev_cam_projection,
		scene.cam_transform, r_state.reset_history ? scene.cam_transform : custom->prev_cam_transform, jitter_px, scene.z_near, scene.z_far, scene.time_step, r_state.reset_history, frame.pre_exposure, scene.flip_y };
#ifdef TOOLS_ENABLED
	r_frame.stationary_camera = !r_state.reset_history && unjittered == custom->prev_unjittered_vp;
#endif
	r_frame.prev_vp_for_hzb = custom->prev_vp;
	r_frame.prev_hzb_valid = !r_state.reset_history && custom->has_prev_hzb && !r_state.rt_surface_debug;
	custom->prev_cam_transform = scene.cam_transform;
	custom->prev_cam_projection = scene.cam_projection;
	custom->prev_vp = r_frame.vp;
	custom->prev_unjittered_vp = unjittered;
	custom->prev_inv_vp = inv_vp;
	custom->prev_camera = viewport_camera;
	custom->prev_scenario = r_frame.scenario;
	custom->prev_camera_layers = camera_layers;
	custom->prev_camera_pos = scene.cam_transform.origin;
	custom->prev_exposure = frame.exposure;
	custom->prev_time = frame.time;
	++custom->frame_index;
	custom->prev_jitter_uv = r_frame.jitter_uv;
	custom->prev_region = targets.region;
	custom->prev_render_size = r_state.upscaler_active ? render_size : render_data.render_buffers->get_target_size();
	custom->prev_orthogonal = scene.cam_orthogonal;
	custom->prev_mode = environment.upscaler_mode;
	custom->prev_quality = environment.upscaler_quality;
	custom->prev_dlss_rr = r_state.dlss_rr_active;
	custom->prev_view = r_state.debug_view;
	custom->prev_upscaler_active = r_state.upscaler_active;
	custom->has_prev_camera = false;
	custom->has_prev_hzb = false;
	const int anisotropy_level = CLAMP(render_data.render_buffers->get_samplers().anisotropic_filtering_level, 0, 4);
	float mip_lod_bias = 0.0f;
	if (r_state.upscaler_active) {
		const float log_ratio = std::log2(float(render_size.x) / display_size.x);
		mip_lod_bias = environment.upscaler_mode == UpscalerMode::DLSS ? (render_size.x < display_size.x ? log_ratio - 1.0f : 0.0f) : (log_ratio - 0.5f);
	}
	material_system.set_sampler_state(mip_lod_bias, float(1 << anisotropy_level));
	if (frame_buffer.is_null()) {
		frame_buffer = rd->uniform_buffer_create(sizeof(frame));
		ERR_FAIL_COND_V(frame_buffer.is_null(), false);
		rd->set_resource_name(frame_buffer, "Yutrel Frame UBO");
	}
	{
		const ScopedGpuLabel upload_label("Yutrel Frame Upload", Color(0.4, 0.45, 0.55));
		ERR_FAIL_COND_V(rd->buffer_update(frame_buffer, 0, sizeof(frame), &frame) != OK, false);
	}

	if (environment.shadow_mode != ShadowMode::RAY_TRACED && custom->rt_shadow_history.raw_shadow.is_valid()) {
		custom->rt_shadow_history.clear();
	}
	ERR_FAIL_COND_V(!local_light_pass.collect(render_data), false);
	r_frame.lights = DirectionalLightPass::collect(render_data);
	light_snapshot.local_lights = local_light_pass.get_lights();
	light_snapshot.local_buffer = local_light_pass.get_buffer();
	light_snapshot.area_light_atlas = local_light_pass.get_area_light_atlas();
	light_snapshot.local_hash = local_light_pass.get_hash();
	light_snapshot.has_shadowed_local_lights = local_light_pass.has_shadows();
	r_state.atmosphere_mode = environment.sky_mode == SkyMode::ATMOSPHERE;
	r_state.custom_sky_mode = environment.sky_mode == SkyMode::CUSTOM_SHADER;
	r_frame.atmosphere_sun = (r_state.atmosphere_mode || r_state.custom_sky_mode || environment.clouds.enabled) ? DirectionalLightPass::collect_atmosphere_sun(render_data) : AtmosphereSunLight();
	r_frame.sky_params = {
		environment.sky_intensity,
		(r_state.atmosphere_mode || r_state.custom_sky_mode) ? 0.0f : Math::sin(environment.sky_rotation_radians),
		(r_state.atmosphere_mode || r_state.custom_sky_mode) ? 1.0f : Math::cos(environment.sky_rotation_radians),
	};
	return true;
}

bool SceneRenderer::_upload_directional_lights(FrameTemporaries &r_frame) {
	const LocalVector<DirectionalLightItem> &lights = r_frame.lights;
	LightSnapshot &light_snapshot = r_frame.light_snapshot;

	// Freeze the same params the RT passes used at this stage, including completed CSM jobs.
	light_snapshot.directional_lights = lights;
	if (!directional_light_pass.upload_lights(lights, light_snapshot.directional_hash)) {
		return false;
	}
	light_snapshot.directional_buffer = directional_light_pass.get_buffer();
	light_snapshot.combined_hash = hash_djb2_one_64(light_snapshot.directional_hash, light_snapshot.local_hash);
	return true;
}

void SceneRenderer::_render_path_tracer_path(const PipelineState &p_state, FrameTemporaries &r_frame, const Color &p_default_color) {
	RenderDataRD &render_data = r_frame.render_data;
	const Ref<YutrelRenderBufferData> &custom = r_frame.custom;
	SceneTextures &targets = r_frame.targets;
	const EnvironmentSettings &environment = r_frame.environment;
	const FrameData &frame = r_frame.frame_data;
	const LightSnapshot &light_snapshot = r_frame.light_snapshot;

	custom->release_sss_targets(render_data.render_buffers.ptr());
	custom->frame_history.clear();
	custom->hzb_history.clear();
	custom->volumetric_cloud_history.clear();
	custom->volumetric_fog_history.clear();
	custom->indirect_frame_passes.unref();
	ERR_FAIL_COND(!_upload_directional_lights(r_frame));
	custom->rt_geometry_history.invalidate();
	custom->rt_geometry_history.finish_frame(frame);
	custom->rt_shadow_history.invalidate();
	const bool reflect_clouds = environment.clouds.enabled && environment.clouds.reflection_enabled;
	const bool pt_atmo_ready = (!p_state.atmosphere_mode && !reflect_clouds) || sky_atmosphere_pass.prepare(environment, r_frame.atmosphere_sun, frame_buffer, frame, false);
	const bool pt_clouds_ready = reflect_clouds && pt_atmo_ready && volumetric_cloud_pass.prepare(environment, r_frame.atmosphere_sun, frame, sky_atmosphere_pass, false);
	const bool pt_custom_sky_ready = p_state.custom_sky_mode && custom_sky_pass.prepare(environment, r_frame.atmosphere_sun, frame, material_system, false);
	ERR_FAIL_COND(!tonemap_pass.prepare() || !pt_atmo_ready ||
			!ibl_pass.prepare_environment(environment, p_state.atmosphere_mode ? &sky_atmosphere_pass : nullptr, pt_custom_sky_ready ? &custom_sky_pass : nullptr, &material_system, pt_clouds_ready ? &volumetric_cloud_pass : nullptr));
#ifdef TOOLS_ENABLED
	if (Engine::get_singleton()->is_editor_hint()) {
		ERR_FAIL_COND(!prepare_opaque_framebuffers(targets));
		ERR_FAIL_COND(!gpu_scene.prepare() || !base_pass.prepare() || !transparent_pass.prepare());
		_collect_geometry(render_data);
		ERR_FAIL_COND(!base_pass.render(targets, frame_buffer, gpu_scene, material_system, p_default_color.srgb_to_linear(), render_data.render_info));
		if (forward_pass.has_prepass_draws()) {
			ERR_FAIL_COND(!forward_pass.render_prepass(targets, frame_buffer, gpu_scene, material_system, render_data.render_info));
		}
	}
#endif
	gpu_scene.get_geometry_pool().begin_frame(RSG::rasterizer->get_frame_number());
	if (custom->path_tracer_accum.is_null()) {
		custom->path_tracer_accum = render_data.render_buffers->create_texture(SNAME("YutrelPathTracer"), SNAME("PathTracerAccum"),
				RD::DATA_FORMAT_R32G32B32A32_SFLOAT, RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT);
	}
	targets.path_tracer_accum = custom->path_tracer_accum;
	RENDER_TIMESTAMP("Yutrel RT Scene Update");
	ERR_FAIL_COND(targets.path_tracer_accum.is_null() || !rt_scene.update(render_data, material_system));
	RENDER_TIMESTAMP("Yutrel Path Tracer");
	ERR_FAIL_COND(!path_tracer_pass.render(targets, frame_buffer, frame, light_snapshot, environment, ibl_pass, rt_scene, custom->pt_state_hash, custom->pt_sample_count));
	tonemap_pass.render(targets, environment, targets.path_tracer_accum, targets.output_region, frame.frame_index);
#ifdef TOOLS_ENABLED
	if (Engine::get_singleton()->is_editor_hint()) {
		RENDER_TIMESTAMP("Yutrel Editor Gizmos");
		editor_gizmos.render(targets, *render_data.scene_data, frame);
	}
#endif
	RendererRD::TextureStorage::get_singleton()->render_target_disable_clear_request(targets.render_target);
}

bool SceneRenderer::_render_geometry_and_decals(PipelineState &r_state, FrameTemporaries &r_frame, IndirectLightingInputs &r_inputs, const Color &p_default_color) {
	RenderDataRD &render_data = r_frame.render_data;
	RD *rd = r_frame.rd;
	const Ref<YutrelRenderBufferData> &custom = r_frame.custom;
	SceneTextures &targets = r_frame.targets;
	const EnvironmentSettings &environment = r_frame.environment;
	const FrameData &frame = r_frame.frame_data;
	LocalVector<DirectionalLightItem> &lights = r_frame.lights;

	if (r_state.rt_surface_debug) {
		// Geometry collection resolves material sets for both opaque and transparent batches.
		ERR_FAIL_COND_V(!gpu_scene.prepare() || !base_pass.prepare() || !transparent_pass.prepare(), false);
	} else if (!_prepare_passes()) {
		return false;
	}
	RENDER_TIMESTAMP("Yutrel Collect Geometry");
	_collect_geometry(render_data, r_state.upscaler_active || r_state.debug_view == DebugViewMode::MOTION_VECTORS || environment.motion_blur.enabled);
	r_state.fog_active = environment.fog.enabled && r_state.final_view && !r_state.rt_surface_debug;
	r_state.fog_volumetric_active = r_state.fog_active && environment.fog.volumetric_enabled;
	if (r_state.fog_volumetric_active) {
		FogVolumeSettings::get_all(r_frame.scenario, r_frame.fog_volumes, r_frame.fog_volumes_revision);
	}
	r_state.lighting_only = r_state.debug_view == DebugViewMode::LIGHTING;
	r_state.draw_forward_opaque = r_inputs.is_lighting_view() && forward_pass.has_opaque_draws() &&
			r_state.debug_view != DebugViewMode::SUBSURFACE_DIFFUSE;
	r_state.draw_forward_pre_transparent = r_inputs.is_lighting_view() && forward_pass.has_pre_transparent_draws() &&
			r_state.debug_view != DebugViewMode::SUBSURFACE_DIFFUSE;
	r_state.draw_forward_transparent = r_inputs.is_lighting_view() && forward_pass.has_transparent_draws() &&
			r_state.debug_view != DebugViewMode::SUBSURFACE_DIFFUSE;
	r_inputs.has_opaque_draws = gpu_scene.has_draws() || forward_pass.has_prepass_draws() || forward_pass.has_opaque_draws();
	r_inputs.has_transparent_draws = gpu_scene.has_transparent_draws() && r_state.debug_view != DebugViewMode::SUBSURFACE_DIFFUSE;
	r_inputs.wants_volumetric_indirect = r_state.fog_volumetric_active && environment.fog.volumetric_indirect_intensity > 0.0f;
	r_inputs.dfg_lut = directional_light_pass.get_dfg_lut();
	if (r_inputs.is_lighting_view() && !environment.path_tracing.accumulate && r_state.active_provider == ExternalIndirectProviderRegistry::get_path_tracer_provider()) {
		r_inputs.blue_noise = shared_blue_noise.get_texture();
	}
	r_state.provider_debug = r_state.active_provider->handles_debug_view(r_state.debug_view);
	r_state.any_provider_debug = r_state.provider_debug || _is_provider_debug_view(r_state.debug_view);
	r_state.indirect_requirements = r_state.active_provider->get_requirements(r_inputs);
	if (environment.shadow_mode != ShadowMode::RAY_TRACED && !r_state.indirect_requirements.needs_half_geo() && !r_state.indirect_requirements.needs_full_geo()) {
		custom->rt_geometry_history.clear();
	}
	const bool replace_direct = r_state.indirect_requirements.replaces_direct_lighting && r_inputs.is_lighting_view();
	r_state.draw_lighting = !replace_direct && (r_inputs.is_lighting_view() || r_state.provider_debug) && r_inputs.has_opaque_draws;
	const bool split_lighting = r_state.draw_lighting || (replace_direct && r_state.indirect_requirements.uses_screen_space_subsurface);
	r_state.sss_active = split_lighting && !r_state.indirect_only && (gpu_scene.get_visible_shading_models() & MaterialSystem::SHADING_SSS_MODELS) != 0;
	const bool need_storage_color = r_state.sss_active || (r_state.indirect_requirements.needs_storage_scene_color && r_inputs.is_lighting_view());
	if (need_storage_color) {
		const RD::TextureFormat color_format = rd->texture_get_format(targets.scene_color);
		const Size2i extent(color_format.width, color_format.height);
		constexpr uint32_t usage = RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
		// At native resolution the shared scene color can be attachment-only. Draw
		// straight into a storage-capable target so compute/SSS passes can work in place.
		custom->has_sss_targets = true;
		if (!(color_format.usage_bits & RD::TEXTURE_USAGE_STORAGE_BIT)) {
			targets.scene_color = render_data.render_buffers->create_texture(SNAME("YutrelSSS"), SNAME("SceneColor"), color_format.format, usage, RD::TEXTURE_SAMPLES_1, extent);
			ERR_FAIL_COND_V(targets.scene_color.is_null(), false);
		}
		if (r_state.sss_active) {
			targets.sss_diffuse = render_data.render_buffers->create_texture(SNAME("YutrelSSS"), SNAME("SSSDiffuse"), color_format.format, usage | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT, RD::TEXTURE_SAMPLES_1, extent);
			ERR_FAIL_COND_V(targets.sss_diffuse.is_null(), false);
			if (r_state.draw_lighting) {
				targets.sss_lighting_framebuffer = FramebufferCacheRD::get_singleton()->get_cache(targets.scene_color, targets.sss_diffuse);
				ERR_FAIL_COND_V(targets.sss_lighting_framebuffer.is_null(), false);
			}
			const ScopedGpuLabel clear_label("Yutrel Clear Subsurface Targets");
			ERR_FAIL_COND_V(rd->texture_clear(targets.sss_diffuse, Color(0, 0, 0, 0), 0, 1, 0, 1) != OK, false);
			if (r_state.dlss_rr_active) {
				constexpr uint32_t guide_usage = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
				targets.sss_guide = render_data.render_buffers->create_texture(SNAME("YutrelSSS"), SNAME("SSSGuide"), RD::DATA_FORMAT_R16_SFLOAT, guide_usage, RD::TEXTURE_SAMPLES_1, extent);
				ERR_FAIL_COND_V(targets.sss_guide.is_null(), false);
				// The indirect dispatch only visits tiles with SSS shading models.
				ERR_FAIL_COND_V(rd->texture_clear(targets.sss_guide, Color(0, 0, 0, 0), 0, 1, 0, 1) != OK, false);
			}
		}
	} else {
		custom->release_sss_targets(render_data.render_buffers.ptr());
	}
	ERR_FAIL_COND_V(!prepare_opaque_framebuffers(targets), false);
	const bool replace_transparent = r_state.indirect_requirements.replaces_transparent && r_inputs.is_lighting_view();
	r_state.draw_transparent = !replace_transparent && r_inputs.is_lighting_view() && r_inputs.has_transparent_draws;
	r_state.debug_mask = r_state.debug_view == DebugViewMode::SHADOW_MASK;
	r_state.debug_cascades = r_state.debug_view == DebugViewMode::CSM_CASCADES;
	r_state.transparent_rt_supported = r_state.draw_transparent && RayTracingScene::is_supported(
			TransparentPass::get_rt_sampled_images(r_state.indirect_requirements.transparent_rt_textures));
	r_state.want_rt_shadow = environment.shadow_mode == ShadowMode::RAY_TRACED && !r_state.debug_cascades &&
			RayTracingScene::is_supported(RTShadowPass::RT_SAMPLED_IMAGES) && (!r_state.draw_transparent || r_state.transparent_rt_supported);
	for (const DirectionalLightItem &light : lights) {
		if (light.shadow_enabled) {
			r_state.has_shadow_light = true;
			break;
		}
	}

	// CSM updates the directional lights before their upload and the base pass.
	if (!r_state.want_rt_shadow && !r_state.rt_surface_debug &&
			(r_state.draw_lighting || r_state.draw_transparent || r_state.debug_mask || r_state.debug_cascades || r_state.fog_volumetric_active)) {
		RENDER_TIMESTAMP("Yutrel CSM Shadows");
		const auto sync_shadow_caster = [](const RenderGeometryInstanceBase &p_base, uint64_t p_frame, GPUScene &r_gpu_scene, MaterialSystem &r_bridge) -> bool {
			const auto &inst = static_cast<const GeometryInstance &>(p_base);
			const bool teleported = inst.is_teleported_on_frame(p_frame);
			if (inst.has_cached_transform()) {
				if (!inst.has_cached_valid_normal_basis()) {
					return false;
				}
				const real_t det = inst.get_cached_determinant();
				return r_gpu_scene.add_shadow_instance(inst, inst.get_gpu_sync(), inst.get_prev_transform(p_frame), &inst.get_cached_normal_basis(), &det, r_bridge, teleported);
			}
			return r_gpu_scene.add_shadow_instance(inst, inst.get_gpu_sync(), inst.get_prev_transform(p_frame), nullptr, nullptr, r_bridge, teleported);
		};
		ERR_FAIL_COND_V(!csm_shadow_pass.prepare() || !csm_shadow_pass.render(render_data, lights, environment.shadow_resolution, frame.frame_index, gpu_scene, material_system, frame_buffer, sync_shadow_caster), false);
	}
	ERR_FAIL_COND_V(!_upload_directional_lights(r_frame), false);

	BasePass::TwoPhaseHZB hzb_ctx;
	hzb_ctx.hzb_pass = &hzb_pass;
	hzb_ctx.hzb_history = &custom->hzb_history;
	hzb_ctx.prev_vp = r_frame.prev_vp_for_hzb;
	hzb_ctx.curr_vp = r_frame.vp;
	hzb_ctx.prev_hzb_valid = r_frame.prev_hzb_valid;
	if (!base_pass.render(targets, frame_buffer, gpu_scene, material_system, p_default_color.srgb_to_linear(), render_data.render_info, !r_state.rt_surface_debug ? &hzb_ctx : nullptr)) {
		return false;
	}
	if (forward_pass.has_prepass_draws()) {
		RENDER_TIMESTAMP("Yutrel Forward Prepass");
		ERR_FAIL_COND_V(!forward_pass.render_prepass(targets, frame_buffer, gpu_scene, material_system, render_data.render_info), false);
	}
	if (!r_state.rt_surface_debug && decal_pass.has_draws()) {
		RENDER_TIMESTAMP("Yutrel Deferred Decals");
		ERR_FAIL_COND_V(!decal_pass.render(targets, frame_buffer, gpu_scene, material_system, render_data.render_info), false);
	}

	r_state.draw_sky = (r_state.final_view || r_state.provider_debug) && !render_data.transparent_bg;
	r_state.clouds_active = environment.clouds.enabled && r_state.draw_sky && r_state.final_view && !r_state.rt_surface_debug;
	if (!r_state.clouds_active) {
		custom->volumetric_cloud_history.clear();
	}
	r_state.needs_frame_history = !r_state.rt_surface_debug && r_state.indirect_requirements.needs_frame_history();
	const bool needs_hzb = !r_state.rt_surface_debug && r_state.indirect_requirements.needs_hzb();
	if (r_state.needs_frame_history) {
		if (custom->indirect_frame_passes.is_null()) {
			custom->indirect_frame_passes = acquire_indirect_resources<IndirectFramePasses>(indirect_frame_passes_id);
		}
		r_inputs.frame_history = custom->frame_history.get_view(targets.region.size);
	} else {
		custom->indirect_frame_passes.unref();
		custom->frame_history.clear();
	}
	const bool build_final_hzb = !r_state.rt_surface_debug && (needs_hzb || gpu_scene.has_draws());
	if (build_final_hzb) {
		RENDER_TIMESTAMP("Yutrel HZB");
		hzb_pass.build(custom->hzb_history, targets.scene_depth, targets.region);
		custom->has_prev_hzb = custom->hzb_history.get_view().is_valid();
		if (needs_hzb) {
			r_inputs.hzb = custom->hzb_history.get_view();
		}
	} else {
		custom->hzb_history.clear();
	}
	return true;
}

bool SceneRenderer::_render_shadows_and_lighting(PipelineState &r_state, FrameTemporaries &r_frame, IndirectLightingInputs &r_inputs) {
	RenderDataRD &render_data = r_frame.render_data;
	RD *rd = r_frame.rd;
	const Ref<YutrelRenderBufferData> &custom = r_frame.custom;
	SceneTextures &targets = r_frame.targets;
	const EnvironmentSettings &environment = r_frame.environment;
	const FrameData &frame = r_frame.frame_data;
	LocalVector<DirectionalLightItem> &lights = r_frame.lights;
	const LightSnapshot &light_snapshot = r_frame.light_snapshot;

	const bool need_sky_ibl = r_state.indirect_requirements.needs_sky() || r_state.draw_lighting || r_state.draw_sky || r_state.draw_transparent || r_state.draw_forward_opaque || r_state.draw_forward_pre_transparent || r_state.draw_forward_transparent || r_state.fog_volumetric_active;
	r_state.want_aerial_perspective = r_state.atmosphere_mode && r_state.final_view && !r_state.rt_surface_debug && environment.atmosphere.aerial_perspective_view_distance_scale > 0.0f;
	const bool reflect_clouds = environment.clouds.enabled && environment.clouds.reflection_enabled && need_sky_ibl;
	const bool shadow_clouds = environment.clouds.enabled && environment.clouds.shadow_enabled && environment.clouds.shadow_strength > 0.0f &&
			!r_state.debug_cascades && !lights.is_empty() && (r_state.draw_lighting || r_state.debug_mask || r_state.fog_volumetric_active);
	const bool need_clouds = r_state.clouds_active || reflect_clouds || shadow_clouds;
	if (r_state.atmosphere_mode || need_clouds) {
		RENDER_TIMESTAMP("Yutrel Sky Atmosphere LUTs");
		r_frame.atmosphere_ready = sky_atmosphere_pass.prepare(environment, r_frame.atmosphere_sun, frame_buffer, frame, r_state.want_aerial_perspective);
	}
	if (need_clouds && r_frame.atmosphere_ready) {
		r_frame.clouds_ready = volumetric_cloud_pass.prepare(environment, r_frame.atmosphere_sun, frame, sky_atmosphere_pass, shadow_clouds);
		r_frame.clouds_shadow_ready = r_frame.clouds_ready && volumetric_cloud_pass.has_shadow();
	}
	if (r_state.custom_sky_mode && need_sky_ibl) {
		r_frame.custom_sky_ready = custom_sky_pass.prepare(environment, r_frame.atmosphere_sun, frame, material_system, true);
	}
	r_inputs.ibl_ready = need_sky_ibl && ibl_pass.prepare_environment(environment, r_frame.atmosphere_ready ? &sky_atmosphere_pass : nullptr, r_frame.custom_sky_ready ? &custom_sky_pass : nullptr,
			&material_system, reflect_clouds && r_frame.clouds_ready ? &volumetric_cloud_pass : nullptr);
	bool rt_ready = false;
	r_state.needs_rt_shadow = r_state.want_rt_shadow && r_state.has_shadow_light && (r_state.draw_lighting || r_state.draw_transparent || r_state.debug_mask);
	const bool opaque_local_rt = r_state.draw_lighting && light_snapshot.has_shadowed_local_lights && RayTracingScene::is_supported(LocalLightPass::RT_SAMPLED_IMAGES);
	r_state.transparent_local_rt = r_state.transparent_rt_supported && light_snapshot.has_shadowed_local_lights;
	const bool needs_local_rt_shadow = opaque_local_rt || r_state.transparent_local_rt;
	const bool sss_transmission_rt = r_state.sss_active && (!lights.is_empty() || light_snapshot.get_local_count() > 0) &&
			SubsurfaceProfileRegistry::has_transmission() && RayTracingScene::is_supported(SubsurfacePass::RT_SAMPLED_IMAGES);
	const bool forward_needs_rt = (r_state.draw_forward_opaque || r_state.draw_forward_pre_transparent || r_state.draw_forward_transparent) &&
			forward_pass.needs_rt_scene() && RayTracingScene::is_supported(ForwardPass::RT_SAMPLED_IMAGES);
	const bool vol_fog_needs_rt = r_state.fog_volumetric_active && r_state.want_rt_shadow && (r_state.has_shadow_light || light_snapshot.has_shadowed_local_lights) &&
			RayTracingScene::is_supported(VolumetricFogPass::RT_SAMPLED_IMAGES);
	if (r_state.indirect_requirements.needs_rt_scene() || r_state.needs_rt_shadow || needs_local_rt_shadow || sss_transmission_rt || forward_needs_rt || vol_fog_needs_rt || r_state.rt_surface_debug) {
		RENDER_TIMESTAMP("Yutrel RT Scene Update");
		rt_ready = rt_scene.update(render_data, material_system);
	} else {
		rt_scene.prune_destroyed();
	}
	r_inputs.rt_ready = rt_ready;

	const bool need_geo_half = rt_ready && r_state.indirect_requirements.needs_half_geo();
	const bool need_geo_full = rt_ready && r_state.indirect_requirements.needs_full_geo();
	RTGeometryHistoryPass::View half_geo, full_geo;
	bool geometry_prepared = false;
	auto prepare_geometry = [&]() -> IndirectLightingGeometry {
		if (!geometry_prepared) {
			if (need_geo_half) {
				half_geo = rt_geometry_history_pass.prepare(custom->rt_geometry_history, true, targets, frame_buffer, frame);
			}
			if (need_geo_full) {
				full_geo = rt_geometry_history_pass.prepare(custom->rt_geometry_history, false, targets, frame_buffer, frame);
			}
			geometry_prepared = true;
		}
		return { environment.rtao_half_resolution ? half_geo : full_geo, half_geo, full_geo };
	};
	const IndirectGeometryPreparer geometry_preparer = {
		[](void *p_data) { return (*static_cast<decltype(prepare_geometry) *>(p_data))(); },
		&prepare_geometry,
	};
	r_frame.indirect_outputs = r_state.active_provider->prepare_indirect(*custom->indirect_history, r_inputs, r_state.indirect_requirements, geometry_preparer);
	if (r_state.draw_transparent && !r_frame.indirect_outputs.transparent_indirect.is_valid() && r_frame.indirect_outputs.world_gi.uniform_buffer.is_null()) {
		r_frame.indirect_outputs.world_gi = standard_provider.get_inactive_world_gi();
	}
	// At this point scene color contains base-pass emission and history still contains the previous opaque frame.
	r_frame.provider_debug_drawn = r_state.provider_debug && r_state.active_provider->render_debug_view(*custom->indirect_history, r_inputs);
	const IndirectLightingOutputs &indirect_outputs = r_frame.indirect_outputs;
	targets.ao_texture = indirect_outputs.ao_texture;
	targets.rt_reflection_texture = indirect_outputs.rt_reflection_texture;
	RTGeometryHistoryPass::View shadow_geo;
	if (rt_ready && r_state.needs_rt_shadow && (r_state.draw_lighting || r_state.debug_mask)) {
		// Avoid compounding temporal render scaling with another 2x decimation.
		// Native AA and unscaled subregions still honor the native setting.
		const bool upscaling = r_state.upscaler_active && (targets.region.size.x < targets.output_region.size.x || targets.region.size.y < targets.output_region.size.y);
		const bool half_res = environment.shadow_rt_half_resolution && (!upscaling || environment.shadow_rt_half_resolution_when_upscaling);
		shadow_geo = rt_geometry_history_pass.prepare(custom->rt_geometry_history, half_res, targets, frame_buffer, frame, true);
	}

	bool ran_rt_shadow = false;
	const bool draw_local = r_state.draw_lighting && light_snapshot.get_local_count() > 0;
	if (r_state.draw_lighting && !lights.is_empty()) {
		ERR_FAIL_COND_V(!directional_light_pass.prepare(r_state.sss_active), false);
	}
	if (r_state.indirect_only || (r_state.lighting_only && (!r_state.draw_lighting || (lights.is_empty() && !draw_local)))) {
		const ScopedGpuLabel clear_label("Yutrel Clear Lighting", Color(0.3, 0.3, 0.4));
		rd->draw_list_begin(targets.lighting_framebuffer, RD::DRAW_CLEAR_COLOR_0, { Color(0, 0, 0, r_state.indirect_only ? 1 : 0) }, 0.0f, 0, targets.region);
		rd->draw_list_end();
	}
	targets.primary_shadow_mask = material_system.get_white_texture();
	if (r_state.draw_lighting || r_state.debug_mask || r_state.debug_cascades) {
		for (uint32_t i = 0; i < lights.size(); i++) {
			DirectionalLightItem &light = lights[i];
			bool rt_mask = false;
			if (r_state.needs_rt_shadow && shadow_geo.curr_surface.is_valid() && light.shadow_enabled) {
				RENDER_TIMESTAMP("> Yutrel RT Shadow");
				const RID noise = light.params.direction[3] > 0 ? shared_blue_noise.get_texture() : material_system.get_white_texture();
				rt_mask = rt_shadow_pass.render(custom->rt_shadow_history, shadow_geo, light, targets, frame_buffer, frame, environment, noise, rt_scene, render_data.scene_data->time_step);
				RENDER_TIMESTAMP("< Yutrel RT Shadow");
				ran_rt_shadow |= rt_mask;
			}
			light.params.has_shadow = rt_mask || light.shadow.cascade_count > 0;
			if (light.params.has_shadow) {
				if (!rt_mask) {
					RENDER_TIMESTAMP("Yutrel Shadow Mask");
					shadow_mask_pass.render(targets, frame_buffer, csm_shadow_pass.get_depth_array(), light.shadow, r_state.debug_cascades);
				}
			}
			if (light.light_function_material.is_valid() && !r_state.debug_cascades) {
				RENDER_TIMESTAMP("Yutrel Light Function");
				if (light_function_pass.render_screen(targets, frame_buffer, light, light.params.has_shadow != 0, material_system)) {
					light.params.has_shadow = 1;
				}
			}
			if (i == 0 && r_frame.clouds_shadow_ready && !r_state.debug_cascades) {
				volumetric_cloud_pass.apply_shadow_mask(targets, frame_buffer, light.params.has_shadow != 0);
				light.params.has_shadow = 1;
			}
			if (light.params.has_shadow) {
				r_frame.primary_shadow = true;
				if (r_state.debug_mask || r_state.debug_cascades) {
					break;
				}
			}
			if (i == 0) {
				if (light.params.has_shadow) {
					if (lights.size() > 1) {
						const RD::TextureFormat mask_fmt = rd->texture_get_format(targets.shadow_mask);
						const Size2i mask_size = mask_fmt.width > 0 ? Size2i(mask_fmt.width, mask_fmt.height) : targets.region.size;
						const RID saved = render_data.render_buffers->create_texture(SNAME("Yutrel"), SNAME("PrimaryShadowMask"),
								RD::DATA_FORMAT_R16_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT, RD::TEXTURE_SAMPLES_1, mask_size);
						if (saved.is_valid()) {
							const Vector3i pos(targets.region.position.x, targets.region.position.y, 0);
							const Vector3i sz(targets.region.size.x, targets.region.size.y, 1);
							const ScopedGpuLabel copy_label("Yutrel Save Primary Shadow Mask");
							const Error copy_err = rd->texture_copy(targets.shadow_mask, saved, pos, pos, sz, 0, 0, 0, 0);
							if (copy_err == OK) {
								targets.primary_shadow_mask = saved;
							} else {
								ERR_PRINT_ONCE("Yutrel: Failed to copy primary shadow mask; falling back to shared shadow mask.");
								targets.primary_shadow_mask = targets.shadow_mask;
							}
						} else {
							targets.primary_shadow_mask = targets.shadow_mask;
						}
					} else {
						targets.primary_shadow_mask = targets.shadow_mask;
					}
				} else {
					targets.primary_shadow_mask = material_system.get_white_texture();
				}
			}
			if (r_state.draw_lighting) {
				RENDER_TIMESTAMP("Yutrel Direct Lighting");
				const RID mask = light.params.has_shadow ? targets.shadow_mask : material_system.get_white_texture();
				directional_light_pass.render(targets, frame_buffer, light.params, mask, r_state.lighting_only && i == 0);
			}
		}
	}
	custom->rt_geometry_history.finish_frame(frame);
	if (ran_rt_shadow) {
		custom->rt_shadow_history.finish_frame();
	} else {
		custom->rt_shadow_history.invalidate();
	}
	r_frame.local_clusters_built = draw_local || r_state.draw_transparent || r_state.draw_forward_opaque || r_state.draw_forward_pre_transparent || r_state.draw_forward_transparent ||
			(sss_transmission_rt && rt_ready) || (r_state.fog_volumetric_active && light_snapshot.get_local_count() > 0);
	if (r_frame.local_clusters_built) {
		ERR_FAIL_COND_V(!local_light_pass.build_clusters(render_data, targets.region, r_frame.projection), false);
	}
	if (draw_local) {
		local_light_pass.render(targets, frame_buffer, directional_light_pass.get_dfg_lut(),
				opaque_local_rt && rt_ready && local_light_pass.has_rect_lights() ? shared_blue_noise.get_texture() : RID(),
				opaque_local_rt && rt_ready ? &rt_scene : nullptr, r_state.lighting_only && lights.is_empty(), gpu_scene.get_visible_shading_models());
	}
	r_state.active_provider->composite_opaque(*custom->indirect_history, r_inputs, indirect_outputs);
	if (r_state.sss_active) {
		SubsurfacePass::Options options;
		options.temporal_jitter = r_state.upscaler_active;
		if (r_state.indirect_requirements.uses_screen_space_subsurface) {
			options.use_coverage = r_state.indirect_requirements.replaces_transparent && r_inputs.has_transparent_draws;
			// The replacement lighting pass neutralizes the primary material in
			// this debug view without changing the GBuffer sampled by Burley.
			options.neutral_albedo = r_state.lighting_only;
		}
		subsurface_pass.render(targets, frame_buffer, options, light_snapshot, material_system.get_linear_clamp_sampler(),
				&local_light_pass, sss_transmission_rt && rt_ready ? &rt_scene : nullptr);
	}
	r_frame.forward_rt = forward_needs_rt && rt_ready ? &rt_scene : nullptr;
	return true;
}

bool SceneRenderer::_render_atmosphere_and_translucency(const PipelineState &p_state, FrameTemporaries &r_frame, IndirectLightingInputs &r_inputs) {
	RenderDataRD &render_data = r_frame.render_data;
	const Ref<YutrelRenderBufferData> &custom = r_frame.custom;
	SceneTextures &targets = r_frame.targets;
	const EnvironmentSettings &environment = r_frame.environment;
	const FrameData &frame = r_frame.frame_data;
	const LocalVector<DirectionalLightItem> &lights = r_frame.lights;
	const LightSnapshot &light_snapshot = r_frame.light_snapshot;
	const IndirectLightingOutputs &indirect_outputs = r_frame.indirect_outputs;
	const bool aerial_before_clouds = p_state.clouds_active && r_frame.clouds_ready && p_state.want_aerial_perspective &&
			(r_inputs.has_opaque_draws || p_state.draw_forward_opaque);

	forward_pass.set_forward_rt_reflection_rate(environment.forward_rt_reflection_rate, targets.region.size.x);
	if (p_state.draw_forward_opaque) {
		RENDER_TIMESTAMP("Yutrel Scene Depth Copy");
		ERR_FAIL_COND_V(!_copy_scene_depth(render_data.render_buffers, targets), false);
		if (forward_pass.needs_scene_color_opaque()) {
			RENDER_TIMESTAMP("Yutrel Scene Color Copy");
			ERR_FAIL_COND_V(!_copy_scene_color(render_data.render_buffers, targets), false);
		}
		RENDER_TIMESTAMP("Yutrel Forward Opaque");
		ERR_FAIL_COND_V(!forward_pass.render_opaque(targets, frame_buffer, gpu_scene, lights, directional_light_pass.get_dfg_lut(), ibl_pass, r_inputs.ibl_ready, r_frame.sky_params, material_system, r_frame.forward_rt, &local_light_pass, &indirect_outputs.forward_indirect, &fog_pass, render_data.render_info), false);
	}
	if (!p_state.rt_surface_debug) {
		if (p_state.atmosphere_mode && r_frame.atmosphere_ready) {
			RENDER_TIMESTAMP("Yutrel Sky Atmosphere");
			sky_atmosphere_pass.render_sky(targets, frame_buffer, p_state.draw_sky);
		} else if (r_frame.custom_sky_ready) {
			RENDER_TIMESTAMP("Yutrel Custom Sky");
			custom_sky_pass.render_sky(targets, frame_buffer, p_state.draw_sky, material_system);
		} else {
			RENDER_TIMESTAMP("Yutrel Skybox");
			const bool pt_drew_sky = p_state.indirect_requirements.replaces_transparent && r_inputs.is_lighting_view() && r_inputs.has_transparent_draws && r_inputs.rt_ready;
			skybox_pass.render(targets, frame_buffer, (!pt_drew_sky && p_state.draw_sky && r_inputs.ibl_ready) ? ibl_pass.get_skybox_cubemap() : RID(), ibl_pass.get_cube_sampler(), r_frame.sky_params);
		}
		if (p_state.clouds_active && r_frame.clouds_ready) {
			// A cloud already includes air scattering up to its own depth.
			// Apply surface aerial perspective to the background first so a
			// hidden mountain cannot tint an opaque cloud in front of it.
			if (aerial_before_clouds) {
				RENDER_TIMESTAMP("Yutrel Aerial Perspective");
				sky_atmosphere_pass.render_aerial_perspective(targets, frame_buffer);
			}
			volumetric_cloud_pass.render(targets, frame_buffer, frame, environment.clouds, shared_blue_noise.get_texture(), custom->volumetric_cloud_history, p_state.reset_history);
		} else {
			custom->volumetric_cloud_history.valid = false;
		}
		if (p_state.needs_frame_history) {
			// Opaque indirect lighting has finished all previous-frame reads. Overwrite the
			// single capture before transparency and upscaling, which only consume current targets.
			RENDER_TIMESTAMP("Yutrel Frame History");
			r_inputs.frame_history = {};
			custom->indirect_frame_passes->frame_history_pass.capture(custom->frame_history, targets);
		}
	}

	if (p_state.draw_forward_pre_transparent) {
		RENDER_TIMESTAMP("Yutrel Scene Depth Copy");
		ERR_FAIL_COND_V(!_copy_scene_depth(render_data.render_buffers, targets), false);
		if (forward_pass.needs_scene_color_pre_transparent()) {
			RENDER_TIMESTAMP("Yutrel Scene Color Copy");
			ERR_FAIL_COND_V(!_copy_scene_color(render_data.render_buffers, targets), false);
		}
		RENDER_TIMESTAMP("Yutrel Forward Pre-Transparent");
		ERR_FAIL_COND_V(!forward_pass.render_pre_transparent(targets, frame_buffer, gpu_scene, lights, directional_light_pass.get_dfg_lut(), ibl_pass, r_inputs.ibl_ready, r_frame.sky_params, material_system, r_frame.forward_rt, &local_light_pass, true, &fog_pass, render_data.render_info), false);
	}

	if (p_state.fog_active) {
		if (p_state.fog_volumetric_active) {
			RENDER_TIMESTAMP("> Yutrel Volumetric Fog");
		}
		VolumetricFogPass::RenderInputs vf_inputs = {
			render_data, targets, frame, frame_buffer, environment, light_snapshot, r_frame.sky_params,
			indirect_outputs, r_frame.fog_volumes,
			r_frame.atmosphere_ready ? &sky_atmosphere_pass : nullptr,
			r_inputs.ibl_ready ? &ibl_pass : nullptr,
			&local_light_pass,
			&csm_shadow_pass,
			r_inputs.rt_ready ? &rt_scene : nullptr,
			&light_function_pass,
			&material_system,
			p_state.fog_volumetric_active ? shared_blue_noise.get_texture() : RID(),
			shadow_mask_pass.get_comparison_sampler(),
			custom->has_prev_hzb ? custom->hzb_history.get_view() : HZBPass::View{},
			forward_pass.requires_full_depth_fog(),
			r_inputs.ibl_ready,
			r_inputs.rt_ready,
			!p_state.want_rt_shadow && !p_state.rt_surface_debug,
			r_frame.local_clusters_built && light_snapshot.get_local_count() > 0,
			r_frame.atmosphere_ready,
			p_state.want_aerial_perspective,
			p_state.reset_history,
			r_frame.clouds_shadow_ready ? &volumetric_cloud_pass : nullptr,
		};
		volumetric_fog_pass.prepare_and_render(vf_inputs, custom->volumetric_fog_history, fog_pass);
		if (p_state.fog_volumetric_active) {
			RENDER_TIMESTAMP("< Yutrel Volumetric Fog");
		}
		RENDER_TIMESTAMP("Yutrel Fog");
		fog_pass.render(targets, frame_buffer, aerial_before_clouds);
	} else {
		custom->volumetric_fog_history.clear();
		fog_pass.update_disabled();
		if (!aerial_before_clouds && r_frame.atmosphere_ready && p_state.want_aerial_perspective && (r_inputs.has_opaque_draws || p_state.draw_forward_pre_transparent)) {
			RENDER_TIMESTAMP("Yutrel Aerial Perspective");
			sky_atmosphere_pass.render_aerial_perspective(targets, frame_buffer);
		}
	}

	if (p_state.draw_transparent) {
		RENDER_TIMESTAMP("Yutrel Transparent");
		ERR_FAIL_COND_V(!indirect_outputs.transparent_indirect.is_valid() && indirect_outputs.world_gi.uniform_buffer.is_null(), false);
		GPUScene::CullHZBParams opaque_hzb;
		if (custom->has_prev_hzb) {
			const HZBPass::View hzb_view = custom->hzb_history.get_view();
			if (hzb_view.is_valid() && hzb_view.view_size == targets.region.size) {
				opaque_hzb.furthest_hzb = hzb_view.furthest_hzb;
				opaque_hzb.hzb_size = hzb_view.hzb_size;
				opaque_hzb.view_size = hzb_view.view_size;
				opaque_hzb.mip_count = hzb_view.mip_count;
				opaque_hzb.vp = r_frame.vp;
			}
		}
		transparent_pass.render(targets, frame_buffer, gpu_scene, material_system, opaque_hzb, lights, local_light_pass,
				(p_state.needs_rt_shadow || p_state.transparent_local_rt) && r_inputs.rt_ready ? &rt_scene : nullptr, csm_shadow_pass.get_depth_array(),
				shadow_mask_pass.get_comparison_sampler(), directional_light_pass.get_dfg_lut(), ibl_pass, r_inputs.ibl_ready, r_frame.sky_params,
				indirect_outputs.world_gi, indirect_outputs.transparent_indirect, &fog_pass, render_data.render_info, !p_state.draw_forward_pre_transparent);
	}
	if (p_state.draw_forward_transparent) {
		RENDER_TIMESTAMP("Yutrel Scene Depth Copy");
		ERR_FAIL_COND_V(!_copy_scene_depth(render_data.render_buffers, targets), false);
		if (forward_pass.needs_scene_color_transparent()) {
			RENDER_TIMESTAMP("Yutrel Scene Color Copy");
			ERR_FAIL_COND_V(!_copy_scene_color(render_data.render_buffers, targets), false);
		}
		RENDER_TIMESTAMP("Yutrel Forward Transparent");
		ERR_FAIL_COND_V(!forward_pass.render_transparent(targets, frame_buffer, gpu_scene, lights, directional_light_pass.get_dfg_lut(), ibl_pass, r_inputs.ibl_ready, r_frame.sky_params, material_system, r_frame.forward_rt, &local_light_pass, !p_state.draw_transparent && !p_state.draw_forward_pre_transparent, &fog_pass, render_data.render_info), false);
	}
	return true;
}

void SceneRenderer::_render_post_and_output(const PipelineState &p_state, FrameTemporaries &r_frame, const IndirectLightingInputs &p_inputs) {
	RenderDataRD &render_data = r_frame.render_data;
	RD *rd = r_frame.rd;
	const Ref<YutrelRenderBufferData> &custom = r_frame.custom;
	SceneTextures &targets = r_frame.targets;
	const EnvironmentSettings &environment = r_frame.environment;
	const IndirectLightingOutputs &indirect_outputs = r_frame.indirect_outputs;

	if (p_state.upscaler_active) {
		RENDER_TIMESTAMP("Yutrel Temporal Upscale");
		const RID fsr_exposure = environment.auto_exposure_enabled ? custom->auto_exposure_history.get_exposure_texture() : RID();
		UpscalerPass::RayReconstructionInputs rr_inputs;
		rr_inputs.enabled = p_state.dlss_rr_active;
		rr_inputs.frame_buffer = frame_buffer;
		rr_inputs.dfg_lut = directional_light_pass.get_dfg_lut();
		rr_inputs.specular_hit_texture = indirect_outputs.specular_hit_distance;
		rr_inputs.specular_hit_in_alpha = indirect_outputs.specular_hit_in_alpha;
		ERR_FAIL_COND(!upscaler_pass.render(custom->upscaler_history, targets, r_frame.camera, environment, p_state.draw_transparent || p_state.draw_forward_pre_transparent || p_state.draw_forward_transparent, fsr_exposure, rr_inputs));
	}
#ifdef TOOLS_ENABLED
	if ((p_state.upscaler_active || (p_state.final_view && environment.auto_exposure_enabled)) && Engine::get_singleton()->is_editor_hint()) {
		const uint32_t convergence_frames = environment.auto_exposure_enabled ? MAX(90u, r_frame.phases) : r_frame.phases;
		if (!r_frame.stationary_camera) {
			custom->converged_frames = 0;
			custom->prev_scene_hash = 0;
		} else {
			uint64_t hash = hash_djb2_one_64(environment.revision, r_frame.light_snapshot.local_hash);
			hash = hash_djb2_one_64(r_frame.fog_volumes_revision, hash);
			hash = hash_djb2_one_64(ibl_pass.get_bake_input_hash(), hash);
			hash = hash_djb2_one_64(indirect_outputs.volume_config_version, hash);
			if (p_inputs.rt_ready) {
				hash = hash_djb2_one_64(rt_scene.get_scene_hash(), hash);
			}
			hash = gpu_scene.get_render_hash(hash);
			hash = forward_pass.get_render_hash(hash);
			hash = decal_pass.get_render_hash(hash);
			if (p_state.sss_active) {
				hash = hash_djb2_one_64(SubsurfaceProfileRegistry::get_revision(), hash);
			}
			for (const auto &light : r_frame.lights) {
				hash = rt_hash_bytes(hash, &light.params, sizeof(light.params));
			}
			custom->converged_frames = hash == custom->prev_scene_hash ? MIN(custom->converged_frames + 1, convergence_frames) : 0;
			custom->prev_scene_hash = hash;
		}
		if (custom->converged_frames < convergence_frames && DisplayServer::get_singleton() && DisplayServer::get_singleton()->window_is_focused()) {
			RenderingServerDefault::redraw_request();
		}
	}
#endif
	bool copy_depth = p_state.draw_probes;
#ifdef TOOLS_ENABLED
	copy_depth |= editor_gizmos.has_draws();
#endif
	if (targets.scene_depth != targets.output_depth && copy_depth) {
		RENDER_TIMESTAMP("Yutrel Display Depth Copy");
		_copy_output_depth(targets, r_frame.camera.jitter_px);
	}

	if (p_state.final_view || p_state.indirect_only) {
		RID hdr = p_state.upscaler_active ? targets.upscaled_color : targets.scene_color;
		Rect2i hdr_region = targets.output_region;
		RID exposure, bloom, lens_flare;
		if (p_state.final_view) {
			// Post intermediates start at zero. Depth and velocity remain in
			// the jittered render region, at the internal resolution.
			if (environment.dof.enabled) {
				hdr = dof_pass.render(custom->dof_history, hdr, hdr_region, targets, frame_buffer, environment.dof);
				ERR_FAIL_COND(hdr.is_null());
				hdr_region.position = Point2i();
			}
			if (environment.motion_blur.enabled && environment.motion_blur.amount > 0.0f && r_frame.frame_data.history_valid != 0) {
				hdr = motion_blur_pass.render(custom->motion_blur_history, hdr, hdr_region, targets, frame_buffer, environment.motion_blur);
				ERR_FAIL_COND(hdr.is_null());
				hdr_region.position = Point2i();
			}
			if (environment.auto_exposure_enabled || p_state.auto_exposure_debug) {
				ERR_FAIL_COND(!auto_exposure_pass.render(custom->auto_exposure_history, hdr, hdr_region, environment, render_data.scene_data->time_step));
				if (environment.auto_exposure_enabled) {
					exposure = custom->auto_exposure_history.get_exposure_texture();
				}
			}
			if (environment.bloom_enabled && environment.bloom_intensity > 0.0f) {
				// Sample resolved highlights across the output, but size the pyramid from the render region.
				bloom = bloom_pass.render(custom->bloom_history, hdr, exposure, hdr_region, targets.region.size, environment);
				ERR_FAIL_COND(bloom.is_null());
			}
			if (environment.lens_effects.flare_enabled && environment.lens_effects.flare_intensity > 0.0f) {
				lens_flare = lens_flare_pass.render(custom->lens_flare_history, hdr, hdr_region, exposure, environment);
				ERR_FAIL_COND(lens_flare.is_null());
			}
		}
		const RID alpha_source = (p_state.upscaler_active && render_data.transparent_bg) ? targets.scene_color : RID();
		tonemap_pass.render(targets, environment, hdr, hdr_region, r_frame.frame_data.frame_index,
				p_state.final_view ? &custom->grading_lut : nullptr, exposure, bloom, lens_flare, alpha_source, r_frame.jitter_uv);
		p_state.active_provider->draw_debug_overlay(*custom->indirect_history, p_inputs, indirect_outputs);
		if (p_state.auto_exposure_debug) {
			auto_exposure_pass.draw_debug_overlay(custom->auto_exposure_history, targets, environment);
		}
	} else if (p_state.rt_surface_debug || p_state.any_provider_debug) {
		bool drawn = r_frame.provider_debug_drawn;
		if (p_state.rt_surface_debug) {
			RENDER_TIMESTAMP("Yutrel RT Surface Debug View");
			drawn = p_inputs.rt_ready && debug_view_pass.render_rt_surface(targets, frame_buffer, rt_scene, p_state.debug_view);
		}
		if (!drawn) {
			const ScopedGpuLabel clear_label("Yutrel Clear Output", Color(0.3, 0.3, 0.4));
			rd->draw_list_begin(targets.output_framebuffer, RD::DRAW_CLEAR_COLOR_0, { Color(0, 0, 0, 1) }, 0.0f, 0, targets.output_region);
			rd->draw_list_end();
		}
	} else {
		RENDER_TIMESTAMP("Yutrel Debug View");
		debug_view_pass.render(targets, p_state.debug_view, r_frame.primary_shadow);
	}

#ifdef TOOLS_ENABLED
	if (Engine::get_singleton()->is_editor_hint() && (!p_state.any_provider_debug || r_frame.provider_debug_drawn)) {
		RENDER_TIMESTAMP("Yutrel Editor Gizmos");
		editor_gizmos.render(targets, *render_data.scene_data, r_frame.frame_data);
	}
#endif
	custom->has_prev_camera = true;
	RendererRD::TextureStorage::get_singleton()->render_target_disable_clear_request(targets.render_target);
}

bool SceneRenderer::_is_runtime_path_tracing() const {
	if (Engine::get_singleton()->is_editor_hint()) {
		return false;
	}
	if (ProjectSettings::get_singleton()) {
		return bool(ProjectSettings::get_singleton()->get_setting(SNAME("rendering/yutrel/path_tracer/enabled"), runtime_path_tracing));
	}
	return runtime_path_tracing;
}

bool SceneRenderer::is_directional_shadow_culling_needed(RID p_environment, const Ref<RenderSceneBuffers> &p_render_buffers) const {
	const RenderSceneBuffersRD *buffers_rd = Object::cast_to<RenderSceneBuffersRD>(p_render_buffers.ptr());
	const RID target = buffers_rd ? buffers_rd->get_render_target() : RID();
	const ViewportSettings settings = ViewportSettings::get(target, _is_runtime_path_tracing() ? DebugViewMode::PATH_TRACER : DebugViewMode::FINAL);
	if (settings.debug_view == DebugViewMode::PATH_TRACER || is_rt_surface_debug_view(settings.debug_view)) {
		return false;
	}
	if (settings.debug_view == DebugViewMode::CSM_CASCADES) {
		return true;
	}
	const EnvironmentSettings environment = EnvironmentSettings::get(p_environment);
	if (environment.shadow_mode != ShadowMode::RAY_TRACED) {
		return true;
	}
	// If RT shadows are supported even with worst-case transparent RT textures, CSM will not execute.
	return !RayTracingScene::is_supported(TransparentPass::get_rt_sampled_images(8, MaterialSystem::MAX_BINDLESS_TEXTURES));
}

RenderGeometryInstance *SceneRenderer::geometry_instance_create(RID p_base) {
	const RSE::InstanceType type = RendererRD::Utilities::get_singleton()->get_base_type(p_base);
	ERR_FAIL_COND_V(!((1 << type) & RSE::INSTANCE_GEOMETRY_MASK), nullptr);
	return memnew(GeometryInstance(p_base, type));
}

void SceneRenderer::geometry_instance_free(RenderGeometryInstance *p_geometry_instance) {
	ERR_FAIL_NULL(p_geometry_instance);
	GeometryInstance *instance = static_cast<GeometryInstance *>(p_geometry_instance);
	rt_scene.notify_geometry_freed(instance);
	skinning_pass.notify_geometry_freed(instance, gpu_scene.get_geometry_pool());
	gpu_scene.notify_geometry_freed(instance->get_gpu_sync());
	memdelete(instance);
}

void SceneRenderer::_on_rd_texture_replaced(RID p_old_texture, RID p_new_texture, void *p_userdata) {
	if (!p_userdata) {
		return;
	}
	SceneRenderer *self = static_cast<SceneRenderer *>(p_userdata);
	self->material_system.notify_rd_texture_replaced(p_old_texture, p_new_texture);
	self->rt_scene.notify_rd_texture_replaced(p_old_texture, p_new_texture);
}

SceneRenderer::SceneRenderer() {
	const bool enabled = GLOBAL_DEF("rendering/yutrel/path_tracer/enabled", false);
	runtime_path_tracing = enabled && !Engine::get_singleton()->is_editor_hint();
	sky.set_texture_format(_render_buffers_get_preferred_color_format());
	directional_light_pass.initialize_dfg_lut();
	if (RendererRD::MeshStorage::get_singleton()) {
		RendererRD::MeshStorage::get_singleton()->set_skip_3d_mesh_instance_compute(true);
	}
	gpu_scene.set_skinning_pass(&skinning_pass);
	gpu_scene.set_particle_pass(&particle_pass);
	forward_pass.set_particle_pass(&particle_pass);
	rt_scene.set_skinning_pass(&skinning_pass, &gpu_scene.get_geometry_pool());
	skinning_pass.set_rt_pool_reallocate_callback(&RayTracingScene::on_dynamic_rt_pool_will_reallocate_cb, &rt_scene);
	if (RD *rd = RD::get_singleton()) {
		rd->add_texture_replaced_callback(&SceneRenderer::_on_rd_texture_replaced, this);
	}
	print_verbose("Yutrel: Slang deferred renderer created.");
}

SceneRenderer::~SceneRenderer() {
	if (RD *rd = RD::get_singleton()) {
		rd->remove_texture_replaced_callback(&SceneRenderer::_on_rd_texture_replaced, this);
	}
	if (RendererRD::MeshStorage::get_singleton()) {
		RendererRD::MeshStorage::get_singleton()->set_skip_3d_mesh_instance_compute(false);
	}
	RD *rd = RD::get_singleton();
	if (frame_buffer.is_valid()) {
		rd->free_rid(frame_buffer);
	}
	// This can call base_uniforms_changed(), so release before the base destructor.
	RendererRD::LightStorage::get_singleton()->directional_shadow_atlas_set_size(0);
}

} // namespace yutrel
