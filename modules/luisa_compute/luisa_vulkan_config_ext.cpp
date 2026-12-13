/**************************************************************************/
/*  luisa_vulkan_config_ext.cpp                                           */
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

#include "luisa_vulkan_config_ext.h"

#include "drivers/vulkan/rendering_device_driver_vulkan.h"
#include "servers/rendering/rendering_device.h"

// The backend DLL takes ownership and may use a different CRT from the host.
void *GodotVulkanConfigExt::operator new(size_t p_size) {
	return luisa::detail::allocator_allocate(p_size, alignof(GodotVulkanConfigExt));
}

void GodotVulkanConfigExt::operator delete(void *p_ptr) noexcept {
	luisa::detail::allocator_deallocate(p_ptr, alignof(GodotVulkanConfigExt));
}

GodotVulkanConfigExt::GodotVulkanConfigExt(RenderingDevice *p_rd) {
	driver = static_cast<RenderingDeviceDriverVulkan *>(p_rd->get_device_driver());
	const auto features = driver->get_external_enabled_features();
	external.api_version = features.api_version;
	external.instance = reinterpret_cast<VkInstance>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TOPMOST_OBJECT));
	external.physical_device = reinterpret_cast<VkPhysicalDevice>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_PHYSICAL_DEVICE));
	external.device = reinterpret_cast<VkDevice>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_LOGICAL_DEVICE));
	// All roles use the same main queue and ownership domain as the RD graph.
	const VkQueue queue = reinterpret_cast<VkQueue>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_COMMAND_QUEUE));
	const uint32_t family = uint32_t(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_QUEUE_FAMILY));
	external.graphics_queue = external.compute_queue = external.copy_queue = queue;
	external.graphics_queue_family_index = external.compute_queue_family_index = external.copy_queue_family_index = family;
	external.required_features.synchronization2 = features.synchronization2;
	external.required_features.timeline_semaphore = features.timeline_semaphore;

	auto &enabled = external.optional_features;
	enabled.bindless = features.bindless_descriptor_indexing;
	enabled.device_address = features.buffer_device_address;
	enabled.raytracing = features.ray_query && features.acceleration_structure && enabled.device_address;
	enabled.shader_float16 = features.shader_float16;
	enabled.shader_int8 = features.shader_int8;
	enabled.storage_buffer_8bit_access = features.storage_buffer_8bit_access;
	enabled.uniform_storage_buffer_8bit_access = features.uniform_storage_buffer_8bit_access;
	enabled.storage_buffer_16bit_access = features.storage_buffer_16bit_access;
	enabled.uniform_storage_buffer_16bit_access = features.uniform_storage_buffer_16bit_access;
	enabled.shader_int64 = features.shader_int64;
	enabled.shader_float64 = features.shader_float64;
	enabled.buffer_int64_atomics = features.buffer_int64_atomics;
	enabled.shared_int64_atomics = features.shared_int64_atomics;
	enabled.subgroup_extended_types = features.subgroup_extended_types;
	enabled.subgroup_size_control = features.subgroup_size_control;
	enabled.integer_dot_product = features.integer_dot_product;
	enabled.vulkan_memory_model = features.vulkan_memory_model && features.vulkan_memory_model_device_scope;
	enabled.storage_image_read_without_format = features.storage_image_read_without_format;
	enabled.storage_image_write_without_format = features.storage_image_write_without_format;
}

void GodotVulkanConfigExt::begin_inline_recording(VkCommandBuffer p_command_buffer, Usages p_before, Usages p_after) {
	DEV_ASSERT(p_command_buffer && !recording);
	recording = p_command_buffer;
	signal = {};
	before = p_before;
	after = p_after;
}

GodotVulkanConfigExt::InlineSignal GodotVulkanConfigExt::end_inline_recording() {
	recording = VK_NULL_HANDLE;
	before = {};
	after = {};
	return signal;
}

uint64_t GodotVulkanConfigExt::completed_value(VkSemaphore p_semaphore) const {
	uint64_t value = 0;
	ERR_FAIL_COND_V(!p_semaphore, 0);
	const VkResult result = vkGetSemaphoreCounterValue(external.device, p_semaphore, &value);
	if (result == VK_ERROR_DEVICE_LOST) {
		driver->on_device_lost();
	}
	ERR_FAIL_COND_V(result != VK_SUCCESS, 0);
	return value;
}

bool GodotVulkanConfigExt::sync_semaphore(VkSemaphore p_semaphore, uint64_t p_value) noexcept {
	// Luisa's retirement thread can observe device loss before the next RD fence.
	// Report the fault before delegating any failure to the backend's error handler.
	VkSemaphoreWaitInfo info = {};
	info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
	info.semaphoreCount = 1;
	info.pSemaphores = &p_semaphore;
	info.pValues = &p_value;
	const VkResult result = vkWaitSemaphores(external.device, &info, UINT64_MAX);
	if (result == VK_ERROR_DEVICE_LOST) {
		driver->on_device_lost();
	}
	return result == VK_SUCCESS;
}

bool GodotVulkanConfigExt::signal_semaphore(VkQueue p_queue, VkSemaphore p_semaphore, uint64_t p_value) noexcept {
	if (!recording) {
		return false;
	}
	DEV_ASSERT(p_queue == external.compute_queue);
	signal = { p_semaphore, p_value };
	driver->add_external_timeline_signal_semaphore(p_semaphore, p_value);
	return true;
}
