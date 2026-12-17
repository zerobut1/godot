/**************************************************************************/
/*  gpu_scene.cpp                                                         */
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

#include "gpu_scene.h"

#include "custom_material_compiler.h"
#include "material_system.h"
#include "passes/skinning_pass.h"

#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/particles_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"

#include <algorithm>

namespace yutrel {

namespace {

struct ScatterParams {
	uint32_t count = 0;
	uint32_t vec4_per_item = 0;
	uint32_t _pad0 = 0;
	uint32_t _pad1 = 0;
};

struct CullParams {
	float hzb_vp[4][4] = {};
	uint32_t visible_count = 0;
	uint32_t camera_mirrored = 0;
	uint32_t depth_bucket_count = 0;
	uint32_t base_bucket_count = 0;
	uint32_t phase = 0;
	uint32_t use_hzb = 0;
	uint32_t hzb_mip_count = 0;
	uint32_t group_count = 0;
	uint32_t view_width = 0;
	uint32_t view_height = 0;
	uint32_t hzb_width = 0;
	uint32_t hzb_height = 0;
};

static_assert(sizeof(ScatterParams) == 16);
static_assert(sizeof(CullParams) == 112);

void store_projection_rows(const Projection &p_proj, float r_dst[4][4]) {
	for (int row = 0; row < 4; ++row) {
		for (int col = 0; col < 4; ++col) {
			r_dst[row][col] = p_proj.columns[col][row];
		}
	}
}

void fill_hzb_params(CullParams &r_cp, const GPUScene::CullHZBParams &p_hzb) {
	if (!p_hzb.is_valid()) {
		return;
	}
	store_projection_rows(p_hzb.vp, r_cp.hzb_vp);
	r_cp.use_hzb = 1u;
	r_cp.hzb_mip_count = p_hzb.mip_count;
	r_cp.view_width = uint32_t(p_hzb.view_size.x);
	r_cp.view_height = uint32_t(p_hzb.view_size.y);
	r_cp.hzb_width = uint32_t(p_hzb.hzb_size.x);
	r_cp.hzb_height = uint32_t(p_hzb.hzb_size.y);
}

void dispatch_cull_list(RD *p_rd, RID p_pipeline, const RD::Uniform (&p_uniforms)[15], const CullParams *p_params, uint32_t p_dispatch_count) {
	const RD::ComputeListID cl = p_rd->compute_list_begin();
	p_rd->compute_list_bind_compute_pipeline(cl, p_pipeline);
	p_rd->compute_list_push_descriptors(cl, p_uniforms, 0);
	for (uint32_t i = 0; i < p_dispatch_count; ++i) {
		p_rd->compute_list_set_push_constant(cl, &p_params[i], sizeof(CullParams));
		p_rd->compute_list_dispatch(cl, (p_params[i].visible_count + 63u) / 64u, 1, 1);
		if (p_params[i].group_count != 0) {
			// All workgroups must finish appending slots before we read the final instance counts.
			p_rd->compute_list_add_barrier(cl);
			CullParams emit = p_params[i];
			emit.phase += 4u;
			p_rd->compute_list_set_push_constant(cl, &emit, sizeof(emit));
			p_rd->compute_list_dispatch(cl, (emit.group_count + 63u) / 64u, 1, 1);
		}
	}
	p_rd->compute_list_end();
}

uint8_t transparent_blend_bucket(uint8_t p_blend_mode) {
	switch (p_blend_mode) {
		case MaterialSystem::BLEND_SUB:
			return 1u;
		case MaterialSystem::BLEND_MUL:
			return 2u;
		default: // BLEND_MIX & BLEND_ADD share Premultiplied Alpha PSO.
			return 0u;
	}
}

#ifdef TOOLS_ENABLED
uint64_t hash_bytes_fnv64(uint64_t p_hash, const void *p_data, size_t p_size) {
	const uint8_t *bytes = static_cast<const uint8_t *>(p_data);
	for (size_t i = 0; i < p_size; ++i) {
		p_hash = (p_hash ^ bytes[i]) * 1099511628211ull;
	}
	return p_hash;
}
#endif

} // namespace

GPUScene::~GPUScene() {
	for (InstanceRecord *rec : all_records) {
		if (rec) {
			if (rec->sync) {
				rec->sync->record = nullptr;
			}
			memdelete(rec);
		}
	}
	all_records.clear();
	for (ShaderEntry *se : shaders) {
		if (se) {
			memdelete(se);
		}
	}
	shaders.clear();
	RD *rd = RD::get_singleton();
	if (rd) {
		for (RID rid : { gpu_instances, gpu_draws, depth_indirect_cmds_buf, base_indirect_cmds_buf, phase2_candidates_buf, visible_instance_slots_buf, trans_indirect_cmds_buf, shadow_indirect_cmds_buf, depth_draw_counts_buf, base_draw_counts_buf, cull_counts_buf, shadow_draw_counts_buf }) {
			if (rid.is_valid()) {
				rd->free_rid(rid);
			}
		}
	}
}

bool GPUScene::prepare() {
	ERR_FAIL_COND_V(!RD::get_singleton()->has_feature(RD::SUPPORTS_DRAW_INDIRECT_COUNT), false);
	if (!geometry_pool.prepare()) {
		return false;
	}
	if (!scatter_shader.prepare("common/gpu_scene_scatter.slang", nullptr, 0)) {
		return false;
	}
	if (!cull_shader.prepare("common/gpu_cull.slang", nullptr, 0)) {
		return false;
	}
	return _ensure_slot_buffers(INITIAL_SLOT_CAPACITY);
}

uint32_t GPUScene::_alloc_slot() {
	if (!free_slots.is_empty()) {
		const uint32_t slot = free_slots[free_slots.size() - 1];
		free_slots.remove_at(free_slots.size() - 1);
		return slot;
	}
	return next_slot++;
}

void GPUScene::_free_record_slots(InstanceRecord &r_rec) {
	for (const SurfaceSlot &s : r_rec.slots) {
		deferred_free_slots.push_back({ s.slot_id, current_frame });
	}
	r_rec.slots.clear();
	r_rec.particle_groups.clear();
	r_rec.synced_particle_passes.clear();
	r_rec.has_forward_custom_shadow = false;
	r_rec.opaque_slot_ids.clear();
	r_rec.opaque_bucket_counts.clear();
	r_rec.shadow_slot_ids.clear();
	r_rec.shadow_bucket_counts.clear();
	r_rec.opaque_primitive_count = 0;
	r_rec.has_transparent_slots = false;
}

void GPUScene::_rebuild_record_slot_cache(InstanceRecord &r_rec) {
	r_rec.opaque_slot_ids.clear();
	r_rec.opaque_bucket_counts.clear();
	r_rec.shadow_slot_ids.clear();
	r_rec.shadow_bucket_counts.clear();
	r_rec.opaque_primitive_count = 0;
	r_rec.has_transparent_slots = false;
	if (r_rec.slots.is_empty()) {
		return;
	}
	r_rec.opaque_slot_ids.reserve(r_rec.slots.size());
	r_rec.shadow_slot_ids.reserve(r_rec.slots.size());
	// Keep slot runs contiguous by surface and winding. Only rigid runs can
	// share a command, since deformed trails have individual vertex offsets.
	const bool multimesh = r_rec.multimesh_rid.is_valid() || r_rec.particles_rid.is_valid();
	LocalVector<LocalVector<uint32_t>> surface_slots;
	for (const SurfaceSlot &s : r_rec.slots) {
		if (!s.is_transparent && s.cast_shadow) {
			r_rec.shadow_slot_ids.push_back(s.slot_id);
			const uint32_t base_cull = (s.flags & 2u) | ((s.flags & 8u) ? 1u : 0u);
			const bool scissor = (s.flags & 4u) != 0;
			const bool custom_vertex = (s.flags & 16u) != 0;
			const uint32_t s_bucket = (scissor || custom_vertex) ? (4u + s.shader_index * 8u + (scissor ? 4u : 0u) + base_cull) : base_cull;
			bool found_shadow = false;
			for (CachedShadowBucket &sb : r_rec.shadow_bucket_counts) {
				if (sb.bucket == s_bucket) {
					++sb.count;
					found_shadow = true;
					break;
				}
			}
			if (!found_shadow) {
				r_rec.shadow_bucket_counts.push_back({ s_bucket, 1u });
			}
		}
		if (unlikely(s.is_shadow_only)) {
			continue;
		}
		if (unlikely(s.is_transparent)) {
			r_rec.has_transparent_slots = true;
			continue;
		}
		r_rec.opaque_primitive_count += s.primitive_count;
		const uint32_t opaque_flags = s.flags & 23u; // bits 0..2 + bit 4 (custom_vertex)
		const uint32_t surface = multimesh ? s.surface_index : 0u;
		uint32_t bucket = 0;
		for (; bucket < r_rec.opaque_bucket_counts.size(); ++bucket) {
			const CachedOpaqueBucket &ob = r_rec.opaque_bucket_counts[bucket];
			if (ob.shader_index == s.shader_index && ob.flags == opaque_flags && ob.surface_index == surface) {
				break;
			}
		}
		if (bucket == r_rec.opaque_bucket_counts.size()) {
			r_rec.opaque_bucket_counts.push_back({ s.shader_index, opaque_flags, 0u, surface });
			if (multimesh) {
				surface_slots.resize_initialized(bucket + 1);
			}
		}
		++r_rec.opaque_bucket_counts[bucket].count;
		if (multimesh) {
			surface_slots[bucket].push_back(s.slot_id);
		} else {
			r_rec.opaque_slot_ids.push_back(s.slot_id);
		}
	}
	for (const LocalVector<uint32_t> &run : surface_slots) {
		const uint32_t first = r_rec.opaque_slot_ids.size();
		r_rec.opaque_slot_ids.resize_uninitialized(first + run.size());
		memcpy(r_rec.opaque_slot_ids.ptr() + first, run.ptr(), run.size() * sizeof(uint32_t));
	}
}

void GPUScene::_reclaim_slots() {
	auto reclaim_deferred = [this](LocalVector<DeferredSlotFree> &r_deferred, LocalVector<uint32_t> &r_free) {
		constexpr uint64_t DEFER_FRAMES = 3;
		uint32_t write = 0;
		for (uint32_t i = 0; i < r_deferred.size(); ++i) {
			const DeferredSlotFree &df = r_deferred[i];
			if (current_frame < df.free_frame + DEFER_FRAMES) {
				if (write != i) {
					r_deferred[write] = df;
				}
				++write;
			} else {
				r_free.push_back(df.slot);
			}
		}
		r_deferred.resize(write);
	};
	reclaim_deferred(deferred_free_slots, free_slots);
	reclaim_deferred(deferred_free_material_ids, free_material_ids);
	for (ShaderEntry *se : shaders) {
		reclaim_deferred(se->deferred_free_params, se->free_param_indices);
	}
}

uint32_t GPUScene::_alloc_material_id() {
	if (!free_material_ids.is_empty()) {
		const uint32_t id = free_material_ids[free_material_ids.size() - 1];
		free_material_ids.remove_at(free_material_ids.size() - 1);
		return id;
	}
	const uint32_t id = cpu_materials.size();
	cpu_materials.push_back({});
	return id;
}

void GPUScene::_free_material_id(uint32_t p_material_id) {
	if (p_material_id != UINT32_MAX && p_material_id < cpu_materials.size()) {
		deferred_free_material_ids.push_back({ p_material_id, current_frame });
	}
}

uint32_t GPUScene::_alloc_param_index(ShaderEntry &r_se) {
	while (!r_se.free_param_indices.is_empty()) {
		const uint32_t idx = r_se.free_param_indices[r_se.free_param_indices.size() - 1];
		r_se.free_param_indices.remove_at(r_se.free_param_indices.size() - 1);
		if (idx < r_se.param_count) {
			return idx;
		}
	}
	return r_se.param_count++;
}

void GPUScene::_free_param_index(uint32_t p_shader_index, uint32_t p_param_index) {
	if (p_shader_index < shaders.size() && p_param_index != UINT32_MAX) {
		ShaderEntry &se = *shaders[p_shader_index];
		if (se.param_stride > 0 && p_param_index < se.param_count) {
			se.deferred_free_params.push_back({ p_param_index, current_frame });
		}
	}
}

void GPUScene::_release_material_slots(MaterialEntry &r_entry) {
	if (r_entry.param_index != UINT32_MAX) {
		_free_param_index(r_entry.shader_index, r_entry.param_index);
		r_entry.param_index = UINT32_MAX;
	}
	if (r_entry.material_id != UINT32_MAX) {
		_free_material_id(r_entry.material_id);
		r_entry.material_id = UINT32_MAX;
	}
	r_entry.shader_index = UINT32_MAX;
}

bool GPUScene::_ensure_slot_buffers(uint32_t p_min_slots) {
	if (p_min_slots <= slot_capacity && gpu_instances.is_valid() && gpu_draws.is_valid()) {
		return true;
	}
	uint32_t new_cap = MAX(slot_capacity, INITIAL_SLOT_CAPACITY);
	while (new_cap < p_min_slots) {
		new_cap *= 2;
	}
	RD *rd = RD::get_singleton();
	const RID new_inst = rd->storage_buffer_create(new_cap * sizeof(InstanceData));
	const RID new_draw = rd->storage_buffer_create(new_cap * sizeof(GPUDrawRecord));
	ERR_FAIL_COND_V(new_inst.is_null() || new_draw.is_null(), false);
	rd->set_resource_name(new_inst, "Yutrel GpuScene Instances");
	rd->set_resource_name(new_draw, "Yutrel GpuScene Draws");
	if (gpu_instances.is_valid()) {
		const uint32_t copy_slots = MIN(slot_capacity, next_slot);
		if (copy_slots > 0) {
			const ScopedGpuLabel label("Yutrel GPU Scene Grow Instance Buffers");
			rd->buffer_copy(gpu_instances, new_inst, 0, 0, copy_slots * sizeof(InstanceData));
			rd->buffer_copy(gpu_draws, new_draw, 0, 0, copy_slots * sizeof(GPUDrawRecord));
		}
		rd->free_rid(gpu_instances);
		rd->free_rid(gpu_draws);
	}
	gpu_instances = new_inst;
	gpu_draws = new_draw;
	slot_capacity = new_cap;
	return true;
}

bool GPUScene::_ensure_indirect_buffers(uint32_t p_min_cmds, uint32_t p_min_counts, uint32_t p_min_slots) {
	RD *rd = RD::get_singleton();
	if (p_min_cmds > indirect_cmd_capacity || depth_indirect_cmds_buf.is_null()) {
		uint32_t new_cap = MAX(indirect_cmd_capacity, INITIAL_SLOT_CAPACITY);
		while (new_cap < p_min_cmds) {
			new_cap *= 2;
		}
		const RID new_depth = rd->storage_buffer_create(new_cap * INDIRECT_CMD_SIZE, {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
		const RID new_base = rd->storage_buffer_create(new_cap * INDIRECT_CMD_SIZE, {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
		ERR_FAIL_COND_V(new_depth.is_null() || new_base.is_null(), false);
		rd->set_resource_name(new_depth, "Yutrel Depth Indirect Cmds");
		rd->set_resource_name(new_base, "Yutrel Base Indirect Cmds");
		if (depth_indirect_cmds_buf.is_valid()) {
			rd->free_rid(depth_indirect_cmds_buf);
		}
		if (base_indirect_cmds_buf.is_valid()) {
			rd->free_rid(base_indirect_cmds_buf);
		}
		depth_indirect_cmds_buf = new_depth;
		base_indirect_cmds_buf = new_base;
		indirect_cmd_capacity = new_cap;
	}
	if (p_min_slots > cull_slot_capacity) {
		const uint32_t new_cap = MAX(INITIAL_SLOT_CAPACITY, Math::next_power_of_2(p_min_slots));
		// Each group has at least two inputs, so both phases' counters fit in new_cap words.
		const RID candidates = rd->storage_buffer_create(new_cap * sizeof(uint32_t));
		const RID slots = rd->storage_buffer_create(2u * new_cap * sizeof(uint32_t));
		const RID counts = rd->storage_buffer_create((1u + new_cap) * sizeof(uint32_t));
		if (candidates.is_null() || slots.is_null() || counts.is_null()) {
			for (RID rid : { candidates, slots, counts }) {
				if (rid.is_valid()) {
					rd->free_rid(rid);
				}
			}
			return false;
		}
		rd->set_resource_name(candidates, "Yutrel Phase2 Cull Candidates");
		rd->set_resource_name(slots, "Yutrel Visible Instance Slots");
		rd->set_resource_name(counts, "Yutrel Cull Counts");
		for (RID rid : { phase2_candidates_buf, visible_instance_slots_buf, cull_counts_buf }) {
			if (rid.is_valid()) {
				rd->free_rid(rid);
			}
		}
		phase2_candidates_buf = candidates;
		visible_instance_slots_buf = slots;
		cull_counts_buf = counts;
		cull_slot_capacity = new_cap;
	}
	if (p_min_counts > draw_count_capacity || depth_draw_counts_buf.is_null()) {
		uint32_t new_cap = MAX(draw_count_capacity, 64u);
		while (new_cap < p_min_counts) {
			new_cap *= 2;
		}
		const RID new_dc = rd->storage_buffer_create(new_cap * sizeof(uint32_t), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
		const RID new_bc = rd->storage_buffer_create(new_cap * sizeof(uint32_t), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
		ERR_FAIL_COND_V(new_dc.is_null() || new_bc.is_null(), false);
		rd->set_resource_name(new_dc, "Yutrel Depth Draw Counts");
		rd->set_resource_name(new_bc, "Yutrel Base Draw Counts");
		if (depth_draw_counts_buf.is_valid()) {
			rd->free_rid(depth_draw_counts_buf);
		}
		if (base_draw_counts_buf.is_valid()) {
			rd->free_rid(base_draw_counts_buf);
		}
		depth_draw_counts_buf = new_dc;
		base_draw_counts_buf = new_bc;
		draw_count_capacity = new_cap;
	}
	return true;
}

bool GPUScene::_ensure_transparent_indirect_buffer(uint32_t p_min_cmds) {
	if (p_min_cmds <= trans_indirect_capacity && trans_indirect_cmds_buf.is_valid()) {
		return true;
	}
	uint32_t new_cap = MAX(trans_indirect_capacity, 256u);
	while (new_cap < p_min_cmds) {
		new_cap *= 2;
	}
	RD *rd = RD::get_singleton();
	const RID new_buf = rd->storage_buffer_create(new_cap * INDIRECT_CMD_SIZE, {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	ERR_FAIL_COND_V(new_buf.is_null(), false);
	rd->set_resource_name(new_buf, "Yutrel Transparent Indirect Cmds");
	if (trans_indirect_cmds_buf.is_valid()) {
		rd->free_rid(trans_indirect_cmds_buf);
	}
	trans_indirect_cmds_buf = new_buf;
	trans_indirect_capacity = new_cap;
	return true;
}

bool GPUScene::_ensure_shadow_indirect_buffers(uint32_t p_min_cmds, uint32_t p_min_counts) {
	RD *rd = RD::get_singleton();
	if (p_min_cmds > shadow_indirect_capacity || shadow_indirect_cmds_buf.is_null()) {
		uint32_t new_cap = MAX(shadow_indirect_capacity, INITIAL_SLOT_CAPACITY);
		while (new_cap < p_min_cmds) {
			new_cap *= 2;
		}
		const RID new_buf = rd->storage_buffer_create(new_cap * INDIRECT_CMD_SIZE, {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
		ERR_FAIL_COND_V(new_buf.is_null(), false);
		rd->set_resource_name(new_buf, "Yutrel Shadow Indirect Cmds");
		if (shadow_indirect_cmds_buf.is_valid()) {
			rd->free_rid(shadow_indirect_cmds_buf);
		}
		shadow_indirect_cmds_buf = new_buf;
		shadow_indirect_capacity = new_cap;
	}
	if (p_min_counts > shadow_draw_count_capacity || shadow_draw_counts_buf.is_null()) {
		uint32_t new_cap = MAX(shadow_draw_count_capacity, 64u);
		while (new_cap < p_min_counts) {
			new_cap *= 2;
		}
		const RID new_cnt = rd->storage_buffer_create(new_cap * sizeof(uint32_t), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
		ERR_FAIL_COND_V(new_cnt.is_null(), false);
		rd->set_resource_name(new_cnt, "Yutrel Shadow Draw Counts");
		if (shadow_draw_counts_buf.is_valid()) {
			rd->free_rid(shadow_draw_counts_buf);
		}
		shadow_draw_counts_buf = new_cnt;
		shadow_draw_count_capacity = new_cap;
	}
	return true;
}

bool GPUScene::_sync_scene_buffers() {
	ERR_FAIL_COND_V(!geometry_pool.flush_packs(), false);
	if (skinning_pass && skinning_pass->has_pending()) {
		ERR_FAIL_COND_V(!skinning_pass->dispatch_pending(geometry_pool), false);
	}
	// Separate RD lists track the pool writes and the bounds consumed by expansion.
	// Forward-only emitters may have no GPUScene slots.
	if (particle_pass) {
		ERR_FAIL_COND_V(!particle_pass->dispatch_pending(geometry_pool), false);
	}
	if (next_slot == 0 && !materials_dirty && dirty_instance_indices.is_empty() && dirty_draw_indices.is_empty() && pending_particle_jobs.is_empty()) {
		return true;
	}
	ERR_FAIL_COND_V(!prepare(), false);
	ERR_FAIL_COND_V(!_ensure_slot_buffers(next_slot), false);

	if (materials_dirty && !cpu_materials.is_empty()) {
		ERR_FAIL_COND_V(!gpu_materials.upload(cpu_materials, "Yutrel GpuScene Materials"), false);
		materials_dirty = false;
	}
	for (ShaderEntry *se : shaders) {
		if (se->dirty && !se->param_bytes.is_empty()) {
			ERR_FAIL_COND_V(!se->param_buffer.upload(se->param_bytes, "Yutrel GpuScene Material Params"), false);
			se->dirty = false;
		}
	}
	_scatter_updates();
	if (!pending_particle_jobs.is_empty()) {
		if (particle_pass && !pending_particle_slot_map.is_empty()) {
			ERR_FAIL_COND_V(!particle_slot_map_buf.upload(pending_particle_slot_map, "Yutrel Particle Slot Map"), false);
			ERR_FAIL_COND_V(!particle_pass->expand(gpu_instances, particle_slot_map_buf.get_buffer(), RID(), pending_particle_jobs, gpu_draws), false);
		}
		pending_particle_jobs.clear();
		pending_particle_slot_map.clear();
	}
	return true;
}

uint32_t GPUScene::_get_or_create_shader_entry(RID p_shader_rid, uint64_t p_version, uint32_t p_param_stride) {
	if (const uint32_t *existing = shader_indices.getptr(p_shader_rid)) {
		ShaderEntry &se = *shaders[*existing];
		if (se.shader_version != p_version || se.param_stride != p_param_stride) {
			se.shader_version = p_version;
			if (se.param_stride != p_param_stride) {
				se.param_stride = p_param_stride;
				if (se.param_stride == 0) {
					se.param_count = 0;
					se.free_param_indices.clear();
					se.deferred_free_params.clear();
					se.param_bytes.clear();
				} else {
					se.param_bytes.resize_initialized(se.param_count * se.param_stride);
				}
				se.dirty = true;
			}
		}
		return *existing;
	}
	const uint32_t idx = shaders.size();
	ShaderEntry *se = memnew(ShaderEntry);
	se->shader_rid = p_shader_rid;
	se->shader_version = p_version;
	se->param_stride = p_param_stride;
	shaders.push_back(se);
	shader_indices.insert(p_shader_rid, idx);
	return idx;
}

const GPUScene::MaterialEntry &GPUScene::_resolve_material(RID p_material_rid, MaterialSystem &p_bridge) {
	if (const MaterialEntry *cached = material_entries.getptr(p_material_rid)) {
		return *cached;
	}

	MaterialEntry entry;
	MaterialSystem::Material mat;
	if (p_bridge.get_material(p_material_rid, mat, false, false)) {
		entry.valid = true;
		entry.revision = mat.revision;
		entry.is_forward = mat.is_forward();
		entry.cast_shadow = mat.render_config.cast_shadow;
		const bool is_decal = mat.is_decal();
		const bool fwd_shadow = entry.is_forward && mat.render_config.cast_shadow;
		const bool fwd_custom_shadow = fwd_shadow && (mat.render_config.has_custom_vertex || mat.render_config.has_custom_prepass);
		entry.is_forward_opaque_shadow = fwd_shadow && !fwd_custom_shadow;
		entry.is_forward_custom_shadow = fwd_custom_shadow;
		entry.is_transparent = !entry.is_forward && !is_decal && mat.transparent && mat.custom_shader_rid.is_valid();
		entry.is_opaque_deferred = !entry.is_forward && !is_decal && !entry.is_transparent && mat.custom_shader_rid.is_valid();
		entry.possible_shading_models = mat.possible_shading_models;
		entry.blend_mode = uint8_t(mat.blend_mode);
		entry.priority = mat.render_priority;

		if (entry.is_forward_opaque_shadow) {
			entry.structural_flags =
					((mat.data.flags & MaterialData::DOUBLE_SIDED) ? 2u : 0u) |
					((mat.data.flags & MaterialData::CULL_FRONT) ? 4u : 0u);
		}
		if (entry.is_opaque_deferred || entry.is_transparent) {
			const uint32_t param_size = uint32_t(mat.custom_ubo_bytes.size());
			entry.shader_version = mat.custom_shader_version;
			entry.shader_index = _get_or_create_shader_entry(mat.custom_shader_rid, mat.custom_shader_version, param_size);
			entry.structural_flags =
					((mat.data.flags & MaterialData::ALPHA_SCISSOR) ? 1u : 0u) |
					((mat.data.flags & MaterialData::DOUBLE_SIDED) ? 2u : 0u) |
					((mat.data.flags & MaterialData::CULL_FRONT) ? 4u : 0u) |
					(mat.render_config.has_custom_vertex ? 8u : 0u);

			ShaderEntry &se = *shaders[entry.shader_index];
			uint32_t param_index = UINT32_MAX;
			if (param_size > 0) {
				param_index = _alloc_param_index(se);
				const uint32_t req_bytes = se.param_count * param_size;
				if (se.param_bytes.size() < req_bytes) {
					se.param_bytes.resize_initialized(req_bytes);
				}
				uint8_t *dst = se.param_bytes.ptr() + param_index * param_size;
				memcpy(dst, mat.custom_ubo_bytes.ptr(), param_size);
				for (const CustomTextureBinding &tex : mat.custom_textures) {
					if (tex.param_offset + sizeof(uint32_t) > param_size) {
						continue;
					}
					const uint32_t packed = p_bridge.resolve_custom_texture(tex);
					memcpy(dst + tex.param_offset, &packed, sizeof(uint32_t));
				}
				se.dirty = true;
			}
			entry.param_index = param_index;
			entry.material_id = _alloc_material_id();

			RasterMaterialData &raster_mat = cpu_materials[entry.material_id];
			raster_mat.param_index = (param_index != UINT32_MAX) ? param_index : 0u;
			raster_mat.flags = mat.data.flags;
			raster_mat.alpha_scissor_threshold = mat.data.alpha_scissor_threshold;
			raster_mat.blend_mode = uint32_t(mat.blend_mode);
			materials_dirty = true;
		}
	}
	return material_entries.insert(p_material_rid, entry)->value;
}

void GPUScene::_refresh_dirty_materials(MaterialSystem &p_bridge) {
	const uint64_t bridge_rev = p_bridge.get_change_revision();
	const uint64_t tex_gen = p_bridge.get_bindless_texture_generation();
	const uint64_t tex_array_gen = p_bridge.get_bindless_texture_array_generation();
	const uint64_t tex_3d_gen = p_bridge.get_bindless_texture_3d_generation();
	bool any_shader_changed = false;
	for (ShaderEntry *se : shaders) {
		if (ShaderRegistry::get_version(se->shader_rid) != se->shader_version) {
			any_shader_changed = true;
			break;
		}
	}
	if (bridge_rev == last_bridge_revision && tex_gen == last_tex_gen && tex_array_gen == last_tex_array_gen && tex_3d_gen == last_tex_3d_gen && !any_shader_changed) {
		return;
	}

	const bool force_repack_textures = (tex_gen != last_tex_gen) || (tex_array_gen != last_tex_array_gen) || (tex_3d_gen != last_tex_3d_gen);
	bool structural_changed = false;
	LocalVector<RID> dead_materials;

	for (KeyValue<RID, MaterialEntry> &kv : material_entries) {
		const RID mat_rid = kv.key;
		MaterialEntry &entry = kv.value;
		const bool shader_changed = (entry.is_opaque_deferred || entry.is_transparent) && entry.shader_index < shaders.size() &&
				ShaderRegistry::get_version(shaders[entry.shader_index]->shader_rid) != entry.shader_version;
		if (!force_repack_textures && !shader_changed && bridge_rev == last_bridge_revision) {
			continue;
		}

		MaterialSystem::Material mat;
		const bool ok = p_bridge.get_material(mat_rid, mat, false, false);
		if (!ok) {
			if (entry.valid || entry.is_opaque_deferred || entry.is_transparent || entry.is_forward ||
					entry.material_id != UINT32_MAX || entry.param_index != UINT32_MAX) {
				structural_changed = true;
			}
			_release_material_slots(entry);
			dead_materials.push_back(mat_rid);
			continue;
		}

		const bool new_forward = mat.is_forward();
		const bool new_decal = mat.is_decal();
		const bool new_fwd_shadow = new_forward && mat.render_config.cast_shadow;
		const bool new_fwd_custom_shadow = new_fwd_shadow && (mat.render_config.has_custom_vertex || mat.render_config.has_custom_prepass);
		const bool new_fwd_opaque_shadow = new_fwd_shadow && !new_fwd_custom_shadow;
		const bool new_transparent = !new_forward && !new_decal && mat.transparent && mat.custom_shader_rid.is_valid();
		const bool new_opaque = !new_forward && !new_decal && !new_transparent && mat.custom_shader_rid.is_valid();
		const bool new_gpu_scene = new_opaque || new_transparent;
		const uint32_t new_struct_flags = new_gpu_scene
				? (((mat.data.flags & MaterialData::ALPHA_SCISSOR) ? 1u : 0u) |
						  ((mat.data.flags & MaterialData::DOUBLE_SIDED) ? 2u : 0u) |
						  ((mat.data.flags & MaterialData::CULL_FRONT) ? 4u : 0u) |
						  (mat.render_config.has_custom_vertex ? 8u : 0u))
				: (new_fwd_opaque_shadow
								  ? (((mat.data.flags & MaterialData::DOUBLE_SIDED) ? 2u : 0u) |
											((mat.data.flags & MaterialData::CULL_FRONT) ? 4u : 0u))
								  : 0u);
		const uint8_t new_blend_mode = uint8_t(mat.blend_mode);
		const int32_t new_priority = mat.render_priority;

		if (!force_repack_textures && !shader_changed && entry.valid &&
				entry.revision == mat.revision &&
				entry.cast_shadow == mat.render_config.cast_shadow &&
				entry.is_forward == new_forward &&
				entry.is_forward_opaque_shadow == new_fwd_opaque_shadow &&
				entry.is_forward_custom_shadow == new_fwd_custom_shadow &&
				entry.is_transparent == new_transparent &&
				entry.is_opaque_deferred == new_opaque &&
				entry.structural_flags == new_struct_flags &&
				entry.blend_mode == new_blend_mode &&
				entry.priority == new_priority &&
				entry.possible_shading_models == mat.possible_shading_models) {
			continue;
		}

		if (entry.cast_shadow != mat.render_config.cast_shadow ||
				entry.is_forward != new_forward || entry.is_forward_opaque_shadow != new_fwd_opaque_shadow ||
				entry.is_forward_custom_shadow != new_fwd_custom_shadow || entry.is_transparent != new_transparent ||
				entry.is_opaque_deferred != new_opaque || entry.structural_flags != new_struct_flags ||
				entry.blend_mode != new_blend_mode || entry.priority != new_priority ||
				entry.possible_shading_models != mat.possible_shading_models) {
			structural_changed = true;
		}

		entry.valid = true;
		entry.revision = mat.revision;
		entry.cast_shadow = mat.render_config.cast_shadow;
		entry.is_forward = new_forward;
		entry.is_forward_opaque_shadow = new_fwd_opaque_shadow;
		entry.is_forward_custom_shadow = new_fwd_custom_shadow;
		entry.is_transparent = new_transparent;
		entry.is_opaque_deferred = new_opaque;
		entry.possible_shading_models = mat.possible_shading_models;
		entry.structural_flags = new_struct_flags;
		entry.blend_mode = new_blend_mode;
		entry.priority = new_priority;

		if (new_gpu_scene) {
			const uint32_t param_size = uint32_t(mat.custom_ubo_bytes.size());
			const uint32_t new_shader_idx = _get_or_create_shader_entry(mat.custom_shader_rid, mat.custom_shader_version, param_size);
			if (entry.shader_index != new_shader_idx) {
				if (entry.param_index != UINT32_MAX) {
					_free_param_index(entry.shader_index, entry.param_index);
					entry.param_index = UINT32_MAX;
				}
				entry.shader_index = new_shader_idx;
				structural_changed = true;
			}
			entry.shader_version = mat.custom_shader_version;
			ShaderEntry &se = *shaders[new_shader_idx];
			if (param_size > 0) {
				if (entry.param_index == UINT32_MAX || entry.param_index >= se.param_count) {
					entry.param_index = _alloc_param_index(se);
				}
				const uint32_t req_bytes = se.param_count * param_size;
				if (se.param_bytes.size() < req_bytes) {
					se.param_bytes.resize_initialized(req_bytes);
				}
				uint8_t *dst = se.param_bytes.ptr() + entry.param_index * param_size;
				memcpy(dst, mat.custom_ubo_bytes.ptr(), param_size);
				for (const CustomTextureBinding &tex : mat.custom_textures) {
					if (tex.param_offset + sizeof(uint32_t) > param_size) {
						continue;
					}
					const uint32_t packed = p_bridge.resolve_custom_texture(tex);
					memcpy(dst + tex.param_offset, &packed, sizeof(uint32_t));
				}
				se.dirty = true;
			} else if (entry.param_index != UINT32_MAX) {
				_free_param_index(entry.shader_index, entry.param_index);
				entry.param_index = UINT32_MAX;
			}

			if (entry.material_id == UINT32_MAX) {
				entry.material_id = _alloc_material_id();
				structural_changed = true;
			}
			RasterMaterialData &rm = cpu_materials[entry.material_id];
			rm.param_index = (entry.param_index != UINT32_MAX) ? entry.param_index : 0u;
			rm.flags = mat.data.flags;
			rm.alpha_scissor_threshold = mat.data.alpha_scissor_threshold;
			rm.blend_mode = uint32_t(mat.blend_mode);
			materials_dirty = true;
		} else if (entry.material_id != UINT32_MAX || entry.param_index != UINT32_MAX) {
			_release_material_slots(entry);
			structural_changed = true;
		}
	}

	for (RID rid : dead_materials) {
		material_entries.erase(rid);
	}

	if (structural_changed) {
		++mat_structural_version;
	}
	last_bridge_revision = bridge_rev;
	last_tex_gen = p_bridge.get_bindless_texture_generation();
	last_tex_array_gen = p_bridge.get_bindless_texture_array_generation();
	last_tex_3d_gen = p_bridge.get_bindless_texture_3d_generation();
}

void GPUScene::begin_view(uint64_t p_frame, bool p_camera_mirrored, const Vector3 &p_camera_position, const Vector3 &p_camera_forward, MaterialSystem &p_bridge, const Vector3 &p_camera_up) {
	current_frame = p_frame;
	++view_serial;
	camera_mirrored = p_camera_mirrored;
	camera_position = p_camera_position;
	camera_forward = p_camera_forward;
	camera_up = p_camera_up;
	pending_particle_jobs.clear();
	pending_particle_slot_map.clear();
	geometry_pool.begin_frame(p_frame);
	_reclaim_slots();
	_refresh_dirty_materials(p_bridge);

	visible_slots.clear();
	instance_group_starts.clear();
	instance_group_map.clear();
	visible_shading_models = 0;
	visible_object_count = 0;
	visible_primitive_count = 0;
	transparent_object_count = 0;
	transparent_primitive_count = 0;
	active_depth_buckets.clear();
	active_base_buckets.clear();
	transparent_items.clear();
	transparent_runs.clear();
	last_checked_mesh_rid = RID();
	last_checked_mesh_mat_ver = 0;
#ifdef TOOLS_ENABLED
	frame_render_hash = 14695981039346656037ull;
#endif

	const uint32_t shader_count = MAX(1u, shaders.size());
	const uint32_t depth_buckets = 4u + shader_count * 8u;
	const uint32_t base_buckets = shader_count * 8u;
	depth_bucket_max.resize_initialized(depth_buckets);
	base_bucket_max.resize_initialized(base_buckets);
	memset(depth_bucket_max.ptr(), 0, depth_buckets * sizeof(uint32_t));
	memset(base_bucket_max.ptr(), 0, base_buckets * sizeof(uint32_t));
}

void GPUScene::_update_record_transform(InstanceRecord &r_rec, const RenderGeometryInstanceBase &p_instance,
		const Transform3D &p_prev_transform, const Basis *p_normal_basis, const real_t *p_determinant) {
	if (unlikely(r_rec.multimesh_rid.is_valid())) {
		auto *meshes = RendererRD::MeshStorage::get_singleton();
		RendererRD::MeshStorage::MultiMeshCPUView mm_view;
		if (!meshes->multimesh_get_cpu_view(r_rec.multimesh_rid, mm_view)) {
			return;
		}
		const bool has_motion = (&p_prev_transform != &p_instance.transform) && (p_prev_transform != p_instance.transform);
		r_rec.has_motion_prev = has_motion;
		if (has_motion) {
			r_rec.motion_frame = current_frame;
		}
		uint32_t cached_sub = UINT32_MAX;
		Transform3D world_xform;
		InstanceData inst;
		bool sub_mirrored = false;
		bool any_mirrored_changed = false;
#ifdef TOOLS_ENABLED
		uint64_t h = 14695981039346656037ull;
#endif
		for (SurfaceSlot &s : r_rec.slots) {
			if (s.sub_instance >= mm_view.count) {
				continue;
			}
			if (s.sub_instance != cached_sub) {
				cached_sub = s.sub_instance;
				const Transform3D local_xform = mm_view.get_transform(cached_sub);
				world_xform = p_instance.transform * local_xform;
				const real_t sub_det = world_xform.basis.determinant();
				if (!Math::is_finite(sub_det) || sub_det == 0) {
					continue;
				}
				sub_mirrored = sub_det < 0;
				inst = InstanceData();
				inst.set_transform(world_xform, world_xform.basis.inverse().transposed());
				inst.set_instance_data(mm_view.get_color(cached_sub), mm_view.get_custom_data(cached_sub));
				if (sub_mirrored) {
					inst.flags |= InstanceData::MIRRORED;
				}
				if (has_motion) {
					const Transform3D prev_world = p_prev_transform * local_xform;
					RendererRD::MaterialStorage::store_transform_transposed_3x4(prev_world, &inst.prev_model[0][0]);
				} else {
					memcpy(inst.prev_model, inst.model, sizeof(inst.model));
					inst.flags |= InstanceData::STATIC_TRANSFORM;
				}
#ifdef TOOLS_ENABLED
				h = hash_bytes_fnv64(h, &inst.model[0][0], sizeof(inst.model) + sizeof(inst.normal) + sizeof(inst.prev_model));
#endif
			}
			const bool mirrored_changed = sub_mirrored != s.mirrored;
			s.mirrored = sub_mirrored;
			inst.material_id = s.material_id;
			dirty_instance_indices.push_back(s.slot_id);
			dirty_instance_data.push_back(inst);
			if (s.is_transparent) {
				s.world_aabb_center = world_xform.xform(Vector3(s.draw_record.local_aabb_center[0], s.draw_record.local_aabb_center[1], s.draw_record.local_aabb_center[2]));
			} else if (mirrored_changed) {
				s.flags ^= 2u;
				s.draw_record.flags = s.flags;
				dirty_draw_indices.push_back(s.slot_id);
				dirty_draw_data.push_back(s.draw_record);
				any_mirrored_changed = true;
			}
		}
		if (any_mirrored_changed) {
			_rebuild_record_slot_cache(r_rec);
		}
#ifdef TOOLS_ENABLED
		h = hash_djb2_one_64(r_rec.mesh_rid.get_id(), h);
		h = hash_djb2_one_64(r_rec.synced_pool_version, h);
		h = hash_djb2_one_64(r_rec.synced_multimesh_version, h);
		r_rec.cached_hash = h;
#endif
		return;
	}

	const real_t det = p_determinant ? *p_determinant : p_instance.transform.basis.determinant();
	if (!Math::is_finite(det) || det == 0) {
		return;
	}
	const bool new_mirrored = det < 0;
	const bool mirrored_changed = new_mirrored != r_rec.mirrored;
	r_rec.mirrored = new_mirrored;

	InstanceData inst;
	inst.set_transform(p_instance.transform, p_normal_basis ? *p_normal_basis : p_instance.transform.basis.inverse().transposed());
	if (new_mirrored) {
		inst.flags |= InstanceData::MIRRORED;
	}
	const bool has_motion = (&p_prev_transform != &p_instance.transform) && (p_prev_transform != p_instance.transform);
	if (has_motion) {
		RendererRD::MaterialStorage::store_transform_transposed_3x4(p_prev_transform, &inst.prev_model[0][0]);
		r_rec.has_motion_prev = true;
		r_rec.motion_frame = current_frame;
	} else {
		memcpy(inst.prev_model, inst.model, sizeof(inst.model));
		inst.flags |= InstanceData::STATIC_TRANSFORM;
		r_rec.has_motion_prev = false;
	}

	for (SurfaceSlot &s : r_rec.slots) {
		inst.material_id = s.material_id;
		dirty_instance_indices.push_back(s.slot_id);
		dirty_instance_data.push_back(inst);
		if (s.is_transparent) {
			s.world_aabb_center = p_instance.transform.xform(Vector3(s.draw_record.local_aabb_center[0], s.draw_record.local_aabb_center[1], s.draw_record.local_aabb_center[2]));
		} else if (mirrored_changed) {
			s.flags ^= 2u;
			s.mirrored = new_mirrored;
			s.draw_record.flags = s.flags;
			dirty_draw_indices.push_back(s.slot_id);
			dirty_draw_data.push_back(s.draw_record);
		}
	}
	if (mirrored_changed) {
		_rebuild_record_slot_cache(r_rec);
	}
#ifdef TOOLS_ENABLED
	r_rec.cached_hash = hash_bytes_fnv64(14695981039346656037ull, &inst.model[0][0], sizeof(inst.model) + sizeof(inst.normal) + sizeof(inst.prev_model));
	r_rec.cached_hash = hash_djb2_one_64(r_rec.mesh_rid.get_id(), r_rec.cached_hash);
	r_rec.cached_hash = hash_djb2_one_64(r_rec.synced_pool_version, r_rec.cached_hash);
	for (const SurfaceSlot &s : r_rec.slots) {
		r_rec.cached_hash = hash_djb2_one_64((uint64_t(s.material_id) << 32) | s.flags, r_rec.cached_hash);
	}
#endif
}

void GPUScene::_rebuild_record(InstanceRecord &r_rec, const RenderGeometryInstanceBase &p_instance,
		const Transform3D &p_prev_transform, const Basis *p_normal_basis, const real_t *p_determinant, MaterialSystem &p_bridge, bool p_teleported) {
	_free_record_slots(r_rec);
	r_rec.cast_double_sided_shadows = p_instance.data->cast_double_sided_shadows;
	r_rec.visible_shading_models = 0;
	r_rec.mesh_rid = RID();
	r_rec.multimesh_rid = RID();
	r_rec.particles_rid = RID();
	r_rec.synced_particle_amount = 0;
	r_rec.synced_particle_trail_divisor = 1;
	r_rec.synced_particle_local_coords = false;
	r_rec.synced_particle_meshes.clear();
	r_rec.synced_particle_pool_meshes.clear();
	r_rec.synced_particle_pool_versions.clear();
	r_rec.synced_particle_mat_versions.clear();
	r_rec.synced_particle_passes.clear();
	r_rec.synced_mesh_passes.clear();
	r_rec.synced_multimesh_version = 0;
	r_rec.mesh_entry = nullptr;
	r_rec.is_dynamic_skinned = false;
	r_rec.synced_skin_pose_revision = 0;
	r_rec.synced_curr_ping = 0;
	r_rec.synced_prev_ping = 0;
	r_rec.synced_dynamic_aabb = AABB();

	const auto &data = *p_instance.data;
	const bool is_multimesh = data.base_type == RSE::INSTANCE_MULTIMESH;
	if (!is_multimesh && data.base_type != RSE::INSTANCE_MESH) {
		return;
	}
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	RendererRD::MeshStorage::MultiMeshCPUView mm_view;
	RID mesh_rid = data.base;
	if (is_multimesh) {
		r_rec.multimesh_rid = data.base;
		r_rec.synced_multimesh_version = meshes->multimesh_get_data_version(data.base);
		if (!meshes->multimesh_get_cpu_view(data.base, mm_view)) {
			return;
		}
		mesh_rid = mm_view.mesh;
	}

	void *const *surfaces = nullptr;
	uint32_t surface_count = 0;
	if (is_multimesh) {
		meshes->mesh_get_surfaces_if_rigid(mesh_rid, surfaces, surface_count);
	} else {
		meshes->mesh_get_surfaces(mesh_rid, surfaces, surface_count);
	}
	if (surface_count == 0) {
		return;
	}
	if (!is_multimesh) {
		const real_t det = p_determinant ? *p_determinant : p_instance.transform.basis.determinant();
		if (!Math::is_finite(det) || det == 0) {
			return;
		}
		r_rec.mirrored = det < 0;
	} else {
		r_rec.mirrored = false;
	}

	const GeometryPool::MeshEntry *pool_mesh = geometry_pool.ensure_mesh(mesh_rid);
	if (!pool_mesh) {
		return;
	}
	r_rec.mesh_rid = mesh_rid;
	r_rec.mesh_entry = pool_mesh;
	r_rec.synced_pool_version = pool_mesh->pool_version;
	r_rec.synced_mesh_mat_version = meshes->mesh_get_material_version(mesh_rid);

	const SkinningPass::InstanceState *skin_state = nullptr;
	if (!is_multimesh && skinning_pass != nullptr) {
		skin_state = skinning_pass->ensure_instance(p_instance, p_teleported, geometry_pool);
		if (skin_state != nullptr) {
			r_rec.is_dynamic_skinned = true;
			r_rec.synced_skin_pose_revision = skin_state->pose_revision;
			r_rec.synced_curr_ping = skin_state->curr_ping;
			r_rec.synced_prev_ping = skin_state->prev_ping;
			r_rec.synced_dynamic_aabb = data.aabb;
		}
	}

	struct ResolvedSurface {
		GPUDrawRecord draw_record;
		Vector3 aabb_center;
		uint32_t material_id = 0;
		uint32_t shader_index = 0;
		uint32_t base_flags = 0; // without mirrored bit 1
		uint32_t primitive_count = 0;
		uint32_t surface_index = 0;
		int32_t priority = 0;
		uint8_t blend_bucket = 0;
		bool cull_front = false;
		bool is_transparent = false;
		bool is_shadow_only = false;
	};
	LocalVector<ResolvedSurface> resolved_surfaces;
	const uint32_t count = MIN(surface_count, uint32_t(pool_mesh->surfaces.size()));
	resolved_surfaces.reserve(count);
	for (uint32_t s_idx = 0; s_idx < count; ++s_idx) {
		const GeometryPool::SurfaceRange &sr = pool_mesh->surfaces[s_idx];
		if (!sr.valid) {
			continue;
		}
		for (RID mat_rid : MaterialSystem::get_surface_passes(p_instance, surfaces[s_idx], int(s_idx))) {
			if (mat_rid.is_valid()) {
				r_rec.synced_mesh_passes.push_back({ mat_rid, RendererRD::MaterialStorage::get_singleton()->material_get_next_pass(mat_rid) });
			}
			const MaterialEntry &me = _resolve_material(mat_rid, p_bridge);
			if (!me.valid) {
				continue;
			}
			if (me.is_forward) {
				if (me.is_forward_custom_shadow) {
					r_rec.has_forward_custom_shadow = true;
					continue;
				}
				if (!me.is_forward_opaque_shadow) {
					continue;
				}
			} else if (!me.is_opaque_deferred && !me.is_transparent) {
				continue;
			}

			if (me.is_opaque_deferred) {
				r_rec.visible_shading_models |= me.possible_shading_models;
			}

			const bool shadow_only = me.is_forward_opaque_shadow;
			const bool alpha_scissor = !shadow_only && (me.structural_flags & 1u) != 0;
			const bool double_sided = (me.structural_flags & 2u) != 0;
			const bool cull_front = (me.structural_flags & 4u) != 0;
			const bool custom_vertex = !shadow_only && (me.structural_flags & 8u) != 0;
			const bool shadow_ds = data.cast_double_sided_shadows || double_sided;

			AABB local_aabb = sr.local_aabb;
			int32_t v_offset = int32_t(sr.first_vertex);
			int32_t prev_v_offset = v_offset;
			if (skin_state != nullptr && s_idx < skin_state->surfaces.size() && skin_state->surfaces[s_idx].valid) {
				v_offset = int32_t(skin_state->get_curr_vertex_offset(s_idx));
				prev_v_offset = int32_t(skin_state->get_prev_vertex_offset(s_idx));
				if (data.aabb.has_surface()) {
					local_aabb.merge_with(data.aabb);
				}
				local_aabb.grow_by(0.25f);
			} else if (custom_vertex) {
				local_aabb.grow_by(MAX(0.25f, local_aabb.get_longest_axis_size() * 0.05f));
			}
			const Vector3 aabb_center = local_aabb.position + local_aabb.size * 0.5f;
			const Vector3 aabb_extent = local_aabb.size * 0.5f;
			const uint32_t mat_id = shadow_only ? 0u : me.material_id;
			const uint32_t sh_idx = shadow_only ? 0u : me.shader_index;

			ResolvedSurface rs;
			rs.aabb_center = aabb_center;
			rs.material_id = mat_id;
			rs.shader_index = sh_idx;
			rs.base_flags = (double_sided ? 1u : 0u) | (alpha_scissor ? 4u : 0u) | (shadow_ds ? 8u : 0u) | (custom_vertex ? 16u : 0u);
			rs.primitive_count = sr.index_count / 3u;
			rs.surface_index = s_idx;
			rs.priority = me.priority;
			rs.blend_bucket = me.is_transparent ? transparent_blend_bucket(me.blend_mode) : 0u;
			rs.cull_front = cull_front;
			rs.is_transparent = me.is_transparent;
			rs.is_shadow_only = shadow_only;
			rs.draw_record.local_aabb_center[0] = aabb_center.x;
			rs.draw_record.local_aabb_center[1] = aabb_center.y;
			rs.draw_record.local_aabb_center[2] = aabb_center.z;
			rs.draw_record.first_index = sr.first_index;
			rs.draw_record.local_aabb_extent[0] = aabb_extent.x;
			rs.draw_record.local_aabb_extent[1] = aabb_extent.y;
			rs.draw_record.local_aabb_extent[2] = aabb_extent.z;
			rs.draw_record.index_count = sr.index_count;
			rs.draw_record.vertex_offset = v_offset;
			rs.draw_record.shader_index = sh_idx;
			rs.draw_record.prev_vertex_offset = prev_v_offset;
			resolved_surfaces.push_back(rs);
		}
	}
	if (resolved_surfaces.is_empty()) {
		return;
	}

	const bool has_motion = (&p_prev_transform != &p_instance.transform) && (p_prev_transform != p_instance.transform);
	r_rec.has_motion_prev = has_motion;
	if (has_motion) {
		r_rec.motion_frame = current_frame;
	}

	const uint32_t sub_count = is_multimesh ? mm_view.count : 1u;
	r_rec.slots.reserve(sub_count * resolved_surfaces.size());
#ifdef TOOLS_ENABLED
	uint64_t h = 14695981039346656037ull;
#endif
	for (uint32_t sub = 0; sub < sub_count; ++sub) {
		Transform3D world_xform = p_instance.transform;
		Transform3D local_xform;
		Color sub_color(1, 1, 1, 1);
		Color sub_custom(0, 0, 0, 0);
		real_t sub_det = 1.0;
		if (is_multimesh) {
			local_xform = mm_view.get_transform(sub);
			world_xform = p_instance.transform * local_xform;
			sub_det = world_xform.basis.determinant();
			if (!Math::is_finite(sub_det) || sub_det == 0) {
				continue;
			}
			sub_color = mm_view.get_color(sub);
			sub_custom = mm_view.get_custom_data(sub);
		} else {
			sub_det = p_determinant ? *p_determinant : world_xform.basis.determinant();
		}
		const bool sub_mirrored = sub_det < 0;

		InstanceData inst;
		inst.set_transform(world_xform, (!is_multimesh && p_normal_basis) ? *p_normal_basis : world_xform.basis.inverse().transposed());
		inst.set_instance_data(sub_color, sub_custom);
		if (sub_mirrored) {
			inst.flags |= InstanceData::MIRRORED;
		}
		if (has_motion) {
			const Transform3D prev_world = is_multimesh ? (p_prev_transform * local_xform) : p_prev_transform;
			RendererRD::MaterialStorage::store_transform_transposed_3x4(prev_world, &inst.prev_model[0][0]);
		} else {
			memcpy(inst.prev_model, inst.model, sizeof(inst.model));
			inst.flags |= InstanceData::STATIC_TRANSFORM;
		}
#ifdef TOOLS_ENABLED
		h = hash_bytes_fnv64(h, &inst.model[0][0], sizeof(inst.model) + sizeof(inst.normal) + sizeof(inst.prev_model));
		if (is_multimesh) {
			h = hash_bytes_fnv64(h, &inst.instance_color[0], sizeof(inst.instance_color) + sizeof(inst.instance_custom));
		}
#endif
		for (const ResolvedSurface &rs : resolved_surfaces) {
			const bool eff_mirrored = sub_mirrored != rs.cull_front;
			const uint32_t flags = rs.base_flags | (eff_mirrored ? 2u : 0u);
			const uint32_t slot_id = _alloc_slot();
			GPUDrawRecord rec = rs.draw_record;
			rec.flags = flags;

			inst.material_id = rs.material_id;
			dirty_instance_indices.push_back(slot_id);
			dirty_instance_data.push_back(inst);
			dirty_draw_indices.push_back(slot_id);
			dirty_draw_data.push_back(rec);

			SurfaceSlot slot;
			slot.slot_id = slot_id;
			slot.material_id = rs.material_id;
			slot.shader_index = rs.shader_index;
			slot.flags = flags;
			slot.primitive_count = rs.primitive_count;
			slot.surface_index = rs.surface_index;
			slot.sub_instance = sub;
			slot.priority = rs.priority;
			slot.blend_bucket = rs.blend_bucket;
			slot.is_transparent = rs.is_transparent;
			slot.is_shadow_only = rs.is_shadow_only;
			slot.mirrored = sub_mirrored;
			if (rs.is_transparent) {
				slot.world_aabb_center = world_xform.xform(rs.aabb_center);
			}
			slot.draw_record = rec;
			r_rec.slots.push_back(slot);
		}
	}

	_rebuild_record_slot_cache(r_rec);
#ifdef TOOLS_ENABLED
	h = hash_djb2_one_64(r_rec.mesh_rid.get_id(), h);
	h = hash_djb2_one_64(r_rec.synced_pool_version, h);
	if (r_rec.is_dynamic_skinned) {
		h = hash_djb2_one_64(r_rec.synced_skin_pose_revision, h);
	}
	if (is_multimesh) {
		h = hash_djb2_one_64(r_rec.synced_multimesh_version, h);
	}
	for (const SurfaceSlot &s : r_rec.slots) {
		h = hash_djb2_one_64((uint64_t(s.material_id) << 32) | s.flags, h);
	}
	r_rec.cached_hash = h;
#endif
}

void GPUScene::_rebuild_particle_record(InstanceRecord &r_rec, const RenderGeometryInstanceBase &p_instance,
		const ParticlePass::ParticleInfo &p_info, const real_t *p_determinant, MaterialSystem &p_bridge) {
	_free_record_slots(r_rec);
	r_rec.cast_double_sided_shadows = p_instance.data->cast_double_sided_shadows;
	r_rec.visible_shading_models = 0;
	r_rec.mesh_rid = RID();
	r_rec.multimesh_rid = RID();
	r_rec.particles_rid = p_instance.data->base;
	r_rec.mesh_entry = nullptr;
	r_rec.is_dynamic_skinned = false;
	r_rec.synced_particle_amount = p_info.count;
	r_rec.synced_particle_trail_divisor = p_info.trail_divisor;
	r_rec.synced_particle_local_coords = p_info.use_local_coords;
	r_rec.particle_expanded_serial = 0;
	r_rec.synced_particle_meshes.clear();
	r_rec.synced_particle_pool_meshes.clear();
	r_rec.synced_particle_pool_versions.clear();
	r_rec.synced_particle_mat_versions.clear();
	if (r_rec.particle_sort_id == 0) {
		r_rec.particle_sort_id = next_particle_sort_id++;
	}

	const real_t emitter_det = p_determinant ? *p_determinant : p_instance.transform.basis.determinant();
	const bool emitter_mirrored = p_info.use_local_coords && Math::is_finite(emitter_det) && (emitter_det < 0);
	r_rec.mirrored = emitter_mirrored;

	auto *ps = RendererRD::ParticlesStorage::get_singleton();
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	if (!ps || !meshes || p_info.count == 0) {
		return;
	}

	const int draw_passes = ps->particles_get_draw_passes(r_rec.particles_rid);
	if (draw_passes <= 0) {
		return;
	}

	r_rec.synced_particle_meshes.reserve(draw_passes);
	r_rec.synced_particle_pool_meshes.reserve(draw_passes);
	r_rec.synced_particle_pool_versions.reserve(draw_passes);
	r_rec.synced_particle_mat_versions.reserve(draw_passes);

	const auto &data = *p_instance.data;
	const InstanceData zero_inst = {};

	for (int pass_idx = 0; pass_idx < draw_passes; ++pass_idx) {
		const RID mesh_rid = ps->particles_get_draw_pass_mesh(r_rec.particles_rid, pass_idx);
		r_rec.synced_particle_meshes.push_back(mesh_rid);
		if (mesh_rid.is_null()) {
			r_rec.synced_particle_pool_meshes.push_back(nullptr);
			r_rec.synced_particle_pool_versions.push_back(0);
			r_rec.synced_particle_mat_versions.push_back(0);
			continue;
		}
		void *const *surfaces = nullptr;
		uint32_t surface_count = 0;
		meshes->mesh_get_surfaces(mesh_rid, surfaces, surface_count);
		const GeometryPool::MeshEntry *pool_mesh = surface_count > 0 ? geometry_pool.ensure_mesh(mesh_rid) : nullptr;
		r_rec.synced_particle_pool_meshes.push_back(pool_mesh);
		r_rec.synced_particle_pool_versions.push_back(pool_mesh ? pool_mesh->pool_version : 0);
		r_rec.synced_particle_mat_versions.push_back(meshes->mesh_get_material_version(mesh_rid));
		if (!pool_mesh || surface_count == 0) {
			continue;
		}

		const uint32_t count = MIN(surface_count, uint32_t(pool_mesh->surfaces.size()));
		for (uint32_t s_idx = 0; s_idx < count; ++s_idx) {
			const GeometryPool::SurfaceRange &sr = pool_mesh->surfaces[s_idx];
			if (!sr.valid) {
				continue;
			}
			// Reject oversized skinned draws before reserving a slot per particle and pass.
			if (p_info.trail_divisor > 1 && uint64_t(sr.vertex_count) * p_info.count > ParticlePass::TRAIL_VERTEX_BUDGET) {
				constexpr uint64_t skin = RSE::ARRAY_FORMAT_BONES | RSE::ARRAY_FORMAT_WEIGHTS;
				if ((meshes->mesh_surface_get_format(surfaces[s_idx]) & skin) == skin) {
					WARN_PRINT_ONCE("Yutrel: skipping particle trail surface exceeding the dynamic vertex budget.");
					continue;
				}
			}
			for (RID mat_rid : MaterialSystem::get_surface_passes(p_instance, surfaces[s_idx], int(s_idx))) {
				if (mat_rid.is_valid()) {
					r_rec.synced_particle_passes.push_back({ mat_rid, RendererRD::MaterialStorage::get_singleton()->material_get_next_pass(mat_rid) });
				}
				const MaterialEntry &me = _resolve_material(mat_rid, p_bridge);
				if (!me.valid) {
					continue;
				}
				if (me.is_forward) {
					if (me.is_forward_custom_shadow) {
						r_rec.has_forward_custom_shadow = true;
						continue;
					}
					if (!me.is_forward_opaque_shadow) {
						continue;
					}
				} else if (!me.is_opaque_deferred && !me.is_transparent) {
					continue;
				}
				if (p_info.trail_divisor > 1) {
					const uint64_t end = uint64_t(next_slot) + p_info.count - MIN(free_slots.size(), p_info.count);
					const uint64_t limit = MIN(RD::get_singleton()->limit_get(RD::LIMIT_MAX_STORAGE_BUFFER_SIZE), uint64_t(1) << 28);
					if (end > slot_capacity && (end > limit / sizeof(InstanceData) || uint64_t(Math::next_power_of_2(uint32_t(end))) * sizeof(InstanceData) > limit)) {
						WARN_PRINT_ONCE("Yutrel: skipping particle trail pass exceeding the GPUScene instance buffer limit.");
						continue;
					}
				}

				if (me.is_opaque_deferred) {
					r_rec.visible_shading_models |= me.possible_shading_models;
				}

				const bool shadow_only = me.is_forward_opaque_shadow;
				const bool alpha_scissor = !shadow_only && (me.structural_flags & 1u) != 0;
				const bool double_sided = (me.structural_flags & 2u) != 0;
				const bool cull_front = (me.structural_flags & 4u) != 0;
				const bool custom_vertex = !shadow_only && (me.structural_flags & 8u) != 0;
				const bool shadow_ds = data.cast_double_sided_shadows || double_sided;
				const bool eff_mirrored = emitter_mirrored != cull_front;
				const uint32_t flags = (double_sided ? 1u : 0u) | (eff_mirrored ? 2u : 0u) | (alpha_scissor ? 4u : 0u) | (shadow_ds ? 8u : 0u) | (custom_vertex ? 16u : 0u);

				AABB local_aabb = sr.local_aabb;
				if (custom_vertex) {
					local_aabb.grow_by(MAX(0.25f, local_aabb.get_longest_axis_size() * 0.05f));
				}
				const Vector3 aabb_center = local_aabb.position + local_aabb.size * 0.5f;
				const Vector3 aabb_extent = local_aabb.size * 0.5f;
				const uint32_t mat_id = shadow_only ? 0u : me.material_id;
				const uint32_t sh_idx = shadow_only ? 0u : me.shader_index;
				const uint8_t blend_bucket = me.is_transparent ? transparent_blend_bucket(me.blend_mode) : 0u;
				const uint32_t surface_key = r_rec.particle_groups.size();

				GPUDrawRecord draw_rec;
				draw_rec.local_aabb_center[0] = aabb_center.x;
				draw_rec.local_aabb_center[1] = aabb_center.y;
				draw_rec.local_aabb_center[2] = aabb_center.z;
				draw_rec.first_index = sr.first_index;
				draw_rec.local_aabb_extent[0] = aabb_extent.x;
				draw_rec.local_aabb_extent[1] = aabb_extent.y;
				draw_rec.local_aabb_extent[2] = aabb_extent.z;
				draw_rec.index_count = sr.index_count;
				draw_rec.vertex_offset = int32_t(sr.first_vertex);
				draw_rec.shader_index = sh_idx;
				draw_rec.flags = flags;
				draw_rec.prev_vertex_offset = int32_t(sr.first_vertex);

				ParticleSurfaceGroup group;
				group.mesh = mesh_rid;
				group.surface_index = s_idx;
				group.material_id = mat_id;
				group.instance_flags = 0u;
				group.slot_ids.reserve(p_info.count);

				InstanceData init_inst = zero_inst;
				init_inst.material_id = mat_id;

				r_rec.slots.reserve(r_rec.slots.size() + p_info.count);
				for (uint32_t i = 0; i < p_info.count; ++i) {
					const uint32_t slot_id = _alloc_slot();
					// Trail expansion initializes every slot, including dead and over-budget trails.
					if (p_info.trail_divisor == 1) {
						dirty_instance_indices.push_back(slot_id);
						dirty_instance_data.push_back(init_inst);
					}
					dirty_draw_indices.push_back(slot_id);
					dirty_draw_data.push_back(draw_rec);

					SurfaceSlot slot;
					slot.slot_id = slot_id;
					slot.material_id = mat_id;
					slot.shader_index = sh_idx;
					slot.flags = flags;
					slot.primitive_count = sr.index_count / 3u;
					slot.surface_index = surface_key;
					slot.sub_instance = i;
					slot.priority = me.priority;
					slot.blend_bucket = blend_bucket;
					slot.is_transparent = me.is_transparent;
					slot.is_shadow_only = shadow_only;
					slot.cast_shadow = me.cast_shadow;
					slot.mirrored = emitter_mirrored;
					slot.draw_record = draw_rec;
					r_rec.slots.push_back(slot);
					group.slot_ids.push_back(slot_id);
				}
				r_rec.particle_groups.push_back(std::move(group));
			}
		}
	}

	_rebuild_record_slot_cache(r_rec);
}

void GPUScene::_queue_particle_expand(InstanceRecord &r_rec, const RenderGeometryInstanceBase &p_instance,
		const Transform3D &p_prev_transform, const ParticlePass::ParticleInfo &p_info) {
	if (r_rec.particle_expanded_serial == view_serial || r_rec.particle_groups.is_empty() || p_info.instance_buffer.is_null()) {
		return;
	}
	r_rec.particle_expanded_serial = view_serial;

	for (const ParticleSurfaceGroup &group : r_rec.particle_groups) {
		const uint32_t count = MIN(p_info.count, uint32_t(group.slot_ids.size()));
		if (count == 0) {
			continue;
		}
		const uint32_t map_base = pending_particle_slot_map.size();
		pending_particle_slot_map.resize_uninitialized(map_base + count);
		memcpy(pending_particle_slot_map.ptr() + map_base, group.slot_ids.ptr(), count * sizeof(uint32_t));

		ParticlePass::DispatchItem item = particle_pass->make_dispatch(p_instance, p_prev_transform, p_info, group.mesh, group.surface_index, geometry_pool);
		ParticlePass::ExpandJob &job = item.job;
		job.job_flags |= ParticlePass::JOB_USE_SLOT_MAP;
		job.particle_count = count;
		job.dst_base = map_base;
		job.material_id = group.material_id;
		job.base_flags |= group.instance_flags;
		pending_particle_jobs.push_back(item);
	}
}

GPUScene::InstanceRecord *GPUScene::_sync_record(const RenderGeometryInstanceBase &p_instance, InstanceSyncState &r_sync,
		const Transform3D &p_prev_transform, const Basis *p_normal_basis, const real_t *p_determinant, MaterialSystem &p_bridge, bool p_teleported) {
	InstanceRecord *rec = static_cast<InstanceRecord *>(r_sync.record);
	if (unlikely(!rec)) {
		rec = memnew(InstanceRecord);
		rec->owner = &p_instance;
		rec->sync = &r_sync;
		r_sync.record = rec;
		all_records.push_back(rec);
	}

	if (unlikely(p_instance.data->base_type == RSE::INSTANCE_PARTICLES)) {
		ParticlePass::ParticleInfo p_info;
		if (!particle_pass || !particle_pass->resolve_particles(p_instance, camera_forward, camera_up, p_teleported, p_info)) {
			if (particle_pass && rec->synced_particle_trail_divisor > 1) {
				particle_pass->release_trails(&p_instance, geometry_pool);
			}
			if (rec->particles_rid.is_valid() || !rec->slots.is_empty()) {
				_free_record_slots(*rec);
				rec->particles_rid = RID();
				rec->synced_particle_amount = 0;
				rec->synced_particle_trail_divisor = 1;
				rec->synced_particle_meshes.clear();
				rec->synced_particle_pool_meshes.clear();
				rec->synced_particle_pool_versions.clear();
				rec->synced_particle_mat_versions.clear();
			}
			return rec;
		}

		if (rec->synced_particle_trail_divisor > 1 && p_info.trail_divisor == 1) {
			particle_pass->release_trails(&p_instance, geometry_pool);
		}
		auto *ps = RendererRD::ParticlesStorage::get_singleton();
		auto *meshes = RendererRD::MeshStorage::get_singleton();
		const real_t emitter_det = p_determinant ? *p_determinant : p_instance.transform.basis.determinant();
		const bool emitter_mirrored = p_info.use_local_coords && Math::is_finite(emitter_det) && (emitter_det < 0);
		const int draw_passes = ps ? ps->particles_get_draw_passes(p_instance.data->base) : 0;

		bool particle_dirty =
				rec->particles_rid != p_instance.data->base ||
				rec->synced_particle_amount != p_info.count ||
				rec->synced_particle_trail_divisor != p_info.trail_divisor ||
				rec->synced_particle_local_coords != p_info.use_local_coords ||
				rec->mirrored != emitter_mirrored ||
				rec->synced_structural_version != r_sync.structural_version ||
				rec->synced_mat_structural_version != mat_structural_version ||
				rec->cast_double_sided_shadows != p_instance.data->cast_double_sided_shadows ||
				int(rec->synced_particle_meshes.size()) != draw_passes;

		if (!particle_dirty && ps && meshes) {
			for (int pass_idx = 0; pass_idx < draw_passes; ++pass_idx) {
				const RID mesh_rid = ps->particles_get_draw_pass_mesh(p_instance.data->base, pass_idx);
				if (mesh_rid != rec->synced_particle_meshes[pass_idx]) {
					particle_dirty = true;
					break;
				}
				if (mesh_rid.is_valid()) {
					const GeometryPool::MeshEntry *pm = rec->synced_particle_pool_meshes[pass_idx];
					if (!pm || pm->dirty || pm->pool_version != rec->synced_particle_pool_versions[pass_idx] ||
							meshes->mesh_get_material_version(mesh_rid) != rec->synced_particle_mat_versions[pass_idx]) {
						particle_dirty = true;
						break;
					}
				}
			}
		}

		// Native Yutrel materials can change next_pass without bumping the
		// material bridge revision. Check only links used by this emitter.
		if (!particle_dirty) {
			auto *ms = RendererRD::MaterialStorage::get_singleton();
			for (const Pair<RID, RID> &link : rec->synced_particle_passes) {
				if (!ms->owns_material(link.first) || ms->material_get_next_pass(link.first) != link.second) {
					particle_dirty = true;
					break;
				}
			}
		}

		if (unlikely(particle_dirty)) {
			_rebuild_particle_record(*rec, p_instance, p_info, p_determinant, p_bridge);
			rec->synced_structural_version = r_sync.structural_version;
			rec->synced_transform_version = r_sync.transform_version;
			rec->synced_mat_structural_version = mat_structural_version;
			const uint32_t shader_count = MAX(1u, shaders.size());
			const uint32_t depth_buckets = 4u + shader_count * 8u;
			const uint32_t base_buckets = shader_count * 8u;
			if (depth_bucket_max.size() < depth_buckets) {
				const uint32_t old = depth_bucket_max.size();
				depth_bucket_max.resize_initialized(depth_buckets);
				memset(depth_bucket_max.ptr() + old, 0, (depth_buckets - old) * sizeof(uint32_t));
			}
			if (base_bucket_max.size() < base_buckets) {
				const uint32_t old = base_bucket_max.size();
				base_bucket_max.resize_initialized(base_buckets);
				memset(base_bucket_max.ptr() + old, 0, (base_buckets - old) * sizeof(uint32_t));
			}
			if (shadow_bucket_max.size() < depth_buckets) {
				const uint32_t old = shadow_bucket_max.size();
				shadow_bucket_max.resize_initialized(depth_buckets);
				memset(shadow_bucket_max.ptr() + old, 0, (depth_buckets - old) * sizeof(uint32_t));
			}
		}

		const Vector3 local_center = p_instance.data->aabb.has_surface() ? p_instance.data->aabb.get_center() : Vector3();
		rec->particle_emitter_center = p_instance.transform.xform(local_center);
		_queue_particle_expand(*rec, p_instance, p_prev_transform, p_info);
#ifdef TOOLS_ENABLED
		rec->cached_hash = hash_djb2_one_64(p_info.frame_counter, hash_djb2_one_64(rec->particles_rid.get_id(), p_info.count));
#endif
		return rec;
	}

	uint64_t mesh_mat_ver = 0;
	if (likely(rec->mesh_rid.is_valid())) {
		if (rec->mesh_rid == last_checked_mesh_rid) {
			mesh_mat_ver = last_checked_mesh_mat_ver;
		} else {
			mesh_mat_ver = RendererRD::MeshStorage::get_singleton()->mesh_get_material_version(rec->mesh_rid);
			last_checked_mesh_rid = rec->mesh_rid;
			last_checked_mesh_mat_ver = mesh_mat_ver;
		}
	}

	const bool is_mm = p_instance.data->base_type == RSE::INSTANCE_MULTIMESH;
	const RID mm_rid = is_mm ? p_instance.data->base : RID();
	const uint64_t mm_ver = is_mm ? RendererRD::MeshStorage::get_singleton()->multimesh_get_data_version(mm_rid) : 0;

	const bool maybe_dynamic_skinned = (skinning_pass != nullptr) && !is_mm && (p_instance.data->base_type == RSE::INSTANCE_MESH) &&
			(rec->is_dynamic_skinned || p_instance.data->skeleton.is_valid() || (rec->mesh_entry ? rec->mesh_entry->has_blend_shapes : SkinningPass::is_dynamic_skinned_instance(p_instance)));
	const SkinningPass::InstanceState *skin_state = nullptr;
	if (unlikely(maybe_dynamic_skinned)) {
		skin_state = skinning_pass->ensure_instance(p_instance, p_teleported, geometry_pool);
	}

	bool structural_dirty =
			rec->synced_structural_version != r_sync.structural_version ||
			rec->synced_mat_structural_version != mat_structural_version ||
			rec->cast_double_sided_shadows != p_instance.data->cast_double_sided_shadows ||
			rec->multimesh_rid != mm_rid ||
			rec->is_dynamic_skinned != (skin_state != nullptr) ||
			(is_mm && rec->synced_multimesh_version != mm_ver) ||
			(rec->mesh_entry && (rec->mesh_entry->dirty || rec->synced_pool_version != rec->mesh_entry->pool_version)) ||
			(rec->mesh_rid.is_valid() && rec->synced_mesh_mat_version != mesh_mat_ver);

	if (!structural_dirty && !rec->synced_mesh_passes.is_empty()) {
		auto *ms = RendererRD::MaterialStorage::get_singleton();
		for (const Pair<RID, RID> &link : rec->synced_mesh_passes) {
			if (!ms->owns_material(link.first) || ms->material_get_next_pass(link.first) != link.second) {
				structural_dirty = true;
				break;
			}
		}
	}

	if (unlikely(structural_dirty)) {
		_rebuild_record(*rec, p_instance, p_prev_transform, p_normal_basis, p_determinant, p_bridge, p_teleported);
		rec->synced_structural_version = r_sync.structural_version;
		rec->synced_transform_version = r_sync.transform_version;
		rec->synced_mat_structural_version = mat_structural_version;
		// New shaders may have been registered during rebuild; ensure bucket count vectors fit.
		const uint32_t shader_count = MAX(1u, shaders.size());
		const uint32_t depth_buckets = 4u + shader_count * 8u;
		const uint32_t base_buckets = shader_count * 8u;
		if (depth_bucket_max.size() < depth_buckets) {
			const uint32_t old = depth_bucket_max.size();
			depth_bucket_max.resize_initialized(depth_buckets);
			memset(depth_bucket_max.ptr() + old, 0, (depth_buckets - old) * sizeof(uint32_t));
		}
		if (base_bucket_max.size() < base_buckets) {
			const uint32_t old = base_bucket_max.size();
			base_bucket_max.resize_initialized(base_buckets);
			memset(base_bucket_max.ptr() + old, 0, (base_buckets - old) * sizeof(uint32_t));
		}
		if (shadow_bucket_max.size() < depth_buckets) {
			const uint32_t old = shadow_bucket_max.size();
			shadow_bucket_max.resize_initialized(depth_buckets);
			memset(shadow_bucket_max.ptr() + old, 0, (depth_buckets - old) * sizeof(uint32_t));
		}
	} else {
		if (unlikely(rec->synced_transform_version != r_sync.transform_version ||
					 (rec->has_motion_prev && rec->motion_frame != current_frame))) {
			_update_record_transform(*rec, p_instance, p_prev_transform, p_normal_basis, p_determinant);
			rec->synced_transform_version = r_sync.transform_version;
		}
		if (unlikely(skin_state != nullptr &&
					 (rec->synced_skin_pose_revision != skin_state->pose_revision ||
							 rec->synced_curr_ping != skin_state->curr_ping ||
							 rec->synced_prev_ping != skin_state->prev_ping ||
							 rec->synced_dynamic_aabb != p_instance.data->aabb))) {
			const AABB &inst_aabb = p_instance.data->aabb;
			for (SurfaceSlot &s : rec->slots) {
				if (s.surface_index >= skin_state->surfaces.size() || !skin_state->surfaces[s.surface_index].valid) {
					continue;
				}
				s.draw_record.vertex_offset = int32_t(skin_state->get_curr_vertex_offset(s.surface_index));
				s.draw_record.prev_vertex_offset = int32_t(skin_state->get_prev_vertex_offset(s.surface_index));
				if (rec->mesh_entry && s.surface_index < rec->mesh_entry->surfaces.size()) {
					AABB dyn_aabb = rec->mesh_entry->surfaces[s.surface_index].local_aabb;
					if (inst_aabb.has_surface()) {
						dyn_aabb.merge_with(inst_aabb);
					}
					dyn_aabb.grow_by(0.25f);
					const Vector3 center = dyn_aabb.position + dyn_aabb.size * 0.5f;
					const Vector3 extent = dyn_aabb.size * 0.5f;
					s.draw_record.local_aabb_center[0] = center.x;
					s.draw_record.local_aabb_center[1] = center.y;
					s.draw_record.local_aabb_center[2] = center.z;
					s.draw_record.local_aabb_extent[0] = extent.x;
					s.draw_record.local_aabb_extent[1] = extent.y;
					s.draw_record.local_aabb_extent[2] = extent.z;
					if (s.is_transparent) {
						s.world_aabb_center = p_instance.transform.xform(center);
					}
				}
				dirty_draw_indices.push_back(s.slot_id);
				dirty_draw_data.push_back(s.draw_record);
			}
			rec->synced_skin_pose_revision = skin_state->pose_revision;
			rec->synced_curr_ping = skin_state->curr_ping;
			rec->synced_prev_ping = skin_state->prev_ping;
			rec->synced_dynamic_aabb = inst_aabb;
#ifdef TOOLS_ENABLED
			rec->cached_hash = hash_djb2_one_64(skin_state->pose_revision, rec->cached_hash);
#endif
		}
	}
	return rec;
}

void GPUScene::add_instance(const RenderGeometryInstanceBase &p_instance, InstanceSyncState &r_sync,
		const Transform3D &p_prev_transform, const Basis *p_normal_basis, const real_t *p_determinant, MaterialSystem &p_bridge, bool p_teleported) {
	InstanceRecord *rec = _sync_record(p_instance, r_sync, p_prev_transform, p_normal_basis, p_determinant, p_bridge, p_teleported);

	if (!rec->slots.is_empty()) {
		visible_shading_models |= rec->visible_shading_models;
		if (!rec->opaque_slot_ids.is_empty()) {
			const uint32_t add_count = rec->opaque_slot_ids.size();
			const uint32_t prev_size = visible_slots.size();
			visible_slots.resize_uninitialized(prev_size + add_count);
			memcpy(visible_slots.ptr() + prev_size, rec->opaque_slot_ids.ptr(), add_count * sizeof(uint32_t));
			visible_object_count += add_count;
			visible_primitive_count += rec->opaque_primitive_count;
			const uint32_t cam_flip = camera_mirrored ? 2u : 0u;
			uint32_t *dmax = depth_bucket_max.ptr();
			uint32_t *bmax = base_bucket_max.ptr();
			uint32_t first = prev_size;
			for (const CachedOpaqueBucket &ob : rec->opaque_bucket_counts) {
				const uint32_t eff_cull = (ob.flags & 3u) ^ cam_flip;
				const bool scissor = (ob.flags & 4u) != 0;
				const bool custom_vertex = (ob.flags & 16u) != 0;
				const uint32_t d_bucket = (scissor || custom_vertex) ? (4u + ob.shader_index * 8u + (scissor ? 4u : 0u) + eff_cull) : eff_cull;
				const uint32_t b_bucket = ob.shader_index * 8u + (scissor ? 4u : 0u) + eff_cull;
				// Each deformed trail has a distinct base vertex and cannot share an instanced command.
				if ((rec->multimesh_rid.is_valid() || (rec->particles_rid.is_valid() && rec->synced_particle_trail_divisor == 1)) && ob.count > 1) {
					// Zero denotes a singleton. The GPU compacts each group inside its input range.
					instance_group_starts.push_back(first);
					const uint32_t old_size = instance_group_map.size();
					instance_group_map.resize_uninitialized(first + ob.count);
					std::fill_n(instance_group_map.ptr() + old_size, first - old_size, 0u);
					std::fill_n(instance_group_map.ptr() + first, ob.count, instance_group_starts.size());
					// At most one command per group per phase. Base retains both phases.
					dmax[d_bucket] += 1u;
					bmax[b_bucket] += 2u;
				} else {
					dmax[d_bucket] += ob.count;
					bmax[b_bucket] += ob.count;
				}
				first += ob.count;
			}
		}
		if (unlikely(rec->has_transparent_slots)) {
			const bool is_particles = rec->particles_rid.is_valid();
			const float particle_dist = is_particles ? (camera_position - rec->particle_emitter_center).dot(camera_forward) : 0.0f;
			const uint64_t particle_order_hi = is_particles ? (uint64_t(rec->particle_sort_id) << 32) : 0ull;
			for (const SurfaceSlot &s : rec->slots) {
				if (likely(!s.is_transparent || s.is_shadow_only)) {
					continue;
				}
				const float dist = is_particles ? particle_dist : (camera_position - s.world_aabb_center).dot(camera_forward);
				const uint32_t state_key = (s.shader_index << 2u) | uint32_t(s.blend_bucket);
				// Keep equal-priority passes in authored order and particles in storage order within each pass.
				const uint64_t order_key = is_particles ? (particle_order_hi | uint64_t(s.surface_index * rec->synced_particle_amount + s.sub_instance)) : uint64_t(s.slot_id);
				transparent_items.push_back({ s.priority, dist, state_key, s.slot_id, s.shader_index, s.blend_bucket, order_key });
				++transparent_object_count;
				transparent_primitive_count += s.primitive_count;
			}
		}
#ifdef TOOLS_ENABLED
		frame_render_hash = hash_djb2_one_64(rec->cached_hash, frame_render_hash);
#endif
	}
}

void GPUScene::begin_shadow_pass() {
	++shadow_pass_serial;
	shadow_slots.clear();
	active_shadow_buckets.clear();
	shadow_layer_cmd_stride = 0;
	shadow_layer_bucket_count = 0;
	const uint32_t shader_count = MAX(1u, shaders.size());
	const uint32_t shadow_buckets = 4u + shader_count * 8u;
	shadow_bucket_max.resize_initialized(shadow_buckets);
	memset(shadow_bucket_max.ptr(), 0, shadow_buckets * sizeof(uint32_t));
}

bool GPUScene::add_shadow_instance(const RenderGeometryInstanceBase &p_instance, InstanceSyncState &r_sync,
		const Transform3D &p_prev_transform, const Basis *p_normal_basis, const real_t *p_determinant, MaterialSystem &p_bridge, bool p_teleported) {
	InstanceRecord *rec = _sync_record(p_instance, r_sync, p_prev_transform, p_normal_basis, p_determinant, p_bridge, p_teleported);
	if (rec->shadow_seen_serial != shadow_pass_serial) {
		rec->shadow_seen_serial = shadow_pass_serial;
		if (!rec->shadow_slot_ids.is_empty()) {
			const uint32_t add_count = rec->shadow_slot_ids.size();
			const uint32_t prev_size = shadow_slots.size();
			shadow_slots.resize_uninitialized(prev_size + add_count);
			memcpy(shadow_slots.ptr() + prev_size, rec->shadow_slot_ids.ptr(), add_count * sizeof(uint32_t));
			uint32_t *smax = shadow_bucket_max.ptr();
			for (const CachedShadowBucket &sb : rec->shadow_bucket_counts) {
				smax[sb.bucket] += sb.count;
			}
		}
	}
	return rec->has_forward_custom_shadow;
}

void GPUScene::notify_geometry_freed(InstanceSyncState &r_sync) {
	InstanceRecord *rec = static_cast<InstanceRecord *>(r_sync.record);
	if (!rec) {
		return;
	}
	if (particle_pass && rec->particles_rid.is_valid()) {
		particle_pass->release_trails(rec->owner, geometry_pool);
	}
	_free_record_slots(*rec);
	r_sync.record = nullptr;
	rec->sync = nullptr;
	rec->owner = nullptr;
	// Swap-remove from all_records and delete.
	for (uint32_t i = 0; i < all_records.size(); ++i) {
		if (all_records[i] == rec) {
			all_records[i] = all_records[all_records.size() - 1];
			all_records.remove_at(all_records.size() - 1);
			break;
		}
	}
	memdelete(rec);
}

void GPUScene::_scatter_updates() {
	if (dirty_instance_indices.is_empty() && dirty_draw_indices.is_empty()) {
		return;
	}
	const bool has_inst = !dirty_instance_indices.is_empty();
	const bool has_draw = !dirty_draw_indices.is_empty();
	if (has_inst) {
		ERR_FAIL_COND(!scatter_inst_indices_buf.upload(dirty_instance_indices, "Yutrel Scatter Instance Indices"));
		ERR_FAIL_COND(!scatter_inst_data_buf.upload(dirty_instance_data, "Yutrel Scatter Instance Data"));
	}
	if (has_draw) {
		ERR_FAIL_COND(!scatter_draw_indices_buf.upload(dirty_draw_indices, "Yutrel Scatter Draw Indices"));
		ERR_FAIL_COND(!scatter_draw_data_buf.upload(dirty_draw_data, "Yutrel Scatter Draw Data"));
	}

	RD *rd = RD::get_singleton();
	const ScopedGpuLabel label("Yutrel GpuScene Scatter", Color(0.4, 0.7, 0.6));
	const RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, scatter_shader.pipeline);
	if (has_inst) {
		const RD::Uniform uniforms[3] = {
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, scatter_inst_indices_buf.get_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, scatter_inst_data_buf.get_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, gpu_instances),
		};
		constexpr uint32_t vec4_per_inst = sizeof(InstanceData) / 16u;
		const ScatterParams sp = { uint32_t(dirty_instance_indices.size()), vec4_per_inst, 0, 0 };
		rd->compute_list_push_descriptors(cl, uniforms, 0);
		rd->compute_list_set_push_constant(cl, &sp, sizeof(sp));
		rd->compute_list_dispatch(cl, (uint32_t(dirty_instance_indices.size()) * vec4_per_inst + 63u) / 64u, 1, 1);
	}
	if (has_draw) {
		const RD::Uniform uniforms[3] = {
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, scatter_draw_indices_buf.get_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, scatter_draw_data_buf.get_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, gpu_draws),
		};
		constexpr uint32_t vec4_per_draw = sizeof(GPUDrawRecord) / 16u;
		const ScatterParams sp = { uint32_t(dirty_draw_indices.size()), vec4_per_draw, 0, 0 };
		rd->compute_list_push_descriptors(cl, uniforms, 0);
		rd->compute_list_set_push_constant(cl, &sp, sizeof(sp));
		rd->compute_list_dispatch(cl, (uint32_t(dirty_draw_indices.size()) * vec4_per_draw + 63u) / 64u, 1, 1);
	}
	rd->compute_list_end();

	dirty_instance_indices.clear();
	dirty_instance_data.clear();
	dirty_draw_indices.clear();
	dirty_draw_data.clear();
}

bool GPUScene::finalize_and_cull_phase1(RID p_frame_buffer, const CullHZBParams &p_prev_hzb) {
	// Always sync geometry packs, materials, and scatter updates even if this view has only transparent draws.
	ERR_FAIL_COND_V(!_sync_scene_buffers(), false);
	if (visible_slots.is_empty()) {
		return true;
	}

	// 3. Build contiguous indirect command slices for active buckets.
	const uint32_t depth_buckets = depth_bucket_max.size();
	const uint32_t base_buckets = base_bucket_max.size();
	depth_bucket_offsets.resize_initialized(depth_buckets);
	base_bucket_offsets.resize_initialized(base_buckets);

	uint32_t depth_cursor = 0;
	for (uint32_t b = 0; b < depth_buckets; ++b) {
		depth_bucket_offsets[b] = depth_cursor;
		const uint32_t max_draws = depth_bucket_max[b];
		if (max_draws == 0) {
			continue;
		}
		ActiveBucket ab;
		ab.bucket_id = b;
		ab.cmd_offset_bytes = depth_cursor * INDIRECT_CMD_SIZE;
		ab.count_offset_bytes = b * sizeof(uint32_t);
		ab.max_draw_count = max_draws;
		if (b < 4u) {
			ab.cull_key = uint8_t(b);
			ab.alpha_scissor = false;
		} else {
			const uint32_t custom_idx = b - 4u;
			ab.shader_index = custom_idx / 8u;
			ab.alpha_scissor = ((custom_idx & 4u) != 0);
			ab.cull_key = uint8_t(custom_idx & 3u);
			const ShaderEntry &se = *shaders[ab.shader_index];
			ab.custom_shader = se.shader_rid;
			ab.shader_version = se.shader_version;
			ab.param_buffer = se.param_buffer.get_buffer();
		}
		active_depth_buckets.push_back(ab);
		depth_cursor += max_draws;
	}

	uint32_t base_cursor = 0;
	for (uint32_t b = 0; b < base_buckets; ++b) {
		base_bucket_offsets[b] = base_cursor;
		const uint32_t max_draws = base_bucket_max[b];
		if (max_draws == 0) {
			continue;
		}
		ActiveBucket ab;
		ab.bucket_id = b;
		ab.cmd_offset_bytes = base_cursor * INDIRECT_CMD_SIZE;
		ab.count_offset_bytes = b * sizeof(uint32_t);
		ab.max_draw_count = max_draws;
		ab.shader_index = b / 8u;
		ab.alpha_scissor = ((b & 4u) != 0);
		ab.cull_key = uint8_t(b & 3u);
		const ShaderEntry &se = *shaders[ab.shader_index];
		ab.custom_shader = se.shader_rid;
		ab.shader_version = se.shader_version;
		ab.param_buffer = se.param_buffer.get_buffer();
		active_base_buckets.push_back(ab);
		base_cursor += max_draws;
	}

	const uint32_t max_cmds = MAX(1u, MAX(depth_cursor, base_cursor));
	const uint32_t max_counts = MAX(1u, MAX(depth_buckets, base_buckets));
	ERR_FAIL_COND_V(!_ensure_indirect_buffers(max_cmds, max_counts, visible_slots.size()), false);
	const uint32_t group_count = instance_group_starts.size();
	if (group_count != 0) {
		// [one-based group ID per input, first input index per group].
		const uint32_t old_size = instance_group_map.size();
		instance_group_map.resize_uninitialized(visible_slots.size() + group_count);
		std::fill_n(instance_group_map.ptr() + old_size, visible_slots.size() - old_size, 0u);
		memcpy(instance_group_map.ptr() + visible_slots.size(), instance_group_starts.ptr(), group_count * sizeof(uint32_t));
		ERR_FAIL_COND_V(!instance_group_map_buf.upload(instance_group_map, "Yutrel Instance Groups"), false);
	}
	ERR_FAIL_COND_V(!visible_slots_buf.upload(visible_slots, "Yutrel Visible Slots"), false);
	ERR_FAIL_COND_V(!depth_bucket_offsets_buf.upload(depth_bucket_offsets, "Yutrel Depth Bucket Offsets"), false);
	ERR_FAIL_COND_V(!base_bucket_offsets_buf.upload(base_bucket_offsets, "Yutrel Base Bucket Offsets"), false);

	// 4. Clear indirect draw counters & run Phase 1 GPU frustum (+ prev-frame HZB) culling.
	RD *rd = RD::get_singleton();
	const bool use_hzb = p_prev_hzb.is_valid();
	const ScopedGpuLabel label(use_hzb ? Span<char>("Yutrel GPU Cull Phase 1") : Span<char>("Yutrel GPU Cull"), Color(0.25, 0.8, 0.55));
	rd->buffer_clear(depth_draw_counts_buf, 0, depth_buckets * sizeof(uint32_t));
	rd->buffer_clear(base_draw_counts_buf, 0, base_buckets * sizeof(uint32_t));
	if (use_hzb || group_count != 0) {
		rd->buffer_clear(cull_counts_buf, 0, (1u + 2u * group_count) * sizeof(uint32_t));
	}

	RD::Uniform uniforms[15];
	_fill_cull_uniforms(uniforms, p_frame_buffer, visible_slots_buf.get_buffer(),
			depth_bucket_offsets_buf.get_buffer(), base_bucket_offsets_buf.get_buffer(),
			depth_indirect_cmds_buf, depth_draw_counts_buf, use_hzb ? p_prev_hzb.furthest_hzb : RID());
	CullParams cp;
	fill_hzb_params(cp, p_prev_hzb);
	cp.visible_count = uint32_t(visible_slots.size());
	cp.camera_mirrored = camera_mirrored ? 1u : 0u;
	cp.depth_bucket_count = depth_buckets;
	cp.base_bucket_count = base_buckets;
	cp.phase = 0u;
	cp.group_count = group_count;
	dispatch_cull_list(rd, cull_shader.pipeline, uniforms, &cp, 1u);
	return true;
}

void GPUScene::_fill_cull_uniforms(RD::Uniform (&r_uniforms)[15], RID p_frame_buffer, RID p_slots, RID p_offsets_a, RID p_offsets_b,
		RID p_cmds_a, RID p_counts_a, RID p_hzb_tex) const {
	const RID hzb_tex = p_hzb_tex.is_valid()
			? p_hzb_tex
			: RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	r_uniforms[0] = RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer);
	r_uniforms[1] = RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, gpu_instances);
	r_uniforms[2] = RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, gpu_draws);
	r_uniforms[3] = RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_slots);
	r_uniforms[4] = RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_offsets_a);
	r_uniforms[5] = RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_offsets_b);
	r_uniforms[6] = RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, p_cmds_a);
	r_uniforms[7] = RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_counts_a);
	r_uniforms[8] = RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, base_indirect_cmds_buf);
	r_uniforms[9] = RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, base_draw_counts_buf);
	r_uniforms[10] = RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 10, phase2_candidates_buf);
	r_uniforms[11] = RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 11, cull_counts_buf);
	r_uniforms[12] = RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 12, hzb_tex);
	r_uniforms[13] = RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 13, visible_instance_slots_buf);
	r_uniforms[14] = RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 14, instance_group_map_buf.get_buffer().is_valid() ? instance_group_map_buf.get_buffer() : p_slots);
}

bool GPUScene::cull_phase2(RID p_frame_buffer, const CullHZBParams &p_curr_hzb) {
	if (visible_slots.is_empty() || !p_curr_hzb.is_valid()) {
		return true;
	}
	const uint32_t depth_buckets = depth_bucket_max.size();
	const uint32_t base_buckets = base_bucket_max.size();

	RD *rd = RD::get_singleton();
	const ScopedGpuLabel label("Yutrel GPU Cull Phase 2", Color(0.25, 0.75, 0.65));
	// Reset only depth counts so Phase 2 Depth Prepass renders exclusively rescued draws,
	// while BasePass counts retain Phase 1 draws and receive rescued Phase 2 appends.
	rd->buffer_clear(depth_draw_counts_buf, 0, depth_buckets * sizeof(uint32_t));

	RD::Uniform uniforms[15];
	_fill_cull_uniforms(uniforms, p_frame_buffer, visible_slots_buf.get_buffer(),
			depth_bucket_offsets_buf.get_buffer(), base_bucket_offsets_buf.get_buffer(),
			depth_indirect_cmds_buf, depth_draw_counts_buf, p_curr_hzb.furthest_hzb);
	CullParams cp;
	fill_hzb_params(cp, p_curr_hzb);
	cp.visible_count = uint32_t(visible_slots.size());
	cp.camera_mirrored = camera_mirrored ? 1u : 0u;
	cp.depth_bucket_count = depth_buckets;
	cp.base_bucket_count = base_buckets;
	cp.phase = 1u;
	cp.group_count = instance_group_starts.size();
	dispatch_cull_list(rd, cull_shader.pipeline, uniforms, &cp, 1u);
	return true;
}

bool GPUScene::cull_transparent(RID p_frame_buffer, const CullHZBParams &p_opaque_hzb) {
	ERR_FAIL_COND_V(!_sync_scene_buffers(), false);
	transparent_runs.clear();
	if (transparent_items.is_empty()) {
		return true;
	}
	ERR_FAIL_COND_V(!prepare(), false);
	ERR_FAIL_COND_V(!_ensure_indirect_buffers(1u, 1u), false);

	const uint32_t count = transparent_items.size();
	transparent_items.sort_custom<ByTransparentSortItem>();

	trans_sorted_slots.resize_uninitialized(count);
	uint32_t *dst_slots = trans_sorted_slots.ptr();
	const TransparentSortItem *items = transparent_items.ptr();

	uint32_t run_start = 0;
	for (uint32_t i = 0; i < count; ++i) {
		dst_slots[i] = items[i].slot_id;
		const bool end_of_run = (i + 1u == count) || (items[i + 1u].state_key != items[run_start].state_key);
		if (end_of_run) {
			const TransparentSortItem &head = items[run_start];
			const ShaderEntry &se = *shaders[head.shader_index];
			TransparentRun run;
			run.first_cmd = run_start;
			run.cmd_count = (i + 1u) - run_start;
			run.shader_index = head.shader_index;
			run.custom_shader = se.shader_rid;
			run.shader_version = se.shader_version;
			run.param_buffer = se.param_buffer.get_buffer();
			run.blend_bucket = head.blend_bucket;
			transparent_runs.push_back(run);
			run_start = i + 1u;
		}
	}

	ERR_FAIL_COND_V(!_ensure_transparent_indirect_buffer(count), false);
	ERR_FAIL_COND_V(!trans_sorted_slots_buf.upload(trans_sorted_slots, "Yutrel Transparent Sorted Slots"), false);

	RD *rd = RD::get_singleton();
	const ScopedGpuLabel label("Yutrel GPU Transparent Cull", Color(0.45, 0.75, 0.9));
	// Bind valid scene buffers for unused opaque bindings in the shared layout.
	const RID sorted_buf = trans_sorted_slots_buf.get_buffer();
	RD::Uniform uniforms[15];
	_fill_cull_uniforms(uniforms, p_frame_buffer, sorted_buf, sorted_buf, sorted_buf,
			trans_indirect_cmds_buf, depth_draw_counts_buf, p_opaque_hzb.is_valid() ? p_opaque_hzb.furthest_hzb : RID());
	CullParams cp;
	fill_hzb_params(cp, p_opaque_hzb);
	cp.visible_count = count;
	cp.camera_mirrored = camera_mirrored ? 1u : 0u;
	cp.phase = 2u;
	dispatch_cull_list(rd, cull_shader.pipeline, uniforms, &cp, 1u);
	return true;
}

bool GPUScene::cull_shadow_cascades(RID p_frame_buffer, const LocalVector<ShadowCascadeView> &p_cascades) {
	ERR_FAIL_COND_V(!_sync_scene_buffers(), false);
	active_shadow_buckets.clear();
	shadow_layer_cmd_stride = 0;
	shadow_layer_bucket_count = 0;
	if (shadow_slots.is_empty() || p_cascades.is_empty()) {
		return true;
	}
	ERR_FAIL_COND_V(!prepare(), false);
	ERR_FAIL_COND_V(!_ensure_indirect_buffers(1u, 1u), false);

	const uint32_t bucket_count = shadow_bucket_max.size();
	bool any_mirrored = false;
	for (const ShadowCascadeView &c : p_cascades) {
		if (c.mirrored) {
			any_mirrored = true;
			break;
		}
	}
	if (unlikely(any_mirrored)) {
		// Symmetrize cull_key pairs (b vs b ^ 2) so mirrored cascades fit in the same layout.
		for (uint32_t b = 0; b < bucket_count; b += 4u) {
			for (uint32_t ds = 0; ds < 2u; ++ds) {
				const uint32_t b0 = b + ds;
				const uint32_t b1 = b0 + 2u;
				if (b1 < bucket_count) {
					const uint32_t m = MAX(shadow_bucket_max[b0], shadow_bucket_max[b1]);
					shadow_bucket_max[b0] = m;
					shadow_bucket_max[b1] = m;
				}
			}
		}
	}

	shadow_bucket_offsets.resize_initialized(bucket_count);
	uint32_t cursor = 0;
	for (uint32_t b = 0; b < bucket_count; ++b) {
		shadow_bucket_offsets[b] = cursor;
		const uint32_t max_draws = shadow_bucket_max[b];
		if (max_draws == 0) {
			continue;
		}
		ActiveBucket ab;
		ab.bucket_id = b;
		ab.cmd_offset_bytes = cursor * INDIRECT_CMD_SIZE;
		ab.count_offset_bytes = b * sizeof(uint32_t);
		ab.max_draw_count = max_draws;
		if (b < 4u) {
			ab.cull_key = uint8_t(b);
			ab.alpha_scissor = false;
		} else {
			const uint32_t custom_idx = b - 4u;
			ab.shader_index = custom_idx / 8u;
			ab.alpha_scissor = ((custom_idx & 4u) != 0);
			ab.cull_key = uint8_t(custom_idx & 3u);
			const ShaderEntry &se = *shaders[ab.shader_index];
			ab.custom_shader = se.shader_rid;
			ab.shader_version = se.shader_version;
			ab.param_buffer = se.param_buffer.get_buffer();
		}
		active_shadow_buckets.push_back(ab);
		cursor += max_draws;
	}
	if (cursor == 0) {
		return true;
	}

	shadow_layer_cmd_stride = cursor;
	shadow_layer_bucket_count = bucket_count;
	const uint32_t layer_count = p_cascades.size();
	ERR_FAIL_COND_V(!_ensure_shadow_indirect_buffers(layer_count * shadow_layer_cmd_stride, layer_count * shadow_layer_bucket_count), false);
	ERR_FAIL_COND_V(!shadow_slots_buf.upload(shadow_slots, "Yutrel Shadow Slots"), false);
	ERR_FAIL_COND_V(!shadow_bucket_offsets_buf.upload(shadow_bucket_offsets, "Yutrel Shadow Bucket Offsets"), false);

	RD *rd = RD::get_singleton();
	const ScopedGpuLabel label("Yutrel GPU Shadow Cull", Color(0.3, 0.45, 0.75));
	rd->buffer_clear(shadow_draw_counts_buf, 0, layer_count * shadow_layer_bucket_count * sizeof(uint32_t));

	const RID shadow_offsets_buf = shadow_bucket_offsets_buf.get_buffer();
	RD::Uniform uniforms[15];
	_fill_cull_uniforms(uniforms, p_frame_buffer, shadow_slots_buf.get_buffer(),
			shadow_offsets_buf, shadow_offsets_buf, shadow_indirect_cmds_buf, shadow_draw_counts_buf, RID());

	const uint32_t slot_count = uint32_t(shadow_slots.size());
	LocalVector<CullParams> layer_params;
	layer_params.resize_initialized(layer_count);
	for (uint32_t l = 0; l < layer_count; ++l) {
		CullParams &cp = layer_params[l];
		store_projection_rows(p_cascades[l].vp, cp.hzb_vp);
		cp.visible_count = slot_count;
		cp.camera_mirrored = p_cascades[l].mirrored ? 1u : 0u;
		cp.depth_bucket_count = shadow_layer_bucket_count;
		cp.base_bucket_count = l * shadow_layer_cmd_stride;
		cp.phase = 3u;
		cp.use_hzb = l * shadow_layer_bucket_count;
	}
	dispatch_cull_list(rd, cull_shader.pipeline, uniforms, layer_params.ptr(), layer_count);
	return true;
}

#ifdef TOOLS_ENABLED
uint64_t GPUScene::get_render_hash(uint64_t p_hash) const {
	p_hash = hash_djb2_one_64(frame_render_hash, p_hash);
	p_hash = hash_djb2_one_64(visible_slots.size(), p_hash);
	p_hash = hash_djb2_one_64(transparent_items.size(), p_hash);
	p_hash = hash_djb2_one_64(last_bridge_revision, p_hash);
	p_hash = hash_djb2_one_64(last_tex_gen, p_hash);
	p_hash = hash_djb2_one_64(last_tex_array_gen, p_hash);
	p_hash = hash_djb2_one_64(last_tex_3d_gen, p_hash);
	for (const ShaderEntry *se : shaders) {
		p_hash = hash_djb2_one_64(se->shader_version, p_hash);
	}
	return p_hash;
}
#endif

} // namespace yutrel
