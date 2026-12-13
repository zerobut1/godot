/**************************************************************************/
/*  luisa_scene_bridge.h                                                  */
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

#include <luisa/runtime/bindless_array.h>
#include <luisa/runtime/buffer.h>
#include <luisa/runtime/device.h>
#include <luisa/runtime/image.h>
#include <luisa/runtime/rtx/accel.h>

#include "../luisa_rd_bridge.h"
#include "luisa_pt_types.h"

#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"

#include <memory>
#include <vector>

namespace luisa_pt {

// Zero-copy bridge from Yutrel's RayTracingScene, LightSnapshot, and IBL
// equirectangular sky into LuisaCompute Vulkan wrappers. All imported wrappers
// are reference-counted via std::shared_ptr so queued RDG callbacks keep every
// VkBuffer/VkImage/VkAccelerationStructureKHR wrapper alive until recording
// completes even if Godot reallocates a buffer or replaces a texture.
class LuisaSceneBridge {
public:
	static constexpr uint32_t MAX_BINDLESS_TEXTURES = yutrel::RayTracingScene::MAX_TEXTURES;

	struct BoundTextureInfo {
		RID rid;
		uint64_t vk_image = 0;
		uint64_t wrapper_id = 0;
		uint32_t width = 0;
		uint32_t height = 0;
		uint32_t mip_levels = 1;
		VkFormat vk_format = VK_FORMAT_UNDEFINED;
		std::shared_ptr<luisa::compute::Image<float>> image;
	};

	struct Snapshot {
		std::shared_ptr<luisa::compute::Accel> tlas;
		std::shared_ptr<luisa::compute::Buffer<LcRTVertex>> vertices;
		std::shared_ptr<luisa::compute::Buffer<LcRTVertex>> dynamic_vertices;
		std::shared_ptr<luisa::compute::Buffer<uint32_t>> indices;
		std::shared_ptr<luisa::compute::Buffer<LcRTInstance>> instances;
		std::shared_ptr<luisa::compute::Buffer<LcRTSurface>> surfaces;
		std::shared_ptr<luisa::compute::Buffer<LcMaterialData>> materials;
		std::shared_ptr<luisa::compute::Buffer<LcRTMaterialTextures>> material_textures;
		std::shared_ptr<luisa::compute::Buffer<LcDirectionalLight>> directional_lights;
		std::shared_ptr<luisa::compute::Buffer<LcLocalLight>> local_lights;
		std::shared_ptr<luisa::compute::Image<float>> sky_equirect;
		std::shared_ptr<luisa::compute::Image<float>> area_light_atlas;

		// Unique external scene textures referenced by bindless_textures for this
		// dispatch (deduplicated by VkImage).
		std::vector<BoundTextureInfo> external_textures;

		// External RIDs for RDG callback barrier declaration (deduplicated).
		LocalVector<RD::CallbackResource> callback_resources;
		// External resource usages for LC before_states / after_states.
		luisa::vector<LuisaRDBridge::Usage> external_usages;

		bool bindless_needs_update = false;
		bool has_sky = false;
		bool has_tlas = false;
	};

private:
	RD *rd = nullptr;
	luisa::compute::Device *device = nullptr;
	luisa::compute::NativeResourceExt *native = nullptr;
	LuisaRDBridge *bridge = nullptr;

	template <typename T>
	struct CachedBuffer {
		RID rid;
		uint64_t vk_handle = 0;
		size_t count = 0;
		std::shared_ptr<luisa::compute::Buffer<T>> buffer;
	};

	struct CachedImage {
		RID rid;
		uint64_t vk_handle = 0;
		uint32_t width = 0;
		uint32_t height = 0;
		uint32_t mip_levels = 1;
		RD::DataFormat format = RD::DATA_FORMAT_MAX;
		std::shared_ptr<luisa::compute::Image<float>> image;

		bool matches(RID p_rid, uint64_t p_handle, const RD::TextureFormat &p_format) const {
			return image && rid == p_rid && vk_handle == p_handle && width == p_format.width && height == p_format.height &&
					mip_levels == MAX(1u, p_format.mipmaps) && format == p_format.format;
		}
	};

	struct CachedAccel {
		RID rid;
		uint64_t vk_handle = 0;
		std::shared_ptr<luisa::compute::Accel> accel;
	};

	// Owned 1-element fallback buffers/textures so unused shader arguments remain valid.
	std::shared_ptr<luisa::compute::Buffer<LcRTVertex>> dummy_vertices;
	std::shared_ptr<luisa::compute::Buffer<uint32_t>> dummy_indices;
	std::shared_ptr<luisa::compute::Buffer<LcRTInstance>> dummy_instances;
	std::shared_ptr<luisa::compute::Buffer<LcRTSurface>> dummy_surfaces;
	std::shared_ptr<luisa::compute::Buffer<LcMaterialData>> dummy_materials;
	std::shared_ptr<luisa::compute::Buffer<LcRTMaterialTextures>> dummy_mat_textures;
	std::shared_ptr<luisa::compute::Buffer<LcDirectionalLight>> dummy_dir_lights;
	std::shared_ptr<luisa::compute::Buffer<LcLocalLight>> dummy_local_lights;
	std::shared_ptr<luisa::compute::Image<float>> dummy_sky;
	std::shared_ptr<luisa::compute::Image<float>> dummy_white;

	CachedAccel cached_tlas;
	CachedBuffer<LcRTVertex> cached_vertices;
	CachedBuffer<LcRTVertex> cached_dynamic_vertices;
	CachedBuffer<uint32_t> cached_indices;
	CachedBuffer<LcRTInstance> cached_instances;
	CachedBuffer<LcRTSurface> cached_surfaces;
	CachedBuffer<LcMaterialData> cached_materials;
	CachedBuffer<LcRTMaterialTextures> cached_mat_textures;
	CachedBuffer<LcDirectionalLight> cached_dir_lights;
	CachedBuffer<LcLocalLight> cached_local_lights;
	CachedImage cached_sky;
	CachedImage cached_area_light_atlas;

	// Bindless 2D texture heap mirroring RayTracingScene::ExportView::textures.
	luisa::compute::BindlessArray bindless_textures;
	uint64_t last_textures_revision = 0;
	uint64_t last_textures_fingerprint = 0;
	uint32_t last_slot_count = 0;
	uint64_t next_wrapper_id = 1; // 1 = dummy_white; monotonic ID prevents C++ heap ABA on recycled Texture*.
	uint64_t slot_wrapper_ids[MAX_BINDLESS_TEXTURES] = {};
	HashMap<uint64_t, BoundTextureInfo> active_vk_textures; // vk_image -> wrapper
	std::vector<BoundTextureInfo> active_texture_list;

	template <typename T>
	std::shared_ptr<luisa::compute::Buffer<T>> _wrap_or_reuse_buffer(
			RID p_rid, CachedBuffer<T> &r_cache, const std::shared_ptr<luisa::compute::Buffer<T>> &p_fallback,
			LocalVector<RD::CallbackResource> &r_cb_res, luisa::vector<LuisaRDBridge::Usage> &r_usages,
			LocalVector<uint64_t> &r_seen_buffers);

	std::shared_ptr<luisa::compute::Image<float>> _wrap_bindless_texture(RID p_rid, uint64_t p_vk_image, const RD::TextureFormat &p_fmt, VkFormat p_vk_format, uint32_t &r_mips);

public:
	LuisaSceneBridge(RD *p_rd, luisa::compute::Device *p_device, LuisaRDBridge *p_bridge);
	~LuisaSceneBridge() = default;

	bool is_valid() const { return bool(bindless_textures) && dummy_white != nullptr; }
	luisa::compute::BindlessArray &get_bindless_textures() { return bindless_textures; }

	// Release stale external VkImage wrappers BEFORE any new create_native_image()
	// call in the frame so recycled Vulkan VkImage pointers never collide in LC's
	// _native_image_states table across scene switches or viewport resizes.
	void prune_stale_images(const yutrel::RayTracingScene &p_rt_scene, RID p_sky_equirect, RID p_area_light_atlas);

	bool sync(const yutrel::RayTracingScene &p_rt_scene, const yutrel::LightSnapshot &p_lights,
			RID p_sky_equirect, Snapshot &r_snapshot);

	static VkFormat rd_data_format_to_vk_format(RD::DataFormat p_format);
};

} // namespace luisa_pt
