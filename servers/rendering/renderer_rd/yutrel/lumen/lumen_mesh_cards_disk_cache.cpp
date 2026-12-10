/**************************************************************************/
/*  lumen_mesh_cards_disk_cache.cpp                                       */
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

#include "lumen_mesh_cards_disk_cache.h"

#include "lumen_mesh_cards_builder.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/marshalls.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_rt_scene.h"

#include <atomic>

#ifdef WINDOWS_ENABLED
#include <windows.h>
#elif defined(UNIX_ENABLED)
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace RendererSceneRenderImplementation {

namespace {

constexpr uint32_t PACK_MAGIC = 0x50434d4c;
constexpr uint16_t PACK_VERSION = 1;
constexpr uint32_t HEADER_SIZE = 24;
constexpr uint32_t RECORD_SIZE = 24;
constexpr uint32_t MAX_PAYLOAD = 65536;
constexpr uint64_t FNV_OFFSET = UINT64_C(14695981039346656037);

bool cache_allowed() {
	ProjectSettings *settings = ProjectSettings::get_singleton();
	return OS::get_singleton()->get_environment("YUTREL_LUMEN_DISABLE_DISK_CACHE") != "1" &&
			(!settings || bool(settings->get_setting("rendering/yutrel/lumen/mesh_cards_disk_cache", true)));
}

uint32_t record_hash(const uint8_t *p_prefix, const PackedByteArray &p_payload) {
	uint64_t hash = rt_hash_bytes(FNV_OFFSET, p_prefix, 20);
	hash = rt_hash_bytes(hash, p_payload.ptr(), p_payload.size());
	return uint32_t(hash ^ (hash >> 32));
}

String temp_path(const String &p_path) {
	static std::atomic<uint64_t> sequence{ 0 };
	return vformat("%s.%d.%d.tmp", p_path, OS::get_singleton()->get_process_id(), sequence.fetch_add(1, std::memory_order_relaxed));
}

#ifdef WINDOWS_ENABLED
Char16String windows_path(const String &p_absolute) {
	String path = p_absolute.simplify_path().replace_char('/', '\\');
	if (!path.begins_with(R"(\\?\)")) {
		path = p_absolute.is_network_share_path() ? R"(\\?\UNC\)" + path.substr(2) : R"(\\?\)" + path;
	}
	return path.utf16();
}
#endif

// Hold the writer lock across both the merge and the replacement. The OS releases
// it even if the writer dies. Readers only ever open a complete pack.
class PackWriteLock {
#ifdef WINDOWS_ENABLED
	HANDLE handle = INVALID_HANDLE_VALUE;
#elif defined(UNIX_ENABLED)
	int fd = -1;
#endif

public:
	bool acquire(const String &p_path) {
#ifdef WINDOWS_ENABLED
		// FILE_FLAG_DELETE_ON_CLOSE requires the Win32 DELETE standard right (0x00010000),
		// which Godot headers undefine as a macro.
		constexpr DWORD access_delete = 0x00010000UL;
		const Char16String path = windows_path(p_path + ".lock");
		handle = CreateFileW((LPCWSTR)path.get_data(), GENERIC_WRITE | access_delete, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
		return handle != INVALID_HANDLE_VALUE;
#elif defined(UNIX_ENABLED)
		fd = ::open(p_path.get_base_dir().utf8().get_data(), O_RDONLY | O_CLOEXEC);
		return fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0;
#else
		return false;
#endif
	}
	~PackWriteLock() {
#ifdef WINDOWS_ENABLED
		if (handle != INVALID_HANDLE_VALUE) {
			CloseHandle(handle);
		}
#elif defined(UNIX_ENABLED)
		if (fd >= 0) {
			::close(fd);
		}
#endif
	}
};

bool replace_pack(const String &p_temp, const String &p_path) {
#ifdef WINDOWS_ENABLED
	// DirAccessWindows::rename unlinks an existing destination before moving.
	return MoveFileExW((LPCWSTR)windows_path(p_temp).get_data(), (LPCWSTR)windows_path(p_path).get_data(),
				   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
	return DirAccess::create_for_path(p_path)->rename(p_temp, p_path) == OK;
#endif
}

} // namespace

bool LumenMeshCardsDiskCache::use_path(const String &p_path) {
	const String parent = p_path.get_base_dir();
	if (!DirAccess::dir_exists_absolute(parent) && DirAccess::make_dir_recursive_absolute(parent) != OK) {
		return false;
	}
	Ref<DirAccess> dir = DirAccess::open(parent);
	if (dir.is_null()) {
		return false;
	}
	const String path = dir->get_current_dir().path_join(p_path.get_file());
	if (FileAccess::exists(path) && FileAccess::get_read_only_attribute(path)) {
		return false;
	}
	const String probe = temp_path(path);
	Ref<FileAccess> file = FileAccess::open(probe, FileAccess::WRITE_READ);
	if (file.is_null()) {
		return false;
	}
	file.unref();
	if (DirAccess::remove_absolute(probe) != OK) {
		return false;
	}
	file_path = path;
	if (!merge_from_disk()) {
		file_path = String();
		return false;
	}
	return true;
}

void LumenMeshCardsDiskCache::ensure_initialized(uint64_t p_algo_version, const String &p_override_path) {
	if (initialized) {
		return;
	}
	initialized = true;
	if (!cache_allowed()) {
		return;
	}
	algo_version = p_algo_version;
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (!p_override_path.is_empty()) {
		enabled = use_path(settings ? settings->globalize_path(p_override_path) : p_override_path);
		return;
	}
	const String relative = "yutrel/lumen_mesh_cards/cards_v1.pack";
	if (settings && !settings->get_resource_path().is_empty()) {
		enabled = use_path(settings->globalize_path(settings->get_project_data_path().path_join(relative)));
	}
	const String user_dir = OS::get_singleton()->get_user_data_dir();
	if (!enabled && !user_dir.is_empty()) {
		enabled = use_path(user_dir.path_join(relative));
	}
}

bool LumenMeshCardsDiskCache::merge_from_disk() {
	Error err;
	Ref<FileAccess> file = FileAccess::open(file_path, FileAccess::READ, &err);
	if (file.is_null()) {
		return err == ERR_FILE_NOT_FOUND;
	}
	const int64_t size = file->get_length();
	const uint64_t mtime = FileAccess::get_modified_time(file_path);
	if (size == observed_size && mtime == observed_mtime) {
		return true;
	}
	uint8_t header[HEADER_SIZE];
	if (size >= HEADER_SIZE && file->get_buffer(header, HEADER_SIZE) == HEADER_SIZE &&
			decode_uint32(header) == PACK_MAGIC && decode_uint16(header + 4) == PACK_VERSION &&
			header[6] == sizeof(real_t) && header[7] == 0 && decode_uint64(header + 8) == algo_version &&
			decode_uint64(header + 16) == rt_hash_bytes(FNV_OFFSET, header, 16)) {
		int64_t remaining = size - HEADER_SIZE;
		while (remaining > 0) {
			uint8_t prefix[RECORD_SIZE];
			if (remaining < RECORD_SIZE || file->get_buffer(prefix, RECORD_SIZE) != RECORD_SIZE) {
				break;
			}
			const uint32_t length = decode_uint32(prefix + 16);
			if (length == 0 || length > MAX_PAYLOAD || length > remaining - RECORD_SIZE) {
				break;
			}
			PackedByteArray payload;
			payload.resize(length);
			if (file->get_buffer(payload.ptrw(), length) != length || decode_uint32(prefix + 20) != record_hash(prefix, payload)) {
				break;
			}
			const LumenMeshCardsCacheKey key{ decode_uint64(prefix), decode_uint64(prefix + 8) };
			if (!entries.has(key)) {
				entries.insert(key, std::move(payload));
			}
			remaining -= RECORD_SIZE + length;
		}
		if (remaining && (file->get_error() == OK || file->get_error() == ERR_FILE_EOF)) {
			WARN_PRINT("Lumen: Dropping corrupt Mesh Cards pack tail in " + file_path);
			dirty = true;
		}
	}
	if (file->get_error() != OK && file->get_error() != ERR_FILE_EOF) {
		return false;
	}
	observed_size = size;
	observed_mtime = mtime;
	return true;
}

bool LumenMeshCardsDiskCache::lookup(const LumenMeshCardsCacheKey &p_key, LumenMeshCardsBuildData &r_out) const {
	const PackedByteArray *bytes = entries.getptr(p_key);
	return bytes && LumenMeshCardsBuilder::deserialize(*bytes, r_out);
}

bool LumenMeshCardsDiskCache::stage(const LumenMeshCardsCacheKey &p_key, const PackedByteArray &p_lmc1_bytes) {
	if (!enabled || p_lmc1_bytes.is_empty() || p_lmc1_bytes.size() > MAX_PAYLOAD) {
		return false;
	}
	if (const PackedByteArray *old = entries.getptr(p_key)) {
		// A valid pack checksum alone does not guarantee a valid LMC1 payload.
		LumenMeshCardsBuildData existing;
		if (*old == p_lmc1_bytes || LumenMeshCardsBuilder::deserialize(*old, existing)) {
			return false;
		}
	}
	entries.insert(p_key, p_lmc1_bytes);
	++pending_write_count;
	dirty = true;
	return true;
}

bool LumenMeshCardsDiskCache::write_pack(const String &p_temp_path) const {
	Ref<FileAccess> file = FileAccess::open(p_temp_path, FileAccess::WRITE_READ);
	if (file.is_null()) {
		return false;
	}
	uint8_t header[HEADER_SIZE] = {};
	encode_uint32(PACK_MAGIC, header);
	encode_uint16(PACK_VERSION, header + 4);
	header[6] = sizeof(real_t);
	encode_uint64(algo_version, header + 8);
	encode_uint64(rt_hash_bytes(FNV_OFFSET, header, 16), header + 16);
	if (!file->store_buffer(header, HEADER_SIZE)) {
		return false;
	}
	uint64_t size = HEADER_SIZE;
	for (const KeyValue<LumenMeshCardsCacheKey, PackedByteArray> &record : entries) {
		uint8_t prefix[RECORD_SIZE];
		encode_uint64(record.key.lo, prefix);
		encode_uint64(record.key.hi, prefix + 8);
		encode_uint32(uint32_t(record.value.size()), prefix + 16);
		encode_uint32(record_hash(prefix, record.value), prefix + 20);
		if (!file->store_buffer(prefix, RECORD_SIZE) || !file->store_buffer(record.value)) {
			return false;
		}
		size += RECORD_SIZE + record.value.size();
	}
	file->flush();
	return file->get_error() == OK && file->get_length() == size;
}

bool LumenMeshCardsDiskCache::flush() {
	if (!enabled || !dirty || file_path.is_empty()) {
		return true;
	}
	const uint64_t now = OS::get_singleton()->get_ticks_usec();
	if (now < retry_after_usec) {
		return false;
	}
	PackWriteLock lock;
	retry_after_usec = now + 1000000;
	if (!lock.acquire(file_path) || !merge_from_disk()) {
		return false;
	}
	const String temp = temp_path(file_path);
	if (!write_pack(temp) || !replace_pack(temp, file_path)) {
		DirAccess::remove_absolute(temp);
		return false;
	}
	observed_size = FileAccess::get_size(file_path);
	observed_mtime = FileAccess::get_modified_time(file_path);
	dirty = false;
	pending_write_count = 0;
	retry_after_usec = 0;
	return true;
}

void LumenMeshCardsDiskCache::reset_for_shutdown() {
	retry_after_usec = 0;
	flush();
	entries.clear();
	enabled = false;
	dirty = false;
	pending_write_count = 0;
}

#ifdef DEV_ENABLED
bool LumenMeshCardsDiskCache::run_self_tests(String &r_report) {
	if (!cache_allowed()) {
		r_report = "disk pack disabled";
		return true;
	}
	Error err;
	Ref<DirAccess> dir = DirAccess::create_temp("lumen-mesh-cards", false, &err);
	if (dir.is_null()) {
		r_report = "Could not create temporary pack directory";
		return false;
	}
	const String path = dir->get_current_dir().path_join("cards_v1.pack");
	const uint64_t version = LumenMeshCardsBuilder::CACHE_ALGO_VERSION;
	const LumenMeshCardsCacheKey first{ 1, 2 }, second{ 1, 3 }, third{ 4, 2 };
	LumenMeshCardsBuildData data;
	data.bounds = AABB(Vector3(), Vector3(2, 3, 4));
	LumenMeshCardsBuilder::set_cards_from_bounds(data, false);
	const PackedByteArray payload = LumenMeshCardsBuilder::serialize(data);
	const PackedByteArray empty = LumenMeshCardsBuilder::serialize({});
	LumenMeshCardsDiskCache writer;
	writer.ensure_initialized(version, path);
	if (!writer.stage(first, payload) || writer.stage(first, payload) || !writer.flush()) {
		r_report = "Pack staging or initial write";
		return false;
	}
	LumenMeshCardsDiskCache reader;
	reader.ensure_initialized(version, path);
	if (reader.get_entry_count() != 1 || !reader.lookup(first, data) || LumenMeshCardsBuilder::serialize(data) != payload) {
		r_report = "Pack round-trip";
		return false;
	}

	// Append a complete record with a bad checksum after the known-good prefix.
	Ref<FileAccess> file = FileAccess::open(path, FileAccess::READ_WRITE);
	if (file.is_null()) {
		r_report = "Opening pack corruption fixture";
		return false;
	}
	file->seek(HEADER_SIZE);
	PackedByteArray tail = file->get_buffer(RECORD_SIZE + payload.size());
	if (tail.size() != RECORD_SIZE + payload.size()) {
		r_report = "Reading pack corruption fixture";
		return false;
	}
	tail.ptrw()[20] ^= 1;
	file->seek_end();
	if (!file->store_buffer(tail)) {
		r_report = "Writing pack corruption fixture";
		return false;
	}
	file.unref();
	LumenMeshCardsDiskCache recovered;
	recovered.ensure_initialized(version, path);
	if (recovered.get_entry_count() != 1 || !recovered.lookup(first, data) || !recovered.flush() ||
			FileAccess::get_size(path) != HEADER_SIZE + RECORD_SIZE + payload.size()) {
		r_report = "Corrupt pack tail recovery";
		return false;
	}
	LumenMeshCardsDiskCache incompatible;
	incompatible.ensure_initialized(version + 1, path);
	if (!incompatible.is_enabled() || incompatible.get_entry_count() || incompatible.lookup(first, data)) {
		r_report = "Incompatible pack algorithm version";
		return false;
	}
	// Both writers observed only the first key. Each must retain the other's addition.
	if (!writer.stage(second, empty) || !reader.stage(third, payload) || !writer.flush() || !reader.flush()) {
		r_report = "External pack merge write";
		return false;
	}
	LumenMeshCardsDiskCache merged;
	merged.ensure_initialized(version, path);
	if (merged.get_entry_count() != 3 || !merged.lookup(first, data) || !merged.lookup(second, data) ||
			LumenMeshCardsBuilder::serialize(data) != empty || !merged.lookup(third, data)) {
		r_report = "External pack merge lost a record";
		return false;
	}
	r_report = "disk pack round-trip, tail recovery, versioning and external merge";
	return true;
}
#endif

} // namespace RendererSceneRenderImplementation
