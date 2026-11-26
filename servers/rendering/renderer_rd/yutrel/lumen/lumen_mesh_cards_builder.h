/**************************************************************************/
/*  lumen_mesh_cards_builder.h                                            */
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

#include "lumen_constants.h"

#include "core/math/aabb.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"
#include "core/variant/variant.h"

namespace RendererSceneRenderImplementation {

class YutrelMaterialBridge;

struct LumenCardOBB {
	// Mesh-local center and positive half-extents along the right-handed axes.
	Vector3 origin;
	Vector3 extent;
	Vector3 axis_x;
	Vector3 axis_y;
	Vector3 axis_z;

	Vector3 rotate_local_to_card(const Vector3 &p_v) const { return Vector3(p_v.dot(axis_x), p_v.dot(axis_y), p_v.dot(axis_z)); }
	Vector3 rotate_card_to_local(const Vector3 &p_v) const { return axis_x * p_v.x + axis_y * p_v.y + axis_z * p_v.z; }
};

struct LumenCardBuildData {
	LumenCardOBB obb;
	// -X, +X, -Y, +Y, -Z, +Z. The OBB's Z axis faces outward.
	uint8_t axis_aligned_direction_index = 0;
};

struct LumenMeshCardsBuildData {
	AABB bounds;
	bool mostly_two_sided = false;
	LocalVector<LumenCardBuildData> cards;
	uint64_t content_hash = 0;
};

struct LumenMeshTriangleInput {
	Vector3 v0, v1, v2;
	bool two_sided = false;
};

struct LumenMeshCardsBuildSettings {
	uint32_t max_lumen_mesh_cards = LumenConstants::MAX_LUMEN_MESH_CARDS;
	float target_voxel_size = LumenConstants::CARD_BUILD_VOXEL_SIZE_M;
	uint32_t max_voxels_per_axis = LumenConstants::CARD_BUILD_MAX_VOXELS_PER_AXIS;
	uint32_t target_num_surfels = LumenConstants::CARD_BUILD_TARGET_SURFELS;
	float normal_threshold = LumenConstants::CARD_BUILD_NORMAL_THRESHOLD;
	float min_density = 0.2f;
	bool generate_as_if_two_sided = false;
};

class LumenMeshCardsBuilder {
public:
	static Vector3 axis_aligned_direction(uint32_t p_direction);
	static LumenMeshCardsBuildData build_from_triangles(Span<const LumenMeshTriangleInput> p_triangles, const LumenMeshCardsBuildSettings &p_settings = {});
	static LumenMeshCardsBuildData build_from_mesh(RID p_mesh, YutrelMaterialBridge &p_bridge, const LumenMeshCardsBuildSettings &p_settings = {});
	static void set_cards_from_bounds(LumenMeshCardsBuildData &r_data, bool p_cover_half_bounds);
	static void build_card_lookup(const LumenMeshCardsBuildData &p_data, uint32_t (&r_lookup)[6]);
	static PackedByteArray serialize(const LumenMeshCardsBuildData &p_data);
	static bool deserialize(const PackedByteArray &p_bytes, LumenMeshCardsBuildData &r_out);
#ifdef DEV_ENABLED
	static bool run_self_tests(String &r_report);
#endif
};

// Render-thread cache. Returned data belongs to the cache for the lifetime of the entry.
class LumenMeshCardsCache {
	struct Entry;
	HashMap<RID, Entry *> entries;
	LocalVector<Entry *> retired;
	void release_retired();

public:
	LumenMeshCardsCache() = default;
	LumenMeshCardsCache(const LumenMeshCardsCache &) = delete;
	LumenMeshCardsCache &operator=(const LumenMeshCardsCache &) = delete;
	~LumenMeshCardsCache();

	const LumenMeshCardsBuildData *get_or_build(RID p_mesh, YutrelMaterialBridge &p_bridge, const LumenMeshCardsBuildSettings &p_settings = {});
	uint64_t get_version(RID p_mesh) const;
	// Raw vertex/index buffer-region updates do not emit a mesh dependency notification.
	void invalidate(RID p_mesh);
	void erase(RID p_mesh);
	void clear();
	uint32_t get_cached_count() const { return entries.size(); }
};

} // namespace RendererSceneRenderImplementation
