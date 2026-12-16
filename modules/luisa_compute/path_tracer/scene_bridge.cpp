/**************************************************************************/
/*  scene_bridge.cpp                                                      */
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

#include "scene_bridge.h"

#include "core/math/math_defs.h"
#include "core/templates/hash_set.h"
#include "core/templates/hashfuncs.h"
#include "drivers/vulkan/godot_vulkan.h"

namespace lcompute = luisa::compute;

namespace luisa_pt {

VkFormat LuisaSceneBridge::rd_data_format_to_vk_format(RD::DataFormat p_format) {
	switch (p_format) {
		case RD::DATA_FORMAT_R4G4_UNORM_PACK8:
			return VK_FORMAT_R4G4_UNORM_PACK8;
		case RD::DATA_FORMAT_R4G4B4A4_UNORM_PACK16:
			return VK_FORMAT_R4G4B4A4_UNORM_PACK16;
		case RD::DATA_FORMAT_B4G4R4A4_UNORM_PACK16:
			return VK_FORMAT_B4G4R4A4_UNORM_PACK16;
		case RD::DATA_FORMAT_R5G6B5_UNORM_PACK16:
			return VK_FORMAT_R5G6B5_UNORM_PACK16;
		case RD::DATA_FORMAT_B5G6R5_UNORM_PACK16:
			return VK_FORMAT_B5G6R5_UNORM_PACK16;
		case RD::DATA_FORMAT_R5G5B5A1_UNORM_PACK16:
			return VK_FORMAT_R5G5B5A1_UNORM_PACK16;
		case RD::DATA_FORMAT_B5G5R5A1_UNORM_PACK16:
			return VK_FORMAT_B5G5R5A1_UNORM_PACK16;
		case RD::DATA_FORMAT_A1R5G5B5_UNORM_PACK16:
			return VK_FORMAT_A1R5G5B5_UNORM_PACK16;
		case RD::DATA_FORMAT_R8_UNORM:
			return VK_FORMAT_R8_UNORM;
		case RD::DATA_FORMAT_R8_SNORM:
			return VK_FORMAT_R8_SNORM;
		case RD::DATA_FORMAT_R8_UINT:
			return VK_FORMAT_R8_UINT;
		case RD::DATA_FORMAT_R8_SINT:
			return VK_FORMAT_R8_SINT;
		case RD::DATA_FORMAT_R8_SRGB:
			return VK_FORMAT_R8_SRGB;
		case RD::DATA_FORMAT_R8G8_UNORM:
			return VK_FORMAT_R8G8_UNORM;
		case RD::DATA_FORMAT_R8G8_SNORM:
			return VK_FORMAT_R8G8_SNORM;
		case RD::DATA_FORMAT_R8G8_UINT:
			return VK_FORMAT_R8G8_UINT;
		case RD::DATA_FORMAT_R8G8_SINT:
			return VK_FORMAT_R8G8_SINT;
		case RD::DATA_FORMAT_R8G8_SRGB:
			return VK_FORMAT_R8G8_SRGB;
		case RD::DATA_FORMAT_R8G8B8A8_UNORM:
			return VK_FORMAT_R8G8B8A8_UNORM;
		case RD::DATA_FORMAT_R8G8B8A8_SNORM:
			return VK_FORMAT_R8G8B8A8_SNORM;
		case RD::DATA_FORMAT_R8G8B8A8_UINT:
			return VK_FORMAT_R8G8B8A8_UINT;
		case RD::DATA_FORMAT_R8G8B8A8_SINT:
			return VK_FORMAT_R8G8B8A8_SINT;
		case RD::DATA_FORMAT_R8G8B8A8_SRGB:
			return VK_FORMAT_R8G8B8A8_SRGB;
		case RD::DATA_FORMAT_B8G8R8A8_UNORM:
			return VK_FORMAT_B8G8R8A8_UNORM;
		case RD::DATA_FORMAT_B8G8R8A8_SNORM:
			return VK_FORMAT_B8G8R8A8_SNORM;
		case RD::DATA_FORMAT_B8G8R8A8_UINT:
			return VK_FORMAT_B8G8R8A8_UINT;
		case RD::DATA_FORMAT_B8G8R8A8_SINT:
			return VK_FORMAT_B8G8R8A8_SINT;
		case RD::DATA_FORMAT_B8G8R8A8_SRGB:
			return VK_FORMAT_B8G8R8A8_SRGB;
		case RD::DATA_FORMAT_A8B8G8R8_UNORM_PACK32:
			return VK_FORMAT_A8B8G8R8_UNORM_PACK32;
		case RD::DATA_FORMAT_A8B8G8R8_SRGB_PACK32:
			return VK_FORMAT_A8B8G8R8_SRGB_PACK32;
		case RD::DATA_FORMAT_A2R10G10B10_UNORM_PACK32:
			return VK_FORMAT_A2R10G10B10_UNORM_PACK32;
		case RD::DATA_FORMAT_A2B10G10R10_UNORM_PACK32:
			return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
		case RD::DATA_FORMAT_R16_UNORM:
			return VK_FORMAT_R16_UNORM;
		case RD::DATA_FORMAT_R16_SNORM:
			return VK_FORMAT_R16_SNORM;
		case RD::DATA_FORMAT_R16_UINT:
			return VK_FORMAT_R16_UINT;
		case RD::DATA_FORMAT_R16_SINT:
			return VK_FORMAT_R16_SINT;
		case RD::DATA_FORMAT_R16_SFLOAT:
			return VK_FORMAT_R16_SFLOAT;
		case RD::DATA_FORMAT_R16G16_UNORM:
			return VK_FORMAT_R16G16_UNORM;
		case RD::DATA_FORMAT_R16G16_SNORM:
			return VK_FORMAT_R16G16_SNORM;
		case RD::DATA_FORMAT_R16G16_UINT:
			return VK_FORMAT_R16G16_UINT;
		case RD::DATA_FORMAT_R16G16_SINT:
			return VK_FORMAT_R16G16_SINT;
		case RD::DATA_FORMAT_R16G16_SFLOAT:
			return VK_FORMAT_R16G16_SFLOAT;
		case RD::DATA_FORMAT_R16G16B16A16_UNORM:
			return VK_FORMAT_R16G16B16A16_UNORM;
		case RD::DATA_FORMAT_R16G16B16A16_SNORM:
			return VK_FORMAT_R16G16B16A16_SNORM;
		case RD::DATA_FORMAT_R16G16B16A16_UINT:
			return VK_FORMAT_R16G16B16A16_UINT;
		case RD::DATA_FORMAT_R16G16B16A16_SINT:
			return VK_FORMAT_R16G16B16A16_SINT;
		case RD::DATA_FORMAT_R16G16B16A16_SFLOAT:
			return VK_FORMAT_R16G16B16A16_SFLOAT;
		case RD::DATA_FORMAT_R32_UINT:
			return VK_FORMAT_R32_UINT;
		case RD::DATA_FORMAT_R32_SINT:
			return VK_FORMAT_R32_SINT;
		case RD::DATA_FORMAT_R32_SFLOAT:
			return VK_FORMAT_R32_SFLOAT;
		case RD::DATA_FORMAT_R32G32_UINT:
			return VK_FORMAT_R32G32_UINT;
		case RD::DATA_FORMAT_R32G32_SINT:
			return VK_FORMAT_R32G32_SINT;
		case RD::DATA_FORMAT_R32G32_SFLOAT:
			return VK_FORMAT_R32G32_SFLOAT;
		case RD::DATA_FORMAT_R32G32B32A32_UINT:
			return VK_FORMAT_R32G32B32A32_UINT;
		case RD::DATA_FORMAT_R32G32B32A32_SINT:
			return VK_FORMAT_R32G32B32A32_SINT;
		case RD::DATA_FORMAT_R32G32B32A32_SFLOAT:
			return VK_FORMAT_R32G32B32A32_SFLOAT;
		case RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32:
			return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
		case RD::DATA_FORMAT_E5B9G9R9_UFLOAT_PACK32:
			return VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
		case RD::DATA_FORMAT_BC1_RGB_UNORM_BLOCK:
			return VK_FORMAT_BC1_RGB_UNORM_BLOCK;
		case RD::DATA_FORMAT_BC1_RGB_SRGB_BLOCK:
			return VK_FORMAT_BC1_RGB_SRGB_BLOCK;
		case RD::DATA_FORMAT_BC1_RGBA_UNORM_BLOCK:
			return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
		case RD::DATA_FORMAT_BC1_RGBA_SRGB_BLOCK:
			return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
		case RD::DATA_FORMAT_BC2_UNORM_BLOCK:
			return VK_FORMAT_BC2_UNORM_BLOCK;
		case RD::DATA_FORMAT_BC2_SRGB_BLOCK:
			return VK_FORMAT_BC2_SRGB_BLOCK;
		case RD::DATA_FORMAT_BC3_UNORM_BLOCK:
			return VK_FORMAT_BC3_UNORM_BLOCK;
		case RD::DATA_FORMAT_BC3_SRGB_BLOCK:
			return VK_FORMAT_BC3_SRGB_BLOCK;
		case RD::DATA_FORMAT_BC4_UNORM_BLOCK:
			return VK_FORMAT_BC4_UNORM_BLOCK;
		case RD::DATA_FORMAT_BC4_SNORM_BLOCK:
			return VK_FORMAT_BC4_SNORM_BLOCK;
		case RD::DATA_FORMAT_BC5_UNORM_BLOCK:
			return VK_FORMAT_BC5_UNORM_BLOCK;
		case RD::DATA_FORMAT_BC5_SNORM_BLOCK:
			return VK_FORMAT_BC5_SNORM_BLOCK;
		case RD::DATA_FORMAT_BC6H_UFLOAT_BLOCK:
			return VK_FORMAT_BC6H_UFLOAT_BLOCK;
		case RD::DATA_FORMAT_BC6H_SFLOAT_BLOCK:
			return VK_FORMAT_BC6H_SFLOAT_BLOCK;
		case RD::DATA_FORMAT_BC7_UNORM_BLOCK:
			return VK_FORMAT_BC7_UNORM_BLOCK;
		case RD::DATA_FORMAT_BC7_SRGB_BLOCK:
			return VK_FORMAT_BC7_SRGB_BLOCK;
		case RD::DATA_FORMAT_ETC2_R8G8B8_UNORM_BLOCK:
			return VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
		case RD::DATA_FORMAT_ETC2_R8G8B8_SRGB_BLOCK:
			return VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK;
		case RD::DATA_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK:
			return VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK;
		case RD::DATA_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK:
			return VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK;
		case RD::DATA_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK:
			return VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK;
		case RD::DATA_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK:
			return VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK;
		case RD::DATA_FORMAT_EAC_R11_UNORM_BLOCK:
			return VK_FORMAT_EAC_R11_UNORM_BLOCK;
		case RD::DATA_FORMAT_EAC_R11_SNORM_BLOCK:
			return VK_FORMAT_EAC_R11_SNORM_BLOCK;
		case RD::DATA_FORMAT_EAC_R11G11_UNORM_BLOCK:
			return VK_FORMAT_EAC_R11G11_UNORM_BLOCK;
		case RD::DATA_FORMAT_EAC_R11G11_SNORM_BLOCK:
			return VK_FORMAT_EAC_R11G11_SNORM_BLOCK;
		case RD::DATA_FORMAT_ASTC_4x4_UNORM_BLOCK:
			return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
		case RD::DATA_FORMAT_ASTC_4x4_SRGB_BLOCK:
			return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
		case RD::DATA_FORMAT_ASTC_5x5_UNORM_BLOCK:
			return VK_FORMAT_ASTC_5x5_UNORM_BLOCK;
		case RD::DATA_FORMAT_ASTC_5x5_SRGB_BLOCK:
			return VK_FORMAT_ASTC_5x5_SRGB_BLOCK;
		case RD::DATA_FORMAT_ASTC_6x6_UNORM_BLOCK:
			return VK_FORMAT_ASTC_6x6_UNORM_BLOCK;
		case RD::DATA_FORMAT_ASTC_6x6_SRGB_BLOCK:
			return VK_FORMAT_ASTC_6x6_SRGB_BLOCK;
		case RD::DATA_FORMAT_ASTC_8x8_UNORM_BLOCK:
			return VK_FORMAT_ASTC_8x8_UNORM_BLOCK;
		case RD::DATA_FORMAT_ASTC_8x8_SRGB_BLOCK:
			return VK_FORMAT_ASTC_8x8_SRGB_BLOCK;
		case RD::DATA_FORMAT_ASTC_10x10_UNORM_BLOCK:
			return VK_FORMAT_ASTC_10x10_UNORM_BLOCK;
		case RD::DATA_FORMAT_ASTC_10x10_SRGB_BLOCK:
			return VK_FORMAT_ASTC_10x10_SRGB_BLOCK;
		case RD::DATA_FORMAT_ASTC_12x12_UNORM_BLOCK:
			return VK_FORMAT_ASTC_12x12_UNORM_BLOCK;
		case RD::DATA_FORMAT_ASTC_12x12_SRGB_BLOCK:
			return VK_FORMAT_ASTC_12x12_SRGB_BLOCK;
		default:
			return VK_FORMAT_UNDEFINED;
	}
}

LuisaSceneBridge::LuisaSceneBridge(RD *p_rd, lcompute::Device *p_device, LuisaRDBridge *p_bridge) :
		rd(p_rd), device(p_device), native(p_device->extension<lcompute::NativeResourceExt>()), bridge(p_bridge) {
	dummy_dir_lights = std::make_shared<lcompute::Buffer<LcDirectionalLight>>(device->create_buffer<LcDirectionalLight>(1));
	dummy_local_lights = std::make_shared<lcompute::Buffer<LcLocalLight>>(device->create_buffer<LcLocalLight>(1));
	dummy_sky = std::make_shared<lcompute::Image<float>>(device->create_image<float>(lcompute::PixelStorage::HALF4, 1u, 1u));
	sss_profiles_buf = device->create_buffer<LcSubsurfaceProfile>(yutrel::SubsurfaceProfileRegistry::SLOT_COUNT);
	bindless_textures = device->create_bindless_array(MAX_BINDLESS_TEXTURES, lcompute::BindlessSlotType::TEXTURE2D_ONLY);
}

template <typename T>
std::shared_ptr<lcompute::Buffer<T>> LuisaSceneBridge::_wrap_or_reuse_buffer(
		RID p_rid, CachedBuffer<T> &r_cache,
		LocalVector<RD::CallbackResource> &r_cb_res, luisa::vector<LuisaRDBridge::Usage> &r_usages,
		LocalVector<uint64_t> &r_seen_buffers) {
	if (p_rid.is_null()) {
		return nullptr;
	}
	const uint64_t vk_handle = rd->get_driver_resource(RD::DRIVER_RESOURCE_BUFFER, p_rid);
	if (vk_handle == 0) {
		return nullptr;
	}
	const uint64_t byte_size = rd->buffer_get_size(p_rid);
	const size_t count = size_t(byte_size / sizeof(T));
	if (count == 0) {
		return nullptr;
	}
	if (!r_cache.buffer || r_cache.rid != p_rid || r_cache.vk_handle != vk_handle || r_cache.count != count) {
		r_cache = {};
		auto wrapped = bridge->wrap_buffer<T>(p_rid, count);
		if (!wrapped) {
			return nullptr;
		}
		r_cache.rid = p_rid;
		r_cache.vk_handle = vk_handle;
		r_cache.count = count;
		r_cache.buffer = std::make_shared<lcompute::Buffer<T>>(std::move(wrapped));
	}
	bool already_seen = false;
	for (uint64_t seen : r_seen_buffers) {
		if (seen == vk_handle) {
			already_seen = true;
			break;
		}
	}
	if (!already_seen) {
		r_seen_buffers.push_back(vk_handle);
		r_cb_res.push_back({ p_rid, RD::CALLBACK_RESOURCE_TYPE_BUFFER, RD::CALLBACK_RESOURCE_USAGE_STORAGE_BUFFER_READ });
		r_usages.emplace_back(LuisaRDBridge::buffer_usage(*r_cache.buffer, RD::CALLBACK_RESOURCE_USAGE_STORAGE_BUFFER_READ));
	}
	return r_cache.buffer;
}

std::shared_ptr<const LuisaSceneBridge::BoundTextureInfo> LuisaSceneBridge::_wrap_bindless_texture(RID p_rid, uint64_t p_vk_image) {
	const RD::TextureFormat fmt = rd->texture_get_format(p_rid);
	if (fmt.texture_type != RD::TEXTURE_TYPE_2D || fmt.array_layers != 1 || fmt.samples != RD::TEXTURE_SAMPLES_1 || fmt.width == 0 || fmt.height == 0 ||
			!(fmt.usage_bits & RD::TEXTURE_USAGE_SAMPLING_BIT)) {
		return nullptr;
	}
	VkFormat vk_format = static_cast<VkFormat>(rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_DATA_FORMAT, p_rid));
	if (vk_format == VK_FORMAT_UNDEFINED) {
		vk_format = rd_data_format_to_vk_format(fmt.format);
	}
	if (vk_format == VK_FORMAT_UNDEFINED) {
		WARN_PRINT_ONCE(vformat("LuisaSceneBridge: unsupported RD texture format %d for bindless RT texture; falling back to default white.", int(fmt.format)));
		return nullptr;
	}
	// Every material slot uses a color view and a floating-point linear sampler.
	// A shared view can override the underlying RD texture's format.
	if (vk_format >= VK_FORMAT_D16_UNORM && vk_format <= VK_FORMAT_D32_SFLOAT_S8_UINT) {
		return nullptr;
	}
	const VkPhysicalDevice physical_device = reinterpret_cast<VkPhysicalDevice>(rd->get_driver_resource(RD::DRIVER_RESOURCE_PHYSICAL_DEVICE));
	VkFormatProperties properties = {};
	vkGetPhysicalDeviceFormatProperties(physical_device, vk_format, &properties);
	if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) {
		return nullptr;
	}
	const RD::TextureView view = rd->texture_get_view(p_rid);
	const VkComponentMapping components = {
		static_cast<VkComponentSwizzle>(view.swizzle_r),
		static_cast<VkComponentSwizzle>(view.swizzle_g),
		static_cast<VkComponentSwizzle>(view.swizzle_b),
		static_cast<VkComponentSwizzle>(view.swizzle_a),
	};
	const uint32_t packed_swizzle = (uint32_t(components.r) & 0xFFu) |
			((uint32_t(components.g) & 0xFFu) << 8u) |
			((uint32_t(components.b) & 0xFFu) << 16u) |
			((uint32_t(components.a) & 0xFFu) << 24u);

	// LC's NativeImageState is keyed by VkImage, even across queued jobs.
	// Reuse one wrapper for aliases, including those held by another viewport.
	if (const auto *entry = live_textures.getptr(p_vk_image)) {
		if (auto existing = entry->lock()) {
			if (existing->vk_format != vk_format || existing->packed_swizzle != packed_swizzle) {
				WARN_PRINT_ONCE(vformat("LuisaSceneBridge: VkImage 0x%x aliased with conflicting view formats/swizzles (%d/0x%x vs %d/0x%x); reusing first view.",
						p_vk_image, int(existing->vk_format), existing->packed_swizzle, int(vk_format), packed_swizzle));
			}
			return existing;
		}
	}
	// Pass VkExternalImageInfo so LC creates the sampled VkImageView with the exact
	// view VkFormat and component swizzle (including sRGB, BCn, and L8/LA8 grayscale)
	// while staying read-only in BindlessArray.
	lcompute::VkExternalImageInfo ext_info;
	ext_info.format = vk_format;
	ext_info.components = components;
	auto wrapped = native->create_native_image<float>(
			reinterpret_cast<void *>(p_vk_image), fmt.width, fmt.height,
			lcompute::PixelStorage::BYTE4, MAX(1u, fmt.mipmaps), &ext_info);
	if (!wrapped) {
		return nullptr;
	}
	auto info = std::make_shared<BoundTextureInfo>();
	info->wrapper_id = ++next_wrapper_id;
	info->vk_format = vk_format;
	info->packed_swizzle = packed_swizzle;
	info->image = std::move(wrapped);
	live_textures.insert(p_vk_image, info);
	return info;
}

void LuisaSceneBridge::prune_stale_images(RID p_sky_equirect, RID p_area_light_atlas) {
	auto prune = [&](RID p_rid, CachedImage &r_cache) {
		if (!r_cache.image) {
			return;
		}
		if (p_rid != r_cache.rid || !rd->texture_is_valid(p_rid) ||
				!r_cache.matches(p_rid, rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_rid), rd->texture_get_format(p_rid))) {
			r_cache = {};
		}
	};
	prune(p_sky_equirect, cached_sky);
	prune(p_area_light_atlas, cached_area_light_atlas);

	// A replaced texture can invalidate the old image independently of the
	// incoming scene's revision. Drop the entire cached mapping on failure.
	if (cached_textures) {
		for (const TextureTable::ExternalTexture &tex : cached_textures->external) {
			if (!rd->texture_is_valid(tex.rid) || rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, tex.rid) != tex.vk_image) {
				cached_textures.reset();
				break;
			}
		}
	}
}

lcompute::BindlessArray &LuisaSceneBridge::record_textures(lcompute::CommandList &r_commands, const std::shared_ptr<const TextureTable> &p_textures) {
	if (recorded_textures.lock() == p_textures) {
		return bindless_textures;
	}
	// Never stage these changes during sync(). Several viewports can be queued
	// before any callback consumes update(), and RDG can reorder callbacks.
	const lcompute::Sampler sampler = lcompute::Sampler::linear_linear_repeat();
	const uint32_t slot_count = uint32_t(p_textures->slots.size());
	for (uint32_t i = 0; i < slot_count; i++) {
		const auto &info = p_textures->slots[i];
		if (slot_wrapper_ids[i] != info->wrapper_id) {
			bindless_textures.emplace_on_update(i, info->image, sampler);
			slot_wrapper_ids[i] = info->wrapper_id;
		}
	}
	for (uint32_t i = slot_count; i < recorded_slot_count; i++) {
		bindless_textures.remove_tex2d_on_update(i);
		slot_wrapper_ids[i] = 0;
	}
	if (bindless_textures.dirty()) {
		r_commands << bindless_textures.update();
	}
	recorded_slot_count = slot_count;
	recorded_textures = p_textures;
	return bindless_textures;
}

lcompute::Buffer<LcSubsurfaceProfile> &LuisaSceneBridge::record_profiles(lcompute::CommandList &r_commands, const ProfileTable &p_profiles) {
	// Advance the upload revision only when recording, so a rejected RD job
	// cannot leave the next frame using uninitialized or stale profile data.
	if (uploaded_profiles_revision != p_profiles.revision) {
		r_commands << sss_profiles_buf.copy_from(p_profiles.slots);
		uploaded_profiles_revision = p_profiles.revision;
	}
	return sss_profiles_buf;
}

bool LuisaSceneBridge::sync(const yutrel::RayTracingScene &p_rt_scene, const yutrel::LightSnapshot &p_lights,
		RID p_sky_equirect, Snapshot &r_snapshot) {
	r_snapshot = {};
	if (!is_valid()) {
		return false;
	}

	yutrel::RayTracingScene::ExportView ev;
	if (!p_rt_scene.get_export_view(ev) || ev.tlas.is_null() || !rd->tlas_is_built(ev.tlas)) {
		return false;
	}

	const uint64_t tlas_vk = rd->get_driver_resource(RD::DRIVER_RESOURCE_ACCELERATION_STRUCTURE, ev.tlas);
	if (tlas_vk == 0) {
		return false;
	}
	if (!cached_tlas.accel || cached_tlas.rid != ev.tlas || cached_tlas.vk_handle != tlas_vk) {
		cached_tlas = {};
		auto wrapped = bridge->wrap_tlas(ev.tlas);
		if (!wrapped) {
			return false;
		}
		cached_tlas.rid = ev.tlas;
		cached_tlas.vk_handle = tlas_vk;
		cached_tlas.accel = std::make_shared<lcompute::Accel>(std::move(wrapped));
	}
	if (!cached_profiles || cached_profiles->revision != yutrel::SubsurfaceProfileRegistry::get_revision()) {
		auto table = std::make_shared<ProfileTable>();
		table->revision = yutrel::SubsurfaceProfileRegistry::copy_table(table->slots);
		cached_profiles = std::move(table);
	}
	r_snapshot.profiles = cached_profiles;
	r_snapshot.tlas = cached_tlas.accel;
	r_snapshot.has_tlas = true;
	r_snapshot.callback_resources.push_back({ ev.tlas, RD::CALLBACK_RESOURCE_TYPE_ACCELERATION_STRUCTURE, RD::CALLBACK_RESOURCE_USAGE_ACCELERATION_STRUCTURE_READ });

	LocalVector<uint64_t> seen_buffers;
	seen_buffers.reserve(10);
	auto wrap_buffer = [&](RID p_rid, auto &r_cache) {
		return _wrap_or_reuse_buffer(p_rid, r_cache, r_snapshot.callback_resources, r_snapshot.external_usages, seen_buffers);
	};
	// Exported offsets address the actual vertex and material pools. A failed
	// import must not redirect indexed reads into an unrelated or dummy buffer.
	r_snapshot.vertices = wrap_buffer(ev.vertices, cached_vertices);
	r_snapshot.dynamic_vertices = ev.dynamic_vertices == ev.vertices ? r_snapshot.vertices : wrap_buffer(ev.dynamic_vertices, cached_dynamic_vertices);
	r_snapshot.indices = wrap_buffer(ev.indices, cached_indices);
	r_snapshot.instances = wrap_buffer(ev.instances, cached_instances);
	r_snapshot.surfaces = wrap_buffer(ev.surfaces, cached_surfaces);
	r_snapshot.materials = wrap_buffer(ev.materials, cached_materials);
	r_snapshot.material_textures = wrap_buffer(ev.material_textures, cached_mat_textures);
	r_snapshot.directional_lights = p_lights.get_directional_count() == 0 ? dummy_dir_lights : wrap_buffer(p_lights.directional_buffer, cached_dir_lights);
	r_snapshot.local_lights = p_lights.get_local_count() == 0 ? dummy_local_lights : wrap_buffer(p_lights.local_buffer, cached_local_lights);
	if (!r_snapshot.vertices || !r_snapshot.dynamic_vertices || !r_snapshot.indices || !r_snapshot.instances || !r_snapshot.surfaces ||
			!r_snapshot.materials || !r_snapshot.material_textures || !r_snapshot.directional_lights || !r_snapshot.local_lights) {
		return false;
	}

	auto wrap_sampled_image = [&](RID p_rid, CachedImage &r_cache, RD::DataFormat p_format, lcompute::PixelStorage p_storage) -> std::shared_ptr<lcompute::Image<float>> {
		if (p_rid.is_null() || !rd->texture_is_valid(p_rid)) {
			return nullptr;
		}
		const uint64_t handle = rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_rid);
		const RD::TextureFormat fmt = rd->texture_get_format(p_rid);
		if (!handle || fmt.format != p_format || !fmt.width || !fmt.height) {
			return nullptr;
		}
		if (!r_cache.matches(p_rid, handle, fmt)) {
			r_cache = {};
			auto wrapped = bridge->wrap_texture<float>(p_rid, fmt, p_storage);
			if (!wrapped) {
				return nullptr;
			}
			r_cache = { p_rid, handle, fmt.width, fmt.height, MAX(1u, fmt.mipmaps), fmt.format, std::make_shared<lcompute::Image<float>>(std::move(wrapped)) };
		}
		r_snapshot.callback_resources.push_back({ p_rid, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE });
		for (uint32_t m = 0; m < r_cache.mip_levels; m++) {
			r_snapshot.external_usages.emplace_back(
					lcompute::Argument::Texture{ r_cache.image->handle(), m },
					VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
					VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
					VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}
		return r_cache.image;
	};
	r_snapshot.sky_equirect = wrap_sampled_image(p_sky_equirect, cached_sky, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, lcompute::PixelStorage::HALF4);
	r_snapshot.has_sky = bool(r_snapshot.sky_equirect);
	if (!r_snapshot.sky_equirect) {
		r_snapshot.sky_equirect = dummy_sky;
	}
	r_snapshot.area_light_atlas = wrap_sampled_image(p_lights.area_light_atlas, cached_area_light_atlas, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, lcompute::PixelStorage::HALF4);
	if (!r_snapshot.area_light_atlas) {
		return false;
	}

	// Compute a fast fingerprint over ExportView::textures so switching worlds
	// or replacing textures always invalidates the bindless cache cleanly.
	// Material records already contain slot indices. Never truncate their table
	// or dispatch without its initialized white fallback.
	ERR_FAIL_COND_V(ev.textures.is_empty() || ev.textures.size() > MAX_BINDLESS_TEXTURES, false);
	const uint32_t tex_count = ev.textures.size();
	uint64_t fp = hash_djb2_one_64(tex_count, ev.textures_revision);
	for (uint32_t i = 0; i < tex_count; i++) {
		fp = hash_djb2_one_64(ev.textures[i].get_id(), fp);
	}

	if (!cached_textures || ev.textures_revision != last_textures_revision || fp != last_textures_fingerprint) {
		// Discard expired weak entries without extending any native image's lifetime.
		for (auto it = live_textures.begin(); it != live_textures.end();) {
			if (it->value.expired()) {
				const auto expired = it;
				++it;
				live_textures.remove(expired);
			} else {
				++it;
			}
		}

		auto table = std::make_shared<TextureTable>();
		table->slots.reserve(tex_count);
		table->external.reserve(tex_count);
		HashSet<uint64_t> seen_images;
		for (uint32_t i = 0; i < tex_count; i++) {
			const RID rid = ev.textures[i];
			const bool valid = rid.is_valid() && rd->texture_is_valid(rid);
			const uint64_t vk_image = valid ? rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, rid) : 0;
			auto info = vk_image ? _wrap_bindless_texture(rid, vk_image) : nullptr;
			if (info && !seen_images.has(vk_image)) {
				seen_images.insert(vk_image);
				table->external.push_back({ rid, vk_image });
			}
			ERR_FAIL_COND_V_MSG(!info && i == 0, false, "LuisaSceneBridge: cannot import the RT scene's white fallback.");
			table->slots.push_back(info ? info : table->slots[0]);
		}
		cached_textures = std::move(table);
		last_textures_revision = ev.textures_revision;
		last_textures_fingerprint = fp;
	}
	r_snapshot.textures = cached_textures;

	// Declare every external bindless texture to Godot RDG so any newly uploaded
	// or dynamically rendered scene texture is transitioned to
	// SHADER_READ_ONLY_OPTIMAL before our callback (and WAR-ordered after it).
	// External sampled-only textures stay natively in SHADER_READ_ONLY_OPTIMAL
	// inside LC's BindlessArray and ResourceBarrier, avoiding per-frame per-mip
	// SHADER_READ_ONLY_OPTIMAL <-> GENERAL round-trip barriers.
	for (const TextureTable::ExternalTexture &info : r_snapshot.textures->external) {
		if (info.rid != p_sky_equirect && info.rid != p_lights.area_light_atlas) {
			r_snapshot.callback_resources.push_back({ info.rid, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE });
		}
	}

	return true;
}

} // namespace luisa_pt
