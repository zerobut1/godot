/**************************************************************************/
/*  luisa_scene_bridge.cpp                                                */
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

#include "luisa_scene_bridge.h"

#include "core/math/math_defs.h"
#include "core/templates/hashfuncs.h"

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
	dummy_vertices = std::make_shared<lcompute::Buffer<LcRTVertex>>(device->create_buffer<LcRTVertex>(1));
	dummy_indices = std::make_shared<lcompute::Buffer<uint32_t>>(device->create_buffer<uint32_t>(1));
	dummy_instances = std::make_shared<lcompute::Buffer<LcRTInstance>>(device->create_buffer<LcRTInstance>(1));
	dummy_surfaces = std::make_shared<lcompute::Buffer<LcRTSurface>>(device->create_buffer<LcRTSurface>(1));
	dummy_materials = std::make_shared<lcompute::Buffer<LcMaterialData>>(device->create_buffer<LcMaterialData>(1));
	dummy_mat_textures = std::make_shared<lcompute::Buffer<LcRTMaterialTextures>>(device->create_buffer<LcRTMaterialTextures>(1));
	dummy_dir_lights = std::make_shared<lcompute::Buffer<LcDirectionalLight>>(device->create_buffer<LcDirectionalLight>(1));
	dummy_local_lights = std::make_shared<lcompute::Buffer<LcLocalLight>>(device->create_buffer<LcLocalLight>(1));
	dummy_sky = std::make_shared<lcompute::Image<float>>(device->create_image<float>(lcompute::PixelStorage::HALF4, 1u, 1u));
	dummy_white = std::make_shared<lcompute::Image<float>>(device->create_image<float>(lcompute::PixelStorage::BYTE4, 1u, 1u));
	bindless_textures = device->create_bindless_array(MAX_BINDLESS_TEXTURES, lcompute::BindlessSlotType::TEXTURE2D_ONLY);
}

template <typename T>
std::shared_ptr<lcompute::Buffer<T>> LuisaSceneBridge::_wrap_or_reuse_buffer(
		RID p_rid, CachedBuffer<T> &r_cache, const std::shared_ptr<lcompute::Buffer<T>> &p_fallback,
		LocalVector<RD::CallbackResource> &r_cb_res, luisa::vector<LuisaRDBridge::Usage> &r_usages,
		LocalVector<uint64_t> &r_seen_buffers) {
	if (p_rid.is_null()) {
		return p_fallback;
	}
	const uint64_t vk_handle = rd->get_driver_resource(RD::DRIVER_RESOURCE_BUFFER, p_rid);
	if (vk_handle == 0) {
		return p_fallback;
	}
	const uint64_t byte_size = rd->buffer_get_size(p_rid);
	const size_t count = size_t(byte_size / sizeof(T));
	if (count == 0) {
		return p_fallback;
	}
	if (!r_cache.buffer || r_cache.vk_handle != vk_handle || r_cache.count != count) {
		auto wrapped = bridge->wrap_buffer<T>(p_rid, count);
		if (!wrapped) {
			return p_fallback;
		}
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

std::shared_ptr<lcompute::Image<float>> LuisaSceneBridge::_wrap_bindless_texture(RID p_rid, uint64_t p_vk_image, uint32_t &r_mips, VkFormat &r_vk_format) {
	if (p_rid.is_null() || !rd->texture_is_valid(p_rid) || p_vk_image == 0) {
		return nullptr;
	}
	const RD::TextureFormat fmt = rd->texture_get_format(p_rid);
	if (fmt.texture_type != RD::TEXTURE_TYPE_2D || fmt.array_layers != 1 || fmt.samples != RD::TEXTURE_SAMPLES_1 || fmt.width == 0 || fmt.height == 0) {
		return nullptr;
	}
	// Query the exact Vulkan view VkFormat via DRIVER_RESOURCE_TEXTURE_DATA_FORMAT.
	// Godot's texture_create_shared() keeps the base linear DataFormat in Texture::format
	// and only applies the sRGB format_override to TextureInfo::vk_view_create_info.format.
	VkFormat vk_format = static_cast<VkFormat>(rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_DATA_FORMAT, p_rid));
	if (vk_format == VK_FORMAT_UNDEFINED) {
		vk_format = rd_data_format_to_vk_format(fmt.format);
	}
	if (vk_format == VK_FORMAT_UNDEFINED) {
		WARN_PRINT_ONCE(vformat("LuisaSceneBridge: unsupported RD texture format %d for bindless RT texture; falling back to default white.", int(fmt.format)));
		return nullptr;
	}
	r_mips = MAX(1u, fmt.mipmaps);
	r_vk_format = vk_format;
	// Pass &vk_format so LC creates the sampled VkImageView with the exact view
	// VkFormat (including sRGB and BCn formats) while staying read-only in BindlessArray.
	auto wrapped = native->create_native_image<float>(
			reinterpret_cast<void *>(p_vk_image),
			fmt.width, fmt.height,
			lcompute::PixelStorage::BYTE4,
			r_mips,
			&vk_format);
	if (!wrapped) {
		return nullptr;
	}
	return std::make_shared<lcompute::Image<float>>(std::move(wrapped));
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
	if (!cached_tlas.accel || cached_tlas.vk_handle != tlas_vk) {
		auto wrapped = bridge->wrap_tlas(ev.tlas);
		if (!wrapped) {
			return false;
		}
		cached_tlas.vk_handle = tlas_vk;
		cached_tlas.accel = std::make_shared<lcompute::Accel>(std::move(wrapped));
	}
	r_snapshot.tlas = cached_tlas.accel;
	r_snapshot.has_tlas = true;
	r_snapshot.callback_resources.push_back({ ev.tlas, RD::CALLBACK_RESOURCE_TYPE_ACCELERATION_STRUCTURE, RD::CALLBACK_RESOURCE_USAGE_ACCELERATION_STRUCTURE_READ });

	LocalVector<uint64_t> seen_buffers;
	seen_buffers.reserve(10);
	r_snapshot.vertices = _wrap_or_reuse_buffer(ev.vertices, cached_vertices, dummy_vertices, r_snapshot.callback_resources, r_snapshot.external_usages, seen_buffers);
	r_snapshot.dynamic_vertices = _wrap_or_reuse_buffer(ev.dynamic_vertices, cached_dynamic_vertices, r_snapshot.vertices, r_snapshot.callback_resources, r_snapshot.external_usages, seen_buffers);
	r_snapshot.indices = _wrap_or_reuse_buffer(ev.indices, cached_indices, dummy_indices, r_snapshot.callback_resources, r_snapshot.external_usages, seen_buffers);
	r_snapshot.instances = _wrap_or_reuse_buffer(ev.instances, cached_instances, dummy_instances, r_snapshot.callback_resources, r_snapshot.external_usages, seen_buffers);
	r_snapshot.surfaces = _wrap_or_reuse_buffer(ev.surfaces, cached_surfaces, dummy_surfaces, r_snapshot.callback_resources, r_snapshot.external_usages, seen_buffers);
	r_snapshot.materials = _wrap_or_reuse_buffer(ev.materials, cached_materials, dummy_materials, r_snapshot.callback_resources, r_snapshot.external_usages, seen_buffers);
	r_snapshot.material_textures = _wrap_or_reuse_buffer(ev.material_textures, cached_mat_textures, dummy_mat_textures, r_snapshot.callback_resources, r_snapshot.external_usages, seen_buffers);
	r_snapshot.directional_lights = _wrap_or_reuse_buffer(p_lights.directional_buffer, cached_dir_lights, dummy_dir_lights, r_snapshot.callback_resources, r_snapshot.external_usages, seen_buffers);
	r_snapshot.local_lights = _wrap_or_reuse_buffer(p_lights.local_buffer, cached_local_lights, dummy_local_lights, r_snapshot.callback_resources, r_snapshot.external_usages, seen_buffers);

	// Equirectangular sky HDR texture (RGBA16F, 1024x512, mip 1).
	if (p_sky_equirect.is_valid() && rd->texture_is_valid(p_sky_equirect)) {
		const uint64_t sky_vk = rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_sky_equirect);
		const RD::TextureFormat sky_fmt = rd->texture_get_format(p_sky_equirect);
		if (sky_vk != 0 && sky_fmt.format == RD::DATA_FORMAT_R16G16B16A16_SFLOAT && sky_fmt.width > 0 && sky_fmt.height > 0) {
			if (!cached_sky.image || cached_sky.vk_handle != sky_vk || cached_sky.width != sky_fmt.width || cached_sky.height != sky_fmt.height) {
				auto wrapped = bridge->wrap_texture<float>(p_sky_equirect, sky_fmt, lcompute::PixelStorage::HALF4);
				if (wrapped) {
					cached_sky.vk_handle = sky_vk;
					cached_sky.width = sky_fmt.width;
					cached_sky.height = sky_fmt.height;
					cached_sky.mip_levels = MAX(1u, sky_fmt.mipmaps);
					cached_sky.format = sky_fmt.format;
					cached_sky.image = std::make_shared<lcompute::Image<float>>(std::move(wrapped));
				}
			}
			if (cached_sky.image) {
				r_snapshot.sky_equirect = cached_sky.image;
				r_snapshot.has_sky = true;
				r_snapshot.callback_resources.push_back({ p_sky_equirect, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE });
				for (uint32_t m = 0; m < cached_sky.mip_levels; m++) {
					r_snapshot.external_usages.emplace_back(
							lcompute::Argument::Texture{ cached_sky.image->handle(), m },
							VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
							VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
							VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
				}
			}
		}
	}
	if (!r_snapshot.sky_equirect) {
		r_snapshot.sky_equirect = dummy_sky;
	}

	// Compute a fast fingerprint over ExportView::textures so switching worlds
	// or replacing textures always invalidates the bindless cache cleanly.
	const uint32_t tex_count = MIN(uint32_t(ev.textures.size()), MAX_BINDLESS_TEXTURES);
	uint64_t fp = hash_djb2_one_64(tex_count, ev.textures_revision);
	for (uint32_t i = 0; i < tex_count; i++) {
		fp = hash_djb2_one_64(ev.textures[i].get_id(), fp);
	}

	const bool need_resync = (ev.textures_revision != last_textures_revision) || (fp != last_textures_fingerprint) || (tex_count != last_slot_count);
	if (need_resync) {
		HashMap<uint64_t, BoundTextureInfo> next_vk_textures;
		std::vector<BoundTextureInfo> next_texture_list;
		next_texture_list.reserve(tex_count);
		const lcompute::Sampler sampler = lcompute::Sampler::linear_linear_repeat();

		// Resolve slot 0 first so it can serve as fallback for any invalid slot.
		std::shared_ptr<lcompute::Image<float>> fallback_slot0 = dummy_white;
		for (uint32_t i = 0; i < tex_count; i++) {
			const RID tex_rid = ev.textures[i];
			const bool rid_valid = tex_rid.is_valid() && rd->texture_is_valid(tex_rid);
			const uint64_t vk_img = rid_valid ? rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, tex_rid) : 0;
			const VkFormat view_vk_fmt = (vk_img != 0) ? static_cast<VkFormat>(rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_DATA_FORMAT, tex_rid)) : VK_FORMAT_UNDEFINED;
			std::shared_ptr<lcompute::Image<float>> wrapped;
			if (vk_img != 0) {
				if (const BoundTextureInfo *existing = next_vk_textures.getptr(vk_img)) {
					if (view_vk_fmt != VK_FORMAT_UNDEFINED && existing->vk_format != view_vk_fmt) {
						WARN_PRINT_ONCE(vformat("LuisaSceneBridge: VkImage 0x%llx aliased with conflicting view formats (%d vs %d); reusing first view.",
								uint64_t(vk_img), int(existing->vk_format), int(view_vk_fmt)));
					}
					wrapped = existing->image;
				} else if (const BoundTextureInfo *cached = active_vk_textures.getptr(vk_img)) {
					// Reuse existing LC Texture wrapper for this VkImage to avoid
					// redundant descriptor updates and NativeImageState format collisions.
					if (view_vk_fmt != VK_FORMAT_UNDEFINED && cached->vk_format != view_vk_fmt) {
						WARN_PRINT_ONCE(vformat("LuisaSceneBridge: cached VkImage 0x%llx view format changed (%d -> %d); reusing existing wrapper.",
								uint64_t(vk_img), int(cached->vk_format), int(view_vk_fmt)));
					}
					BoundTextureInfo info = *cached;
					info.rid = tex_rid;
					next_vk_textures.insert(vk_img, info);
					next_texture_list.push_back(info);
					wrapped = info.image;
				} else {
					uint32_t mips = 1;
					VkFormat wrapped_fmt = VK_FORMAT_UNDEFINED;
					wrapped = _wrap_bindless_texture(tex_rid, vk_img, mips, wrapped_fmt);
					if (wrapped) {
						BoundTextureInfo info{ tex_rid, vk_img, mips, wrapped_fmt, wrapped };
						next_vk_textures.insert(vk_img, info);
						next_texture_list.push_back(info);
					}
				}
			}
			if (i == 0 && wrapped) {
				fallback_slot0 = wrapped;
			}
			const std::shared_ptr<lcompute::Image<float>> &chosen = wrapped ? wrapped : fallback_slot0;
			const uint64_t target_handle = chosen->handle();
			if (slot_handles[i] != target_handle) {
				bindless_textures.emplace_on_update(i, *chosen, sampler);
				slot_handles[i] = target_handle;
			}
		}
		for (uint32_t i = tex_count; i < last_slot_count; i++) {
			if (slot_handles[i] != 0) {
				bindless_textures.remove_tex2d_on_update(i);
				slot_handles[i] = 0;
			}
		}

		// Retain any retired wrappers on this frame's snapshot until bindless.update()
		// has replaced their descriptors on the GPU.
		for (const BoundTextureInfo &old_info : active_texture_list) {
			if (!next_vk_textures.has(old_info.vk_image)) {
				r_snapshot.keep_alive_textures.push_back(old_info.image);
			}
		}
		active_vk_textures = std::move(next_vk_textures);
		active_texture_list = std::move(next_texture_list);
		last_textures_revision = ev.textures_revision;
		last_textures_fingerprint = fp;
		last_slot_count = tex_count;
	}

	r_snapshot.bindless_needs_update = bindless_textures.dirty();
	r_snapshot.external_textures = active_texture_list;

	// Declare every external bindless texture to BOTH Godot RDG (for layout
	// transition to SHADER_READ_ONLY_OPTIMAL before our callback) AND LC
	// before_states/after_states (so LC transitions SHADER_READ_ONLY_OPTIMAL ->
	// GENERAL for bindless sampling and restores GENERAL -> SHADER_READ_ONLY_OPTIMAL
	// at the end of commit, even for newly emplaced textures!).
	for (const BoundTextureInfo &info : r_snapshot.external_textures) {
		r_snapshot.callback_resources.push_back({ info.rid, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE });
		for (uint32_t m = 0; m < info.mip_levels; m++) {
			r_snapshot.external_usages.emplace_back(
					lcompute::Argument::Texture{ info.image->handle(), m },
					VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
					VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
					VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}
	}

	return true;
}

} // namespace luisa_pt
