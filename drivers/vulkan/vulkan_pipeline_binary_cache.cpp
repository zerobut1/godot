/**************************************************************************/
/*  vulkan_pipeline_binary_cache.cpp                                      */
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

#include "vulkan_pipeline_binary_cache.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/templates/hashfuncs.h"

#include <cstring>

String VulkanPipelineBinaryCache::_key_to_hex(const VkPipelineBinaryKeyKHR &p_key) {
	const uint32_t len = MIN(p_key.keySize, uint32_t(VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR));
	return String::hex_encode_buffer(p_key.key, len);
}

String VulkanPipelineBinaryCache::_index_path(const VkPipelineBinaryKeyKHR &p_pipeline_key) const {
	return pipelines_dir.path_join(_key_to_hex(p_pipeline_key) + ".pidx");
}

String VulkanPipelineBinaryCache::_blob_path_from_hex(const String &p_bin_key_hex) const {
	return blobs_dir.path_join(p_bin_key_hex + ".pblob");
}

void VulkanPipelineBinaryCache::_remove_dir_recursive(const String &p_path) {
	Ref<DirAccess> dir = DirAccess::open(p_path);
	if (dir.is_valid()) {
		LocalVector<String> subdirs;
		LocalVector<String> files;
		dir->list_dir_begin();
		while (true) {
			String name = dir->get_next();
			if (name.is_empty()) {
				break;
			}
			if (name == "." || name == "..") {
				continue;
			}
			const String full = p_path.path_join(name);
			if (dir->current_is_dir()) {
				subdirs.push_back(full);
			} else {
				files.push_back(full);
			}
		}
		dir->list_dir_end();
		for (const String &f : files) {
			DirAccess::remove_absolute(f);
		}
		for (const String &d : subdirs) {
			_remove_dir_recursive(d);
		}
	}
	DirAccess::remove_absolute(p_path);
}

void VulkanPipelineBinaryCache::_cleanup_stale_global_dirs() {
	Ref<DirAccess> dir = DirAccess::open(root_dir);
	if (dir.is_null()) {
		return;
	}

	LocalVector<String> stale_dirs;
	dir->list_dir_begin();
	while (true) {
		String name = dir->get_next();
		if (name.is_empty()) {
			break;
		}
		if (name == "." || name == "..") {
			continue;
		}
		if (dir->current_is_dir() && name != global_key_hex) {
			stale_dirs.push_back(root_dir.path_join(name));
		}
	}
	dir->list_dir_end();

	for (const String &stale_path : stale_dirs) {
		_remove_dir_recursive(stale_path);
	}
}

void VulkanPipelineBinaryCache::_scan_existing_entries() {
	total_disk_bytes = 0;
	pipeline_entry_count = 0;
	blob_entry_count = 0;
	known_blobs.clear();

	// Clean any legacy v1 flat .pbin files in active_dir.
	{
		Ref<DirAccess> dir = DirAccess::open(active_dir);
		if (dir.is_valid()) {
			LocalVector<String> legacy_files;
			dir->list_dir_begin();
			while (true) {
				String name = dir->get_next();
				if (name.is_empty()) {
					break;
				}
				if (!dir->current_is_dir() && (name.ends_with(".pbin") || name.ends_with(".tmp"))) {
					legacy_files.push_back(active_dir.path_join(name));
				}
			}
			dir->list_dir_end();
			for (const String &f : legacy_files) {
				DirAccess::remove_absolute(f);
			}
		}
	}

	// Scan pipeline index entries.
	{
		Ref<DirAccess> dir = DirAccess::open(pipelines_dir);
		if (dir.is_valid()) {
			LocalVector<String> stale_temps;
			dir->list_dir_begin();
			while (true) {
				String name = dir->get_next();
				if (name.is_empty()) {
					break;
				}
				if (dir->current_is_dir()) {
					continue;
				}
				const String full_path = pipelines_dir.path_join(name);
				if (name.ends_with(".pidx")) {
					Ref<FileAccess> f = FileAccess::open(full_path, FileAccess::READ);
					if (f.is_valid()) {
						total_disk_bytes += f->get_length();
						pipeline_entry_count++;
					}
				} else if (name.ends_with(".tmp")) {
					stale_temps.push_back(full_path);
				}
			}
			dir->list_dir_end();
			for (const String &t : stale_temps) {
				DirAccess::remove_absolute(t);
			}
		}
	}

	// Scan deduplicated binary blobs.
	{
		Ref<DirAccess> dir = DirAccess::open(blobs_dir);
		if (dir.is_valid()) {
			LocalVector<String> stale_temps;
			dir->list_dir_begin();
			while (true) {
				String name = dir->get_next();
				if (name.is_empty()) {
					break;
				}
				if (dir->current_is_dir()) {
					continue;
				}
				const String full_path = blobs_dir.path_join(name);
				if (name.ends_with(".pblob")) {
					Ref<FileAccess> f = FileAccess::open(full_path, FileAccess::READ);
					if (f.is_valid()) {
						total_disk_bytes += f->get_length();
						blob_entry_count++;
						known_blobs.insert(name.get_basename());
					}
				} else if (name.ends_with(".tmp")) {
					stale_temps.push_back(full_path);
				}
			}
			dir->list_dir_end();
			for (const String &t : stale_temps) {
				DirAccess::remove_absolute(t);
			}
		}
	}
}

void VulkanPipelineBinaryCache::_enforce_budget_locked() {
	if (max_cache_bytes == 0 || total_disk_bytes <= max_cache_bytes) {
		return;
	}

	struct FileEntry {
		String path;
		String key_hex;
		uint64_t mtime = 0;
		uint64_t size = 0;
		bool is_blob = false;

		bool operator<(const FileEntry &p_other) const {
			return mtime < p_other.mtime;
		}
	};

	LocalVector<FileEntry> files;
	auto collect_dir = [&](const String &p_dir, const String &p_ext, bool p_is_blob) {
		Ref<DirAccess> dir = DirAccess::open(p_dir);
		if (dir.is_null()) {
			return;
		}
		dir->list_dir_begin();
		while (true) {
			String name = dir->get_next();
			if (name.is_empty()) {
				break;
			}
			if (dir->current_is_dir() || !name.ends_with(p_ext)) {
				continue;
			}
			const String full_path = p_dir.path_join(name);
			Ref<FileAccess> f = FileAccess::open(full_path, FileAccess::READ);
			if (f.is_valid()) {
				FileEntry fe;
				fe.path = full_path;
				fe.key_hex = name.get_basename();
				fe.size = f->get_length();
				fe.mtime = FileAccess::get_modified_time(full_path);
				fe.is_blob = p_is_blob;
				files.push_back(fe);
			}
		}
		dir->list_dir_end();
	};

	collect_dir(blobs_dir, ".pblob", true);
	collect_dir(pipelines_dir, ".pidx", false);
	files.sort();

	const uint64_t target_bytes = (max_cache_bytes * 4ULL) / 5ULL;
	uint64_t current_bytes = 0;
	for (const FileEntry &fe : files) {
		current_bytes += fe.size;
	}

	for (const FileEntry &fe : files) {
		if (current_bytes <= target_bytes) {
			break;
		}
		// Keep active shared dictionary blobs while evicting older per-pipeline stage blobs first.
		if (fe.is_blob && shared_handles.has(fe.key_hex)) {
			continue;
		}
		if (DirAccess::remove_absolute(fe.path) == OK) {
			current_bytes = current_bytes > fe.size ? (current_bytes - fe.size) : 0;
			if (fe.is_blob) {
				known_blobs.erase(fe.key_hex);
				if (blob_entry_count > 0) {
					blob_entry_count--;
				}
			} else if (pipeline_entry_count > 0) {
				pipeline_entry_count--;
			}
		}
	}

	total_disk_bytes = current_bytes;
}

bool VulkanPipelineBinaryCache::_write_atomic(const String &p_dst_path, const uint8_t *p_data, size_t p_size, uint64_t &r_added_bytes) {
	r_added_bytes = 0;
	const uint64_t seq = temp_file_seq.increment();
	const String tmp_path = vformat("%s.%d.%d.%d.tmp", p_dst_path, OS::get_singleton()->get_process_id(), uint64_t(Thread::get_caller_id()), seq);

	{
		Ref<FileAccess> f = FileAccess::open(tmp_path, FileAccess::WRITE);
		if (f.is_null()) {
			return false;
		}
		f->store_buffer(p_data, p_size);
		f->flush();
	}

	if (FileAccess::exists(p_dst_path)) {
		DirAccess::remove_absolute(tmp_path);
		return true;
	}

	Error rename_err = DirAccess::rename_absolute(tmp_path, p_dst_path);
	if (rename_err != OK) {
		DirAccess::remove_absolute(tmp_path);
		return FileAccess::exists(p_dst_path);
	}

	r_added_bytes = uint64_t(p_size);
	return true;
}

bool VulkanPipelineBinaryCache::initialize(const String &p_cache_root_dir, const VkPipelineBinaryKeyKHR &p_global_key, uint64_t p_max_cache_bytes) {
	MutexLock lock(cache_mutex);
	if (initialized) {
		return true;
	}
	if (p_cache_root_dir.is_empty() || p_global_key.keySize == 0 || p_global_key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) {
		return false;
	}

	String resolved_root = p_cache_root_dir;
	if (ProjectSettings::get_singleton() != nullptr) {
		resolved_root = ProjectSettings::get_singleton()->globalize_path(p_cache_root_dir);
	}
	global_key_hex = _key_to_hex(p_global_key);
	if (global_key_hex.is_empty()) {
		return false;
	}

	root_dir = resolved_root;
	active_dir = root_dir.path_join(global_key_hex);
	pipelines_dir = active_dir.path_join("pipelines");
	blobs_dir = active_dir.path_join("blobs");
	max_cache_bytes = p_max_cache_bytes;

	if (DirAccess::make_dir_recursive_absolute(pipelines_dir) != OK ||
			DirAccess::make_dir_recursive_absolute(blobs_dir) != OK) {
		return false;
	}

	_cleanup_stale_global_dirs();
	_scan_existing_entries();
	_enforce_budget_locked();

	initialized = true;
	return true;
}

void VulkanPipelineBinaryCache::shutdown(VkDevice p_device, PFN_vkDestroyPipelineBinaryKHR p_destroy_fn, const VkAllocationCallbacks *p_allocator) {
	MutexLock lock(cache_mutex);
	if (!initialized) {
		return;
	}

	const uint32_t shared_count = shared_handles.size();
	if (p_device != VK_NULL_HANDLE && p_destroy_fn != nullptr) {
		for (const KeyValue<String, VkPipelineBinaryKHR> &E : shared_handles) {
			if (E.value != VK_NULL_HANDLE) {
				p_destroy_fn(p_device, E.value, p_allocator);
			}
		}
	}
	shared_handles.clear();
	known_blobs.clear();

	print_verbose(vformat("- Vulkan Pipeline Binary Cache stats: hits=%d (%.2f ms, %d KiB), misses=%d (%.2f ms, %d KiB), fallbacks=%d, dedupSkips=%d, sharedHandleHits=%d (%d cached), on_disk=%d pipelines / %d blobs (%d KiB)",
			stats.hit_count.get(),
			double(stats.hit_time_usec.get()) / 1000.0,
			stats.bytes_loaded.get() / 1024ULL,
			stats.miss_count.get(),
			double(stats.miss_time_usec.get()) / 1000.0,
			stats.bytes_stored.get() / 1024ULL,
			stats.fallback_count.get(),
			stats.blob_dedup_skips.get(),
			stats.shared_handle_hits.get(),
			shared_count,
			pipeline_entry_count,
			blob_entry_count,
			total_disk_bytes / 1024ULL));
	initialized = false;
}

bool VulkanPipelineBinaryCache::load_index(const VkPipelineBinaryKeyKHR &p_pipeline_key, LocalVector<VkPipelineBinaryKeyKHR> &r_binary_keys) const {
	if (!initialized || p_pipeline_key.keySize == 0 || p_pipeline_key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) {
		return false;
	}

	const String path = _index_path(p_pipeline_key);
	Ref<FileAccess> f = FileAccess::open(path, FileAccess::READ);
	if (f.is_null()) {
		return false;
	}

	const uint64_t file_size = f->get_length();
	if (file_size < sizeof(IndexHeader) || file_size > 16ULL * 1024ULL) {
		f.unref();
		DirAccess::remove_absolute(path);
		return false;
	}

	IndexHeader header = {};
	if (f->get_buffer(reinterpret_cast<uint8_t *>(&header), sizeof(IndexHeader)) != sizeof(IndexHeader)) {
		f.unref();
		DirAccess::remove_absolute(path);
		return false;
	}

	constexpr size_t rec_size = sizeof(uint32_t) + VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR;
	const uint64_t expected_payload = uint64_t(header.binary_count) * rec_size;
	if (header.magic != INDEX_MAGIC ||
			header.version != FILE_VERSION ||
			header.pipeline_key_size != p_pipeline_key.keySize ||
			memcmp(header.pipeline_key, p_pipeline_key.key, p_pipeline_key.keySize) != 0 ||
			header.binary_count == 0 ||
			header.binary_count > MAX_BINARIES_PER_PIPELINE ||
			sizeof(IndexHeader) + expected_payload != file_size) {
		f.unref();
		DirAccess::remove_absolute(path);
		return false;
	}

	Vector<uint8_t> payload;
	payload.resize(expected_payload);
	if (f->get_buffer(payload.ptrw(), expected_payload) != expected_payload) {
		f.unref();
		DirAccess::remove_absolute(path);
		return false;
	}
	f.unref();

	if (hash_murmur3_buffer(payload.ptr(), payload.size()) != header.payload_hash) {
		DirAccess::remove_absolute(path);
		return false;
	}

	r_binary_keys.clear();
	r_binary_keys.reserve(header.binary_count);
	const uint8_t *cursor = payload.ptr();
	for (uint32_t i = 0; i < header.binary_count; i++) {
		VkPipelineBinaryKeyKHR key = {};
		key.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR;
		memcpy(&key.keySize, cursor, sizeof(uint32_t));
		cursor += sizeof(uint32_t);
		memcpy(key.key, cursor, VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR);
		cursor += VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR;

		if (key.keySize == 0 || key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) {
			DirAccess::remove_absolute(path);
			return false;
		}
		r_binary_keys.push_back(key);
	}

	return true;
}

bool VulkanPipelineBinaryCache::store_index(const VkPipelineBinaryKeyKHR &p_pipeline_key, const LocalVector<VkPipelineBinaryKeyKHR> &p_binary_keys) {
	if (!initialized || p_pipeline_key.keySize == 0 || p_pipeline_key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) {
		return false;
	}
	if (p_binary_keys.is_empty() || p_binary_keys.size() > MAX_BINARIES_PER_PIPELINE) {
		return false;
	}

	constexpr size_t rec_size = sizeof(uint32_t) + VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR;
	const uint64_t payload_size = uint64_t(p_binary_keys.size()) * rec_size;
	Vector<uint8_t> file_bytes;
	file_bytes.resize(sizeof(IndexHeader) + payload_size);

	uint8_t *payload_begin = file_bytes.ptrw() + sizeof(IndexHeader);
	uint8_t *cursor = payload_begin;
	for (uint32_t i = 0; i < p_binary_keys.size(); i++) {
		const uint32_t ks = p_binary_keys[i].keySize;
		if (ks == 0 || ks > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) {
			return false;
		}
		memcpy(cursor, &ks, sizeof(uint32_t));
		cursor += sizeof(uint32_t);
		memcpy(cursor, p_binary_keys[i].key, VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR);
		cursor += VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR;
	}

	IndexHeader header = {};
	header.magic = INDEX_MAGIC;
	header.version = FILE_VERSION;
	header.pipeline_key_size = p_pipeline_key.keySize;
	memcpy(header.pipeline_key, p_pipeline_key.key, p_pipeline_key.keySize);
	header.binary_count = p_binary_keys.size();
	header.payload_hash = hash_murmur3_buffer(payload_begin, payload_size);
	memcpy(file_bytes.ptrw(), &header, sizeof(IndexHeader));

	const String dst_path = _index_path(p_pipeline_key);
	uint64_t added_bytes = 0;
	MutexLock lock(cache_mutex);
	if (!_write_atomic(dst_path, file_bytes.ptr(), file_bytes.size(), added_bytes)) {
		return false;
	}
	if (added_bytes > 0) {
		total_disk_bytes += added_bytes;
		pipeline_entry_count++;
		stats.bytes_stored.add(added_bytes);
		_enforce_budget_locked();
	}
	return true;
}

void VulkanPipelineBinaryCache::evict_index(const VkPipelineBinaryKeyKHR &p_pipeline_key) {
	if (!initialized || p_pipeline_key.keySize == 0 || p_pipeline_key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) {
		return;
	}
	const String path = _index_path(p_pipeline_key);
	MutexLock lock(cache_mutex);
	Ref<FileAccess> f = FileAccess::open(path, FileAccess::READ);
	uint64_t fsize = 0;
	if (f.is_valid()) {
		fsize = f->get_length();
		f.unref();
	}
	if (DirAccess::remove_absolute(path) == OK) {
		total_disk_bytes = total_disk_bytes > fsize ? (total_disk_bytes - fsize) : 0;
		if (pipeline_entry_count > 0) {
			pipeline_entry_count--;
		}
	}
}

bool VulkanPipelineBinaryCache::has_blob(const VkPipelineBinaryKeyKHR &p_binary_key) const {
	if (!initialized || p_binary_key.keySize == 0 || p_binary_key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) {
		return false;
	}
	const String hex = _key_to_hex(p_binary_key);
	{
		MutexLock lock(cache_mutex);
		if (known_blobs.has(hex)) {
			return true;
		}
	}
	return FileAccess::exists(_blob_path_from_hex(hex));
}

bool VulkanPipelineBinaryCache::load_blob(const VkPipelineBinaryKeyKHR &p_binary_key, Vector<uint8_t> &r_data) const {
	if (!initialized || p_binary_key.keySize == 0 || p_binary_key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) {
		return false;
	}

	const String hex = _key_to_hex(p_binary_key);
	const String path = _blob_path_from_hex(hex);
	Ref<FileAccess> f = FileAccess::open(path, FileAccess::READ);
	if (f.is_null()) {
		MutexLock lock(cache_mutex);
		const_cast<HashSet<String> &>(known_blobs).erase(hex);
		return false;
	}

	const uint64_t file_size = f->get_length();
	if (file_size <= sizeof(BlobHeader) || file_size > 128ULL * 1024ULL * 1024ULL) {
		f.unref();
		DirAccess::remove_absolute(path);
		return false;
	}

	BlobHeader header = {};
	if (f->get_buffer(reinterpret_cast<uint8_t *>(&header), sizeof(BlobHeader)) != sizeof(BlobHeader)) {
		f.unref();
		DirAccess::remove_absolute(path);
		return false;
	}

	if (header.magic != BLOB_MAGIC ||
			header.version != FILE_VERSION ||
			header.binary_key_size != p_binary_key.keySize ||
			memcmp(header.binary_key, p_binary_key.key, p_binary_key.keySize) != 0 ||
			header.data_size == 0 ||
			sizeof(BlobHeader) + header.data_size != file_size) {
		f.unref();
		DirAccess::remove_absolute(path);
		return false;
	}

	r_data.resize(header.data_size);
	if (f->get_buffer(r_data.ptrw(), header.data_size) != header.data_size) {
		f.unref();
		DirAccess::remove_absolute(path);
		return false;
	}
	f.unref();

	if (hash_murmur3_buffer(r_data.ptr(), r_data.size()) != header.payload_hash) {
		DirAccess::remove_absolute(path);
		return false;
	}

	return true;
}

bool VulkanPipelineBinaryCache::store_blob(const VkPipelineBinaryKeyKHR &p_binary_key, const Vector<uint8_t> &p_data) {
	if (!initialized || p_binary_key.keySize == 0 || p_binary_key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR || p_data.is_empty()) {
		return false;
	}

	const String hex = _key_to_hex(p_binary_key);
	{
		MutexLock lock(cache_mutex);
		if (known_blobs.has(hex)) {
			stats.blob_dedup_skips.increment();
			return true;
		}
	}

	Vector<uint8_t> file_bytes;
	file_bytes.resize(sizeof(BlobHeader) + p_data.size());

	BlobHeader header = {};
	header.magic = BLOB_MAGIC;
	header.version = FILE_VERSION;
	header.binary_key_size = p_binary_key.keySize;
	memcpy(header.binary_key, p_binary_key.key, p_binary_key.keySize);
	header.data_size = uint64_t(p_data.size());
	header.payload_hash = hash_murmur3_buffer(p_data.ptr(), p_data.size());

	memcpy(file_bytes.ptrw(), &header, sizeof(BlobHeader));
	memcpy(file_bytes.ptrw() + sizeof(BlobHeader), p_data.ptr(), p_data.size());

	const String dst_path = _blob_path_from_hex(hex);
	uint64_t added_bytes = 0;
	MutexLock lock(cache_mutex);
	if (!_write_atomic(dst_path, file_bytes.ptr(), file_bytes.size(), added_bytes)) {
		return false;
	}
	known_blobs.insert(hex);
	if (added_bytes > 0) {
		total_disk_bytes += added_bytes;
		blob_entry_count++;
		stats.bytes_stored.add(added_bytes);
		_enforce_budget_locked();
	}
	return true;
}

void VulkanPipelineBinaryCache::evict_blob(const VkPipelineBinaryKeyKHR &p_binary_key) {
	if (!initialized || p_binary_key.keySize == 0 || p_binary_key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) {
		return;
	}
	const String hex = _key_to_hex(p_binary_key);
	const String path = _blob_path_from_hex(hex);
	MutexLock lock(cache_mutex);
	if (shared_handles.has(hex)) {
		return;
	}
	Ref<FileAccess> f = FileAccess::open(path, FileAccess::READ);
	uint64_t fsize = 0;
	if (f.is_valid()) {
		fsize = f->get_length();
		f.unref();
	}
	known_blobs.erase(hex);
	if (DirAccess::remove_absolute(path) == OK) {
		total_disk_bytes = total_disk_bytes > fsize ? (total_disk_bytes - fsize) : 0;
		if (blob_entry_count > 0) {
			blob_entry_count--;
		}
	}
}

VkPipelineBinaryKHR VulkanPipelineBinaryCache::get_shared_handle(const VkPipelineBinaryKeyKHR &p_binary_key) const {
	if (!initialized || p_binary_key.keySize == 0 || p_binary_key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) {
		return VK_NULL_HANDLE;
	}
	const String hex = _key_to_hex(p_binary_key);
	MutexLock lock(cache_mutex);
	const VkPipelineBinaryKHR *found = shared_handles.getptr(hex);
	if (found != nullptr && *found != VK_NULL_HANDLE) {
		stats.shared_handle_hits.increment();
		return *found;
	}
	return VK_NULL_HANDLE;
}

bool VulkanPipelineBinaryCache::try_cache_shared_handle(const VkPipelineBinaryKeyKHR &p_binary_key, VkPipelineBinaryKHR p_handle) {
	if (!initialized || p_handle == VK_NULL_HANDLE || p_binary_key.keySize == 0 || p_binary_key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) {
		return false;
	}
	const String hex = _key_to_hex(p_binary_key);
	MutexLock lock(cache_mutex);
	if (shared_handles.has(hex) || shared_handles.size() >= MAX_SHARED_HANDLES) {
		return false;
	}
	shared_handles.insert(hex, p_handle);
	return true;
}
