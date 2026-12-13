/**************************************************************************/
/*  luisa_vulkan_config_ext.h                                             */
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

#include <luisa/backends/ext/vk_config_ext.h>

class RenderingDevice;
class RenderingDeviceDriverVulkan;

// Owned by the Luisa device. Recording scopes only live on the render thread.
class GodotVulkanConfigExt final : public luisa::compute::VulkanDeviceConfigExt {
public:
	using Usages = luisa::span<const luisa::compute::VKCustomCmd::ResourceUsage>;
	struct InlineSignal {
		VkSemaphore semaphore = VK_NULL_HANDLE;
		uint64_t value = 0;
	};

private:
	RenderingDeviceDriverVulkan *driver;
	ExternalDevice external;
	VkCommandBuffer recording = VK_NULL_HANDLE;
	InlineSignal signal;
	Usages before;
	Usages after;

public:
	explicit GodotVulkanConfigExt(RenderingDevice *p_rd);
	static void *operator new(size_t p_size);
	static void operator delete(void *p_ptr) noexcept;

	ExternalDevice create_external_device() noexcept override { return external; }
	uint32_t min_api_version() const noexcept override { return VK_API_VERSION_1_4; }
	bool load_dxc() const noexcept override { return false; }
	void init_volk(PFN_vkGetInstanceProcAddr) noexcept override {}
	void readback_vulkan_device(VkInstance, VkPhysicalDevice, VkDevice, VkAllocationCallbacks *,
			const VkPipelineCacheHeaderVersionOne &, VkQueue, VkQueue, VkQueue, uint32_t, uint32_t, uint32_t,
			IDxcCompiler3 *, IDxcLibrary *, IDxcUtils *) noexcept override {}

	void begin_inline_recording(VkCommandBuffer p_command_buffer, Usages p_before, Usages p_after);
	InlineSignal end_inline_recording();
	uint64_t completed_value(VkSemaphore p_semaphore) const;
	VkCommandBuffer borrow_command_buffer(luisa::compute::StreamTag) noexcept override { return recording; }
	bool borrowed_command_buffer_is_recording() const noexcept override { return recording != VK_NULL_HANDLE; }
	bool execute_command_buffer(VkCommandBuffer p_buffer) noexcept override { return recording && p_buffer == recording; }
	bool signal_semaphore(VkQueue p_queue, VkSemaphore p_semaphore, uint64_t p_value) noexcept override;
	bool sync_semaphore(VkSemaphore p_semaphore, uint64_t p_value) noexcept override;
	Usages before_states(uint64_t) noexcept override { return before; }
	Usages after_states(uint64_t) noexcept override { return after; }
};
