/**************************************************************************/
/*  provider.cpp                                                          */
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

#include "sky_sampling.h"

#include <luisa/runtime/device.h>
#include <luisa/runtime/shader.h>
#include <luisa/runtime/stream.h>

#include "../luisa_compute.h"
#include "../luisa_rd_bridge.h"
#include "../luisa_vulkan_config_ext.h"
#include "dsl/integrator.h"
#include "provider.h"
#include "scene_bridge.h"

#include "core/config/engine.h"
#include "core/templates/hash_map.h"
#include "core/templates/hashfuncs.h"
#include "drivers/vulkan/rendering_device_driver_vulkan.h"
#include "servers/display/display_server.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_rd/yutrel/passes/ibl_pass.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/rendering_server_default.h"
#include "servers/rendering/rendering_server_globals.h"

#include <deque>

namespace lcompute = luisa::compute;

namespace luisa_pt {

struct LuisaPathTracerState::Impl {
	RD *rd = nullptr;
	GodotVulkanConfigExt *config = nullptr;
	lcompute::Device *device = nullptr;
	lcompute::Stream *stream = nullptr;
	LuisaRDBridge *bridge = nullptr;

	LuisaSceneBridge scene_bridge;
	struct KernelVariant {
		PTShader shader;
		bool compile_attempted = false;
	};
	KernelVariant interactive;
	KernelVariant interactive_single;
	KernelVariant progressive;
	SkySampling sky_sampling;
	bool sky_compile_attempted = false;
	bool sky_ready = false;

	// 1x1 dummy FLOAT4 accumulation image bound when accumulate == false.
	std::shared_ptr<lcompute::Image<float>> dummy_accum;
	std::shared_ptr<lcompute::Image<float>> dummy_sss_diffuse;
	std::shared_ptr<lcompute::Image<float>> dummy_dfg;

	struct ViewportData {
		std::shared_ptr<lcompute::Image<float>> accum;
		Size2i accum_size;
		uint64_t state_hash = 0;
		uint32_t sample_count = 0;
		uint32_t frame_index = 0;
	};
	HashMap<uint64_t, ViewportData> viewports;

	// Keep the complete recorded binding set alive through the inline GPU signal.
	// Cache eviction on another viewport must only drop the cache's reference.
	struct FrameJob;
	struct InFlightHold {
		GodotVulkanConfigExt::InlineSignal signal;
		std::unique_ptr<FrameJob> job;
		std::shared_ptr<lcompute::Buffer<float>> sky_cdf;
	};
	std::deque<InFlightHold> in_flight;
	uint64_t last_poll_frame = 0;

	void drain_completed() {
		if (in_flight.empty() || last_poll_frame == rd->get_frames_drawn()) {
			return;
		}
		// RD may have already retired and recycled VkImages while the LC host
		// retirement thread is still catching up. Read the actual GPU timeline
		// once per RD frame, before importing potentially recycled handles.
		last_poll_frame = rd->get_frames_drawn();
		const VkSemaphore semaphore = in_flight.front().signal.semaphore;
		const uint64_t completed = config->completed_value(semaphore);
		while (!in_flight.empty() && in_flight.front().signal.semaphore == semaphore && in_flight.front().signal.value <= completed) {
			in_flight.pop_front();
		}
	}

	template <typename T>
	struct CachedTarget {
		RID rid;
		uint64_t vk_handle = 0;
		uint32_t width = 0;
		uint32_t height = 0;
		uint32_t mip_levels = 1;
		RD::DataFormat format = RD::DATA_FORMAT_MAX;
		std::shared_ptr<lcompute::Image<T>> image;
	};
	CachedTarget<uint32_t> cached_curr_surface;
	CachedTarget<float> cached_gbuffer_a;
	CachedTarget<float> cached_gbuffer_b;
	CachedTarget<float> cached_gbuffer_c;
	CachedTarget<float> cached_gbuffer_d;
	CachedTarget<float> cached_dfg;
	CachedTarget<float> cached_blue_noise;
	CachedTarget<float> cached_scene_color;
	CachedTarget<float> cached_sss_diffuse;
	CachedTarget<float> cached_spec_hit;

	struct FrameJob {
		Impl *owner = nullptr;
		PTShader *shader = nullptr;
		LuisaSceneBridge::Snapshot scene;
		std::shared_ptr<lcompute::Image<uint32_t>> curr_surface;
		std::shared_ptr<lcompute::Image<float>> gbuffer_a;
		std::shared_ptr<lcompute::Image<float>> gbuffer_b;
		std::shared_ptr<lcompute::Image<float>> gbuffer_c;
		std::shared_ptr<lcompute::Image<float>> gbuffer_d;
		std::shared_ptr<lcompute::Image<float>> dfg;
		std::shared_ptr<lcompute::Image<float>> blue_noise;
		uint64_t sky_hash = 0;
		std::shared_ptr<lcompute::Image<float>> scene_color;
		std::shared_ptr<lcompute::Image<float>> sss_diffuse;
		std::shared_ptr<lcompute::Image<float>> spec_hit;
		std::shared_ptr<lcompute::Image<float>> accum_img;
		LcPTParams params = {};
		luisa::uint2 dispatch_size = {};

		static void record(RDD *p_driver, RDD::CommandBufferID p_cmd_buf, void *p_userdata) {
			std::unique_ptr<FrameJob> job(static_cast<FrameJob *>(p_userdata));
			Impl &s = *job->owner;
			const VkCommandBuffer cmd = static_cast<RenderingDeviceDriverVulkan *>(p_driver)->get_command_buffer_vk_handle(p_cmd_buf);
			s.config->begin_inline_recording(cmd, job->scene.external_usages, job->scene.external_usages);
			lcompute::CommandList cl;
			auto &textures = s.scene_bridge.record_textures(cl, job->scene.textures);
			auto &profiles = s.scene_bridge.record_profiles(cl, *job->scene.profiles);
			auto sky_cdf = s.sky_sampling.record(*s.device, cl, job->scene.sky_equirect, job->sky_hash, job->scene.has_sky);
			cl << (*job->shader)(
					*job->scene.tlas,
					*job->scene.vertices,
					*job->scene.dynamic_vertices,
					*job->scene.indices,
					*job->scene.instances,
					*job->scene.surfaces,
					*job->scene.materials,
					*job->scene.material_textures,
					textures,
					*job->scene.directional_lights,
					*job->scene.local_lights,
					*job->scene.sky_equirect,
					*job->curr_surface,
					*job->gbuffer_a,
					*job->gbuffer_b,
					*job->gbuffer_c,
					*job->scene_color,
					job->sss_diffuse ? *job->sss_diffuse : *s.dummy_sss_diffuse,
					*job->spec_hit,
					*job->accum_img,
					*job->scene.area_light_atlas,
					*job->gbuffer_d,
					job->dfg ? *job->dfg : *s.dummy_dfg,
					profiles,
					*sky_cdf,
					job->blue_noise ? *job->blue_noise : *s.dummy_dfg,
					job->params)
							.dispatch(job->dispatch_size);

			*s.stream << cl.commit();
			const auto signal = s.config->end_inline_recording();
			DEV_ASSERT(signal.semaphore && signal.value > 0);
			s.in_flight.push_back({ signal, std::move(job), std::move(sky_cdf) });
		}
	};

	Impl(RD *p_rd, GodotVulkanConfigExt *p_config, lcompute::Device *p_device,
			lcompute::Stream *p_stream, LuisaRDBridge *p_bridge) :
			rd(p_rd), config(p_config), device(p_device), stream(p_stream), bridge(p_bridge), scene_bridge(p_rd, p_device, p_bridge) {
		dummy_accum = std::make_shared<lcompute::Image<float>>(device->create_image<float>(lcompute::PixelStorage::FLOAT4, 1u, 1u));
		dummy_sss_diffuse = std::make_shared<lcompute::Image<float>>(device->create_image<float>(lcompute::PixelStorage::HALF4, 1u, 1u));
		dummy_dfg = std::make_shared<lcompute::Image<float>>(device->create_image<float>(lcompute::PixelStorage::HALF2, 1u, 1u));
	}

	template <typename T>
	void prune_target(RID p_rid, CachedTarget<T> &r_cache) {
		if (!r_cache.image) {
			return;
		}
		bool same = false;
		if (p_rid.is_valid() && p_rid == r_cache.rid && rd->texture_is_valid(p_rid)) {
			const uint64_t vk_img = rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_rid);
			const RD::TextureFormat fmt = rd->texture_get_format(p_rid);
			same = (vk_img == r_cache.vk_handle && fmt.width == r_cache.width && fmt.height == r_cache.height &&
					MAX(1u, fmt.mipmaps) == r_cache.mip_levels && fmt.format == r_cache.format);
		}
		if (!same) {
			r_cache = {};
		}
	}

	template <typename T>
	std::shared_ptr<lcompute::Image<T>> wrap_target(RID p_rid, lcompute::PixelStorage p_storage, CachedTarget<T> &r_cache) {
		if (p_rid.is_null() || !rd->texture_is_valid(p_rid)) {
			r_cache = {};
			return nullptr;
		}
		const uint64_t vk_img = rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_rid);
		const RD::TextureFormat fmt = rd->texture_get_format(p_rid);
		if (vk_img == 0 || fmt.width == 0 || fmt.height == 0) {
			r_cache = {};
			return nullptr;
		}
		const uint32_t mips = MAX(1u, fmt.mipmaps);
		if (!r_cache.image || r_cache.rid != p_rid || r_cache.vk_handle != vk_img ||
				r_cache.width != fmt.width || r_cache.height != fmt.height ||
				r_cache.mip_levels != mips || r_cache.format != fmt.format) {
			// Release old wrapper BEFORE wrapping so LC's _native_image_states drops
			// any expired entry if Vulkan recycled the VkImage pointer address.
			r_cache = {};
			auto wrapped = bridge->wrap_texture<T>(p_rid, fmt, p_storage);
			if (!wrapped) {
				return nullptr;
			}
			r_cache.rid = p_rid;
			r_cache.vk_handle = vk_img;
			r_cache.width = fmt.width;
			r_cache.height = fmt.height;
			r_cache.mip_levels = mips;
			r_cache.format = fmt.format;
			r_cache.image = std::make_shared<lcompute::Image<T>>(std::move(wrapped));
		}
		return r_cache.image;
	}
};

LuisaPathTracerState::LuisaPathTracerState(RenderingDevice *p_rd, GodotVulkanConfigExt *p_config,
		lcompute::Device *p_device, lcompute::Stream *p_stream, LuisaRDBridge *p_bridge) :
		impl(std::make_unique<Impl>(p_rd, p_config, p_device, p_stream, p_bridge)) {}

LuisaPathTracerState::~LuisaPathTracerState() = default;

void LuisaPathTracerState::erase_viewport(uint64_t p_viewport_id) {
	if (impl) {
		impl->drain_completed();
		impl->viewports.erase(p_viewport_id);
	}
}

void LuisaPathTracerState::reset_viewport(uint64_t p_viewport_id) {
	if (impl) {
		if (Impl::ViewportData *vp = impl->viewports.getptr(p_viewport_id)) {
			vp->sample_count = 0;
			vp->state_hash = 0;
		}
	}
}

bool LuisaPathTracerState::dispatch(uint64_t p_viewport_id, RID p_curr_surface, RID p_specular_hit_distance,
		const yutrel::IndirectLightingInputs &p_inputs) {
	if (!impl) {
		return false;
	}
	impl->drain_completed();
	if (!p_inputs.is_lighting_view() || !p_inputs.rt_ready || p_curr_surface.is_null() || p_specular_hit_distance.is_null()) {
		return false;
	}
	const Rect2i &region = p_inputs.targets.region;
	if (region.size.x <= 0 || region.size.y <= 0) {
		return false;
	}

	if (!impl->sky_compile_attempted) {
		impl->sky_compile_attempted = true;
		const auto features = impl->config->create_external_device().optional_features;
		ERR_FAIL_COND_V_MSG(!features.raytracing || !features.bindless || !features.storage_image_write_without_format,
				false, "LuisaPathTracer: Vulkan device lacks required raytracing/bindless/storage-image features.");
		impl->sky_ready = impl->sky_sampling.compile(*impl->device);
		ERR_FAIL_COND_V_MSG(!impl->sky_ready, false, "LuisaPathTracer: failed to compile sky CDF kernels.");
	}
	if (!impl->sky_ready) {
		return false;
	}
	// Specialize on the host so the interactive kernel does not carry the
	// progressive walk's ray queries, spectral sampling and TIR state, and
	// single-sample interactive rendering drops the outer SPP loop state.
	const yutrel::PathTracingSettings &pt = p_inputs.environment.path_tracing;
	const bool accumulate = pt.accumulate;
	const uint32_t spp = uint32_t(CLAMP(pt.samples_per_pixel, 1, 16));
	const bool single_sample = !accumulate && spp == 1u;
	auto &variant = accumulate ? impl->progressive : (single_sample ? impl->interactive_single : impl->interactive);
	if (!variant.compile_attempted) {
		variant.compile_attempted = true;
		variant.shader = compile_pt_shader(*impl->device, accumulate, single_sample);
		ERR_FAIL_COND_V_MSG(!variant.shader, false, "LuisaPathTracer: failed to compile LuisaCompute path tracing kernel.");
	}
	if (!variant.shader) {
		return false;
	}

	const RID sky_equirect = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_source_equirect() : RID();
	const RID sss_diffuse = accumulate ? RID() : p_inputs.targets.sss_diffuse;

	// Phase 0: Evict ALL stale external VkImage wrappers (targets, sky, atlas, bindless textures)
	// BEFORE wrapping any new VkImage in this frame, so recycled Vulkan VkImage handles
	// never collide with an older NativeImageState during scene switches or resizes.
	impl->prune_target(p_curr_surface, impl->cached_curr_surface);
	impl->prune_target(p_inputs.targets.gbuffer_a, impl->cached_gbuffer_a);
	impl->prune_target(p_inputs.targets.gbuffer_b, impl->cached_gbuffer_b);
	impl->prune_target(p_inputs.targets.gbuffer_c, impl->cached_gbuffer_c);
	impl->prune_target(p_inputs.targets.gbuffer_d, impl->cached_gbuffer_d);
	impl->prune_target(p_inputs.dfg_lut, impl->cached_dfg);
	impl->prune_target(p_inputs.blue_noise, impl->cached_blue_noise);
	impl->prune_target(p_inputs.targets.scene_color, impl->cached_scene_color);
	impl->prune_target(sss_diffuse, impl->cached_sss_diffuse);
	impl->prune_target(p_specular_hit_distance, impl->cached_spec_hit);
	impl->scene_bridge.prune_stale_images(sky_equirect, p_inputs.light_snapshot.area_light_atlas);

	auto job = std::make_unique<Impl::FrameJob>();
	job->owner = impl.get();
	job->shader = &variant.shader;
	job->sky_hash = p_inputs.ibl_pass.get_bake_input_hash();

	if (!impl->scene_bridge.sync(p_inputs.rt_scene, p_inputs.light_snapshot, sky_equirect, job->scene)) {
		return false;
	}

	job->curr_surface = impl->wrap_target<uint32_t>(p_curr_surface, lcompute::PixelStorage::INT2, impl->cached_curr_surface);
	job->gbuffer_a = impl->wrap_target<float>(p_inputs.targets.gbuffer_a, lcompute::PixelStorage::BYTE4_SRGB, impl->cached_gbuffer_a);
	job->gbuffer_b = impl->wrap_target<float>(p_inputs.targets.gbuffer_b, lcompute::PixelStorage::SHORT4, impl->cached_gbuffer_b);
	job->gbuffer_c = impl->wrap_target<float>(p_inputs.targets.gbuffer_c, lcompute::PixelStorage::BYTE4, impl->cached_gbuffer_c);
	job->gbuffer_d = impl->wrap_target<float>(p_inputs.targets.gbuffer_d, lcompute::PixelStorage::BYTE4, impl->cached_gbuffer_d);
	job->dfg = impl->wrap_target<float>(p_inputs.dfg_lut, lcompute::PixelStorage::HALF2, impl->cached_dfg);
	job->blue_noise = impl->wrap_target<float>(p_inputs.blue_noise, lcompute::PixelStorage::BYTE4, impl->cached_blue_noise);
	job->scene_color = impl->wrap_target<float>(p_inputs.targets.scene_color, lcompute::PixelStorage::HALF4, impl->cached_scene_color);
	if (sss_diffuse.is_valid()) {
		job->sss_diffuse = impl->wrap_target<float>(sss_diffuse, lcompute::PixelStorage::HALF4, impl->cached_sss_diffuse);
		ERR_FAIL_COND_V(!job->sss_diffuse, false);
	}
	job->spec_hit = impl->wrap_target<float>(p_specular_hit_distance, lcompute::PixelStorage::HALF1, impl->cached_spec_hit);
	if (!job->curr_surface || !job->gbuffer_a || !job->gbuffer_b || !job->gbuffer_c || !job->gbuffer_d || !job->scene_color || !job->spec_hit) {
		return false;
	}

	Impl::ViewportData &vp = impl->viewports[p_viewport_id];
	if (accumulate) {
		if (!vp.accum || vp.accum_size != region.size) {
			vp.accum = std::make_shared<lcompute::Image<float>>(
					impl->device->create_image<float>(lcompute::PixelStorage::FLOAT4, uint32_t(region.size.x), uint32_t(region.size.y)));
			vp.accum_size = region.size;
			vp.sample_count = 0;
			vp.state_hash = 0;
		}
		job->accum_img = vp.accum;
	} else {
		vp.accum.reset();
		vp.accum_size = Size2i();
		vp.sample_count = 0;
		vp.state_hash = 0;
		job->accum_img = impl->dummy_accum;
	}

	// Accumulation invalidation hash (matching PathTracerPass + PT settings).
	const yutrel::FrameData &frame = p_inputs.frame;
	uint64_t hash = yutrel::rt_hash_bytes(p_inputs.rt_scene.get_scene_hash(), &frame.unjittered_view_projection, sizeof(frame.unjittered_view_projection));
	hash = yutrel::rt_hash_bytes(hash, &frame.inv_view_projection, sizeof(frame.inv_view_projection));
	hash = yutrel::rt_hash_bytes(hash, &frame.camera_position, sizeof(frame.camera_position));
	hash = yutrel::rt_hash_bytes(hash, &frame.camera_forward, sizeof(frame.camera_forward));
	hash = yutrel::rt_hash_bytes(hash, &frame.viewport_origin, sizeof(frame.viewport_origin));
	hash = yutrel::rt_hash_bytes(hash, &frame.inv_viewport_size, sizeof(frame.inv_viewport_size));
	hash = hash_djb2_one_64(p_inputs.light_snapshot.combined_hash, hash);
	hash = hash_djb2_one_64(job->sky_hash, hash);
	hash = hash_djb2_one_64(impl->cached_dfg.vk_handle, hash);
	hash = hash_djb2_one_64(job->scene.profiles->revision, hash);
	hash = hash_djb2_one_64(uint32_t(p_inputs.environment.sky_mode), hash);
	hash = hash_djb2_one_64(p_inputs.environment.sky_texture_rid.get_id(), hash);
	hash = yutrel::rt_hash_bytes(hash, &p_inputs.environment.linear_sky_color, sizeof(Color));
	hash = yutrel::rt_hash_bytes(hash, &p_inputs.sky_params, sizeof(p_inputs.sky_params));
	hash = hash_djb2_one_64(pt.max_bounces, hash);
	hash = hash_djb2_one_64(pt.samples_per_pixel, hash);
	hash = yutrel::rt_hash_bytes(hash, &pt.firefly_clamp, sizeof(float));
	hash = hash_djb2_one_64(uint32_t(p_inputs.debug_view), hash);

	if (accumulate) {
		if (p_inputs.reset || hash != vp.state_hash) {
			vp.sample_count = 0;
			vp.state_hash = hash;
		}
	}

	const uint32_t cur_sample = vp.sample_count;
	const uint32_t cur_frame = vp.frame_index++;

	// Populate kernel parameters.
	LcPTParams &p = job->params;
	p.inv_vp0 = luisa::make_float4(frame.inv_view_projection[0][0], frame.inv_view_projection[0][1], frame.inv_view_projection[0][2], frame.inv_view_projection[0][3]);
	p.inv_vp1 = luisa::make_float4(frame.inv_view_projection[1][0], frame.inv_view_projection[1][1], frame.inv_view_projection[1][2], frame.inv_view_projection[1][3]);
	p.inv_vp2 = luisa::make_float4(frame.inv_view_projection[2][0], frame.inv_view_projection[2][1], frame.inv_view_projection[2][2], frame.inv_view_projection[2][3]);
	p.inv_vp3 = luisa::make_float4(frame.inv_view_projection[3][0], frame.inv_view_projection[3][1], frame.inv_view_projection[3][2], frame.inv_view_projection[3][3]);
	p.camera_position = luisa::make_float4(frame.camera_position[0], frame.camera_position[1], frame.camera_position[2], frame.camera_position[3]);
	p.camera_forward = luisa::make_float4(frame.camera_forward[0], frame.camera_forward[1], frame.camera_forward[2], frame.camera_forward[3]);
	p.viewport_params = luisa::make_float4(frame.viewport_origin[0], frame.viewport_origin[1], frame.inv_viewport_size[0], frame.inv_viewport_size[1]);
	p.sky_params = luisa::make_float4(p_inputs.sky_params.intensity, p_inputs.sky_params.sin_rot, p_inputs.sky_params.cos_rot, MAX(0.0f, pt.firefly_clamp));
	p.region_rect = luisa::make_uint4(uint32_t(region.position.x), uint32_t(region.position.y), uint32_t(region.size.x), uint32_t(region.size.y));
	p.counts = luisa::make_uint4(
			p_inputs.light_snapshot.get_directional_count(),
			p_inputs.light_snapshot.get_local_count(),
			uint32_t(CLAMP(pt.max_bounces, 1, 16)),
			spp);
	const bool draw_sky_bg = !p_inputs.render_data.transparent_bg &&
			(p_inputs.debug_view == yutrel::DebugViewMode::FINAL ||
					p_inputs.debug_view == yutrel::DebugViewMode::AUTO_EXPOSURE ||
					p_inputs.debug_view == yutrel::DebugViewMode::DDGI_PROBES);
	const uint32_t bitflags =
			(job->scene.has_sky ? 1u : 0u) |
			(job->scene.has_tlas ? 2u : 0u) |
			(p_inputs.debug_view == yutrel::DebugViewMode::LIGHTING ? 4u : 0u) |
			((p_inputs.has_transparent_draws && job->scene.has_tlas) ? 8u : 0u) |
			(draw_sky_bg ? 16u : 0u) |
			(job->dfg ? 32u : 0u) |
			(job->blue_noise ? 64u : 0u) |
			(job->sss_diffuse ? 128u : 0u);
	p.flags = luisa::make_uint4(cur_frame, cur_sample, accumulate ? 1u : 0u, bitflags);
	job->dispatch_size = luisa::make_uint2(uint32_t(region.size.x), uint32_t(region.size.y));

	// Combine scene + per-pass callback resources and LC before/after usages.
	auto &resources = job->scene.callback_resources;
	auto &usages = job->scene.external_usages;

	auto add_sampled_target = [&](RID p_rid, const auto &p_img) {
		resources.push_back({ p_rid, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE });
		usages.emplace_back(LuisaRDBridge::texture_usage(*p_img, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE));
	};
	auto add_storage_target = [&](RID p_rid, const auto &p_img) {
		resources.push_back({ p_rid, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE });
		usages.emplace_back(LuisaRDBridge::texture_usage(*p_img, RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE));
	};
	add_sampled_target(p_curr_surface, job->curr_surface);
	add_sampled_target(p_inputs.targets.gbuffer_a, job->gbuffer_a);
	add_sampled_target(p_inputs.targets.gbuffer_b, job->gbuffer_b);
	add_sampled_target(p_inputs.targets.gbuffer_c, job->gbuffer_c);
	add_sampled_target(p_inputs.targets.gbuffer_d, job->gbuffer_d);
	if (job->dfg) {
		add_sampled_target(p_inputs.dfg_lut, job->dfg);
	}
	if (job->blue_noise) {
		add_sampled_target(p_inputs.blue_noise, job->blue_noise);
	}
	add_storage_target(p_inputs.targets.scene_color, job->scene_color);
	if (job->sss_diffuse) {
		add_storage_target(sss_diffuse, job->sss_diffuse);
	}
	add_storage_target(p_specular_hit_distance, job->spec_hit);

	{
		RENDER_TIMESTAMP("Yutrel Luisa Path Tracer");
		const yutrel::ScopedGpuLabel pass_label("Yutrel Luisa Path Tracer", Color(0.25, 0.85, 0.65));
		if (impl->rd->driver_callback_add(&Impl::FrameJob::record, job.get(), resources) != OK) {
			return false;
		}
		(void)job.release(); // The RDG callback takes ownership.
	}

	if (accumulate) {
		vp.sample_count++;
#ifdef TOOLS_ENABLED
		constexpr uint32_t kEditorAutoRedrawSamples = 256u;
		if (vp.sample_count < kEditorAutoRedrawSamples && Engine::get_singleton()->is_editor_hint() &&
				DisplayServer::get_singleton() && DisplayServer::get_singleton()->window_is_focused()) {
			RenderingServerDefault::redraw_request();
		}
#endif
	}
	return true;
}

// --- LuisaPathTracerProvider::History ---

LuisaPathTracerProvider::History::~History() {
	clear();
	LuisaCompute *lc = LuisaCompute::get_singleton();
	if (lc && lc->is_initialized()) {
		lc->erase_path_tracer_viewport(viewport_id);
	}
}

void LuisaPathTracerProvider::History::begin_frame(const yutrel::IndirectLightingInputs &p_inputs) {
	curr_surface = RID();
	if (p_inputs.reset) {
		LuisaCompute *lc = LuisaCompute::get_singleton();
		if (lc && lc->is_initialized()) {
			lc->reset_path_tracer_viewport(viewport_id);
		}
	}
}

void LuisaPathTracerProvider::History::clear() {
	curr_surface = RID();
	if (specular_hit_distance.is_valid()) {
		if (RD *rd = RD::get_singleton()) {
			rd->free_rid(specular_hit_distance);
		}
		specular_hit_distance = RID();
		spec_hit_size = Size2i();
	}
	LuisaCompute *lc = LuisaCompute::get_singleton();
	if (lc && lc->is_initialized()) {
		lc->reset_path_tracer_viewport(viewport_id);
	}
}

// --- LuisaPathTracerProvider ---

yutrel::IndirectLightingRequirements LuisaPathTracerProvider::get_requirements(const yutrel::IndirectLightingInputs &p_inputs) const {
	yutrel::IndirectLightingRequirements req;
	req.rt_scene = true;
	req.sky = true;
	req.full_geo = p_inputs.is_lighting_view();
	req.replaces_direct_lighting = true;
	req.replaces_transparent = true;
	req.needs_storage_scene_color = true;
	req.uses_screen_space_subsurface = p_inputs.is_lighting_view() && !p_inputs.environment.path_tracing.accumulate;
	req.transparent_rt_textures = yutrel::WorldGIBindings::TEXTURE_COUNT;
	return req;
}

yutrel::IndirectLightingOutputs LuisaPathTracerProvider::prepare_indirect(
		yutrel::IndirectLightingProvider::History &r_history,
		const yutrel::IndirectLightingInputs &p_inputs,
		const yutrel::IndirectLightingRequirements &p_requirements,
		yutrel::IndirectGeometryPreparer p_prepare_geometry) {
	History &hist = static_cast<History &>(r_history);
	yutrel::IndirectLightingOutputs out;
	if (!p_inputs.is_lighting_view() || !p_inputs.rt_ready) {
		return out;
	}

	const yutrel::IndirectLightingGeometry geo = p_prepare_geometry();
	hist.curr_surface = geo.full_geo.curr_surface;

	const Size2i size = p_inputs.targets.region.size;
	if (size.x > 0 && size.y > 0 && (hist.specular_hit_distance.is_null() || hist.spec_hit_size != size)) {
		RD *rd = RD::get_singleton();
		if (hist.specular_hit_distance.is_valid()) {
			rd->free_rid(hist.specular_hit_distance);
		}
		RD::TextureFormat fmt;
		fmt.width = uint32_t(size.x);
		fmt.height = uint32_t(size.y);
		fmt.format = RD::DATA_FORMAT_R16_SFLOAT;
		fmt.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
		hist.specular_hit_distance = rd->texture_create(fmt, {});
		if (hist.specular_hit_distance.is_valid()) {
			rd->set_resource_name(hist.specular_hit_distance, "Yutrel LuisaPT SpecularHitDist");
			hist.spec_hit_size = size;
		} else {
			hist.spec_hit_size = Size2i();
		}
	}

	out.specular_hit_distance = hist.specular_hit_distance;
	out.specular_hit_in_alpha = false;
	return out;
}

void LuisaPathTracerProvider::composite_opaque(
		const yutrel::IndirectLightingProvider::History &p_history,
		const yutrel::IndirectLightingInputs &p_inputs,
		const yutrel::IndirectLightingOutputs &p_outputs) {
	if (!owner) {
		return;
	}
	const History &hist = static_cast<const History &>(p_history);
	owner->dispatch_path_tracer(hist.viewport_id, hist.curr_surface, hist.specular_hit_distance, p_inputs);
}

} // namespace luisa_pt
