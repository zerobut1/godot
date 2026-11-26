/**************************************************************************/
/*  lumen_mesh_cards_disk_cache.h                                         */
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

#include "core/templates/hash_map.h"
#include "core/variant/variant.h"

namespace RendererSceneRenderImplementation {

struct LumenMeshCardsBuildData;

struct LumenMeshCardsCacheKey {
	uint64_t lo = 0;
	uint64_t hi = 0;

	bool operator==(const LumenMeshCardsCacheKey &p_other) const { return lo == p_other.lo && hi == p_other.hi; }
	bool operator!=(const LumenMeshCardsCacheKey &p_other) const { return !(*this == p_other); }
	static uint32_t hash(const LumenMeshCardsCacheKey &p_key) {
		return hash_murmur3_one_64(p_key.hi, hash_murmur3_one_64(p_key.lo));
	}
};

// Render-thread store. Workers only produce serialized LMC1 payloads.
class LumenMeshCardsDiskCache {
	HashMap<LumenMeshCardsCacheKey, PackedByteArray, LumenMeshCardsCacheKey> entries;
	String file_path;
	uint64_t algo_version = 0;
	int64_t observed_size = -1;
	uint64_t observed_mtime = 0;
	uint64_t retry_after_usec = 0;
	uint32_t pending_write_count = 0;
	bool initialized = false;
	bool enabled = false;
	bool dirty = false;

	bool use_path(const String &p_path);
	bool merge_from_disk();
	bool write_pack(const String &p_temp_path) const;

public:
	void ensure_initialized(uint64_t p_algo_version, const String &p_override_path = String());
	bool lookup(const LumenMeshCardsCacheKey &p_key, LumenMeshCardsBuildData &r_out) const;
	bool stage(const LumenMeshCardsCacheKey &p_key, const PackedByteArray &p_lmc1_bytes);
	bool flush();
	void reset_for_shutdown();

	bool is_enabled() const { return enabled; }
	const String &get_file_path() const { return file_path; }
	uint32_t get_entry_count() const { return entries.size(); }
	uint32_t get_pending_write_count() const { return pending_write_count; }
#ifdef DEV_ENABLED
	static bool run_self_tests(String &r_report);
#endif
};

} // namespace RendererSceneRenderImplementation
