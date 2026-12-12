/**************************************************************************/
/*  luisa_rd_bridge.h                                                     */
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

#pragma once

#include <luisa/backends/ext/native_resource_ext.hpp>
#include <luisa/backends/ext/vk_custom_cmd.h>

#include "servers/rendering/rendering_device.h"

class LuisaRDBridge {
	RenderingDevice *rd;
	luisa::compute::NativeResourceExt *native;

public:
	using Usage = luisa::compute::VKCustomCmd::ResourceUsage;

	LuisaRDBridge(RenderingDevice *p_rd, luisa::compute::NativeResourceExt *p_native) :
			rd(p_rd), native(p_native) {}

	template <typename T>
	luisa::compute::Buffer<T> wrap_buffer(RID p_buffer, size_t p_count) const {
		auto ptr = reinterpret_cast<void *>(rd->get_driver_resource(RD::DRIVER_RESOURCE_BUFFER, p_buffer));
		return native->create_native_buffer<T>(ptr, p_count, nullptr);
	}

	template <typename T>
	luisa::compute::Image<T> wrap_texture(RID p_texture, const RD::TextureFormat &p_format, luisa::compute::PixelStorage p_storage) const {
		auto ptr = reinterpret_cast<void *>(rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_texture));
		// Pass nullptr so LC uses the PixelFormat overload (its raw VkFormat
		// overload tags bit 31 on _format, which fails LC's UAV capability check).
		return native->create_native_image<T>(ptr, p_format.width, p_format.height, p_storage, p_format.mipmaps, nullptr);
	}

	luisa::compute::Accel wrap_tlas(RID p_tlas) const;

	// Luisa's barrier tracker dereferences backend wrapper handles. Raw Vulkan
	// handles are only used when importing the resources above.
	template <typename T>
	static Usage buffer_usage(const luisa::compute::Buffer<T> &p_buffer, RD::CallbackResourceUsage p_usage) {
		DEV_ASSERT(p_usage == RD::CALLBACK_RESOURCE_USAGE_STORAGE_BUFFER_READ || p_usage == RD::CALLBACK_RESOURCE_USAGE_STORAGE_BUFFER_READ_WRITE);
		const VkAccessFlags2 write = p_usage == RD::CALLBACK_RESOURCE_USAGE_STORAGE_BUFFER_READ_WRITE ? VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT : 0;
		return Usage(luisa::compute::Argument::Buffer{ p_buffer.handle(), 0, p_buffer.size_bytes() },
				VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | write);
	}

	template <typename T>
	static Usage texture_usage(const luisa::compute::Image<T> &p_image, RD::CallbackResourceUsage p_usage) {
		const luisa::compute::Argument::Texture texture{ p_image.handle(), 0 };
		if (p_usage == RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE) {
			return Usage(texture, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}
		DEV_ASSERT(p_usage == RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ || p_usage == RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE);
		const VkAccessFlags2 write = p_usage == RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE ? VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT : 0;
		return Usage(texture, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | write, VK_IMAGE_LAYOUT_GENERAL);
	}
};
