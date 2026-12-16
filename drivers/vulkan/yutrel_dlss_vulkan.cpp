/**************************************************************************/
/*  yutrel_dlss_vulkan.cpp                                                */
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

#include "yutrel_dlss_vulkan.h"

#ifdef YUTREL_DLSS_ENABLED

#include "core/io/dir_access.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "drivers/vulkan/godot_vulkan.h"
#include "drivers/vulkan/rendering_device_driver_vulkan.h"
#include "servers/rendering/rendering_device.h"

#include <nvsdk_ngx_helpers_vk.h>

// The DLSSD helpers depend on the Vulkan G-buffer types and image-view macros above.
#include <nvsdk_ngx_helpers_dlssd_vk.h>

#include <cstring>
#include <string>

namespace YutrelDLSS {

namespace {

constexpr const char *YUTREL_NGX_PROJECT_ID = "b7d9a3e2-4c1f-4e8a-9b2d-7f3a1c5e8d04";
constexpr const char *YUTREL_NGX_ENGINE_VERSION = "4.0";

std::wstring to_wstring(const String &p_str) {
	const String native = p_str.replace("/", "\\");
	const Char16String u16 = native.utf16();
	return std::wstring(reinterpret_cast<const wchar_t *>(u16.get_data()), size_t(u16.length()));
}

void NVSDK_CONV ngx_log_callback(const char *p_message, NVSDK_NGX_Logging_Level p_level, NVSDK_NGX_Feature p_component) {
	if (!p_message || p_message[0] == '\0') {
		return;
	}
	const String msg = String::utf8(p_message).strip_edges();
	if (!msg.is_empty()) {
		print_verbose(vformat("Yutrel DLSS [NGX %d]: %s", int(p_component), msg));
	}
}

NVSDK_NGX_PerfQuality_Value to_ngx_quality(Quality p_quality) {
	switch (p_quality) {
		case Quality::QUALITY:
			return NVSDK_NGX_PerfQuality_Value_MaxQuality;
		case Quality::BALANCED:
			return NVSDK_NGX_PerfQuality_Value_Balanced;
		case Quality::PERFORMANCE:
			return NVSDK_NGX_PerfQuality_Value_MaxPerf;
		case Quality::NATIVE_AA:
		default:
			return NVSDK_NGX_PerfQuality_Value_DLAA;
	}
}

float fallback_render_scale(Quality p_quality) {
	switch (p_quality) {
		case Quality::QUALITY:
			return 1.0f / 1.5f;
		case Quality::BALANCED:
			return 1.0f / 1.7f;
		case Quality::PERFORMANCE:
			return 0.5f;
		case Quality::NATIVE_AA:
		default:
			return 1.0f;
	}
}

struct NgxPaths {
	std::wstring data_path;
	std::wstring exe_dir;
	const wchar_t *search_paths[1] = {};
	NVSDK_NGX_FeatureCommonInfo common_info = {};
	NVSDK_NGX_FeatureDiscoveryInfo discovery = {};
	bool ready = false;

	void ensure() {
		if (ready) {
			return;
		}
		OS *os = OS::get_singleton();
		String cache_dir = os ? os->get_cache_path() : String();
		if (cache_dir.is_empty() && os) {
			cache_dir = os->get_user_data_dir();
		}
		if (cache_dir.is_empty() && os) {
			cache_dir = os->get_executable_path().get_base_dir();
		}
		const String ngx_data = cache_dir.path_join("yutrel_ngx");
		DirAccess::make_dir_recursive_absolute(ngx_data);
		data_path = to_wstring(ngx_data);

		const String exe_base = os ? os->get_executable_path().get_base_dir() : String(".");
		exe_dir = to_wstring(exe_base);
		search_paths[0] = exe_dir.c_str();

		common_info = {};
		common_info.PathListInfo.Path = search_paths;
		common_info.PathListInfo.Length = 1;
		common_info.LoggingInfo.LoggingCallback = &ngx_log_callback;
		common_info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_ON;
		common_info.LoggingInfo.DisableOtherLoggingSinks = true;

		discovery = {};
		discovery.SDKVersion = NVSDK_NGX_Version_API;
		discovery.FeatureID = NVSDK_NGX_Feature_SuperSampling;
		discovery.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
		discovery.Identifier.v.ProjectDesc.ProjectId = YUTREL_NGX_PROJECT_ID;
		discovery.Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
		discovery.Identifier.v.ProjectDesc.EngineVersion = YUTREL_NGX_ENGINE_VERSION;
		discovery.ApplicationDataPath = data_path.c_str();
		discovery.FeatureInfo = &common_info;
		ready = true;
	}
};

struct DlssState {
	Mutex mutex;
	NgxPaths paths;
	VkDevice vk_device = VK_NULL_HANDLE;
	NVSDK_NGX_Parameter *capability_params = nullptr;
	bool init_attempted = false;
	bool initialized = false;
	bool available = false;
	bool rr_available = false;
	LocalVector<Context *> active_contexts;
	LocalVector<Context *> deferred_destroys;
};

DlssState &get_state() {
	static DlssState state;
	return state;
}

} // namespace

struct Context {
	NVSDK_NGX_Handle *handle = nullptr;
	NVSDK_NGX_Parameter *params = nullptr;
	Size2i render_size;
	Size2i display_size;
	Quality quality = Quality::NATIVE_AA;
	bool ray_reconstruction = false;
	bool orphaned = false;
	uint64_t retire_frame = 0;
};

namespace {

void free_context_immediate(Context *p_ctx) {
	if (!p_ctx) {
		return;
	}
	if (p_ctx->handle) {
		NVSDK_NGX_VULKAN_ReleaseFeature(p_ctx->handle);
		p_ctx->handle = nullptr;
	}
	if (p_ctx->params) {
		NVSDK_NGX_VULKAN_DestroyParameters(p_ctx->params);
		p_ctx->params = nullptr;
	}
	memdelete(p_ctx);
}

void reclaim_deferred_locked(DlssState &r_state, uint64_t p_frame) {
	uint32_t write = 0;
	for (uint32_t i = 0; i < r_state.deferred_destroys.size(); ++i) {
		Context *ctx = r_state.deferred_destroys[i];
		if (p_frame < ctx->retire_frame) {
			r_state.deferred_destroys[write++] = ctx;
		} else {
			free_context_immediate(ctx);
		}
	}
	r_state.deferred_destroys.resize(write);
}

bool ensure_initialized_locked(DlssState &r_state) {
	if (r_state.init_attempted) {
		return r_state.available;
	}
	r_state.init_attempted = true;

	RD *rd = RD::get_singleton();
	if (!rd || rd->get_device_api_name() != "Vulkan") {
		return false;
	}

	const VkInstance vk_instance = reinterpret_cast<VkInstance>(rd->get_driver_resource(RD::DRIVER_RESOURCE_TOPMOST_OBJECT));
	const VkPhysicalDevice vk_pd = reinterpret_cast<VkPhysicalDevice>(rd->get_driver_resource(RD::DRIVER_RESOURCE_PHYSICAL_DEVICE));
	const VkDevice vk_device = reinterpret_cast<VkDevice>(rd->get_driver_resource(RD::DRIVER_RESOURCE_LOGICAL_DEVICE));
	if (vk_instance == VK_NULL_HANDLE || vk_pd == VK_NULL_HANDLE || vk_device == VK_NULL_HANDLE) {
		return false;
	}

	r_state.paths.ensure();

	NVSDK_NGX_FeatureRequirement req = {};
	const NVSDK_NGX_Result req_res = NVSDK_NGX_VULKAN_GetFeatureRequirements(vk_instance, vk_pd, &r_state.paths.discovery, &req);
	print_verbose(vformat("Yutrel DLSS: GetFeatureRequirements res=0x%08X support=0x%X (exe=%s, data=%s).",
			uint32_t(req_res), uint32_t(req.FeatureSupported),
			String::utf16(reinterpret_cast<const char16_t *>(r_state.paths.exe_dir.c_str())),
			String::utf16(reinterpret_cast<const char16_t *>(r_state.paths.data_path.c_str()))));
	if (NVSDK_NGX_SUCCEED(req_res) && req.FeatureSupported != NVSDK_NGX_FeatureSupportResult_Supported) {
		print_verbose(vformat("Yutrel DLSS: Not supported on this Vulkan adapter (support=0x%X).", uint32_t(req.FeatureSupported)));
		return false;
	}
	if (NVSDK_NGX_FAILED(req_res) && req_res != NVSDK_NGX_Result_FAIL_NotImplemented) {
		print_verbose(vformat("Yutrel DLSS: GetFeatureRequirements failed (res=0x%08X).", uint32_t(req_res)));
		return false;
	}

	const PFN_vkGetInstanceProcAddr gipa = vkGetInstanceProcAddr;
	const PFN_vkGetDeviceProcAddr gdpa = gipa ? reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(vk_instance, "vkGetDeviceProcAddr")) : nullptr;
	const NVSDK_NGX_Result init_res = NVSDK_NGX_VULKAN_Init_with_ProjectID(
			YUTREL_NGX_PROJECT_ID,
			NVSDK_NGX_ENGINE_TYPE_CUSTOM,
			YUTREL_NGX_ENGINE_VERSION,
			r_state.paths.data_path.c_str(),
			vk_instance,
			vk_pd,
			vk_device,
			gipa,
			gdpa,
			&r_state.paths.common_info,
			NVSDK_NGX_Version_API);
	if (NVSDK_NGX_FAILED(init_res)) {
		print_verbose(vformat("Yutrel DLSS: NVSDK_NGX_VULKAN_Init_with_ProjectID failed (0x%08X).", uint32_t(init_res)));
		return false;
	}

	r_state.vk_device = vk_device;
	r_state.initialized = true;

	const NVSDK_NGX_Result cap_res = NVSDK_NGX_VULKAN_GetCapabilityParameters(&r_state.capability_params);
	if (NVSDK_NGX_FAILED(cap_res) || !r_state.capability_params) {
		print_verbose(vformat("Yutrel DLSS: NVSDK_NGX_VULKAN_GetCapabilityParameters failed (0x%08X).", uint32_t(cap_res)));
		return false;
	}

	int needs_updated_driver = 0;
	if (NVSDK_NGX_SUCCEED(NVSDK_NGX_Parameter_GetI(r_state.capability_params, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needs_updated_driver)) && needs_updated_driver) {
		unsigned int min_major = 0, min_minor = 0;
		NVSDK_NGX_Parameter_GetUI(r_state.capability_params, NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &min_major);
		NVSDK_NGX_Parameter_GetUI(r_state.capability_params, NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &min_minor);
		WARN_PRINT_ONCE(vformat("Yutrel DLSS requires NVIDIA driver >= %d.%d.", int(min_major), int(min_minor)));
		return false;
	}

	int dlss_available = 0;
	const NVSDK_NGX_Result avail_res = NVSDK_NGX_Parameter_GetI(r_state.capability_params, NVSDK_NGX_Parameter_SuperSampling_Available, &dlss_available);
	if (NVSDK_NGX_FAILED(avail_res) || !dlss_available) {
		int feat_init = 0;
		NVSDK_NGX_Parameter_GetI(r_state.capability_params, NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &feat_init);
		print_verbose(vformat("Yutrel DLSS: SuperSampling unavailable (avail_res=0x%08X, init_res=0x%08X).", uint32_t(avail_res), uint32_t(feat_init)));
		return false;
	}

	r_state.available = true;
	print_verbose("Yutrel DLSS: NVIDIA DLSS Super Resolution initialized.");

	int rr_needs_driver = 0;
	int rr_avail = 0;
	if (NVSDK_NGX_SUCCEED(NVSDK_NGX_Parameter_GetI(r_state.capability_params, NVSDK_NGX_Parameter_SuperSamplingDenoising_Available, &rr_avail)) && rr_avail) {
		if (!NVSDK_NGX_SUCCEED(NVSDK_NGX_Parameter_GetI(r_state.capability_params, NVSDK_NGX_Parameter_SuperSamplingDenoising_NeedsUpdatedDriver, &rr_needs_driver)) || !rr_needs_driver) {
			r_state.rr_available = true;
			print_verbose("Yutrel DLSS: NVIDIA DLSS Ray Reconstruction available.");
		}
	} else {
		int rr_init_res = 0;
		NVSDK_NGX_Parameter_GetI(r_state.capability_params, NVSDK_NGX_Parameter_SuperSamplingDenoising_FeatureInitResult, &rr_init_res);
		print_verbose(vformat("Yutrel DLSS: Ray Reconstruction unavailable (init_res=0x%08X).", uint32_t(rr_init_res)));
	}
	return true;
}

NVSDK_NGX_Resource_VK make_image_resource(RD *p_rd, RID p_rid, bool p_is_depth, bool p_read_write) {
	const RD::TextureFormat fmt = p_rd->texture_get_format(p_rid);
	const VkImage vk_image = reinterpret_cast<VkImage>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_rid));
	const VkImageView vk_view = reinterpret_cast<VkImageView>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_VIEW, p_rid));
	const VkFormat vk_format = static_cast<VkFormat>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_DATA_FORMAT, p_rid));
	VkImageSubresourceRange range = {};
	range.aspectMask = p_is_depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
	range.baseMipLevel = 0;
	range.levelCount = 1;
	range.baseArrayLayer = 0;
	range.layerCount = 1;
	return NVSDK_NGX_Create_ImageView_Resource_VK(vk_view, vk_image, range, vk_format, fmt.width, fmt.height, p_read_write);
}

struct EvalJob {
	Context *context = nullptr;
	NVSDK_NGX_Resource_VK color = {};
	NVSDK_NGX_Resource_VK depth = {};
	NVSDK_NGX_Resource_VK velocity = {};
	NVSDK_NGX_Resource_VK bias_mask = {};
	NVSDK_NGX_Resource_VK diffuse_albedo = {};
	NVSDK_NGX_Resource_VK specular_albedo = {};
	NVSDK_NGX_Resource_VK normals_roughness = {};
	NVSDK_NGX_Resource_VK specular_hit_distance = {};
	NVSDK_NGX_Resource_VK sss_guide = {};
	NVSDK_NGX_Resource_VK output = {};
	NVSDK_NGX_Coordinates render_origin = {};
	bool has_bias_mask = false;
	bool has_specular_hit_distance = false;
	bool has_sss_guide = false;
	bool use_ray_reconstruction = false;
	bool has_matrices = false;
	float world_to_view[16] = {};
	float view_to_clip[16] = {};
	Size2i render_size;
	Size2i display_size;
	Quality quality = Quality::NATIVE_AA;
	Vector2 jitter_px;
	float pre_exposure = 1.0f;
	float delta_time_ms = 16.6667f;
	bool reset = false;
};

void dlss_eval_callback(RDD *p_driver, RDD::CommandBufferID p_command_buffer, void *p_userdata) {
	EvalJob *job = static_cast<EvalJob *>(p_userdata);
	if (!job) {
		return;
	}
	auto cleanup = [&]() {
		memdelete(job);
	};

	DlssState &state = get_state();
	MutexLock lock(state.mutex);
	Context *ctx = job->context;
	if (!state.initialized || !state.available || (job->use_ray_reconstruction && !state.rr_available) || !ctx || ctx->orphaned) {
		cleanup();
		return;
	}

	const VkCommandBuffer vk_cmd = static_cast<RenderingDeviceDriverVulkan *>(p_driver)->get_vk_command_buffer(p_command_buffer);
	if (vk_cmd == VK_NULL_HANDLE) {
		cleanup();
		return;
	}

	bool created_this_frame = false;
	if (!ctx->handle) {
		if (!ctx->params) {
			const NVSDK_NGX_Result alloc_res = NVSDK_NGX_VULKAN_AllocateParameters(&ctx->params);
			if (NVSDK_NGX_FAILED(alloc_res) || !ctx->params) {
				ERR_PRINT_ONCE(vformat("Yutrel DLSS: NVSDK_NGX_VULKAN_AllocateParameters failed (0x%08X).", uint32_t(alloc_res)));
				cleanup();
				return;
			}
		}

		const int base_create_flags =
				NVSDK_NGX_DLSS_Feature_Flags_IsHDR |
				NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
				NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;

		if (job->use_ray_reconstruction) {
			// Use SDK default Ray Reconstruction transformer render presets.
			NVSDK_NGX_Parameter_SetUI(ctx->params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_DLAA, NVSDK_NGX_RayReconstruction_Hint_Render_Preset_Default);
			NVSDK_NGX_Parameter_SetUI(ctx->params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Quality, NVSDK_NGX_RayReconstruction_Hint_Render_Preset_Default);
			NVSDK_NGX_Parameter_SetUI(ctx->params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Balanced, NVSDK_NGX_RayReconstruction_Hint_Render_Preset_Default);
			NVSDK_NGX_Parameter_SetUI(ctx->params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Performance, NVSDK_NGX_RayReconstruction_Hint_Render_Preset_Default);
			NVSDK_NGX_Parameter_SetUI(ctx->params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_UltraPerformance, NVSDK_NGX_RayReconstruction_Hint_Render_Preset_Default);

			NVSDK_NGX_DLSSD_Create_Params create_params = {};
			create_params.InDenoiseMode = NVSDK_NGX_DLSS_Denoise_Mode_DLUnified;
			create_params.InRoughnessMode = NVSDK_NGX_DLSS_Roughness_Mode_Packed;
			create_params.InUseHWDepth = NVSDK_NGX_DLSS_Depth_Type_HW;
			create_params.InWidth = uint32_t(job->render_size.x);
			create_params.InHeight = uint32_t(job->render_size.y);
			create_params.InTargetWidth = uint32_t(job->display_size.x);
			create_params.InTargetHeight = uint32_t(job->display_size.y);
			create_params.InPerfQualityValue = to_ngx_quality(job->quality);
			// Auto-Exposure is not supported by DLSS Ray Reconstruction (Guide 3.7).
			create_params.InFeatureCreateFlags = base_create_flags;
			create_params.InEnableOutputSubrects = false;

			const NVSDK_NGX_Result create_res = NGX_VULKAN_CREATE_DLSSD_EXT1(state.vk_device, vk_cmd, 1, 1, &ctx->handle, ctx->params, &create_params);
			if (NVSDK_NGX_FAILED(create_res) || !ctx->handle) {
				ERR_PRINT_ONCE(vformat("Yutrel DLSS: NGX_VULKAN_CREATE_DLSSD_EXT1 failed (0x%08X) for %dx%d -> %dx%d.",
						uint32_t(create_res), job->render_size.x, job->render_size.y, job->display_size.x, job->display_size.y));
				cleanup();
				return;
			}
		} else {
			// Use SDK default render presets (Transformer Preset K for DLAA/Quality/Balanced, Preset M for Performance).
			NVSDK_NGX_Parameter_SetUI(ctx->params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_DLSS_Hint_Render_Preset_Default);
			NVSDK_NGX_Parameter_SetUI(ctx->params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, NVSDK_NGX_DLSS_Hint_Render_Preset_Default);
			NVSDK_NGX_Parameter_SetUI(ctx->params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, NVSDK_NGX_DLSS_Hint_Render_Preset_Default);
			NVSDK_NGX_Parameter_SetUI(ctx->params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance, NVSDK_NGX_DLSS_Hint_Render_Preset_Default);
			NVSDK_NGX_Parameter_SetUI(ctx->params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, NVSDK_NGX_DLSS_Hint_Render_Preset_Default);

			NVSDK_NGX_DLSS_Create_Params create_params = {};
			create_params.Feature.InWidth = uint32_t(job->render_size.x);
			create_params.Feature.InHeight = uint32_t(job->render_size.y);
			create_params.Feature.InTargetWidth = uint32_t(job->display_size.x);
			create_params.Feature.InTargetHeight = uint32_t(job->display_size.y);
			create_params.Feature.InPerfQualityValue = to_ngx_quality(job->quality);
			create_params.InFeatureCreateFlags = base_create_flags | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
			create_params.InEnableOutputSubrects = false;

			const NVSDK_NGX_Result create_res = NGX_VULKAN_CREATE_DLSS_EXT1(state.vk_device, vk_cmd, 1, 1, &ctx->handle, ctx->params, &create_params);
			if (NVSDK_NGX_FAILED(create_res) || !ctx->handle) {
				ERR_PRINT_ONCE(vformat("Yutrel DLSS: NGX_VULKAN_CREATE_DLSS_EXT1 failed (0x%08X) for %dx%d -> %dx%d.",
						uint32_t(create_res), job->render_size.x, job->render_size.y, job->display_size.x, job->display_size.y));
				cleanup();
				return;
			}
		}
		created_this_frame = true;
	}

	if (job->use_ray_reconstruction) {
		NVSDK_NGX_VK_DLSSD_Eval_Params eval = {};
		eval.pInDiffuseAlbedo = &job->diffuse_albedo;
		eval.pInSpecularAlbedo = &job->specular_albedo;
		eval.pInNormals = &job->normals_roughness;
		eval.pInRoughness = nullptr; // Packed in pInNormals.w (NVSDK_NGX_DLSS_Roughness_Mode_Packed).
		eval.pInColor = &job->color;
		eval.pInOutput = &job->output;
		eval.pInDepth = &job->depth;
		eval.pInMotionVectors = &job->velocity;
		eval.pInBiasCurrentColorMask = job->has_bias_mask ? &job->bias_mask : nullptr;
		eval.pInSpecularHitDistance = job->has_specular_hit_distance ? &job->specular_hit_distance : nullptr;
		// Burley writes directly in scene coordinates. The packed RR guides start at (0, 0).
		eval.InColorSubrectBase = job->render_origin;
		eval.InDepthSubrectBase = job->render_origin;
		eval.InMVSubrectBase = job->render_origin;
		eval.InBiasCurrentColorSubrectBase = job->render_origin;
		if (job->has_sss_guide) {
			eval.pInScreenSpaceSubsurfaceScatteringGuide = &job->sss_guide;
			eval.InScreenSpaceSubsurfaceScatteringGuideSubrectBase = job->render_origin;
		}
		eval.pInWorldToViewMatrix = job->has_matrices ? job->world_to_view : nullptr;
		eval.pInViewToClipMatrix = job->has_matrices ? job->view_to_clip : nullptr;
		eval.InJitterOffsetX = job->jitter_px.x;
		eval.InJitterOffsetY = job->jitter_px.y;
		eval.InRenderSubrectDimensions.Width = uint32_t(job->render_size.x);
		eval.InRenderSubrectDimensions.Height = uint32_t(job->render_size.y);
		eval.InReset = (job->reset || created_this_frame) ? 1 : 0;
		eval.InMVScaleX = float(job->render_size.x);
		eval.InMVScaleY = float(job->render_size.y);
		eval.InPreExposure = job->pre_exposure > 0.0f ? job->pre_exposure : 1.0f;
		eval.InExposureScale = 1.0f;
		eval.InFrameTimeDeltaInMsec = job->delta_time_ms;

		const NVSDK_NGX_Result eval_res = NGX_VULKAN_EVALUATE_DLSSD_EXT(vk_cmd, ctx->handle, ctx->params, &eval);
		if (NVSDK_NGX_FAILED(eval_res)) {
			ERR_PRINT_ONCE(vformat("Yutrel DLSS: NGX_VULKAN_EVALUATE_DLSSD_EXT failed (0x%08X).", uint32_t(eval_res)));
		}
	} else {
		NVSDK_NGX_VK_DLSS_Eval_Params eval = {};
		eval.Feature.pInColor = &job->color;
		eval.Feature.pInOutput = &job->output;
		eval.pInDepth = &job->depth;
		eval.pInMotionVectors = &job->velocity;
		eval.pInBiasCurrentColorMask = job->has_bias_mask ? &job->bias_mask : nullptr;
		// Yutrel applies (+2 * jitter_px / render_size) in Vulkan clip space (+Y down), matching both FSR 2 and DLSS.
		eval.InJitterOffsetX = job->jitter_px.x;
		eval.InJitterOffsetY = job->jitter_px.y;
		eval.InRenderSubrectDimensions.Width = uint32_t(job->render_size.x);
		eval.InRenderSubrectDimensions.Height = uint32_t(job->render_size.y);
		eval.InReset = (job->reset || created_this_frame) ? 1 : 0;
		eval.InMVScaleX = float(job->render_size.x);
		eval.InMVScaleY = float(job->render_size.y);
		eval.InPreExposure = job->pre_exposure > 0.0f ? job->pre_exposure : 1.0f;
		eval.InExposureScale = 1.0f;
		eval.InFrameTimeDeltaInMsec = job->delta_time_ms;

		const NVSDK_NGX_Result eval_res = NGX_VULKAN_EVALUATE_DLSS_EXT(vk_cmd, ctx->handle, ctx->params, &eval);
		if (NVSDK_NGX_FAILED(eval_res)) {
			ERR_PRINT_ONCE(vformat("Yutrel DLSS: NGX_VULKAN_EVALUATE_DLSS_EXT failed (0x%08X).", uint32_t(eval_res)));
		}
	}

	cleanup();
}

void push_unique_extension(LocalVector<CharString> &r_extensions, const char *p_name) {
	if (!p_name || p_name[0] == '\0') {
		return;
	}
	const CharString ext(p_name);
	for (const CharString &existing : r_extensions) {
		if (existing == ext) {
			return;
		}
	}
	r_extensions.push_back(ext);
}

} // namespace

void get_required_instance_extensions(LocalVector<CharString> &r_extensions) {
	DlssState &state = get_state();
	MutexLock lock(state.mutex);
	state.paths.ensure();

	bool any_succeeded = false;
	const NVSDK_NGX_Feature features[] = { NVSDK_NGX_Feature_SuperSampling, NVSDK_NGX_Feature_RayReconstruction };
	for (NVSDK_NGX_Feature feature : features) {
		NVSDK_NGX_FeatureDiscoveryInfo disc = state.paths.discovery;
		disc.FeatureID = feature;
		uint32_t count = 0;
		VkExtensionProperties *props = nullptr;
		const NVSDK_NGX_Result res = NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&disc, &count, &props);
		print_verbose(vformat("Yutrel DLSS: GetFeatureInstanceExtensionRequirements(feat=%d) res=0x%08X count=%d.", int(feature), uint32_t(res), int(count)));
		if (NVSDK_NGX_SUCCEED(res) && props) {
			any_succeeded = true;
			for (uint32_t i = 0; i < count; ++i) {
				print_verbose(vformat("Yutrel DLSS: Required instance extension: %s", props[i].extensionName));
				push_unique_extension(r_extensions, props[i].extensionName);
			}
		}
	}
	if (any_succeeded) {
		return;
	}
	unsigned int legacy_inst_count = 0;
	const char **legacy_inst_exts = nullptr;
	unsigned int legacy_dev_count = 0;
	const char **legacy_dev_exts = nullptr;
	const NVSDK_NGX_Result legacy_res = NVSDK_NGX_VULKAN_RequiredExtensions(&legacy_inst_count, &legacy_inst_exts, &legacy_dev_count, &legacy_dev_exts);
	print_verbose(vformat("Yutrel DLSS: Fallback RequiredExtensions(inst) res=0x%08X count=%d.", uint32_t(legacy_res), int(legacy_inst_count)));
	if (NVSDK_NGX_SUCCEED(legacy_res) && legacy_inst_exts) {
		for (unsigned int i = 0; i < legacy_inst_count; ++i) {
			if (legacy_inst_exts[i]) {
				print_verbose(vformat("Yutrel DLSS: Required instance extension (legacy): %s", legacy_inst_exts[i]));
				push_unique_extension(r_extensions, legacy_inst_exts[i]);
			}
		}
	}
}

void get_required_device_extensions(void *p_vk_instance, void *p_vk_physical_device, LocalVector<CharString> &r_extensions) {
	if (!p_vk_instance || !p_vk_physical_device) {
		return;
	}
	DlssState &state = get_state();
	MutexLock lock(state.mutex);
	state.paths.ensure();

	bool any_succeeded = false;
	const NVSDK_NGX_Feature features[] = { NVSDK_NGX_Feature_SuperSampling, NVSDK_NGX_Feature_RayReconstruction };
	for (NVSDK_NGX_Feature feature : features) {
		NVSDK_NGX_FeatureDiscoveryInfo disc = state.paths.discovery;
		disc.FeatureID = feature;
		uint32_t count = 0;
		VkExtensionProperties *props = nullptr;
		const NVSDK_NGX_Result res = NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(
				reinterpret_cast<VkInstance>(p_vk_instance),
				reinterpret_cast<VkPhysicalDevice>(p_vk_physical_device),
				&disc,
				&count,
				&props);
		print_verbose(vformat("Yutrel DLSS: GetFeatureDeviceExtensionRequirements(feat=%d) res=0x%08X count=%d.", int(feature), uint32_t(res), int(count)));
		if (NVSDK_NGX_SUCCEED(res) && props) {
			any_succeeded = true;
			for (uint32_t i = 0; i < count; ++i) {
				print_verbose(vformat("Yutrel DLSS: Required device extension: %s", props[i].extensionName));
				push_unique_extension(r_extensions, props[i].extensionName);
			}
		}
	}
	if (any_succeeded) {
		return;
	}
	unsigned int legacy_inst_count = 0;
	const char **legacy_inst_exts = nullptr;
	unsigned int legacy_dev_count = 0;
	const char **legacy_dev_exts = nullptr;
	const NVSDK_NGX_Result legacy_res = NVSDK_NGX_VULKAN_RequiredExtensions(&legacy_inst_count, &legacy_inst_exts, &legacy_dev_count, &legacy_dev_exts);
	print_verbose(vformat("Yutrel DLSS: Fallback RequiredExtensions(dev) res=0x%08X count=%d.", uint32_t(legacy_res), int(legacy_dev_count)));
	if (NVSDK_NGX_SUCCEED(legacy_res) && legacy_dev_exts) {
		for (unsigned int i = 0; i < legacy_dev_count; ++i) {
			if (legacy_dev_exts[i]) {
				print_verbose(vformat("Yutrel DLSS: Required device extension (legacy): %s", legacy_dev_exts[i]));
				push_unique_extension(r_extensions, legacy_dev_exts[i]);
			}
		}
	}
}

void notify_device_destroying(void *p_vk_device) {
	DlssState &state = get_state();
	MutexLock lock(state.mutex);
	if (!state.initialized || state.vk_device != reinterpret_cast<VkDevice>(p_vk_device)) {
		return;
	}
	if (state.vk_device != VK_NULL_HANDLE) {
		vkDeviceWaitIdle(state.vk_device);
	}
	for (Context *ctx : state.active_contexts) {
		if (ctx) {
			ctx->orphaned = true;
			if (ctx->handle) {
				NVSDK_NGX_VULKAN_ReleaseFeature(ctx->handle);
				ctx->handle = nullptr;
			}
			if (ctx->params) {
				NVSDK_NGX_VULKAN_DestroyParameters(ctx->params);
				ctx->params = nullptr;
			}
		}
	}
	reclaim_deferred_locked(state, UINT64_MAX);
	if (state.capability_params) {
		NVSDK_NGX_VULKAN_DestroyParameters(state.capability_params);
		state.capability_params = nullptr;
	}
	NVSDK_NGX_VULKAN_Shutdown1(state.vk_device);
	state.vk_device = VK_NULL_HANDLE;
	state.initialized = false;
	state.available = false;
	state.rr_available = false;
	state.init_attempted = false;
}

bool is_available() {
	DlssState &state = get_state();
	MutexLock lock(state.mutex);
	return ensure_initialized_locked(state);
}

bool is_ray_reconstruction_available() {
	DlssState &state = get_state();
	MutexLock lock(state.mutex);
	return ensure_initialized_locked(state) && state.rr_available;
}

Size2i get_optimal_render_size(Size2i p_display_size, Quality p_quality, bool p_ray_reconstruction) {
	const float scale = fallback_render_scale(p_quality);
	Size2i fallback(MAX(1, int(Math::round(p_display_size.x * scale))), MAX(1, int(Math::round(p_display_size.y * scale))));
	if (p_quality == Quality::NATIVE_AA || p_display_size.x <= 0 || p_display_size.y <= 0) {
		return p_display_size;
	}

	DlssState &state = get_state();
	MutexLock lock(state.mutex);
	if (!ensure_initialized_locked(state) || !state.capability_params) {
		return fallback;
	}

	void *callback = nullptr;
	if (p_ray_reconstruction && state.rr_available) {
		NVSDK_NGX_Parameter_GetVoidPointer(state.capability_params, NVSDK_NGX_Parameter_DLSSDOptimalSettingsCallback, &callback);
	}
	if (!callback) {
		NVSDK_NGX_Parameter_GetVoidPointer(state.capability_params, NVSDK_NGX_Parameter_DLSSOptimalSettingsCallback, &callback);
	}
	if (!callback) {
		return fallback;
	}

	NVSDK_NGX_Parameter_SetUI(state.capability_params, NVSDK_NGX_Parameter_Width, uint32_t(p_display_size.x));
	NVSDK_NGX_Parameter_SetUI(state.capability_params, NVSDK_NGX_Parameter_Height, uint32_t(p_display_size.y));
	NVSDK_NGX_Parameter_SetI(state.capability_params, NVSDK_NGX_Parameter_PerfQualityValue, to_ngx_quality(p_quality));
	NVSDK_NGX_Parameter_SetI(state.capability_params, NVSDK_NGX_Parameter_RTXValue, 0);

	const auto pfn = reinterpret_cast<PFN_NVSDK_NGX_DLSS_GetOptimalSettingsCallback>(callback);
	if (NVSDK_NGX_FAILED(pfn(state.capability_params))) {
		return fallback;
	}

	unsigned int opt_w = 0, opt_h = 0;
	NVSDK_NGX_Parameter_GetUI(state.capability_params, NVSDK_NGX_Parameter_OutWidth, &opt_w);
	NVSDK_NGX_Parameter_GetUI(state.capability_params, NVSDK_NGX_Parameter_OutHeight, &opt_h);
	if (opt_w == 0 || opt_h == 0) {
		return fallback;
	}
	return Size2i(MIN(int(opt_w), p_display_size.x), MIN(int(opt_h), p_display_size.y));
}

void destroy_context(Context *&r_context) {
	if (!r_context) {
		return;
	}
	DlssState &state = get_state();
	MutexLock lock(state.mutex);
	Context *ctx = r_context;
	r_context = nullptr;

	for (uint32_t i = 0; i < state.active_contexts.size(); ++i) {
		if (state.active_contexts[i] == ctx) {
			state.active_contexts.remove_at_unordered(i);
			break;
		}
	}

	if (!state.initialized) {
		memdelete(ctx);
		return;
	}
	state.deferred_destroys.push_back(ctx);
}

bool evaluate(Context *&r_context, const EvalParams &p_params) {
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL_V(rd, false);
	ERR_FAIL_COND_V(p_params.color.is_null() || p_params.depth.is_null() || p_params.velocity.is_null() || p_params.output.is_null(), false);
	if (p_params.render_size.x < 32 || p_params.render_size.y < 32 || p_params.display_size.x < 32 || p_params.display_size.y < 32) {
		return false;
	}

	DlssState &state = get_state();
	Context *ctx = nullptr;
	bool force_reset = p_params.reset;
	bool use_rr = p_params.use_ray_reconstruction &&
			p_params.diffuse_albedo.is_valid() &&
			p_params.specular_albedo.is_valid() &&
			p_params.normals_roughness.is_valid();
	{
		MutexLock lock(state.mutex);
		if (!ensure_initialized_locked(state)) {
			return false;
		}
		if (use_rr && !state.rr_available) {
			use_rr = false;
		}
		const uint64_t frame = rd->get_frames_drawn();
		reclaim_deferred_locked(state, frame);

		const bool recreate = !r_context || r_context->orphaned ||
				r_context->render_size != p_params.render_size ||
				r_context->display_size != p_params.display_size ||
				r_context->quality != p_params.quality ||
				r_context->ray_reconstruction != use_rr;
		if (recreate) {
			if (r_context) {
				Context *old_ctx = r_context;
				r_context = nullptr;
				for (uint32_t i = 0; i < state.active_contexts.size(); ++i) {
					if (state.active_contexts[i] == old_ctx) {
						state.active_contexts.remove_at_unordered(i);
						break;
					}
				}
				state.deferred_destroys.push_back(old_ctx);
			}
			r_context = memnew(Context);
			r_context->render_size = p_params.render_size;
			r_context->display_size = p_params.display_size;
			r_context->quality = p_params.quality;
			r_context->ray_reconstruction = use_rr;
			state.active_contexts.push_back(r_context);
			force_reset = true;
		}
		ctx = r_context;
		// Several viewports can enqueue evaluations before RD records any of them.
		// Keep this context usable until RD has waited for this frame's fence.
		ctx->retire_frame = frame + rd->get_frame_delay();
	}

	EvalJob *job = memnew(EvalJob);
	job->context = ctx;
	job->use_ray_reconstruction = use_rr;
	job->color = make_image_resource(rd, p_params.color, false, false);
	job->depth = make_image_resource(rd, p_params.depth, true, false);
	job->velocity = make_image_resource(rd, p_params.velocity, false, false);
	job->output = make_image_resource(rd, p_params.output, false, true);
	job->has_bias_mask = p_params.bias_current_color_mask.is_valid();
	if (job->has_bias_mask) {
		job->bias_mask = make_image_resource(rd, p_params.bias_current_color_mask, false, false);
	}
	if (use_rr) {
		job->diffuse_albedo = make_image_resource(rd, p_params.diffuse_albedo, false, false);
		job->specular_albedo = make_image_resource(rd, p_params.specular_albedo, false, false);
		job->normals_roughness = make_image_resource(rd, p_params.normals_roughness, false, false);
		job->has_specular_hit_distance = p_params.specular_hit_distance.is_valid();
		if (job->has_specular_hit_distance) {
			job->specular_hit_distance = make_image_resource(rd, p_params.specular_hit_distance, false, false);
		}
		job->has_sss_guide = p_params.sss_guide.is_valid();
		if (job->has_sss_guide) {
			job->sss_guide = make_image_resource(rd, p_params.sss_guide, false, false);
		}
		job->render_origin = { uint32_t(p_params.render_origin.x), uint32_t(p_params.render_origin.y) };
		job->has_matrices = p_params.has_matrices;
		if (job->has_matrices) {
			memcpy(job->world_to_view, p_params.world_to_view, sizeof(job->world_to_view));
			memcpy(job->view_to_clip, p_params.view_to_clip, sizeof(job->view_to_clip));
		}
	}
	job->render_size = p_params.render_size;
	job->display_size = p_params.display_size;
	job->quality = p_params.quality;
	job->jitter_px = p_params.jitter_px;
	job->pre_exposure = p_params.pre_exposure;
	job->delta_time_ms = p_params.delta_time_ms;
	job->reset = force_reset;

	RD::CallbackResource resources[10];
	uint32_t res_count = 0;
	resources[res_count++] = { p_params.color, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE };
	resources[res_count++] = { p_params.depth, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE };
	resources[res_count++] = { p_params.velocity, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE };
	if (job->has_bias_mask) {
		resources[res_count++] = { p_params.bias_current_color_mask, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE };
	}
	if (use_rr) {
		resources[res_count++] = { p_params.diffuse_albedo, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE };
		resources[res_count++] = { p_params.specular_albedo, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE };
		resources[res_count++] = { p_params.normals_roughness, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE };
		if (job->has_specular_hit_distance) {
			resources[res_count++] = { p_params.specular_hit_distance, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE };
		}
		if (job->has_sss_guide) {
			resources[res_count++] = { p_params.sss_guide, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE };
		}
	}
	resources[res_count++] = { p_params.output, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_GENERAL };

	const Error err = rd->driver_callback_add(&dlss_eval_callback, job, VectorView<RD::CallbackResource>(resources, res_count));
	if (err != OK) {
		memdelete(job);
		return false;
	}
	return true;
}

} // namespace YutrelDLSS

#else

namespace YutrelDLSS {

void get_required_instance_extensions(LocalVector<CharString> &r_extensions) {}
void get_required_device_extensions(void *p_vk_instance, void *p_vk_physical_device, LocalVector<CharString> &r_extensions) {}
void notify_device_destroying(void *p_vk_device) {}
bool is_available() {
	return false;
}
bool is_ray_reconstruction_available() {
	return false;
}

Size2i get_optimal_render_size(Size2i p_display_size, Quality p_quality, bool p_ray_reconstruction) {
	float scale = 1.0f;
	switch (p_quality) {
		case Quality::QUALITY:
			scale = 1.0f / 1.5f;
			break;
		case Quality::BALANCED:
			scale = 1.0f / 1.7f;
			break;
		case Quality::PERFORMANCE:
			scale = 0.5f;
			break;
		default:
			break;
	}
	return Size2i(MAX(1, int(Math::round(p_display_size.x * scale))), MAX(1, int(Math::round(p_display_size.y * scale))));
}

void destroy_context(Context *&r_context) {
	r_context = nullptr;
}

bool evaluate(Context *&r_context, const EvalParams &p_params) {
	return false;
}

} // namespace YutrelDLSS

#endif
