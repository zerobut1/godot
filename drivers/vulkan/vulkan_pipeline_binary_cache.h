/**************************************************************************/
/*  vulkan_pipeline_binary_cache.h                                        */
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

#include "core/os/mutex.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "core/templates/safe_refcount.h"
#include "core/templates/vector.h"

#include <drivers/vulkan/godot_vulkan.h>

// Two-level deduplicated per-PSO persistent binary disk cache backed by VK_KHR_pipeline_binary:
//   <root>/<global_key_hex>/pipelines/<pipeline_key_hex>.pidx  -> list of VkPipelineBinaryKeyKHRs
//   <root>/<global_key_hex>/blobs/<binary_key_hex>.pblob       -> individual deduplicated binary blob
//
// Deduplicating by binary key collapses shared driver blobs (such as NVIDIA's 2 MiB _NVDICT_
// compression dictionary and shared vertex shader binaries) to a single disk copy and allows
// reusing live immutable VkPipelineBinaryKHR handles for large shared blobs across PSOs.
class VulkanPipelineBinaryCache {
public:
	struct Stats {
		SafeNumeric<uint64_t> hit_count;
		SafeNumeric<uint64_t> miss_count;
		SafeNumeric<uint64_t> fallback_count;
		SafeNumeric<uint64_t> hit_time_usec;
		SafeNumeric<uint64_t> miss_time_usec;
		SafeNumeric<uint64_t> bytes_loaded;
		SafeNumeric<uint64_t> bytes_stored;
		SafeNumeric<uint64_t> blob_dedup_skips;
		SafeNumeric<uint64_t> shared_handle_hits;
	};

private:
	static constexpr uint32_t INDEX_MAGIC = 0x49505459u; // 'YTPI'
	static constexpr uint32_t BLOB_MAGIC = 0x42505459u; // 'YTPB'
	static constexpr uint32_t FILE_VERSION = 2u;
	static constexpr uint32_t MAX_BINARIES_PER_PIPELINE = 64u;
	static constexpr uint64_t DEFAULT_MAX_CACHE_BYTES = 256ULL * 1024ULL * 1024ULL;
	static constexpr uint64_t SHARED_HANDLE_MIN_BYTES = 256ULL * 1024ULL;
	static constexpr uint32_t MAX_SHARED_HANDLES = 16u;

	struct IndexHeader {
		uint32_t magic = INDEX_MAGIC;
		uint32_t version = FILE_VERSION;
		uint32_t pipeline_key_size = 0;
		uint8_t pipeline_key[VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR] = {};
		uint32_t binary_count = 0;
		uint32_t payload_hash = 0;
	};

	struct BlobHeader {
		uint32_t magic = BLOB_MAGIC;
		uint32_t version = FILE_VERSION;
		uint32_t binary_key_size = 0;
		uint8_t binary_key[VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR] = {};
		uint32_t payload_hash = 0;
		uint64_t data_size = 0;
	};

	bool initialized = false;
	String root_dir;
	String active_dir;
	String pipelines_dir;
	String blobs_dir;
	String global_key_hex;
	uint64_t max_cache_bytes = DEFAULT_MAX_CACHE_BYTES;

	mutable Mutex cache_mutex;
	uint64_t total_disk_bytes = 0;
	uint32_t pipeline_entry_count = 0;
	uint32_t blob_entry_count = 0;
	HashSet<String> known_blobs;
	HashMap<String, VkPipelineBinaryKHR> shared_handles;
	SafeNumeric<uint64_t> temp_file_seq;
	mutable Stats stats;

	static String _key_to_hex(const VkPipelineBinaryKeyKHR &p_key);
	String _index_path(const VkPipelineBinaryKeyKHR &p_pipeline_key) const;
	String _blob_path_from_hex(const String &p_bin_key_hex) const;
	bool _write_atomic(const String &p_dst_path, const uint8_t *p_data, size_t p_size, uint64_t &r_added_bytes);
	void _remove_dir_recursive(const String &p_path);
	void _cleanup_stale_global_dirs();
	void _scan_existing_entries();
	void _enforce_budget_locked();

public:
	bool initialize(const String &p_cache_root_dir, const VkPipelineBinaryKeyKHR &p_global_key, uint64_t p_max_cache_bytes = DEFAULT_MAX_CACHE_BYTES);
	void shutdown(VkDevice p_device, PFN_vkDestroyPipelineBinaryKHR p_destroy_fn, const VkAllocationCallbacks *p_allocator);

	bool is_initialized() const { return initialized; }
	const String &get_active_dir() const { return active_dir; }
	const String &get_global_key_hex() const { return global_key_hex; }
	uint64_t get_disk_bytes() const { return total_disk_bytes; }
	uint32_t get_pipeline_entry_count() const { return pipeline_entry_count; }
	uint32_t get_blob_entry_count() const { return blob_entry_count; }
	Stats &get_stats() { return stats; }
	const Stats &get_stats() const { return stats; }

	bool load_index(const VkPipelineBinaryKeyKHR &p_pipeline_key, LocalVector<VkPipelineBinaryKeyKHR> &r_binary_keys) const;
	bool store_index(const VkPipelineBinaryKeyKHR &p_pipeline_key, const LocalVector<VkPipelineBinaryKeyKHR> &p_binary_keys);
	void evict_index(const VkPipelineBinaryKeyKHR &p_pipeline_key);

	bool has_blob(const VkPipelineBinaryKeyKHR &p_binary_key) const;
	bool load_blob(const VkPipelineBinaryKeyKHR &p_binary_key, Vector<uint8_t> &r_data) const;
	bool store_blob(const VkPipelineBinaryKeyKHR &p_binary_key, const Vector<uint8_t> &p_data);
	void evict_blob(const VkPipelineBinaryKeyKHR &p_binary_key);

	// Shared live immutable VkPipelineBinaryKHR handle cache for large shared blobs (e.g. driver compression dictionaries).
	static bool should_cache_shared_handle(size_t p_data_size) { return p_data_size >= SHARED_HANDLE_MIN_BYTES; }
	VkPipelineBinaryKHR get_shared_handle(const VkPipelineBinaryKeyKHR &p_binary_key) const;
	// Takes ownership of p_handle if inserted; returns true if ownership was taken, false if caller should destroy p_handle.
	bool try_cache_shared_handle(const VkPipelineBinaryKeyKHR &p_binary_key, VkPipelineBinaryKHR p_handle);
};
