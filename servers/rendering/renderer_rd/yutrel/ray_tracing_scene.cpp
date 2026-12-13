/**************************************************************************/
/*  ray_tracing_scene.cpp                                                 */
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

#include "ray_tracing_scene.h"

#include "geometry_pool.h"
#include "passes/skinning_pass.h"

#include "core/io/marshalls.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_scene_cull.h"
#include "servers/rendering/renderer_viewport.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_globals.h"

#include <algorithm>

namespace yutrel {

bool RayTracingScene::is_supported(uint32_t p_pass_textures) {
	RD *rd = RD::get_singleton();
	return rd->has_feature(RD::SUPPORTS_RAY_QUERY) &&
			rd->has_feature(RD::SUPPORTS_SAMPLED_IMAGE_ARRAY_NON_UNIFORM_INDEXING) &&
			rd->limit_get(RD::LIMIT_MAX_TEXTURES_PER_SHADER_STAGE) >= MAX_TEXTURES + p_pass_textures &&
			rd->limit_get(RD::LIMIT_MAX_TEXTURES_PER_UNIFORM_SET) >= MAX_TEXTURES;
}

RID RayTracingScene::get_scenario(const RenderDataRD &p_data) {
	for (const RendererViewport::Viewport *viewport : RSG::viewport->active_viewports) {
		if (viewport->render_buffers.ptr() == p_data.render_buffers.ptr()) {
			return viewport->scenario;
		}
	}
	return RID();
}

namespace {

constexpr uint32_t SCENE_LAYER_MASK = (1u << 20) - 1;

// Mix each dense index into its contribution so equal records in different
// positions don't cancel. XOR lets a refit replace just the changed terms.
uint64_t instance_hash(uint32_t p_index, const RTInstance &p_record, uint64_t p_pose_revision) {
	const uint64_t seed = hash64_murmur3_64(p_index, UINT64_C(0x9e3779b97f4a7c15));
	return hash64_murmur3_64(rt_hash_bytes(seed, &p_record, sizeof(p_record)), p_pose_revision);
}

void store_instance_transform(RTInstance &r_record, const Transform3D &p_transform, real_t p_det) {
	r_record.flags = (r_record.flags & ~1u) | uint32_t(p_det < 0);
	const Basis normal = p_transform.basis.inverse().transposed();
	RendererRD::MaterialStorage::store_transform_transposed_3x4(p_transform, r_record.model[0]);
	for (int row = 0; row < 3; ++row) {
		for (int col = 0; col < 3; ++col) {
			r_record.normal[row][col] = normal[row][col];
		}
	}
}

struct SceneInstance {
	const RenderGeometryInstanceBase *geometry;
	bool shadows_only;
	bool casts_shadow = true;
	bool double_sided_shadow = false;

	bool operator<(const SceneInstance &p_other) const { return geometry < p_other.geometry; }
};

// A camera's raster draw list omits off-screen reflectors, emitters and occluders.
void collect_instances(const RenderDataRD &p_data, RID p_scenario, LocalVector<SceneInstance> &result) {
	result.clear();
	const auto *scenario = RendererSceneCull::singleton->scenario_owner.get_or_null(p_scenario);
	if (scenario) {
		using CullInstanceData = RendererSceneCull::InstanceData;
		const uint32_t layers = p_data.scene_data->camera_visible_layers & SCENE_LAYER_MASK;
		for (uint32_t i = 0; i < scenario->instance_data.size(); i++) {
			const CullInstanceData &data = scenario->instance_data[i];
			const uint32_t btype = data.flags & CullInstanceData::FLAG_BASE_TYPE_MASK;
			if ((btype != RSE::INSTANCE_MESH && btype != RSE::INSTANCE_MULTIMESH) || !(data.layer_mask & layers) || !data.instance->visible) {
				continue;
			}
			const uint32_t visibility = data.flags & (CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_NEEDS_CHECK | CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_FADE_CHILDREN);
			if (visibility == CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN || visibility == CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN_CLOSE_RANGE) {
				continue;
			}
			const auto *geom = static_cast<const RenderGeometryInstanceBase *>(data.instance_geometry);
			const bool double_sided_shadow = geom && geom->data && geom->data->cast_double_sided_shadows;
			result.push_back({ geom, bool(data.flags & CullInstanceData::FLAG_CAST_SHADOWS_ONLY), bool(data.flags & CullInstanceData::FLAG_CAST_SHADOWS), double_sided_shadow });
		}
		return;
	}
	// Preview renders can supply a draw list without an associated viewport scenario.
	if (p_data.instances) {
		for (uint32_t i = 0; i < p_data.instances->size(); i++) {
			const auto *geom = static_cast<const RenderGeometryInstanceBase *>((*p_data.instances)[i]);
			const bool double_sided_shadow = geom && geom->data && geom->data->cast_double_sided_shadows;
			result.push_back({ geom, false, true, double_sided_shadow });
		}
	}
}

struct RTMaterials {
	LocalVector<MaterialData> material_records;
	LocalVector<uint32_t> possible_shading_models;
	LocalVector<uint64_t> material_hashes;
	LocalVector<RTMaterialTextures> texture_records;
	HashMap<RID, int> material_ids;
	HashMap<RID, uint32_t> texture_ids;
	LocalVector<RID> table;

	void reset(RID p_white) {
		material_records.clear();
		possible_shading_models.clear();
		material_hashes.clear();
		texture_records.clear();
		material_ids.clear();
		texture_ids.clear();
		table.clear();
		table.push_back(p_white);
		texture_ids.insert(p_white, 0);
	}

	int resolve(MaterialSystem &p_bridge, RID p_material) {
		if (const int *id = material_ids.getptr(p_material)) {
			return *id;
		}
		MaterialSystem::Material mat;
		int id = -1;
		if (p_bridge.get_material(p_material, mat) && !mat.is_decal() && (!mat.is_forward() || mat.render_config.cast_shadow)) {
			id = material_records.size();
			material_records.push_back(mat.data);
			possible_shading_models.push_back(mat.possible_shading_models);
			uint64_t hash = rt_hash_bytes(5381, &mat.data, sizeof(mat.data));
			if (mat.custom_shader_rid.is_valid()) {
				hash = hash_djb2_one_64(p_material.get_id(), hash);
				hash = hash_djb2_one_64(mat.revision, hash);
			}
			RTMaterialTextures slots = {};
			for (int slot = 0; slot < MaterialSystem::TEXTURE_COUNT; slot++) {
				const RID texture = mat.textures[slot];
				hash = hash_djb2_one_64(texture.get_id(), hash);
				if (const uint32_t *index = texture_ids.getptr(texture)) {
					slots.slots[slot] = *index;
				} else if (table.size() < RayTracingScene::MAX_TEXTURES) {
					slots.slots[slot] = table.size();
					texture_ids.insert(texture, table.size());
					table.push_back(texture);
				} else {
					WARN_PRINT_ONCE("Yutrel RT texture table exceeded 2048 entries. Using white for excess textures.");
					hash = hash_djb2_one_64(table[0].get_id(), hash);
				}
			}
			material_hashes.push_back(hash);
			texture_records.push_back(slots);
		}
		material_ids.insert(p_material, id);
		return id;
	}
};

} // namespace

RTGeometryHash::RTGeometryHash(uint32_t p_triangle_count) {
	uint8_t bytes[4];
	encode_uint32(p_triangle_count, bytes);
	append(bytes, sizeof(bytes));
}

void RTGeometryHash::add_position(const Vector3 &p_position) {
	uint8_t bytes[12];
	for (int axis = 0; axis < 3; ++axis) {
		const float value = float(p_position[axis]);
		encode_float(value == 0.0f ? 0.0f : value, bytes + 4 * axis);
	}
	append(bytes, sizeof(bytes));
}

struct RayTracingScene::MeshEntry {
	LocalVector<MeshGeometryView::Surface> surfaces;
	LocalVector<uint8_t> surface_default_opaque;
	LocalVector<RTVertex> vertices;
	LocalVector<uint32_t> indices;
	AABB local_aabb;
	RID vertex_buffer, index_buffer, blas;
	RayTracingScene *owner = nullptr;
	DependencyTracker dependency;
	bool dirty = false;

	bool build(RID p_mesh, RayTracingScene *p_owner, const RenderGeometryInstanceBase &p_seed_instance, MaterialSystem &p_bridge) {
		auto *storage = RendererRD::MeshStorage::get_singleton();
		owner = p_owner;
		dependency.userdata = this;
		dependency.changed_callback = [](Dependency::DependencyChangedNotification p_change, DependencyTracker *p_tracker) {
			MeshEntry *entry = static_cast<MeshEntry *>(p_tracker->userdata);
			if (p_change == Dependency::DEPENDENCY_CHANGED_MESH) {
				entry->dirty = true;
				if (entry->owner) {
					entry->owner->_invalidate_all_scenarios();
				}
			} else if (p_change == Dependency::DEPENDENCY_CHANGED_MATERIAL) {
				if (entry->owner) {
					entry->owner->_invalidate_all_scenarios();
				}
			}
		};
		dependency.deleted_callback = [](const RID &p_rid, DependencyTracker *p_tracker) {
			MeshEntry *entry = static_cast<MeshEntry *>(p_tracker->userdata);
			if (entry->owner) {
				entry->owner->_mark_mesh_deleted(p_rid);
			}
		};
		dependency.update_dependency(storage->mesh_get_dependency(p_mesh));

		for (int i = 0; i < storage->mesh_get_surface_count(p_mesh); i++) {
			void *surface = storage->mesh_get_surface(p_mesh, uint32_t(i));
			const uint64_t format = storage->mesh_surface_get_format(surface);
			constexpr uint64_t required = RSE::ARRAY_FORMAT_VERTEX;
			constexpr uint64_t unsupported = RSE::ARRAY_FLAG_USE_2D_VERTICES;
			if ((format & required) != required || (format & unsupported) || storage->mesh_surface_get_primitive(surface) != RSE::PRIMITIVE_TRIANGLES) {
				continue;
			}
			const auto sd = static_cast<const RendererRD::MeshStorage *>(storage)->mesh_get_surface(p_mesh, i);
			const uint32_t count = sd.index_count ? sd.index_count : sd.vertex_count;
			if (!count || count % 3) {
				continue;
			}
			// The engine decoder handles both packed TBN encodings, UV scale, UNORM colors and index widths.
			const Array arrays = RS::get_singleton()->mesh_create_arrays_from_surface_data(sd);
			ERR_FAIL_COND_V(arrays.size() != RSE::ARRAY_MAX, false);
			const bool has_normal = (format & RSE::ARRAY_FORMAT_NORMAL) != 0;
			const bool has_tangent = has_normal && ((format & RSE::ARRAY_FORMAT_TANGENT) != 0);
			const PackedVector3Array positions = arrays[RSE::ARRAY_VERTEX];
			const PackedVector3Array normals = has_normal ? PackedVector3Array(arrays[RSE::ARRAY_NORMAL]) : PackedVector3Array();
			const PackedFloat32Array tangents = has_tangent ? PackedFloat32Array(arrays[RSE::ARRAY_TANGENT]) : PackedFloat32Array();
			const PackedColorArray colors = arrays[RSE::ARRAY_COLOR];
			const PackedVector2Array uvs = arrays[RSE::ARRAY_TEX_UV];
			const PackedInt32Array triangle_indices = arrays[RSE::ARRAY_INDEX];
			const uint32_t first_vertex = vertices.size();
			const uint32_t first_index = indices.size();
			RTGeometryHash geometry_hash(count / 3);
			for (uint32_t j = 0; j < sd.vertex_count; j++) {
				RTVertex vertex = {};
				const Vector3 normal = (j < uint32_t(normals.size())) ? normals[j] : Vector3(0.0f, 1.0f, 0.0f);
				for (int axis = 0; axis < 3; axis++) {
					vertex.position[axis] = positions[j][axis];
					vertex.normal[axis] = normal[axis];
				}
				if (has_tangent && (j * 4 + 3 < uint32_t(tangents.size()))) {
					memcpy(vertex.tangent, tangents.ptr() + j * 4, sizeof(vertex.tangent));
				}
				const Color color = colors.is_empty() ? Color(1, 1, 1, 1) : colors[j];
				memcpy(vertex.color, color.as_float4_buffer(), sizeof(vertex.color));
				if (!uvs.is_empty()) {
					vertex.u = uvs[j].x;
					vertex.v = uvs[j].y;
				}
				vertices.push_back(vertex);
			}
			for (uint32_t j = 0; j < count; j++) {
				const uint32_t index = triangle_indices.is_empty() ? j : uint32_t(triangle_indices[j]);
				ERR_FAIL_UNSIGNED_INDEX_V(index, sd.vertex_count, false);
				if (indices.is_empty()) {
					local_aabb.position = positions[index];
				} else {
					local_aabb.expand_to(positions[index]);
				}
				indices.push_back(index);
				geometry_hash.add_position(positions[index]);
			}
			surfaces.push_back({ i, first_index, count, geometry_hash.lo, geometry_hash.hi, first_vertex, sd.vertex_count });
		}
		if (surfaces.is_empty()) {
			return true;
		}

		RD *rd = RD::get_singleton();
		const BitField<RD::BufferCreationBits> usage = RD::BUFFER_CREATION_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT | RD::BUFFER_CREATION_DEVICE_ADDRESS_BIT;
		{
			const ScopedGpuLabel upload_label("Yutrel RT BLAS Index Upload", Color(0.45, 0.55, 0.75));
			index_buffer = rd->index_buffer_create(indices.size(), RD::INDEX_BUFFER_FORMAT_UINT32, { reinterpret_cast<const uint8_t *>(indices.ptr()), indices.size() * sizeof(uint32_t) }, false, usage);
		}
		ERR_FAIL_COND_V(index_buffer.is_null(), false);
		rd->set_resource_name(index_buffer, "Yutrel BLAS Indices");
		surface_default_opaque.clear();
		surface_default_opaque.reserve(surfaces.size());
		MaterialSystem::Material surface_mat;
		for (const MeshGeometryView::Surface &s : surfaces) {
			bool default_opaque = false;
			if (p_bridge.get_material(MaterialSystem::get_surface_material(p_seed_instance, p_mesh, s.mesh_surface), surface_mat) &&
					!surface_mat.is_decal() && (!surface_mat.is_forward() || surface_mat.render_config.cast_shadow)) {
				const uint32_t mat_flags = surface_mat.data.flags;
				default_opaque = (mat_flags & (MaterialData::TRANSPARENT | MaterialData::ALPHA_SCISSOR | MaterialData::CULL_FRONT)) == 0;
			}
			surface_default_opaque.push_back(default_opaque ? 1 : 0);
		}
		return true;
	}

	bool ensure_static_blas() {
		if (blas.is_valid() || surfaces.is_empty()) {
			return true;
		}
		RD *rd = RD::get_singleton();
		const BitField<RD::BufferCreationBits> usage = RD::BUFFER_CREATION_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT | RD::BUFFER_CREATION_DEVICE_ADDRESS_BIT;
		if (vertex_buffer.is_null()) {
			const uint32_t vertex_bytes = vertices.size() * sizeof(RTVertex);
			const ScopedGpuLabel upload_label("Yutrel RT BLAS Vertex Upload", Color(0.45, 0.55, 0.75));
			vertex_buffer = rd->vertex_buffer_create(vertex_bytes, { reinterpret_cast<const uint8_t *>(vertices.ptr()), vertex_bytes }, usage);
			ERR_FAIL_COND_V(vertex_buffer.is_null(), false);
			rd->set_resource_name(vertex_buffer, "Yutrel BLAS Vertices");
		}
		LocalVector<RD::AccelerationStructureGeometry> geometries;
		geometries.reserve(surfaces.size());
		for (uint32_t si = 0; si < surfaces.size(); ++si) {
			const MeshGeometryView::Surface &s = surfaces[si];
			RD::AccelerationStructureGeometry geometry;
			geometry.vertex_buffer = vertex_buffer;
			geometry.vertex_offset = s.first_vertex * sizeof(RTVertex);
			geometry.vertex_stride = sizeof(RTVertex);
			geometry.vertex_format = RD::DATA_FORMAT_R32G32B32_SFLOAT;
			geometry.vertex_count = s.vertex_count;
			geometry.index_buffer = index_buffer;
			geometry.index_offset = s.first_index * sizeof(uint32_t);
			geometry.index_count = s.index_count;
			if (si < surface_default_opaque.size() && surface_default_opaque[si] != 0) {
				geometry.flags.set_flag(RD::ACCELERATION_STRUCTURE_GEOMETRY_OPAQUE_BIT);
			}
			geometries.push_back(geometry);
		}
		blas = rd->blas_create(geometries, RD::ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT);
		ERR_FAIL_COND_V(blas.is_null(), false);
		rd->set_resource_name(blas, "Yutrel Mesh BLAS");
		const ScopedGpuLabel blas_label("Yutrel RT BLAS Build", Color(0.45, 0.55, 0.75));
		return rd->blas_build(blas) == OK;
	}

	~MeshEntry() {
		for (RID rid : { blas, index_buffer, vertex_buffer }) {
			if (rid.is_valid()) {
				RD::get_singleton()->free_rid(rid);
			}
		}
	}
};

bool RayTracingScene::get_mesh_geometry(RID p_mesh, MeshGeometryView &r_view) const {
	MeshEntry *const *entry = meshes.getptr(p_mesh);
	if (!entry) {
		r_view = {};
		return false;
	}
	const MeshEntry &mesh = **entry;
	r_view = { { mesh.surfaces.ptr(), mesh.surfaces.size() }, { mesh.vertices.ptr(), mesh.vertices.size() }, { mesh.indices.ptr(), mesh.indices.size() } };
	return true;
}

// Plan against the last published scene. A failed GPU update can retry with the same
// slot IDs, generations and delta, including when switching between viewport worlds.
struct RayTracingScene::InstanceUpdate {
	LocalVector<SceneInstanceSnapshot> active;
	LocalVector<bool> retained;
	SceneDelta delta;
	uint32_t remaining_free = 0;
	uint32_t slot_count = 0;

	bool assign_slots(const ScenarioState &p_state) {
		const auto &previous = p_state.snapshot.instances;
		if (delta.full_reset) {
			slot_count = 0;
			remaining_free = 0;
			const uint32_t next_gen = p_state.reset_generation + 1;
			for (SceneInstanceSnapshot &item : active) {
				ERR_FAIL_COND_V_MSG(slot_count >= (1u << 24), false, "Yutrel RT exceeded the Vulkan 24-bit instance index limit.");
				item.slot_id = slot_count++;
				item.generation = next_gen;
				delta.added_slots.push_back(item.slot_id);
			}
			for (const SceneInstanceSnapshot &old : previous) {
				if (old.active) {
					delta.removed_slots.push_back(old.slot_id);
				}
			}
			return true;
		}
		slot_count = previous.size();
		remaining_free = p_state.free_slots.size();
		retained.clear();
		retained.resize_initialized(slot_count);
		for (SceneInstanceSnapshot &item : active) {
			const uint32_t *slot = p_state.geometry_to_slot.getptr(ScenarioState::make_instance_key(item.geometry, item.sub_index));
			if (slot) {
				const SceneInstanceSnapshot &old = previous[*slot];
				retained[*slot] = true;
				item.slot_id = *slot;
				item.generation = old.generation;
				if (item.transform_hash != old.transform_hash) {
					delta.transform_changed_slots.push_back(*slot);
				}
				if (item.mesh_rid != old.mesh_rid || item.mesh_version != old.mesh_version || item.is_dynamic_skinned != old.is_dynamic_skinned || item.pose_revision != old.pose_revision) {
					delta.mesh_changed_slots.push_back(*slot);
				}
				if (item.material_hash != old.material_hash || item.ray_mask != old.ray_mask || item.shadows_only != old.shadows_only || item.casts_shadow != old.casts_shadow) {
					delta.material_changed_slots.push_back(*slot);
				}
			} else {
				// Only slots retired by earlier updates are eligible for reuse.
				if (remaining_free > 0) {
					item.slot_id = p_state.free_slots[--remaining_free];
					item.generation = previous[item.slot_id].generation + 1;
				} else {
					ERR_FAIL_COND_V_MSG(slot_count >= (1u << 24), false, "Yutrel RT exceeded the Vulkan 24-bit instance index limit.");
					item.slot_id = slot_count++;
				}
				delta.added_slots.push_back(item.slot_id);
			}
		}
		for (const SceneInstanceSnapshot &old : previous) {
			if (old.active && !retained[old.slot_id]) {
				delta.removed_slots.push_back(old.slot_id);
			}
		}
		return true;
	}

	void publish(ScenarioState &r_state, uint64_t p_hash) {
		SceneSnapshot &out = r_state.snapshot;
		if (delta.full_reset) {
			++r_state.reset_generation;
			r_state.free_slots.clear();
			r_state.geometry_to_slot.clear();
			r_state.geometry_max_sub.clear();
			out.instances.clear();
		} else {
			r_state.free_slots.resize(remaining_free);
			for (uint32_t slot : delta.removed_slots) {
				SceneInstanceSnapshot &old = out.instances[slot];
				if (old.geometry) {
					r_state.geometry_to_slot.erase(ScenarioState::make_instance_key(old.geometry, old.sub_index));
				}
				old.active = false;
				old.geometry = nullptr;
				old.sub_index = 0;
				r_state.free_slots.push_back(slot);
			}
		}
		out.instances.resize(slot_count);
		for (const SceneInstanceSnapshot &item : active) {
			out.instances[item.slot_id] = item;
		}
		for (uint32_t slot : delta.added_slots) {
			const SceneInstanceSnapshot &inst = out.instances[slot];
			r_state.geometry_to_slot.insert(ScenarioState::make_instance_key(inst.geometry, inst.sub_index), slot);
			uint32_t &max_sub = r_state.geometry_max_sub[inst.geometry];
			if (inst.sub_index + 1 > max_sub) {
				max_sub = inst.sub_index + 1;
			}
		}
		delta.revision = out.delta.revision + uint64_t(delta.has_changes() || p_hash != out.scene_hash);
		SWAP(out.delta, delta);
		out.active_instance_count = active.size();
		out.scene_hash = p_hash;
		out.tlas = r_state.tlas;
		r_state.initialized = true;
	}
};

struct RayTracingScene::Scratch {
	struct Change {
		uint32_t check_index;
		uint32_t slot;
		uint64_t skeleton_version;
		uint64_t blend_weights_version;
		uint64_t pose_revision = 0;
	};
	LocalVector<Change> changes;
	LocalVector<uint32_t> upload_slots;
	LocalVector<SceneInstance> ordered;
	LocalVector<RID> active_meshes;
	LocalVector<Pair<RID, uint64_t>> active_versions;
	LocalVector<RTVertex> merged_vertices;
	LocalVector<uint32_t> merged_indices;
	LocalVector<RD::AccelerationStructureGeometry> geometries;
	LocalVector<RTInstance> records;
	LocalVector<RTSurface> surface_records;
	struct SurfaceSlice {
		uint32_t first_surface = 0;
		uint32_t surface_count = 0;
		RID mesh_rid;
		bool is_dynamic = false;
	};
	LocalVector<SurfaceSlice> surface_slices;
	struct DynamicInstanceWork {
		const RenderGeometryInstanceBase *geometry = nullptr;
		RID mesh_rid;
		uint64_t mesh_version = 0;
		uint64_t pose_revision = 0;
		uint32_t build_index = 0;
		LocalVector<uint32_t> surface_rt_offsets;
		LocalVector<uint8_t> surface_opaque_flags;
	};
	LocalVector<DynamicInstanceWork> dynamic_work;
	InstanceUpdate frame;
	HashSet<RID> used;
	RTMaterials frame_materials;
};

bool RayTracingScene::_update_arena(ScenarioState &r_state, Span<RID> p_meshes) {
	auto &active_versions = scratch->active_versions;
	active_versions.resize(p_meshes.size());
	for (uint32_t i = 0; i < p_meshes.size(); ++i) {
		const RID rid = p_meshes[i];
		const uint64_t *ver = mesh_versions.getptr(rid);
		active_versions[i] = Pair<RID, uint64_t>(rid, ver ? *ver : 0);
	}
	if (r_state.tables_valid && r_state.arena_mesh_versions.span() == active_versions.span()) {
		return true;
	}
	auto &merged_vertices = scratch->merged_vertices;
	auto &merged_indices = scratch->merged_indices;
	merged_vertices.clear();
	merged_indices.clear();
	r_state.arena_offsets.clear();
	for (RID rid : p_meshes) {
		const MeshEntry &mesh = *meshes[rid];
		r_state.arena_offsets.insert(rid, { merged_vertices.size(), merged_indices.size() });
		for (const RTVertex &vertex : mesh.vertices) {
			merged_vertices.push_back(vertex);
		}
		for (uint32_t index : mesh.indices) {
			merged_indices.push_back(index);
		}
	}
	if (p_meshes.is_empty()) {
		merged_vertices.push_back({});
		merged_indices.push_back(0);
	}
	{
		const ScopedGpuLabel upload_label("Yutrel RT Arena Upload", Color(0.45, 0.55, 0.75));
		if (!r_state.vertices.upload(merged_vertices, "Yutrel RT Vertices") || !r_state.indices.upload(merged_indices, "Yutrel RT Indices")) {
			return false;
		}
	}
	SWAP(r_state.arena_mesh_versions, active_versions);
	return true;
}

const SceneSnapshot &RayTracingScene::get_snapshot() const {
	static const SceneSnapshot empty_snapshot;
	return active_scenario ? active_scenario->snapshot : empty_snapshot;
}

RayTracingScene::ScenarioState &RayTracingScene::_get_or_create_scenario(const WorldKey &p_key, RID p_scenario) {
	ScenarioState *&state = scenarios[p_key];
	if (!state) {
		state = memnew(ScenarioState);
		state->scenario = p_scenario;
	}
	return *state;
}

void RayTracingScene::_invalidate_all_scenarios() {
	for (const KeyValue<WorldKey, ScenarioState *> &entry : scenarios) {
		entry.value->scene_invalidated = true;
		entry.value->fast_check_valid = false;
	}
}

void RayTracingScene::_mark_mesh_deleted(RID p_mesh) {
	deleted_meshes.push_back(p_mesh);
	_invalidate_all_scenarios();
}

void RayTracingScene::on_dynamic_rt_pool_will_reallocate() {
	RD *rd = RD::get_singleton();
	for (KeyValue<const RenderGeometryInstanceBase *, DynamicBLAS> &kv : dynamic_blases) {
		if (kv.value.blas.is_valid() && rd) {
			rd->free_rid(kv.value.blas);
		}
	}
	dynamic_blases.clear();
	for (const KeyValue<WorldKey, ScenarioState *> &entry : scenarios) {
		entry.value->free_sets();
		entry.value->last_dynamic_vertices_buffer = RID();
		entry.value->tables_valid = false;
		entry.value->snapshot.tlas = RID();
		entry.value->scene_invalidated = true;
		entry.value->fast_check_valid = false;
	}
}

void RayTracingScene::on_dynamic_rt_pool_will_reallocate_cb(void *p_userdata) {
	if (p_userdata) {
		static_cast<RayTracingScene *>(p_userdata)->on_dynamic_rt_pool_will_reallocate();
	}
}

void RayTracingScene::notify_geometry_freed(const RenderGeometryInstanceBase *p_geometry) {
	if (DynamicBLAS *dblas = dynamic_blases.getptr(p_geometry)) {
		if (dblas->blas.is_valid()) {
			RD::get_singleton()->free_rid(dblas->blas);
		}
		dynamic_blases.erase(p_geometry);
		_invalidate_all_scenarios();
	}
	for (const KeyValue<WorldKey, ScenarioState *> &entry : scenarios) {
		ScenarioState &state = *entry.value;
		const uint32_t *max_sub_ptr = state.geometry_max_sub.getptr(p_geometry);
		if (!max_sub_ptr) {
			continue;
		}
		const uint32_t max_sub = *max_sub_ptr;
		for (uint32_t sub = 0; sub < max_sub; ++sub) {
			const ScenarioState::InstanceKey key = ScenarioState::make_instance_key(p_geometry, sub);
			if (const uint32_t *slot = state.geometry_to_slot.getptr(key)) {
				// Retire the old slot even if the allocator reuses this geometry's address.
				state.scene_invalidated = true;
				state.fast_check_valid = false;
				state.snapshot.instances[*slot].geometry = nullptr;
				state.geometry_to_slot.erase(key);
			}
		}
		state.geometry_max_sub.erase(p_geometry);
	}
}

void RayTracingScene::notify_rd_texture_replaced(RID p_old_texture, RID p_new_texture) {
	if (p_old_texture.is_null() || p_old_texture == p_new_texture) {
		return;
	}
	for (const KeyValue<WorldKey, ScenarioState *> &entry : scenarios) {
		ScenarioState &state = *entry.value;
		bool matched = false;
		RID *tex_ptr = state.textures.ptr();
		const int count = state.textures.size();
		for (int i = 0; i < count; ++i) {
			if (tex_ptr[i] == p_old_texture) {
				tex_ptr[i] = p_new_texture.is_valid() ? p_new_texture : (count > 0 ? tex_ptr[0] : RID());
				matched = true;
			}
		}
		if (matched) {
			state.fast_check_valid = false;
			state.scene_invalidated = true;
			++state.textures_revision;
		}
	}
}

void RayTracingScene::_free_mesh(RID p_mesh) {
	// Free any dynamic BLASes sharing this mesh's index_buffer before freeing the mesh.
	RD *rd = RD::get_singleton();
	LocalVector<const RenderGeometryInstanceBase *> to_erase;
	for (KeyValue<const RenderGeometryInstanceBase *, DynamicBLAS> &kv : dynamic_blases) {
		if (kv.value.mesh_rid == p_mesh) {
			if (kv.value.blas.is_valid() && rd) {
				rd->free_rid(kv.value.blas);
			}
			to_erase.push_back(kv.key);
		}
	}
	for (const RenderGeometryInstanceBase *geom : to_erase) {
		dynamic_blases.erase(geom);
	}

	MeshEntry *mesh = meshes[p_mesh];
	for (const KeyValue<WorldKey, ScenarioState *> &entry : scenarios) {
		ScenarioState &state = *entry.value;
		state.scene_invalidated = true;
		state.fast_check_valid = false;
		if (state.arena_offsets.has(p_mesh)) {
			state.tables_valid = false;
			state.snapshot.tlas = RID();
		}
	}
	memdelete(mesh);
	meshes.erase(p_mesh);
}

RayTracingScene::WorldKey RayTracingScene::get_world_key(const RenderDataRD &p_data) {
	const RID scenario = get_scenario(p_data);
	const uint32_t layer_mask = p_data.scene_data ? (p_data.scene_data->camera_visible_layers & SCENE_LAYER_MASK) : SCENE_LAYER_MASK;
	const uint64_t owner_id = scenario.is_valid() ? scenario.get_id() : uint64_t(uintptr_t(p_data.render_buffers.ptr()));
	return WorldKey(owner_id, layer_mask);
}

void RayTracingScene::prune_destroyed(const WorldKey *p_keep) {
	if (scenarios.is_empty() && deleted_meshes.is_empty()) {
		return;
	}
	const uint64_t current_frame = RendererCompositor::get_singleton()->get_frame_number();
	for (auto it = scenarios.begin(); it;) {
		auto entry = it;
		++it;
		if (p_keep && entry->key == *p_keep) {
			continue;
		}
		const ScenarioState *state = entry->value;
		const bool dead_scenario = state->scenario.is_valid() && !RendererSceneCull::singleton->scenario_owner.owns(state->scenario);
		const bool stale_preview = state->scenario.is_null() && current_frame > state->last_seen_frame + 120;
		if (dead_scenario || stale_preview) {
			if (active_scenario == entry->value) {
				active_scenario = nullptr;
			}
			memdelete(entry->value);
			scenarios.remove(entry);
		}
	}
	if (!deleted_meshes.is_empty()) {
		for (RID rid : deleted_meshes) {
			if (meshes.has(rid)) {
				_free_mesh(rid);
				mesh_versions.erase(rid);
			}
		}
		deleted_meshes.clear();
	}
}

bool RayTracingScene::_collect_changes(const ScenarioState &p_state, RID p_scenario, uint32_t p_layer_mask, uint64_t p_material_revision) {
	scratch->changes.clear();
	if (!p_state.tables_valid || !p_state.fast_check_valid || p_state.scene_invalidated ||
			p_scenario.is_null() || p_layer_mask != p_state.last_layer_mask || p_material_revision != p_state.last_material_revision) {
		return false;
	}
	const auto *scenario = RendererSceneCull::singleton->scenario_owner.get_or_null(p_scenario);
	if (!scenario || scenario->instance_data.size() != p_state.fast_check_scenario_size) {
		return false;
	}
	RD *rd = RD::get_singleton();
	// A BLAS refit or replacement in a different layer mask invalidates every
	// TLAS referencing it. Revalidate shared dynamic bindings in _update_changed.
	const bool tlas_ready = rd->tlas_is_built(p_state.tlas);
	for (RID tex : p_state.textures) {
		if (!rd->texture_is_valid(tex)) {
			return false;
		}
	}
	using CullInstanceData = RendererSceneCull::InstanceData;
	uint32_t check_idx = 0;
	const uint32_t check_count = p_state.fast_check.size();
	const ScenarioState::FastCheckEntry *entries = p_state.fast_check.ptr();
	const RID *surf_mats = p_state.fast_check_surface_materials.ptr();
	auto *storage = RendererRD::MeshStorage::get_singleton();
	for (uint32_t i = 0; i < scenario->instance_data.size(); ++i) {
		const CullInstanceData &data = scenario->instance_data[i];
		const uint32_t btype = data.flags & CullInstanceData::FLAG_BASE_TYPE_MASK;
		if ((btype != RSE::INSTANCE_MESH && btype != RSE::INSTANCE_MULTIMESH) || !(data.layer_mask & p_layer_mask) || !data.instance->visible) {
			continue;
		}
		const uint32_t visibility = data.flags & (CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_NEEDS_CHECK | CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_FADE_CHILDREN);
		if (visibility == CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN || visibility == CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN_CLOSE_RANGE) {
			continue;
		}
		if (check_idx >= check_count) {
			return false;
		}
		const ScenarioState::FastCheckEntry &expected = entries[check_idx++];
		const auto *geom = static_cast<const RenderGeometryInstanceBase *>(data.instance_geometry);
		const auto &gdata = *geom->data;
		const uint32_t flags = (data.flags & (CullInstanceData::FLAG_BASE_TYPE_MASK | CullInstanceData::FLAG_CAST_SHADOWS_ONLY | CullInstanceData::FLAG_CAST_SHADOWS)) |
				(gdata.use_baked_light ? (1u << 29) : 0u) |
				(gdata.use_dynamic_gi ? (1u << 30) : 0u) |
				(gdata.cast_double_sided_shadows ? (1u << 31) : 0u);
		const uint64_t mm_ver = btype == RSE::INSTANCE_MULTIMESH ? storage->multimesh_get_data_version(gdata.base) : 0;
		const uint64_t skel_ver = gdata.skeleton.is_valid() ? storage->skeleton_get_version(gdata.skeleton) : 0;
		const uint64_t bw_ver = geom->mesh_instance.is_valid() ? storage->mesh_instance_get_blend_weights_version(geom->mesh_instance) : 0;
		if (geom != expected.geometry || flags != expected.flags || geom->layer_mask != expected.layer_mask ||
				mm_ver != expected.multimesh_version) {
			return false;
		}
		if (gdata.base != expected.base || gdata.skeleton != expected.skeleton || geom->mesh_instance != expected.mesh_instance ||
				gdata.material_override != expected.material_override ||
				uint32_t(gdata.surface_materials.size()) != expected.surface_materials_count) {
			return false;
		}
		if (expected.surface_materials_count > 0) {
			const RID *cur_mats = gdata.surface_materials.ptr();
			const RID *exp_mats = surf_mats + expected.surface_materials_offset;
			for (uint32_t k = 0; k < expected.surface_materials_count; ++k) {
				if (cur_mats[k] != exp_mats[k]) {
					return false;
				}
			}
		}
		const bool inputs_unchanged = geom->transform == expected.transform && skel_ver == expected.skeleton_version && bw_ver == expected.blend_weights_version;
		if (inputs_unchanged && (!geom->mesh_instance.is_valid() || !skinning_pass)) {
			continue;
		}
		const uint32_t *slot = p_state.geometry_to_slot.getptr(ScenarioState::make_instance_key(geom, 0));
		if (!slot) {
			if (inputs_unchanged) {
				continue;
			}
			// Previously filtered (e.g. degenerate or unsupported) geometry may now participate.
			return false;
		}
		const auto &item = p_state.snapshot.instances[*slot];
		if (inputs_unchanged && tlas_ready) {
			// Raster skinning can already have changed the shared RT vertices.
			// A blend shape mode change also affects off-screen instances without
			// changing the skeleton or the blend weights.
			const SkinningPass::InstanceState *skin = skinning_pass->get_instance_state(geom);
			if (!item.is_dynamic_skinned || (skin && skin->pose_revision == item.pose_revision && skin->blend_shape_mode == storage->mesh_get_blend_shape_mode(gdata.base))) {
				continue;
			}
		}
		if (btype != RSE::INSTANCE_MESH || !geom->transform.is_finite()) {
			return false;
		}
		const real_t det = geom->transform.basis.determinant();
		if (!Math::is_finite(det) || det == 0) {
			return false;
		}
		if (!item.active || item.geometry != geom || item.build_index >= p_state.cached_builds.size() ||
				p_state.cached_builds[item.build_index].id != *slot) {
			return false;
		}
		scratch->changes.push_back({ check_idx - 1, *slot, skel_ver, bw_ver });
	}
	return check_idx == check_count && (tlas_ready || !scratch->changes.is_empty());
}

bool RayTracingScene::_update_changed(ScenarioState &r_state) {
	auto &snapshot = r_state.snapshot;
	auto &changes = scratch->changes;
	auto &builds = r_state.cached_builds;
	auto &records = r_state.cached_slot_records;
	auto &upload_slots = scratch->upload_slots;
	upload_slots.clear();

	// Validate every binding before touching the published scene. Skinning can grow
	// the RT pool during dispatch and invalidate all BLASes, including other worlds.
	for (Scratch::Change &change : changes) {
		const auto &item = snapshot.instances[change.slot];
		if (!item.is_dynamic_skinned) {
			continue;
		}
		if (!skinning_pass || !geometry_pool) {
			return false;
		}
		const SkinningPass::InstanceState *skin = skinning_pass->ensure_instance(*item.geometry, false, *geometry_pool);
		const DynamicBLAS *blas = dynamic_blases.getptr(item.geometry);
		if (!skin || !skin->has_rt_slots || !skinning_pass->has_active_rt_pool() ||
				!blas || !blas->built || blas->blas.is_null() || blas->blas != builds[item.build_index].blas ||
				blas->mesh_rid != item.mesh_rid || blas->mesh_version != item.mesh_version ||
				blas->rt_vertex_pool != skinning_pass->get_rt_vertex_buffer() || blas->surface_rt_offsets.size() != item.surface_count) {
			return false;
		}
		const MeshEntry &mesh = *meshes[item.mesh_rid];
		for (uint32_t i = 0; i < item.surface_count; ++i) {
			const uint32_t surface = mesh.surfaces[i].mesh_surface;
			if (surface >= skin->surfaces.size() || !skin->surfaces[surface].valid || skin->get_rt_vertex_offset(surface) != blas->surface_rt_offsets[i]) {
				return false;
			}
		}
		change.pose_revision = skin->pose_revision;
	}
	if (skinning_pass && geometry_pool && skinning_pass->has_pending()) {
		ERR_FAIL_COND_V(!geometry_pool->flush_packs(), false);
		ERR_FAIL_COND_V(!skinning_pass->dispatch_pending(*geometry_pool), false);
	}
	if (r_state.scene_invalidated || !r_state.tables_valid) {
		return false;
	}

	// Preserve the full rebuild's event order. Only mutate the CPU snapshot once
	// all RD calls have succeeded, so a failure can retry from the last publication.
	std::sort(changes.ptr(), changes.ptr() + changes.size(), [&snapshot](const Scratch::Change &a, const Scratch::Change &b) {
		return snapshot.instances[a.slot].build_index < snapshot.instances[b.slot].build_index;
	});
	r_state.tables_valid = false;
	r_state.fast_check_valid = false;
	snapshot.tlas = RID();
	RD *rd = RD::get_singleton();
	bool refitting = false;
	uint64_t hash = snapshot.scene_hash;
	for (const Scratch::Change &change : changes) {
		const auto &item = snapshot.instances[change.slot];
		auto &build = builds[item.build_index];
		auto &record = records[change.slot];
		if (item.is_dynamic_skinned) {
			DynamicBLAS &blas = dynamic_blases[item.geometry];
			if (blas.built_pose_revision != change.pose_revision) {
				if (!refitting) {
					RENDER_TIMESTAMP("Yutrel RT Dynamic BLAS Refit");
					refitting = true;
				}
				const ScopedGpuLabel label("Yutrel RT Dynamic BLAS Refit", Color(0.65, 0.45, 0.85));
				ERR_FAIL_COND_V(rd->blas_update(blas.blas) != OK, false);
				blas.built_pose_revision = change.pose_revision;
			}
		}
		hash ^= instance_hash(item.build_index, record, item.pose_revision);
		if (item.geometry->transform != item.transform) {
			build.transform = item.geometry->transform;
			store_instance_transform(record, build.transform, build.transform.basis.determinant());
			upload_slots.push_back(change.slot);
		}
		hash ^= instance_hash(item.build_index, record, change.pose_revision);
	}

	if (!upload_slots.is_empty()) {
		const ScopedGpuLabel label("Yutrel RT Instances", Color(0.4, 0.7, 0.6));
		upload_slots.sort();
		for (uint32_t i = 0; i < upload_slots.size();) {
			const uint32_t first = upload_slots[i++];
			uint32_t end = first + 1;
			while (i < upload_slots.size() && upload_slots[i] == end) {
				++end;
				++i;
			}
			const uint32_t offset = first * sizeof(RTInstance);
			const uint32_t bytes = (end - first) * sizeof(RTInstance);
			ERR_FAIL_COND_V(rd->buffer_update(r_state.instances.get_buffer(), offset, bytes, records.ptr() + first) != OK, false);
		}
	}
	// Periodically restore the tree quality after repeated motion.
	constexpr uint32_t TLAS_REBUILD_INTERVAL = 128;
	if (r_state.tlas_updates + 1 >= TLAS_REBUILD_INTERVAL) {
		const ScopedGpuLabel label("Yutrel RT TLAS Build", Color(0.45, 0.55, 0.75));
		ERR_FAIL_COND_V(rd->tlas_build(r_state.tlas, builds) != OK, false);
		r_state.tlas_updates = 0;
	} else {
		const ScopedGpuLabel label("Yutrel RT TLAS Update", Color(0.45, 0.55, 0.75));
		ERR_FAIL_COND_V(rd->tlas_update(r_state.tlas, builds) != OK, false);
		++r_state.tlas_updates;
	}

	auto &delta = snapshot.delta;
	delta.clear_events();
	for (const Scratch::Change &change : changes) {
		auto &item = snapshot.instances[change.slot];
		auto &entry = r_state.fast_check[change.check_index];
		entry.transform = item.geometry->transform;
		entry.skeleton_version = change.skeleton_version;
		entry.blend_weights_version = change.blend_weights_version;
		if (item.transform != entry.transform) {
			item.transform = entry.transform;
			const auto &record = records[change.slot];
			item.transform_hash = rt_hash_bytes(5381, record.model, sizeof(record.model));
			delta.transform_changed_slots.push_back(change.slot);
		}
		if (item.is_dynamic_skinned) {
			const AABB &bounds = item.geometry->data->aabb;
			item.local_aabb = bounds.has_surface() ? bounds : meshes[item.mesh_rid]->local_aabb;
			if (item.pose_revision != change.pose_revision) {
				item.pose_revision = change.pose_revision;
				delta.mesh_changed_slots.push_back(change.slot);
			}
		}
	}
	delta.revision += uint64_t(delta.has_changes() || hash != snapshot.scene_hash);
	snapshot.scene_hash = hash;
	snapshot.tlas = r_state.tlas;
	r_state.tables_valid = true;
	r_state.fast_check_valid = true;
	return true;
}

void RayTracingScene::_record_fast_check(ScenarioState &r_state, RID p_scenario, uint64_t p_material_revision) const {
	r_state.fast_check.clear();
	r_state.fast_check_surface_materials.clear();
	r_state.fast_check_valid = false;
	r_state.last_material_revision = p_material_revision;
	if (p_scenario.is_null()) {
		return;
	}
	const auto *scenario = RendererSceneCull::singleton->scenario_owner.get_or_null(p_scenario);
	if (!scenario) {
		return;
	}
	using CullInstanceData = RendererSceneCull::InstanceData;
	const uint32_t layers = r_state.last_layer_mask;
	r_state.fast_check_scenario_size = scenario->instance_data.size();
	r_state.fast_check.reserve(scenario->instance_data.size());
	auto *storage = RendererRD::MeshStorage::get_singleton();
	for (uint32_t i = 0; i < scenario->instance_data.size(); ++i) {
		const CullInstanceData &data = scenario->instance_data[i];
		const uint32_t btype = data.flags & CullInstanceData::FLAG_BASE_TYPE_MASK;
		if ((btype != RSE::INSTANCE_MESH && btype != RSE::INSTANCE_MULTIMESH) || !(data.layer_mask & layers) || !data.instance->visible) {
			continue;
		}
		const uint32_t visibility = data.flags & (CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_NEEDS_CHECK | CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_FADE_CHILDREN);
		if (visibility == CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN || visibility == CullInstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN_CLOSE_RANGE) {
			continue;
		}
		const auto *geom = static_cast<const RenderGeometryInstanceBase *>(data.instance_geometry);
		const auto &gdata = *geom->data;
		ScenarioState::FastCheckEntry entry;
		entry.geometry = geom;
		entry.base = gdata.base;
		entry.skeleton = gdata.skeleton;
		entry.mesh_instance = geom->mesh_instance;
		entry.material_override = gdata.material_override;
		entry.multimesh_version = btype == RSE::INSTANCE_MULTIMESH ? storage->multimesh_get_data_version(gdata.base) : 0;
		entry.skeleton_version = gdata.skeleton.is_valid() ? storage->skeleton_get_version(gdata.skeleton) : 0;
		entry.blend_weights_version = geom->mesh_instance.is_valid() ? storage->mesh_instance_get_blend_weights_version(geom->mesh_instance) : 0;
		entry.surface_materials_offset = r_state.fast_check_surface_materials.size();
		entry.surface_materials_count = uint32_t(gdata.surface_materials.size());
		for (int k = 0; k < gdata.surface_materials.size(); ++k) {
			r_state.fast_check_surface_materials.push_back(gdata.surface_materials[k]);
		}
		entry.layer_mask = geom->layer_mask;
		entry.flags = (data.flags & (CullInstanceData::FLAG_BASE_TYPE_MASK | CullInstanceData::FLAG_CAST_SHADOWS_ONLY | CullInstanceData::FLAG_CAST_SHADOWS)) |
				(gdata.use_baked_light ? (1u << 29) : 0u) |
				(gdata.use_dynamic_gi ? (1u << 30) : 0u) |
				(gdata.cast_double_sided_shadows ? (1u << 31) : 0u);
		entry.transform = geom->transform;
		r_state.fast_check.push_back(entry);
	}
	r_state.fast_check_valid = true;
}

bool RayTracingScene::update(const RenderDataRD &p_data, MaterialSystem &p_bridge) {
	const uint64_t current_frame = RendererCompositor::get_singleton()->get_frame_number();
	const RID scenario = get_scenario(p_data);
	const WorldKey world_key = get_world_key(p_data);
	prune_destroyed(&world_key);
	ScenarioState &state = _get_or_create_scenario(world_key, scenario);
	state.last_seen_frame = current_frame;
	active_scenario = &state;
	const uint32_t layer_mask = world_key.second;
	if (state.tables_valid && !state.scene_invalidated && scenario.is_valid() &&
			layer_mask == state.last_layer_mask && state.last_update_frame == current_frame && RD::get_singleton()->tlas_is_built(state.tlas)) {
		return true;
	}
	const uint64_t material_revision = p_bridge.get_change_revision();
	if (!scratch) {
		scratch = memnew(Scratch);
	}
	if (_collect_changes(state, scenario, layer_mask, material_revision)) {
		if (scratch->changes.is_empty()) {
			state.snapshot.delta.clear_events();
			state.last_update_frame = current_frame;
			return true;
		}
		if (_update_changed(state)) {
			state.last_update_frame = current_frame;
			return true;
		}
	}

	auto *storage = RendererRD::MeshStorage::get_singleton();
	// A failed rebuild must never expose a partially filled build list to the fast path.
	state.fast_check_valid = false;
	auto &builds = state.cached_builds;
	auto &records = scratch->records;
	auto &surface_records = scratch->surface_records;
	auto &surface_slices = scratch->surface_slices;
	auto &frame = scratch->frame;
	auto &used = scratch->used;
	auto &frame_materials = scratch->frame_materials;
	auto &ordered = scratch->ordered;
	builds.clear();
	records.clear();
	surface_records.clear();
	surface_slices.clear();
	frame.active.clear();
	frame.delta.clear_events();
	frame.delta.full_reset = !state.initialized;
	used.clear();
	frame_materials.reset(p_bridge.get_white_texture());
	uint32_t dynamic_count = 0;

	uint64_t hash = UINT64_C(14695981039346656037);
	// Keep the dense surface/material tables and the convergence hash independent of culler order.
	collect_instances(p_data, scenario, ordered);
	ordered.sort();
	const RenderGeometryInstanceBase *previous_geometry = nullptr;
	for (const SceneInstance &candidate : ordered) {
		if (candidate.geometry == previous_geometry) {
			continue;
		}
		previous_geometry = candidate.geometry;
		const RenderGeometryInstanceBase &instance = *candidate.geometry;
		const auto &data = *instance.data;
		const bool is_multimesh = data.base_type == RSE::INSTANCE_MULTIMESH;
		if (!(instance.layer_mask & layer_mask) || (!is_multimesh && data.base_type != RSE::INSTANCE_MESH)) {
			continue;
		}

		bool eff_shadows_only = candidate.shadows_only;
		RendererRD::MeshStorage::MultiMeshCPUView mm_view;
		RID rid = data.base;
		if (is_multimesh) {
			const bool participates_in_gi = data.use_baked_light || data.use_dynamic_gi;
			if (!participates_in_gi) {
				if (!candidate.casts_shadow) {
					continue;
				}
				eff_shadows_only = true;
			}
			if (!storage->multimesh_get_cpu_view(data.base, mm_view)) {
				continue;
			}
			rid = mm_view.mesh;
		} else {
			const real_t det = instance.transform.basis.determinant();
			if (!instance.transform.is_finite() || !Math::is_finite(det) || det == 0) {
				continue;
			}
		}

		const bool is_dynamic_candidate = !is_multimesh && skinning_pass && geometry_pool && SkinningPass::is_dynamic_skinned_instance(instance);
		if (is_multimesh && storage->mesh_get_blend_shape_count(rid) > 0) {
			continue;
		}
		const SkinningPass::InstanceState *skin_state = nullptr;
		if (is_dynamic_candidate) {
			skin_state = skinning_pass->ensure_instance(instance, false, *geometry_pool);
			if (!skin_state) {
				continue;
			}
		} else if (!is_multimesh) {
			// If a skeleton was detached at runtime, release its stale per-instance dynamic BLAS.
			if (DynamicBLAS *stale = dynamic_blases.getptr(candidate.geometry)) {
				if (stale->blas.is_valid()) {
					RD::get_singleton()->free_rid(stale->blas);
				}
				dynamic_blases.erase(candidate.geometry);
			}
		}

		MeshEntry **cached = meshes.getptr(rid);
		if (!cached || (*cached)->dirty) {
			bool has_material = false;
			MaterialSystem::Material material;
			for (int j = 0; j < storage->mesh_get_surface_count(rid); j++) {
				if (p_bridge.get_material(MaterialSystem::get_surface_material(instance, rid, j), material) && !material.is_decal() && (!material.is_forward() || material.render_config.cast_shadow)) {
					has_material = true;
					break;
				}
			}
			if (!has_material) {
				continue;
			}
			MeshEntry *entry = memnew(MeshEntry);
			if (!entry->build(rid, this, instance, p_bridge)) {
				memdelete(entry);
				return false;
			}
			if (cached) {
				_free_mesh(rid);
			}
			meshes.insert(rid, entry);
			++mesh_versions[rid];
		}
		MeshEntry &mesh = *meshes[rid];
		if (mesh.surfaces.is_empty()) {
			continue;
		}
		const bool is_dynamic = (skin_state != nullptr);
		if (!is_dynamic) {
			if (!mesh.ensure_static_blas()) {
				return false;
			}
		}

		const uint32_t first_surface = surface_records.size();
		const uint32_t surface_count = mesh.surfaces.size();
		bool all_opaque = !eff_shadows_only;
		bool needs_force_no_opaque = eff_shadows_only;
		uint32_t mask = 0;
		uint64_t material_hash = 5381;
		Scratch::DynamicInstanceWork *work = nullptr;
		if (is_dynamic) {
			if (scratch->dynamic_work.size() == dynamic_count) {
				scratch->dynamic_work.resize(dynamic_count + 1);
			}
			work = &scratch->dynamic_work[dynamic_count];
			work->surface_rt_offsets.clear();
			work->surface_opaque_flags.clear();
		}
		bool dynamic_surfaces_ok = true;
		for (uint32_t si = 0; si < surface_count; ++si) {
			const MeshGeometryView::Surface &s = mesh.surfaces[si];
			const int id = frame_materials.resolve(p_bridge, MaterialSystem::get_surface_material(instance, rid, s.mesh_surface));
			material_hash = hash_djb2_one_64(id < 0 ? 0 : frame_materials.material_hashes[id], material_hash);
			uint32_t surface_flags = is_dynamic ? RTSurface::DYNAMIC : 0u;
			bool surface_any_hit = false;
			if (id < 0) {
				surface_flags |= RTSurface::SKIP;
				surface_any_hit = true;
			} else {
				const uint32_t flags = frame_materials.material_records[id].flags;
				const bool transparent = (flags & MaterialData::TRANSPARENT) != 0;
				surface_any_hit = transparent || ((flags & (MaterialData::ALPHA_SCISSOR | MaterialData::CULL_FRONT)) != 0);
				if (!eff_shadows_only) {
					mask |= transparent ? MASK_TRANSLUCENT : MASK_SURFACE;
					// A profile shader may use the built-in slot zero. Include mixed
					// shader models and let the walk filter individual mesh surfaces.
					constexpr uint32_t profile_model = MaterialSystem::shading_model_bit(MaterialSystem::SHADING_SUBSURFACE_PROFILE);
					if (!transparent && (frame_materials.possible_shading_models[id] & profile_model) != 0) {
						mask |= MASK_SUBSURFACE;
						surface_flags |= RTSurface::SUBSURFACE;
					}
				}
				if (!transparent && candidate.casts_shadow) {
					mask |= MASK_SHADOW;
				}
			}
			if (surface_any_hit) {
				all_opaque = false;
				if (!is_dynamic && si < mesh.surface_default_opaque.size() && mesh.surface_default_opaque[si] != 0) {
					needs_force_no_opaque = true;
				}
			}
			uint32_t vertex_offset = 0;
			if (is_dynamic) {
				const uint32_t ms = uint32_t(s.mesh_surface);
				if (ms >= skin_state->surfaces.size() || !skin_state->surfaces[ms].valid) {
					dynamic_surfaces_ok = false;
					break;
				}
				vertex_offset = skin_state->get_rt_vertex_offset(ms);
				work->surface_rt_offsets.push_back(vertex_offset);
				work->surface_opaque_flags.push_back((!eff_shadows_only && !surface_any_hit) ? 1 : 0);
			}
			surface_records.push_back({ vertex_offset, s.first_index, uint32_t(MAX(0, id)), surface_flags });
		}
		if (!mask || !dynamic_surfaces_ok) {
			surface_records.resize(first_surface);
			continue;
		}
		surface_slices.push_back({ first_surface, surface_count, rid, is_dynamic });

		BitField<RD::AccelerationStructureInstanceFlagBits> inst_flags = RD::ACCELERATION_STRUCTURE_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT;
		if (all_opaque) {
			inst_flags.set_flag(RD::ACCELERATION_STRUCTURE_INSTANCE_FORCE_OPAQUE_BIT);
		} else if (needs_force_no_opaque) {
			inst_flags.set_flag(RD::ACCELERATION_STRUCTURE_INSTANCE_FORCE_NO_OPAQUE_BIT);
		}

		const uint32_t sub_count = is_multimesh ? mm_view.count : 1u;
		bool any_emitted = false;
		const uint64_t m_ver = mesh_versions[rid];
		for (uint32_t sub = 0; sub < sub_count; ++sub) {
			const Transform3D world_xform = is_multimesh ? (instance.transform * mm_view.get_transform(sub)) : instance.transform;
			const real_t sub_det = world_xform.basis.determinant();
			if (!world_xform.is_finite() || !Math::is_finite(sub_det) || sub_det == 0) {
				continue;
			}
			any_emitted = true;

			RTInstance record = {};
			record.first_surface = first_surface;
			record.surface_count = surface_count;
			record.flags = (uint32_t(eff_shadows_only) << 1) | (uint32_t(candidate.double_sided_shadow) << 2);
			store_instance_transform(record, world_xform, sub_det);
			RD::AccelerationStructureInstance build;
			build.transform = world_xform;
			build.blas = is_dynamic ? RID() : mesh.blas;
			build.mask = mask;
			build.hit_sbt_range = int64_t(1) << 32; // RD requires a nonempty range even for inline queries.
			build.flags = inst_flags;
			const uint32_t build_idx = builds.size();
			builds.push_back(build);
			records.push_back(record);

			if (is_dynamic) {
				work->geometry = candidate.geometry;
				work->mesh_rid = rid;
				work->mesh_version = m_ver;
				work->pose_revision = skin_state->pose_revision;
				work->build_index = build_idx;
				++dynamic_count;
			}

			SceneInstanceSnapshot item;
			item.geometry = candidate.geometry;
			item.build_index = build_idx;
			item.pose_revision = is_dynamic ? skin_state->pose_revision : 0;
			item.sub_index = sub;
			item.mesh_rid = rid;
			item.mesh_version = m_ver;
			item.transform = world_xform;
			item.local_aabb = is_dynamic && data.aabb.has_surface() ? data.aabb : mesh.local_aabb;
			if (is_multimesh) {
				item.instance_color = mm_view.get_color(sub);
				item.instance_custom = mm_view.get_custom_data(sub);
			}
			item.first_surface = first_surface;
			item.surface_count = surface_count;
			item.ray_mask = mask;
			item.transform_hash = rt_hash_bytes(5381, record.model, sizeof(record.model));
			item.material_hash = material_hash;
			item.shadows_only = eff_shadows_only;
			item.casts_shadow = candidate.casts_shadow;
			item.is_dynamic_skinned = is_dynamic;
			item.active = true;
			frame.active.push_back(item);
			hash = hash_djb2_one_64(rid.get_id(), hash);
			if (!is_dynamic) {
				hash = hash_djb2_one_64(mesh.blas.get_id(), hash);
			}
			hash = hash_djb2_one_64(build.mask, hash);
		}
		if (any_emitted) {
			used.insert(rid);
		} else {
			surface_records.resize(first_surface);
			surface_slices.resize(surface_slices.size() - 1);
		}
	}

	// Flush any off-screen / Path Tracer skinned instances before dynamic BLAS creation & refit.
	if (skinning_pass && geometry_pool && skinning_pass->has_pending()) {
		ERR_FAIL_COND_V(!geometry_pool->flush_packs(), false);
		ERR_FAIL_COND_V(!skinning_pass->dispatch_pending(*geometry_pool), false);
	}

	RD *rd = RD::get_singleton();
	if (dynamic_count > 0) {
		const Span<Scratch::DynamicInstanceWork> dynamic_work(scratch->dynamic_work.ptr(), dynamic_count);
		const auto vectors_equal = [](const auto &p_a, const auto &p_b) -> bool {
			return p_a.size() == p_b.size() && (p_a.is_empty() || memcmp(p_a.ptr(), p_b.ptr(), p_a.size() * sizeof(p_a[0])) == 0);
		};
		const RID cur_rt_pool = skinning_pass->get_rt_vertex_buffer();
		ERR_FAIL_COND_V(cur_rt_pool.is_null() || !skinning_pass->has_active_rt_pool(), false);
		bool any_blas_work = false;
		for (const Scratch::DynamicInstanceWork &work : dynamic_work) {
			const DynamicBLAS *existing = dynamic_blases.getptr(work.geometry);
			if (!existing || !existing->built || existing->blas.is_null() ||
					existing->mesh_rid != work.mesh_rid || existing->mesh_version != work.mesh_version ||
					existing->rt_vertex_pool != cur_rt_pool ||
					!vectors_equal(existing->surface_rt_offsets, work.surface_rt_offsets) ||
					!vectors_equal(existing->surface_opaque_flags, work.surface_opaque_flags) ||
					existing->built_pose_revision != work.pose_revision) {
				any_blas_work = true;
				break;
			}
		}
		if (any_blas_work) {
			RENDER_TIMESTAMP("Yutrel RT Dynamic BLAS Refit");
		}
		for (const Scratch::DynamicInstanceWork &work : dynamic_work) {
			DynamicBLAS &dblas = dynamic_blases[work.geometry];
			const MeshEntry &mesh = *meshes[work.mesh_rid];
			const bool need_recreate =
					dblas.blas.is_null() ||
					dblas.mesh_rid != work.mesh_rid ||
					dblas.mesh_version != work.mesh_version ||
					dblas.rt_vertex_pool != cur_rt_pool ||
					!vectors_equal(dblas.surface_rt_offsets, work.surface_rt_offsets) ||
					!vectors_equal(dblas.surface_opaque_flags, work.surface_opaque_flags);
			if (need_recreate) {
				if (dblas.blas.is_valid()) {
					rd->free_rid(dblas.blas);
					dblas.blas = RID();
				}
				auto &geometries = scratch->geometries;
				geometries.clear();
				geometries.reserve(mesh.surfaces.size());
				for (uint32_t si = 0; si < mesh.surfaces.size(); ++si) {
					const MeshGeometryView::Surface &s = mesh.surfaces[si];
					RD::AccelerationStructureGeometry g;
					g.vertex_buffer = cur_rt_pool;
					g.vertex_offset = work.surface_rt_offsets[si] * sizeof(RTVertex);
					g.vertex_stride = sizeof(RTVertex);
					g.vertex_format = RD::DATA_FORMAT_R32G32B32_SFLOAT;
					g.vertex_count = s.vertex_count;
					g.index_buffer = mesh.index_buffer;
					g.index_offset = s.first_index * sizeof(uint32_t);
					g.index_count = s.index_count;
					if (work.surface_opaque_flags[si] != 0) {
						g.flags.set_flag(RD::ACCELERATION_STRUCTURE_GEOMETRY_OPAQUE_BIT);
					}
					geometries.push_back(g);
				}
				dblas.blas = rd->blas_create(geometries, RD::ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT | RD::ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT);
				ERR_FAIL_COND_V(dblas.blas.is_null(), false);
				rd->set_resource_name(dblas.blas, "Yutrel Dynamic Skinned BLAS");
				dblas.mesh_rid = work.mesh_rid;
				dblas.mesh_version = work.mesh_version;
				dblas.rt_vertex_pool = cur_rt_pool;
				dblas.surface_rt_offsets = work.surface_rt_offsets;
				dblas.surface_opaque_flags = work.surface_opaque_flags;
				dblas.built = false;
			}
			if (!dblas.built) {
				const ScopedGpuLabel build_label("Yutrel RT Dynamic BLAS Build", Color(0.65, 0.45, 0.85));
				ERR_FAIL_COND_V(rd->blas_build(dblas.blas) != OK, false);
				dblas.built = true;
				dblas.built_pose_revision = work.pose_revision;
			} else if (dblas.built_pose_revision != work.pose_revision) {
				const ScopedGpuLabel refit_label("Yutrel RT Dynamic BLAS Refit", Color(0.65, 0.45, 0.85));
				ERR_FAIL_COND_V(rd->blas_update(dblas.blas) != OK, false);
				dblas.built_pose_revision = work.pose_revision;
			}
			builds[work.build_index].blas = dblas.blas;
			hash = hash_djb2_one_64(dblas.blas.get_id(), hash);
		}
	}

	if (!frame.assign_slots(state)) {
		return false;
	}
	auto &active = scratch->active_meshes;
	active.clear();
	for (RID mesh : used) {
		active.push_back(mesh);
	}
	active.sort();
	if (!_update_arena(state, active)) {
		state.tables_valid = false;
		state.snapshot.tlas = RID();
		return false;
	}
	for (const Scratch::SurfaceSlice &slice : surface_slices) {
		const ScenarioState::ArenaOffset &offset = state.arena_offsets[slice.mesh_rid];
		const MeshEntry &mesh = *meshes[slice.mesh_rid];
		for (uint32_t j = 0; j < slice.surface_count; j++) {
			RTSurface &s = surface_records[slice.first_surface + j];
			if (!slice.is_dynamic) {
				s.vertex_offset = offset.vertex + mesh.surfaces[j].first_vertex;
			}
			s.index_offset += offset.index;
		}
	}
	hash = rt_hash_bytes(hash, surface_records.ptr(), surface_records.size() * sizeof(RTSurface));
	hash = rt_hash_bytes(hash, frame_materials.material_records.ptr(), frame_materials.material_records.size() * sizeof(MaterialData));
	hash = rt_hash_bytes(hash, frame_materials.texture_records.ptr(), frame_materials.texture_records.size() * sizeof(RTMaterialTextures));
	for (RID texture : frame_materials.table) {
		hash = hash_djb2_one_64(texture.get_id(), hash);
	}
	for (uint32_t i = 0; i < records.size(); ++i) {
		builds[i].id = frame.active[i].slot_id;
		hash ^= instance_hash(i, records[i], frame.active[i].pose_revision);
	}
	if (state.tables_valid && hash == state.snapshot.scene_hash && !frame.delta.has_changes() && rd->tlas_is_built(state.tlas)) {
		state.snapshot.delta.clear_events();
		state.last_layer_mask = layer_mask;
		state.last_update_frame = current_frame;
		state.scene_invalidated = false;
		_record_fast_check(state, scenario, material_revision);
		return true;
	}

	// Sparse GPU records use the TLAS custom index directly. Hash only the dense, sorted contents above.
	auto &slot_records = state.cached_slot_records;
	slot_records.clear();
	slot_records.resize_initialized(MAX(1u, frame.slot_count));
	for (uint32_t i = 0; i < records.size(); i++) {
		const uint32_t slot = frame.active[i].slot_id;
		slot_records[slot] = records[i];
	}
	state.tables_valid = false;
	state.snapshot.tlas = RID();
	if (state.capacity < MAX(1u, builds.size())) {
		if (state.tlas.is_valid()) {
			rd->free_rid(state.tlas);
		}
		state.capacity = Math::next_power_of_2(MAX(1u, builds.size()));
		state.tlas = rd->tlas_create(state.capacity, RD::ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT | RD::ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT);
		if (state.tlas.is_null()) {
			state.capacity = 0;
			return false;
		}
		rd->set_resource_name(state.tlas, "Yutrel Scene TLAS");
	}
	{
		const ScopedGpuLabel tlas_label("Yutrel RT TLAS Build", Color(0.45, 0.55, 0.75));
		ERR_FAIL_COND_V(rd->tlas_build(state.tlas, builds) != OK, false);
		state.tlas_updates = 0;
	}
	if (records.is_empty()) {
		// Bind real descriptors even when the shader only evaluates the sky.
		surface_records.push_back({});
		frame_materials.material_records.push_back({});
		frame_materials.texture_records.push_back({});
	}
	if (!state.instances.upload(slot_records, "Yutrel RT Instances") || !state.surfaces.upload(surface_records, "Yutrel RT Surfaces") ||
			!state.materials.upload(frame_materials.material_records, "Yutrel RT Materials") || !state.material_textures.upload(frame_materials.texture_records, "Yutrel RT Material Textures")) {
		return false;
	}
	if (state.textures.span() != frame_materials.table.span()) {
		state.free_sets();
		state.textures = frame_materials.table;
		++state.textures_revision;
	}
	frame.publish(state, hash);
	state.last_layer_mask = layer_mask;
	state.last_update_frame = current_frame;
	state.scene_invalidated = false;
	state.tables_valid = true;
	_record_fast_check(state, scenario, material_revision);
	return true;
}

void RayTracingScene::ScenarioState::free_sets() {
	RD *rd = RD::get_singleton();
	for (const ShaderSet &entry : shader_sets) {
		if (rd->uniform_set_is_valid(entry.set)) {
			rd->free_rid(entry.set);
		}
	}
	shader_sets.clear();
}

RID RayTracingScene::get_uniform_set(RID p_shader, uint32_t p_set_index) {
	ERR_FAIL_NULL_V(active_scenario, RID());
	ScenarioState &state = *active_scenario;
	RD *rd = RD::get_singleton();
	const RID dyn_verts = skinning_pass ? skinning_pass->get_rt_vertex_buffer() : state.vertices.get_buffer();
	if (state.last_dynamic_vertices_buffer != dyn_verts) {
		state.free_sets();
		state.last_dynamic_vertices_buffer = dyn_verts;
	}
	// Ray-traced passes share the TLAS in the same frame. Keep their descriptor sets
	// alive, pruning dependencies invalidated by shader reloads or buffer growth.
	for (uint32_t i = state.shader_sets.size(); i > 0; --i) {
		const ShaderSet &entry = state.shader_sets[i - 1];
		if (!rd->uniform_set_is_valid(entry.set)) {
			state.shader_sets.remove_at_unordered(i - 1);
		} else if (entry.shader == p_shader && entry.set_index == p_set_index) {
			return entry.set;
		}
	}
	Vector<RD::Uniform> bindings = { RD::Uniform(RD::UNIFORM_TYPE_ACCELERATION_STRUCTURE, 0, state.tlas) };
	for (RID buffer : { state.vertices.get_buffer(), state.indices.get_buffer(), state.instances.get_buffer(), state.surfaces.get_buffer(), state.materials.get_buffer(), state.material_textures.get_buffer() }) {
		bindings.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, bindings.size(), buffer));
	}
	const RID sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_ENABLED);
	bindings.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 7, sampler));
	RD::Uniform images;
	images.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
	images.binding = 8;
	for (int i = 0; i < int(MAX_TEXTURES); i++) {
		images.append_id(uint32_t(i) < state.textures.size() ? state.textures[i] : state.textures[0]);
	}
	bindings.push_back(images);
	bindings.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, dyn_verts));
	const RID set = rd->uniform_set_create(bindings, p_shader, p_set_index);
	if (set.is_valid()) {
		state.shader_sets.push_back({ p_shader, p_set_index, set });
	}
	return set;
}

bool RayTracingScene::get_export_view(ExportView &r_view) const {
	r_view = {};
	if (!active_scenario || !active_scenario->tables_valid || active_scenario->tlas.is_null()) {
		return false;
	}
	const ScenarioState &state = *active_scenario;
	r_view.tlas = state.tlas;
	r_view.vertices = state.vertices.get_buffer();
	r_view.dynamic_vertices = skinning_pass ? skinning_pass->get_rt_vertex_buffer() : state.vertices.get_buffer();
	if (r_view.dynamic_vertices.is_null()) {
		r_view.dynamic_vertices = r_view.vertices;
	}
	r_view.indices = state.indices.get_buffer();
	r_view.instances = state.instances.get_buffer();
	r_view.surfaces = state.surfaces.get_buffer();
	r_view.materials = state.materials.get_buffer();
	r_view.material_textures = state.material_textures.get_buffer();
	r_view.textures = Span<const RID>(state.textures.ptr(), state.textures.size());
	r_view.scene_hash = state.snapshot.scene_hash;
	r_view.textures_revision = state.textures_revision;
	return r_view.vertices.is_valid() && r_view.indices.is_valid() && r_view.instances.is_valid() &&
			r_view.surfaces.is_valid() && r_view.materials.is_valid() && r_view.material_textures.is_valid();
}

RayTracingScene::ScenarioState::~ScenarioState() {
	free_sets();
	if (tlas.is_valid()) {
		RD::get_singleton()->free_rid(tlas);
	}
}

RayTracingScene::~RayTracingScene() {
	if (scratch) {
		memdelete(scratch);
	}
	for (const KeyValue<WorldKey, ScenarioState *> &entry : scenarios) {
		memdelete(entry.value);
	}
	scenarios.clear();
	active_scenario = nullptr;
	RD *rd = RD::get_singleton();
	for (KeyValue<const RenderGeometryInstanceBase *, DynamicBLAS> &kv : dynamic_blases) {
		if (kv.value.blas.is_valid() && rd) {
			rd->free_rid(kv.value.blas);
		}
	}
	dynamic_blases.clear();
	for (const KeyValue<RID, MeshEntry *> &entry : meshes) {
		memdelete(entry.value);
	}
}

} // namespace yutrel
