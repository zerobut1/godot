#include "lumen_radiance_cache.h"

#include "lumen_types.h"
#include "lumen_world_cache.h"

#include "servers/rendering/renderer_rd/framebuffer_cache_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/passes/ibl_pass.h"
#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"
#include "servers/rendering/renderer_rd/yutrel/ray_tracing_scene.h"

namespace yutrel {

using namespace LumenConstants;

namespace {

constexpr uint32_t MAX_NUM_PROBES = RC_ATLAS_PROBES_X * RC_ATLAS_PROBES_Y;
constexpr uint32_t GRID_GROUPS = RC_CLIPMAP_GRID_RES / 4;
constexpr uint32_t GRID_GROUPS_X = GRID_GROUPS * RC_NUM_CLIPMAPS;
static_assert(RC_ATLAS_PROBES_X == RC_ATLAS_PROBES_Y);
static_assert(RC_CLIPMAP_GRID_RES % 4 == 0 && RC_PROBE_RESOLUTION == 32 && RC_ATLAS_PROBES_X == 128);

RD::Uniform buffer(uint32_t p_binding, const DynamicStorageBuffer &p_buffer) {
	return RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, p_binding, p_buffer.get_buffer());
}

RD::Uniform texture(uint32_t p_binding, RID p_texture) {
	return RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, p_binding, p_texture);
}

RD::Uniform image(uint32_t p_binding, RID p_texture) {
	return RD::Uniform(RD::UNIFORM_TYPE_IMAGE, p_binding, p_texture);
}

RD::Uniform uniform_buffer(uint32_t p_binding, RID p_buffer) {
	return RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, p_binding, p_buffer);
}

RID create_texture(RD::DataFormat p_format, uint32_t p_width, uint32_t p_height, uint32_t p_depth, uint32_t p_usage, const char *p_name) {
	RD *rd = RD::get_singleton();
	RD::TextureFormat format;
	format.format = p_format;
	format.width = p_width;
	format.height = p_height;
	format.depth = p_depth;
	format.texture_type = p_depth > 1 ? RD::TEXTURE_TYPE_3D : RD::TEXTURE_TYPE_2D;
	format.usage_bits = p_usage;
	RID texture_rid = rd->texture_create(format, {});
	if (texture_rid.is_valid()) {
		rd->set_resource_name(texture_rid, p_name);
	}
	return texture_rid;
}

} // namespace

struct LumenRadianceCache::Pool {
	bool packed = false;
	uint32_t current = 0;
	uint32_t frame_number = 0;
	uint32_t temp_probes_per_side = 0;
	double previous_corner[RC_NUM_CLIPMAPS][3] = {};
	RID indirection[2], radiance_probe_atlas, final_radiance_atlas, depth_probe_atlas, temp_radiance_atlas;
	RID uniforms, visualize_depth;
	DynamicStorageBuffer probe_allocator, free_list_allocator, free_list, last_used, last_traced, world_offset;
	DynamicStorageBuffer priority_histogram, max_bucket, max_traces_from_bucket, probes_trace_cost, min_new_probe_cost;
	DynamicStorageBuffer trace_allocator, trace_data, tile_allocator, tile_data;
	DynamicStorageBuffer generate_tiles_args, trace_tiles_args, filter_probes_args, fixup_borders_args;
	DynamicStorageBuffer visualize_probes, draw_args;

	bool create(const LumenWorldCache &p_cache) {
		packed = p_cache.uses_packed_lighting();
		const RD::DataFormat lighting = packed ? RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32 : RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		constexpr uint32_t rw = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
		constexpr uint32_t rw_atomic = rw | RD::TEXTURE_USAGE_STORAGE_ATOMIC_BIT;
		constexpr uint32_t clearable = rw | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
		for (RID &volume : indirection) {
			volume = create_texture(RD::DATA_FORMAT_R32_UINT, RC_CLIPMAP_GRID_RES * RC_NUM_CLIPMAPS, RC_CLIPMAP_GRID_RES, RC_CLIPMAP_GRID_RES, rw_atomic, "Lumen RC Indirection");
			ERR_FAIL_COND_V(volume.is_null(), false);
		}
		constexpr uint32_t size = RC_ATLAS_PROBES_X * RC_PROBE_RESOLUTION;
		constexpr uint32_t final_size = RC_ATLAS_PROBES_X * RC_FINAL_PROBE_RESOLUTION;
		radiance_probe_atlas = create_texture(lighting, size, size, 1, clearable, "Lumen RC Radiance");
		final_radiance_atlas = create_texture(lighting, final_size, final_size, 1, clearable, "Lumen RC Final Radiance");
		depth_probe_atlas = create_texture(RD::DATA_FORMAT_R16_UINT, size, size, 1, clearable, "Lumen RC Depth");
		ERR_FAIL_COND_V(radiance_probe_atlas.is_null() || final_radiance_atlas.is_null() || depth_probe_atlas.is_null(), false);

		RD *rd = RD::get_singleton();
		uniforms = rd->uniform_buffer_create(sizeof(LumenRadianceCacheUniformsGPU));
		ERR_FAIL_COND_V(uniforms.is_null(), false);

		constexpr uint32_t stride = sizeof(LumenDispatchIndirectArgs);
		return probe_allocator.ensure_capacity(4, "Lumen RC Probe Allocator") &&
				free_list_allocator.ensure_capacity(4, "Lumen RC Free List Allocator") &&
				free_list.ensure_capacity(4 * MAX_NUM_PROBES, "Lumen RC Free List") &&
				last_used.ensure_capacity(4 * MAX_NUM_PROBES, "Lumen RC Last Used") &&
				last_traced.ensure_capacity(4 * MAX_NUM_PROBES, "Lumen RC Last Traced") &&
				world_offset.ensure_capacity(16 * MAX_NUM_PROBES, "Lumen RC World Offset") &&
				priority_histogram.ensure_capacity(16 * 4, "Lumen RC Priority Histogram") &&
				max_bucket.ensure_capacity(4, "Lumen RC Max Bucket") &&
				max_traces_from_bucket.ensure_capacity(4, "Lumen RC Max Traces From Bucket") &&
				probes_trace_cost.ensure_capacity(2 * 4, "Lumen RC Probe Trace Cost") &&
				min_new_probe_cost.ensure_capacity(4, "Lumen RC Min New Probe Cost") &&
				trace_allocator.ensure_capacity(4, "Lumen RC Trace Allocator") &&
				tile_allocator.ensure_capacity(4, "Lumen RC Tile Allocator") &&
				generate_tiles_args.ensure_capacity(stride, "Lumen RC Generate Tiles Args", RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT) &&
				trace_tiles_args.ensure_capacity(stride, "Lumen RC Trace Tiles Args", RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT) &&
				filter_probes_args.ensure_capacity(stride, "Lumen RC Filter Probes Args", RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT) &&
				fixup_borders_args.ensure_capacity(stride, "Lumen RC Fixup Borders Args", RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	}

	~Pool() {
		for (RID rid : { indirection[0], indirection[1], radiance_probe_atlas, final_radiance_atlas, depth_probe_atlas, temp_radiance_atlas, uniforms, visualize_depth }) {
			if (rid.is_valid()) {
				RD::get_singleton()->free_rid(rid);
			}
		}
	}
};

RID LumenRadianceCache::get_uniform_buffer() const { return pool ? pool->uniforms : RID(); }
RID LumenRadianceCache::get_current_indirection() const { return pool ? pool->indirection[pool->current] : RID(); }
RID LumenRadianceCache::get_world_offset() const { return pool ? pool->world_offset.get_buffer() : RID(); }
RID LumenRadianceCache::get_final_radiance_atlas() const {
	return pool ? pool->final_radiance_atlas : RID();
}

bool LumenRadianceCache::ensure_inactive() const {
	if (inactive_uniforms.is_valid()) {
		return true;
	}
	const ScopedGpuLabel init_label("Lumen Radiance Cache Fallback Init");
	RD *rd = RD::get_singleton();
	Vector<uint8_t> zero_ubo;
	zero_ubo.resize(sizeof(LumenRadianceCacheUniformsGPU));
	zero_ubo.fill(0);
	inactive_uniforms = rd->uniform_buffer_create(sizeof(LumenRadianceCacheUniformsGPU), zero_ubo);
	Vector<uint8_t> zero_offsets;
	zero_offsets.resize(16);
	zero_offsets.fill(0);
	inactive_offsets = rd->storage_buffer_create(16, zero_offsets);
	RD::TextureFormat volume;
	volume.texture_type = RD::TEXTURE_TYPE_3D;
	volume.format = RD::DATA_FORMAT_R32_UINT;
	volume.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
	inactive_indirection = rd->texture_create(volume, {}, { Vector<uint8_t>{ 0, 0, 0, 0 } });
	RD::TextureFormat depth_format;
	depth_format.texture_type = RD::TEXTURE_TYPE_2D;
	depth_format.format = RD::DATA_FORMAT_R16_UINT;
	depth_format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
	inactive_depth = rd->texture_create(depth_format, {}, { Vector<uint8_t>{ 0, 0 } });
	if (inactive_uniforms.is_null() || inactive_offsets.is_null() || inactive_indirection.is_null() || inactive_depth.is_null()) {
		for (RID *rid : { &inactive_uniforms, &inactive_offsets, &inactive_indirection, &inactive_depth }) {
			if (rid->is_valid()) {
				rd->free_rid(*rid);
				*rid = RID();
			}
		}
		return false;
	}
	rd->set_resource_name(inactive_uniforms, "Lumen Inactive RC Uniforms");
	rd->set_resource_name(inactive_offsets, "Lumen Inactive RC Offsets");
	rd->set_resource_name(inactive_indirection, "Lumen Inactive RC Indirection");
	rd->set_resource_name(inactive_depth, "Lumen Inactive RC Depth");
	return true;
}

RID LumenRadianceCache::get_inactive_uniform_buffer() const {
	return ensure_inactive() ? inactive_uniforms : RID();
}

RID LumenRadianceCache::get_inactive_indirection() const {
	return ensure_inactive() ? inactive_indirection : RID();
}

RID LumenRadianceCache::get_inactive_world_offset() const {
	return ensure_inactive() ? inactive_offsets : RID();
}

RID LumenRadianceCache::get_read_uniform_set(RID p_shader, bool p_enabled, uint32_t p_set) const {
	ERR_FAIL_COND_V(p_shader.is_null(), RID());
	const bool active = p_enabled && pool != nullptr;
	if (!active && !ensure_inactive()) {
		return RID();
	}
	const RID linear = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RID radiance = active ? pool->final_radiance_atlas : RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	return UniformSetCacheRD::get_singleton()->get_cache(p_shader, p_set,
			uniform_buffer(0, active ? pool->uniforms : inactive_uniforms),
			texture(1, active ? get_current_indirection() : inactive_indirection),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, active ? pool->world_offset.get_buffer() : inactive_offsets),
			texture(3, radiance),
			texture(4, active ? pool->depth_probe_atlas : inactive_depth),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 5, linear));
}

LumenRadianceCache::~LumenRadianceCache() {
	disable();
	for (RID *rid : { &inactive_uniforms, &inactive_indirection, &inactive_offsets, &inactive_depth }) {
		if (rid->is_valid()) {
			RD::get_singleton()->free_rid(*rid);
			*rid = RID();
		}
	}
}

void LumenRadianceCache::disable() {
	if (pool) {
		memdelete(pool);
		pool = nullptr;
	}
	history_valid = false;
	mark_open = false;
	reuse_history = false;
}

bool LumenRadianceCache::prepare(const LumenWorldCache &p_cache) {
	if (!pool || pool->packed != p_cache.uses_packed_lighting()) {
		disable();
		pool = memnew(Pool);
		if (!pool->create(p_cache)) {
			disable();
			return false;
		}
	}
	static const char *const paths[] = {
		"lumen/lumen_rc_clear_free_list.slang", "lumen/lumen_rc_clear_indirection.slang", "lumen/lumen_rc_mark_probes.slang",
		"lumen/lumen_rc_update_cache.slang", "lumen/lumen_rc_clear_update.slang", "lumen/lumen_rc_allocate_probes.slang",
		"lumen/lumen_rc_select_bucket.slang", "lumen/lumen_rc_allocate_traces.slang", "lumen/lumen_rc_setup_args.slang",
		"lumen/lumen_rc_generate_tiles.slang", "lumen/lumen_rc_trace_args.slang", "lumen/lumen_rc_hwrt.slang",
		"lumen/lumen_rc_filter.slang", "lumen/lumen_rc_fixup_borders.slang"
	};
	static_assert(sizeof(paths) / sizeof(paths[0]) == VISUALIZE_BUILD);
	for (int i = 0; i < VISUALIZE_BUILD; ++i) {
		if (!pipelines.shaders[i].prepare(paths[i], nullptr, 0)) {
			return false;
		}
	}
	return true;
}

bool LumenRadianceCache::dispatch(Pass p_pass, const LocalVector<RD::Uniform> &p_uniforms, uint32_t p_x, uint32_t p_y, uint32_t p_z,
		RID p_args, RID p_rt_set, RID p_cache_set, const Rect2i *p_viewport) {
	RD *rd = RD::get_singleton();
	const ScopedGpuLabel dispatch_label(pipelines.shaders[p_pass].dispatch_label.span());
	const auto list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, pipelines.shaders[p_pass].pipeline);
	rd->compute_list_push_descriptors(list, p_uniforms, 0);
	if (p_rt_set.is_valid()) {
		rd->compute_list_bind_uniform_set(list, p_rt_set, 1);
	}
	if (p_cache_set.is_valid()) {
		rd->compute_list_bind_uniform_set(list, p_cache_set, 2);
	}
	if (p_viewport) {
		rd->compute_list_set_push_constant(list, p_viewport, sizeof(Rect2i));
	}
	if (p_args.is_valid()) {
		rd->compute_list_dispatch_indirect(list, p_args, 0);
	} else {
		rd->compute_list_dispatch(list, p_x, p_y, p_z);
	}
	rd->compute_list_end();
	return true;
}

bool LumenRadianceCache::begin_mark(const IndirectLightingInputs &p_inputs, const LumenWorldCache &p_cache) {
	mark_open = false;
	if (!prepare(p_cache)) {
		history_valid = false;
		return false;
	}
	Pool &p = *pool;
	reuse_history = history_valid && !p_inputs.reset;
	history_valid = false;
	p.current ^= 1;

	LumenRadianceCacheUniformsGPU data = {};
	const Vector3 &world_camera = p_inputs.render_data.scene_data->cam_transform.origin;
	constexpr double level0_cell_size = 2.0 * RC_CLIPMAP0_HALF_EXTENT_M / RC_CLIPMAP_GRID_RES;
	for (uint32_t level = 0; level < RC_NUM_CLIPMAPS; ++level) {
		const double cell_size = level0_cell_size * (1u << level);
		for (int axis = 0; axis < 3; ++axis) {
			const double camera = double(world_camera[axis]);
			const double snapped = Math::floor(camera / cell_size) * cell_size;
			const double corner = (snapped - 0.5 * cell_size) - 0.5 * (cell_size * RC_CLIPMAP_GRID_RES);
			data.clipmap_corner_and_cell_size[level][axis] = float(corner - camera);
			data.last_frame_clipmap_corner_and_cell_size[level][axis] = float((reuse_history ? p.previous_corner[level][axis] : corner) - camera);
			p.previous_corner[level][axis] = corner;
		}
		data.clipmap_corner_and_cell_size[level][3] = float(cell_size);
		data.last_frame_clipmap_corner_and_cell_size[level][3] = float(cell_size);
		data.probe_tmin[level] = float(Math::sqrt(3.0) * cell_size);
	}
	memcpy(data.camera_position, p_inputs.frame.camera_position, sizeof(data.camera_position));
	data.reprojection_radius_scale = 1.5f;
	data.inv_clipmap_fade_size = 1.0f;
	data.downsample_distance_sq = 40.0f * 40.0f;
	data.supersample_distance_sq = 0.0f;
	if (++p.frame_number == 0) {
		++p.frame_number;
	}
	data.frame_number = p.frame_number;
	data.num_frames_to_keep = RC_UNUSED_PROBE_FRAMES;
	const LumenSettings &settings = p_inputs.environment.lumen;
	uint32_t temp_side = RC_ATLAS_PROBES_X;
	if (reuse_history) {
		const uint32_t max_temp_probes = MAX(MAX_NUM_PROBES / 16u, 4u * RC_TRACE_BUDGET_EPIC);
		temp_side = CLAMP(Math::next_power_of_2(uint32_t(Math::ceil(Math::sqrt(double(max_temp_probes))))), 1u, RC_ATLAS_PROBES_X);
	}
	RD *rd = RD::get_singleton();
	if (p.temp_radiance_atlas.is_null() || p.temp_probes_per_side != temp_side) {
		if (p.temp_radiance_atlas.is_valid()) {
			rd->free_rid(p.temp_radiance_atlas);
		}
		const RD::DataFormat format = rd->texture_get_format(p.radiance_probe_atlas).format;
		const uint32_t size = temp_side * RC_PROBE_RESOLUTION;
		p.temp_radiance_atlas = create_texture(format, size, size, 1, RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT, "Lumen RC Filtered Radiance");
		ERR_FAIL_COND_V(p.temp_radiance_atlas.is_null(), false);
		p.temp_probes_per_side = temp_side;
	}
	const uint32_t max_probes_to_trace = temp_side * temp_side;
	if (!p.trace_data.ensure_capacity(16 * max_probes_to_trace, "Lumen RC Trace Data") ||
			!p.tile_data.ensure_capacity(8 * max_probes_to_trace * 16, "Lumen RC Tile Data")) {
		return false;
	}
	data.num_probes_to_trace_budget = reuse_history ? MIN(RC_TRACE_BUDGET_EPIC, max_probes_to_trace) : (UINT32_MAX / 4u);
	data.max_probes_to_trace = max_probes_to_trace;
	data.temp_atlas_modulo_mask = temp_side - 1u;
	data.temp_atlas_divide_shift = uint32_t(Math::get_shift_from_power_of_2(temp_side));
	data.max_trace_distance = settings.max_trace_distance;
	data.spatial_filter_max_angle = 0.2f;
	// Match UE 5.8.4 (SkylightLeaking = CalculateIrradiance): Screen Probe Gather applies
	// skylight leaking once after RC interpolation; only irradiance caches apply it inside RC.
	data.sky_light_leaking = 0.0f;
	data.frame_index_mod8 = p_inputs.frame.frame_index & 7u;
	memcpy(data.sky_params, &p_inputs.sky_params, sizeof(data.sky_params));
	data.quantization_error[0] = data.quantization_error[1] = p.packed ? 1.0f / 64 : 1.0f / 1024;
	data.quantization_error[2] = p.packed ? 1.0f / 32 : 1.0f / 1024;
	const ScopedGpuLabel setup_label("Lumen Radiance Cache Setup");
	ERR_FAIL_COND_V(rd->buffer_update(p.uniforms, 0, sizeof(data), &data) != OK, false);

	if (!reuse_history) {
		for (RID atlas : { p.radiance_probe_atlas, p.final_radiance_atlas, p.depth_probe_atlas }) {
			ERR_FAIL_COND_V(rd->texture_clear(atlas, Color(0, 0, 0, 0), 0, 1, 0, 1) != OK, false);
		}
		if (!dispatch(CLEAR_FREE_LIST, { buffer(0, p.probe_allocator), buffer(1, p.free_list_allocator), buffer(2, p.free_list),
					buffer(3, p.last_used), buffer(4, p.last_traced), buffer(5, p.world_offset) }, MAX_NUM_PROBES / 64) ||
				!dispatch(CLEAR_INDIRECTION, { uniform_buffer(0, p.uniforms), image(1, p.indirection[p.current ^ 1]) }, GRID_GROUPS_X, GRID_GROUPS, GRID_GROUPS)) {
			return false;
		}
	}
	mark_open = dispatch(CLEAR_INDIRECTION, { uniform_buffer(0, p.uniforms), image(1, get_current_indirection()) }, GRID_GROUPS_X, GRID_GROUPS, GRID_GROUPS);
	return mark_open;
}

bool LumenRadianceCache::mark_from_depth(const IndirectLightingInputs &p_inputs) {
	ERR_FAIL_COND_V(!mark_open, false);
	const Rect2i &region = p_inputs.targets.region;
	constexpr uint32_t pixels_per_group = 8 * SPG_DOWNSAMPLE_FACTOR;
	return dispatch(MARK_PROBES, { uniform_buffer(0, pool->uniforms), image(1, get_current_indirection()),
			uniform_buffer(2, p_inputs.frame_buffer), texture(3, p_inputs.targets.scene_depth) },
			Math::division_round_up(uint32_t(region.size.x), pixels_per_group), Math::division_round_up(uint32_t(region.size.y), pixels_per_group), 1, RID(), RID(), RID(), &region);
}

bool LumenRadianceCache::update_after_mark(const IndirectLightingInputs &p_inputs, const LumenWorldCache &p_cache) {
	ERR_FAIL_COND_V(!mark_open, false);
	mark_open = false;
	Pool &p = *pool;
	const RD::Uniform rc = uniform_buffer(0, p.uniforms);
	const RID current = get_current_indirection();
	if (reuse_history && !dispatch(UPDATE_CACHE, { rc, texture(1, p.indirection[p.current ^ 1]), image(2, current), buffer(3, p.probe_allocator),
				buffer(4, p.free_list_allocator), buffer(5, p.free_list), buffer(6, p.last_used) }, GRID_GROUPS_X, GRID_GROUPS, GRID_GROUPS)) {
		return false;
	}
	if (!dispatch(CLEAR_UPDATE, { buffer(0, p.trace_allocator), buffer(1, p.max_bucket), buffer(2, p.max_traces_from_bucket),
				buffer(3, p.min_new_probe_cost), buffer(4, p.probes_trace_cost), buffer(5, p.priority_histogram) })) {
		return false;
	}
	if (!dispatch(ALLOCATE_PROBES, { rc, image(1, current), buffer(2, p.probe_allocator), buffer(3, p.free_list_allocator),
				buffer(4, p.free_list), buffer(5, p.last_used), buffer(6, p.last_traced), buffer(7, p.world_offset),
				buffer(8, p.priority_histogram), buffer(9, p.min_new_probe_cost) }, GRID_GROUPS_X, GRID_GROUPS, GRID_GROUPS)) {
		return false;
	}
	if (!dispatch(SELECT_BUCKET, { rc, buffer(1, p.priority_histogram), buffer(2, p.max_bucket), buffer(3, p.max_traces_from_bucket) })) {
		return false;
	}
	if (!dispatch(ALLOCATE_TRACES, { rc, texture(1, current), buffer(2, p.last_used), buffer(3, p.last_traced), buffer(4, p.max_bucket),
				buffer(5, p.max_traces_from_bucket), buffer(6, p.probes_trace_cost), buffer(7, p.min_new_probe_cost),
				buffer(8, p.trace_allocator), buffer(9, p.trace_data) }, GRID_GROUPS_X, GRID_GROUPS, GRID_GROUPS)) {
		return false;
	}
	if (!dispatch(SETUP_ARGS, { rc, buffer(1, p.probe_allocator), buffer(2, p.free_list_allocator), buffer(3, p.trace_allocator),
				buffer(4, p.tile_allocator), buffer(5, p.generate_tiles_args), buffer(6, p.filter_probes_args), buffer(7, p.fixup_borders_args) })) {
		return false;
	}
	if (!dispatch(GENERATE_TILES, { rc, buffer(1, p.trace_allocator), buffer(2, p.trace_data), buffer(3, p.tile_allocator),
				buffer(4, p.tile_data) }, 1, 1, 1, p.generate_tiles_args.get_buffer()) ||
			!dispatch(TRACE_ARGS, { buffer(0, p.tile_allocator), buffer(1, p.trace_tiles_args) })) {
		return false;
	}
	history_valid = trace_and_filter(p_inputs, p_cache);
	return history_valid;
}

bool LumenRadianceCache::trace_and_filter(const IndirectLightingInputs &p_inputs, const LumenWorldCache &p_cache) {
	Pool &p = *pool;
	const RD::Uniform rc = uniform_buffer(0, p.uniforms);
	const RID sky = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_source_cubemap() : RID();
	const RID cube = sky.is_valid() ? sky : RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_CUBEMAP_BLACK);
	const RID point_sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RID hwrt_shader = pipelines.shaders[HWRT].shader.get_shader();
	const RID rt_set = p_inputs.rt_scene.get_uniform_set(hwrt_shader);
	const RID cache_set = p_cache.get_read_uniform_set(hwrt_shader);
	ERR_FAIL_COND_V(rt_set.is_null() || cache_set.is_null(), false);
	if (!dispatch(HWRT, { rc, buffer(1, p.tile_allocator), buffer(2, p.tile_data), buffer(3, p.trace_data), buffer(4, p.world_offset),
				texture(5, cube), RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 6, sky.is_valid() ? p_inputs.ibl_pass.get_cube_sampler() : point_sampler),
				image(7, p.radiance_probe_atlas), image(8, p.depth_probe_atlas) }, 1, 1, 1, p.trace_tiles_args.get_buffer(), rt_set, cache_set)) {
		return false;
	}
	return dispatch(FILTER, { rc, texture(1, get_current_indirection()), buffer(2, p.trace_data), buffer(3, p.world_offset),
				   texture(4, p.radiance_probe_atlas), texture(5, p.depth_probe_atlas), image(6, p.temp_radiance_atlas), buffer(7, p.last_traced), texture(48, p_inputs.blue_noise) }, 1, 1, 1, p.filter_probes_args.get_buffer()) &&
			dispatch(FIXUP_BORDERS, { rc, buffer(1, p.trace_data), texture(2, p.temp_radiance_atlas), image(3, p.final_radiance_atlas), image(4, get_current_indirection()) }, 1, 1, 1, p.fixup_borders_args.get_buffer());
}

bool LumenRadianceCache::render_debug_view(const IndirectLightingInputs &p_inputs) {
	if (!history_valid) {
		return false;
	}
	Pool &p = *pool;
	if (!pipelines.shaders[VISUALIZE_BUILD].prepare("lumen/lumen_rc_visualize_build.slang", nullptr, 0) ||
			!p.visualize_probes.ensure_capacity(MAX_NUM_PROBES * 16, "Lumen RC Visualize Probes") ||
			!p.draw_args.ensure_capacity(16, "Lumen RC Draw Args", RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT)) {
		return false;
	}
	const ScopedGpuLabel label("Lumen Visualize Radiance Cache");
	RD *rd = RD::get_singleton();
	const uint32_t draw_args[4] = { 36, 0, 0, 0 }; // VkDrawIndirectCommand, procedural cube vertices.
	ERR_FAIL_COND_V(rd->buffer_update(p.draw_args.get_buffer(), 0, sizeof(draw_args), draw_args) != OK, false);
	if (!dispatch(VISUALIZE_BUILD, { uniform_buffer(0, p.uniforms), texture(1, get_current_indirection()), buffer(2, p.visualize_probes), buffer(3, p.draw_args) }, GRID_GROUPS_X, GRID_GROUPS, GRID_GROUPS)) {
		return false;
	}
	if (refresh_shader(pipelines.visualize_shader, "lumen/lumen_rc_visualize.slang", false, {}, 0)) {
		RD::PipelineDepthStencilState depth;
		depth.enable_depth_test = true;
		depth.enable_depth_write = true;
		depth.depth_compare_operator = RD::COMPARE_OP_GREATER;
		pipelines.visualize_pipeline.setup(pipelines.visualize_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, depth, RD::PipelineColorBlendState::create_disabled());
	}
	const RID shader = pipelines.visualize_shader.get_shader();
	ERR_FAIL_COND_V(shader.is_null(), false);
	const auto &targets = p_inputs.targets;
	const RD::TextureFormat output = rd->texture_get_format(targets.output_color);
	if (p.visualize_depth.is_valid()) {
		const RD::TextureFormat depth = rd->texture_get_format(p.visualize_depth);
		if (depth.width != output.width || depth.height != output.height || depth.samples != output.samples) {
			rd->free_rid(p.visualize_depth);
			p.visualize_depth = RID();
		}
	}
	if (p.visualize_depth.is_null()) {
		RD::TextureFormat format;
		format.width = output.width;
		format.height = output.height;
		format.samples = output.samples;
		format.format = RD::DATA_FORMAT_D32_SFLOAT;
		format.usage_bits = RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
		p.visualize_depth = rd->texture_create(format, {});
		ERR_FAIL_COND_V(p.visualize_depth.is_null(), false);
	}
	const RID fb = FramebufferCacheRD::get_singleton()->get_cache(targets.output_color, p.visualize_depth);
	ERR_FAIL_COND_V(fb.is_null(), false);
	const RID pipeline = pipelines.visualize_pipeline.get_render_pipeline(RD::INVALID_FORMAT_ID, rd->framebuffer_get_format(fb));
	const RD::Uniform visualize_uniforms[] = {
		uniform_buffer(0, p_inputs.frame_buffer),
		buffer(1, p.visualize_probes),
		texture(2, targets.scene_depth),
	};
	const RID rc_set = get_read_uniform_set(shader, true);
	ERR_FAIL_COND_V(rc_set.is_null() || pipeline.is_null(), false);
	struct ViewParams {
		Rect2i region, output_region;
		uint32_t output_linear;
	} params = { targets.region, targets.output_region, targets.output_linear };
	static_assert(sizeof(ViewParams) == 36);
	const Color gray(0.04f, 0.04f, 0.04f);
	const auto list = rd->draw_list_begin(fb, RD::DRAW_CLEAR_COLOR_0 | RD::DRAW_CLEAR_DEPTH, { targets.output_linear ? gray.srgb_to_linear() : gray }, 0, 0, targets.output_region);
	rd->draw_list_bind_render_pipeline(list, pipeline);
	rd->draw_list_push_descriptors(list, visualize_uniforms, 0);
	rd->draw_list_bind_uniform_set(list, rc_set, 3);
	rd->draw_list_set_push_constant(list, &params, sizeof(params));
	rd->draw_list_draw_indirect(list, false, p.draw_args.get_buffer());
	rd->draw_list_end();
	return true;
}

} // namespace yutrel
