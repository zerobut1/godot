/**************************************************************************/
/*  luisa_compute.cpp                                                     */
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
/* "Software"), to deal in the Software without restriction, including  */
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

#include <luisa/dsl/func.h>
#include <luisa/dsl/rtx/accel.h>
#include <luisa/runtime/context.h>
#include <luisa/runtime/device.h>
#include <luisa/runtime/shader.h>
#include <luisa/runtime/stream.h>

#include "luisa_rd_bridge.h"
#include "luisa_vulkan_config_ext.h"
#include "path_tracer/provider.h"

#include "luisa_compute.h"

#include "core/io/file_access.h"
#include "core/object/class_db.h"
#include "core/os/os.h"
#include "drivers/vulkan/rendering_device_driver_vulkan.h"
#include "servers/rendering/rendering_server.h"

namespace lcompute = luisa::compute;

LuisaCompute *LuisaCompute::singleton = nullptr;

struct LuisaCompute::State {
	RD *rd;
	GodotVulkanConfigExt *config;
	lcompute::Context context;
	lcompute::Device device;
	LuisaRDBridge bridge;
	lcompute::Shader2D<lcompute::Accel, lcompute::Image<float>, lcompute::Buffer<luisa::float4>> ray_shader;
	RID ray_sky_rid;
	lcompute::Buffer<luisa::float4> ray_sky;
	lcompute::Stream stream;

	// A graph callback may still refer to the old RIDs when the caller queues
	// another pass. Keep each pair alive through its last recording.
	struct Pass {
		State *owner;
		RID texture;
		RID tlas;
		lcompute::Image<float> image;
		lcompute::Accel accel;
		uint32_t references = 1;

		void unref() {
			if (--references == 0) {
				memdelete(this);
			}
		}

		static void record(RDD *p_driver, RDD::CommandBufferID p_command_buffer, void *p_userdata) {
			Pass *pass = static_cast<Pass *>(p_userdata);
			State &s = *pass->owner;
			const VkCommandBuffer cmd = static_cast<RenderingDeviceDriverVulkan *>(p_driver)->get_command_buffer_vk_handle(p_command_buffer);
			// RDG owns both transitions and the build-to-traversal dependency.
			// Luisa has no instance or backing buffer for an imported TLAS.
			const LuisaRDBridge::Usage usages[] = {
				LuisaRDBridge::texture_usage(pass->image, RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE),
				LuisaRDBridge::buffer_usage(s.ray_sky, RD::CALLBACK_RESOURCE_USAGE_STORAGE_BUFFER_READ),
			};
			s.config->begin_inline_recording(cmd, usages, usages);
			s.stream << s.ray_shader(pass->accel, pass->image, s.ray_sky).dispatch(pass->image.size()) << lcompute::commit();
			s.config->end_inline_recording();
			pass->unref();
		}
	};

	Pass *cached = nullptr;
	std::unique_ptr<luisa_pt::LuisaPathTracerState> path_tracer;

	State(RD *p_rd, GodotVulkanConfigExt *p_config, lcompute::Context &&p_context, lcompute::Device &&p_device) :
			rd(p_rd), config(p_config), context(std::move(p_context)), device(std::move(p_device)), bridge(rd, device.extension<lcompute::NativeResourceExt>()), stream(device.create_stream()) {}

	~State() {
		path_tracer.reset();
		if (cached) {
			cached->unref();
		}
		if (ray_sky_rid.is_valid()) {
			rd->free_rid(ray_sky_rid);
		}
	}

	bool prepare_pass(RID p_texture, RID p_tlas, const RD::TextureFormat &p_format) {
		if (!ray_shader) {
			using namespace luisa::compute;
			Kernel2D kernel = [](AccelVar accel, ImageFloat output, BufferVar<luisa::float4> sky) noexcept {
				auto pixel = dispatch_id().xy();
				auto uv = (make_float2(pixel) + 0.5f) / make_float2(dispatch_size().xy());
				auto origin = make_float3(0.0f);
				auto dir = normalize(make_float3(uv * 2.0f - 1.0f, -1.0f));
				auto hit = accel.intersect(make_ray(origin, dir, 0.001f, 100.0f), {});
				auto u = hit->bary.x;
				auto v = hit->bary.y;
				auto color = make_float4(1.0f - u - v, u, v, 1.0f);
				output.write(pixel, ite(hit->miss(), sky.read(0u), color));
			};
			ray_shader = device.compile(kernel);
			ERR_FAIL_COND_V(!ray_shader, false);
		}
		// Exercise a callback as the very first consumer of a staged RD buffer.
		if (ray_sky_rid.is_null()) {
			const float color[] = { 0.1f, 0.2f, 0.8f, 1.0f };
			ray_sky_rid = rd->storage_buffer_create(sizeof(color), { reinterpret_cast<const uint8_t *>(color), sizeof(color) });
			ERR_FAIL_COND_V(ray_sky_rid.is_null(), false);
			ray_sky = bridge.wrap_buffer<luisa::float4>(ray_sky_rid, 1);
		}
		ERR_FAIL_COND_V(!ray_sky, false);

		// texture_replace can change the native image under the same RID.
		if (cached && cached->texture == p_texture && cached->tlas == p_tlas &&
				uint64_t(cached->image.native_handle()) == rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_texture)) {
			return true;
		}
		auto image = bridge.wrap_texture<float>(p_texture, p_format, lcompute::PixelStorage::HALF4);
		auto accel = bridge.wrap_tlas(p_tlas);
		ERR_FAIL_COND_V(!image || !accel, false);
		if (cached) {
			cached->unref();
		}
		cached = memnew(Pass(this, p_texture, p_tlas, std::move(image), std::move(accel)));
		return true;
	}
};

void LuisaCompute::_bind_methods() {
	ClassDB::bind_method(D_METHOD("is_runtime_available"), &LuisaCompute::is_runtime_available);
	ClassDB::bind_method(D_METHOD("ensure_device"), &LuisaCompute::ensure_device);
	ClassDB::bind_method(D_METHOD("is_initialized"), &LuisaCompute::is_initialized);
	ClassDB::bind_method(D_METHOD("shutdown"), &LuisaCompute::shutdown);
	ClassDB::bind_method(D_METHOD("run_buffer_self_test", "buffer_rid", "elem_count"), &LuisaCompute::run_buffer_self_test);
	ClassDB::bind_method(D_METHOD("dispatch_inline_tlas_test", "out_texture_rid", "tlas_rid", "width", "height"), &LuisaCompute::dispatch_inline_tlas_test);
}

LuisaCompute::LuisaCompute() {
	singleton = this;
}

LuisaCompute::~LuisaCompute() {
	unregister_path_tracer_provider();
	shutdown();
	singleton = nullptr;
}

void LuisaCompute::register_path_tracer_provider() {
	if (!is_runtime_available()) {
		return;
	}
	if (!pt_provider) {
		pt_provider = std::make_unique<luisa_pt::LuisaPathTracerProvider>(this);
	}
	yutrel::ExternalIndirectProviderRegistry::set_path_tracer_provider(pt_provider.get());
}

void LuisaCompute::unregister_path_tracer_provider() {
	if (pt_provider && yutrel::ExternalIndirectProviderRegistry::get_path_tracer_provider() == pt_provider.get()) {
		yutrel::ExternalIndirectProviderRegistry::set_path_tracer_provider(nullptr);
	}
}

bool LuisaCompute::dispatch_path_tracer(uint64_t p_viewport_id, RID p_curr_surface, RID p_specular_hit_distance, const yutrel::IndirectLightingInputs &p_inputs) {
	if (!ensure_device()) {
		return false;
	}
	if (!state->path_tracer) {
		state->path_tracer = std::make_unique<luisa_pt::LuisaPathTracerState>(state->rd, state->config, &state->device, &state->stream, &state->bridge);
	}
	return state->path_tracer->dispatch(p_viewport_id, p_curr_surface, p_specular_hit_distance, p_inputs);
}

void LuisaCompute::erase_path_tracer_viewport(uint64_t p_viewport_id) {
	if (state && state->path_tracer) {
		state->path_tracer->erase_viewport(p_viewport_id);
	}
}

void LuisaCompute::reset_path_tracer_viewport(uint64_t p_viewport_id) {
	if (state && state->path_tracer) {
		state->path_tracer->reset_viewport(p_viewport_id);
	}
}

bool LuisaCompute::is_runtime_available() const {
	OS *os = OS::get_singleton();
	if (!os) {
		return false;
	}
	const String dir = os->get_executable_path().get_base_dir();
#ifdef WINDOWS_ENABLED
	static constexpr const char *k_required_libs[] = {
		"luisa-core.dll",
		"luisa-runtime.dll",
		"luisa-tile.dll",
		"luisa-backend-vk.dll",
	};
#else
	static constexpr const char *k_required_libs[] = {
		"libluisa-core.so",
		"libluisa-runtime.so",
		"libluisa-tile.so",
		"libluisa-backend-vk.so",
	};
#endif
	for (const char *lib_name : k_required_libs) {
		if (!FileAccess::exists(dir.path_join(lib_name))) {
			return false;
		}
	}
	return true;
}

bool LuisaCompute::ensure_device() {
	ERR_FAIL_COND_V(!RenderingServer::get_singleton()->is_on_render_thread(), false);
	if (state) {
		return true;
	}
	if (!is_runtime_available()) {
		print_verbose("LuisaCompute: optional runtime libraries not found next to executable; LuisaCompute disabled.");
		return false;
	}

#ifdef WINDOWS_ENABLED
	// Preload delay-loaded DLLs explicitly so any load failure returns false
	// cleanly instead of raising a delay-load SEH exception on first symbol call.
	static bool runtime_loaded = false;
	if (!runtime_loaded) {
		const String dir = OS::get_singleton()->get_executable_path().get_base_dir();
		void *core_handle = nullptr;
		void *runtime_handle = nullptr;
		if (OS::get_singleton()->open_dynamic_library(dir.path_join("luisa-core.dll"), core_handle) != OK ||
				OS::get_singleton()->open_dynamic_library(dir.path_join("luisa-runtime.dll"), runtime_handle) != OK) {
			return false;
		}
		runtime_loaded = true;
	}
#endif

	RD *rd = RD::get_singleton();
	if (!rd || rd->get_device_capabilities().device_family != RDD::DEVICE_VULKAN) {
		return false;
	}
	auto *driver = static_cast<RenderingDeviceDriverVulkan *>(rd->get_device_driver());
	const auto features = driver->get_external_enabled_features();
	if (features.api_version < VK_API_VERSION_1_4 || features.device_api_version < VK_API_VERSION_1_4 ||
			!features.synchronization2 || !features.timeline_semaphore) {
		return false;
	}

	lcompute::Context context{ OS::get_singleton()->get_executable_path().utf8().get_data() };
	auto *config = new GodotVulkanConfigExt(rd);
	lcompute::DeviceConfig settings;
	settings.extension.reset(config);
	settings.headless = true;
	// Godot bounds the number of frames in flight. A backend throttle here
	// could wait on a signal that this frame has yet to submit.
	settings.inqueue_buffer_limit = false;
	auto device = context.create_device("vk", &settings, false);
	ERR_FAIL_COND_V(!device || !device.extension<lcompute::NativeResourceExt>(), false);
	state = memnew(State(rd, config, std::move(context), std::move(device)));
	return true;
}

void LuisaCompute::shutdown() {
	if (!state) {
		return;
	}
	// Main-device sync() is forbidden. This also records queued RDG callbacks
	// and submits their timeline signals before waiting for Luisa retirement.
	ERR_FAIL_COND(state->rd->flush_and_wait() != OK);
	state->stream.synchronize();
	memdelete(state);
	state = nullptr;
}

bool LuisaCompute::run_buffer_self_test(RID p_buffer_rid, int64_t p_elem_count) {
	ERR_FAIL_COND_V(!ensure_device() || p_elem_count <= 0 || p_elem_count > UINT32_MAX / sizeof(float), false);
	const uint32_t count = uint32_t(p_elem_count);
	ERR_FAIL_COND_V(state->rd->storage_buffer_get_size(p_buffer_rid) < count * sizeof(float), false);

	// Standalone submissions must follow any outstanding RD uploads and inline
	// work on the shared queue. Only the synchronous buffer probe uses this path.
	ERR_FAIL_COND_V(state->rd->flush_and_wait() != OK, false);
	using namespace luisa::compute;
	Kernel1D kernel = [](BufferFloat output) noexcept {
		auto i = dispatch_x();
		output.write(i, cast<float>(i) * 2.0f + 1.0f);
	};
	auto shader = state->device.compile(kernel);
	ERR_FAIL_COND_V(!shader, false);
	auto verify = [&](const lcompute::Buffer<float> &p_buffer) {
		luisa::vector<float> result(count);
		state->stream << shader(p_buffer).dispatch(count) << p_buffer.copy_to(result.data()) << lcompute::synchronize();
		for (uint32_t i = 0; i < count; i++) {
			if (result[i] != float(i) * 2.0f + 1.0f) {
				return false;
			}
		}
		return true;
	};
	return verify(state->device.create_buffer<float>(count)) && verify(state->bridge.wrap_buffer<float>(p_buffer_rid, count));
}

bool LuisaCompute::dispatch_inline_tlas_test(RID p_out_texture_rid, RID p_tlas_rid, int p_width, int p_height) {
	ERR_FAIL_COND_V(!ensure_device() || p_width <= 0 || p_height <= 0, false);
	RD *rd = state->rd;
	ERR_FAIL_COND_V(!rd->tlas_is_built(p_tlas_rid) || !rd->texture_is_valid(p_out_texture_rid), false);
	const RD::TextureFormat format = rd->texture_get_format(p_out_texture_rid);
	ERR_FAIL_COND_V(format.format != RD::DATA_FORMAT_R16G16B16A16_SFLOAT || format.texture_type != RD::TEXTURE_TYPE_2D ||
					format.width != uint32_t(p_width) || format.height != uint32_t(p_height) || format.samples != RD::TEXTURE_SAMPLES_1 ||
					format.array_layers != 1 || !(format.usage_bits & RD::TEXTURE_USAGE_STORAGE_BIT),
			false);
	const auto features = state->config->create_external_device().optional_features;
	ERR_FAIL_COND_V(!features.raytracing || !features.storage_image_write_without_format, false);
	if (!state->prepare_pass(p_out_texture_rid, p_tlas_rid, format)) {
		return false;
	}

	const RD::CallbackResource resources[] = {
		{ p_tlas_rid, RD::CALLBACK_RESOURCE_TYPE_ACCELERATION_STRUCTURE, RD::CALLBACK_RESOURCE_USAGE_ACCELERATION_STRUCTURE_READ },
		{ p_out_texture_rid, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE },
		{ state->ray_sky_rid, RD::CALLBACK_RESOURCE_TYPE_BUFFER, RD::CALLBACK_RESOURCE_USAGE_STORAGE_BUFFER_READ },
	};
	State::Pass *pass = state->cached;
	pass->references++;
	if (rd->driver_callback_add(State::Pass::record, pass, resources) != OK) {
		pass->unref();
		return false;
	}
	return true;
}
