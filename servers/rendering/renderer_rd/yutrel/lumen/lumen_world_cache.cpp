#include "lumen_world_cache.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/light_snapshot.h"
#include "servers/rendering/renderer_rd/yutrel/passes/ibl_pass.h"
#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"
#include "servers/rendering/renderer_rd/yutrel/passes/light_function_pass.h"
#include "servers/rendering/renderer_rd/yutrel/ray_tracing_scene.h"
#include "servers/rendering/renderer_scene_render.h"
#include "servers/rendering/rendering_server_globals.h"

namespace yutrel {

namespace {

using TextureStorage = RendererRD::TextureStorage;
using Uniform = RD::Uniform;

struct alignas(16) WorldCacheParams {
	float camera[3], cell_size;
	uint32_t snapped_cell[3], index_shift;
	float camera_in_cell[3];
	uint32_t frame_index;
	float previous_camera_offset[3];
	uint32_t filter_lookup;
	float exposure, max_ray_intensity, diffuse_color_boost;
	uint32_t sample_limit;
	uint32_t max_frames_accumulated, max_frames_unused, entry_count, groups_x;
	uint32_t prev_snapped_cell[3], pad;
};
static_assert(sizeof(WorldCacheParams) == 112);
static_assert(offsetof(WorldCacheParams, camera_in_cell) == 32);
static_assert(offsetof(WorldCacheParams, exposure) == 64);

struct TraceParams {
	Rect2i viewport;
	uint32_t path_downsample_factor, max_bounces, directional_light_count, local_light_count;
	SkyParams sky;
	float max_trace_distance;
	uint32_t max_local_light_candidate_samples;
	float max_roughness_to_trace, roughness_fade_length;
	uint32_t russian_roulette;
};
static_assert(sizeof(TraceParams) == 64);
static_assert(offsetof(TraceParams, sky) == 32);
static_assert(offsetof(TraceParams, max_local_light_candidate_samples) == 48);

// Matches WorldCacheLightQueue and WorldCacheLightSample in lumen_world_cache.slang.
struct WorldCacheLightQueue {
	uint32_t count, light_mask, group_offset, groups_x;
};
static_assert(sizeof(WorldCacheLightQueue) == 16);
static_assert(RendererSceneRender::MAX_DIRECTIONAL_LIGHTS <= 32);
constexpr uint32_t LIGHT_SAMPLE_STRIDE = 48;

// A separable world-space grid per 32 consecutive lights. Each axis stores
// the light mask of each slab. Intersecting three masks conservatively tests
// all 32 range boxes without reordering floating-point light accumulation.
struct LumenLightGrid {
	float lower[3], max_radius;
	float scale[3], pad;
	uint32_t masks[3][32];
};
static_assert(sizeof(LumenLightGrid) == 416);

bool upload_light_grids(DynamicStorageBuffer &r_light_grids, Span<LocalLightData> p_lights) {
	LocalVector<LumenLightGrid> grids;
	const uint32_t count = uint32_t(p_lights.size());
	grids.reserve((count + 31u) / 32u);
	for (uint32_t base = 0; base < count; base += 32u) {
		const uint32_t end = MIN(base + 32u, count);
		LumenLightGrid grid = {};
		float radii[32];
		for (uint32_t i = base; i < end; ++i) {
			// Leave a relative margin when the radius spans many slabs,
			// including degenerate blocks of co-located lights.
			radii[i - base] = p_lights[i].get_influence_radius() * 1.00001f;
			grid.max_radius = MAX(grid.max_radius, radii[i - base]);
		}
		for (uint32_t axis = 0; axis < 3; ++axis) {
			float lower = p_lights[base].position[axis];
			float upper = lower;
			for (uint32_t i = base + 1; i < end; ++i) {
				lower = MIN(lower, p_lights[i].position[axis]);
				upper = MAX(upper, p_lights[i].position[axis]);
			}
			grid.lower[axis] = lower;
			grid.scale[axis] = 32.0f / MAX(upper - lower, 1e-4f);
			for (uint32_t i = base; i < end; ++i) {
				const LocalLightData &light = p_lights[i];
				// Clamp both ends to the edge slabs so hits outside the grid
				// still find lights. Include a guard slab for FP32 rounding.
				const double pos = double(light.position[axis]) - lower;
				const double reach = radii[i - base];
				const int first = MAX(0, int(CLAMP((pos - reach) * grid.scale[axis], 0.0, 31.0)) - 1);
				const int last = MIN(31, int(CLAMP((pos + reach) * grid.scale[axis], 0.0, 31.0)) + 1);
				for (int slab = first; slab <= last; ++slab) {
					grid.masks[axis][slab] |= 1u << (i - base);
				}
			}
		}
		grids.push_back(grid);
	}
	return r_light_grids.upload(grids, "Lumen Local Light Grids");
}

Uniform buffer(uint32_t p_binding, RID p_rid) {
	return Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, p_binding, p_rid);
}

} // namespace

LumenWorldCache::~LumenWorldCache() {
	release();
}

void LumenWorldCache::release() {
	for (RID *rid : { &uniforms, &keys, &history[0], &history[1], &sums, &indirect_sums }) {
		if (rid->is_valid()) {
			RD::get_singleton()->free_rid(*rid);
			*rid = RID();
		}
	}
	entry_count = 0;
	valid = false;
}

bool LumenWorldCache::allocate(uint32_t p_entries) {
	release();
	RD *rd = RD::get_singleton();
	ERR_FAIL_COND_V(!rd->has_feature(RD::SUPPORTS_STORAGE_IMAGE_READ_WRITE_WITHOUT_FORMAT), false);
	// Select storage image formats for the screen passes.
	constexpr uint32_t usage = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
	packed_lighting = rd->texture_is_format_supported_for_usage(RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32, usage);
	r8_frames = rd->texture_is_format_supported_for_usage(RD::DATA_FORMAT_R8_UNORM, usage);

	uniforms = rd->uniform_buffer_create(sizeof(WorldCacheParams));
	ERR_FAIL_COND_V(uniforms.is_null(), false);
	rd->set_resource_name(uniforms, "Lumen World Cache Parameters");
	auto create = [&](RID &r_buffer, uint32_t p_stride, const char *p_name) {
		r_buffer = rd->storage_buffer_create(p_entries * p_stride);
		if (r_buffer.is_null()) {
			return false;
		}
		rd->set_resource_name(r_buffer, p_name);
		return true;
	};
	if (!create(keys, 4, "Lumen World Cache Keys") ||
			!create(history[0], 16, "Lumen World Cache Lighting A") ||
			!create(history[1], 16, "Lumen World Cache Lighting B") ||
			!create(sums, 16, "Lumen World Cache Radiance Sums") ||
			!create(indirect_sums, 12, "Lumen World Cache Indirect Sums")) {
		release();
		return false;
	}
	current = 0;
	entry_count = p_entries;
	return true;
}

RID LumenWorldCache::get_read_uniform_set(RID p_shader, uint32_t p_set) const {
	ERR_FAIL_COND_V(!valid || p_shader.is_null(), RID());
	return UniformSetCacheRD::get_singleton()->get_cache(p_shader, p_set,
			Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, uniforms), buffer(1, history[current]));
}

bool LumenWorldCache::render_debug_view(const IndirectLightingInputs &p_inputs) {
	if (refresh_shader(pipelines.visualize_shader, "lumen/lumen_world_cache_visualize.slang", false, {}, 0)) {
		pipelines.visualize_pipeline.setup(pipelines.visualize_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, RD::PipelineColorBlendState::create_disabled());
	}
	const RID shader = pipelines.visualize_shader.get_shader();
	ERR_FAIL_COND_V(shader.is_null(), false);
	const RID rt_set = p_inputs.rt_scene.get_uniform_set(shader);
	const RID cache_set = get_read_uniform_set(shader);
	ERR_FAIL_COND_V(rt_set.is_null() || cache_set.is_null(), false);
	const Uniform bindings[] = { Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_inputs.frame_buffer) };
	const auto &targets = p_inputs.targets;
	struct ViewParams {
		Rect2i region;
		Rect2i output_region;
		uint32_t output_linear;
	};
	static_assert(sizeof(ViewParams) == 36);
	const ViewParams params = { targets.region, targets.output_region, targets.output_linear };
	draw_fullscreen_push("Lumen World Cache Visualize", Color(0.55, 0.7, 0.9), targets.output_region, targets.output_framebuffer,
			pipelines.visualize_pipeline, bindings, &params, sizeof(params), false, rt_set, cache_set);
	return true;
}

bool LumenWorldCache::trace(const IndirectLightingInputs &p_inputs) {
	const auto &lights = p_inputs.light_snapshot;
	LocalVector<LightFunctionPass::WorldCacheMaterial> materials;
	uint32_t light_mask = 0;
	if (p_inputs.light_function_pass && p_inputs.material_system) {
		for (uint32_t i = 0; i < lights.get_directional_count(); ++i) {
			const DirectionalLightItem &light = lights.directional_lights[i];
			if (light.light_function_material.is_null()) {
				continue;
			}
			LightFunctionPass::WorldCacheMaterial material;
			if (p_inputs.light_function_pass->prepare_world_cache(light, *p_inputs.material_system, material)) {
				material.light_index = i;
				materials.push_back(material);
				light_mask |= 1u << i;
			}
		}
	}

	// Keep the usual inline path free of work-list resources and shader branches.
	if (materials.is_empty()) {
		light_functions.reset();
	} else if (!light_functions) {
		light_functions = std::make_unique<LightFunctionResources>();
	}
	ComputePipeline &pipeline = light_functions ? pipelines.trace_light_functions : pipelines.trace_paths;
	const char *entry = light_functions ? "LumenWorldCacheTraceLightFunctionsCS" : "LumenWorldCacheTracePathsCS";
	if (!pipeline.prepare("lumen/lumen_world_cache_trace_paths.slang", entry, 0)) {
		return false;
	}
	const RID shader = pipeline.shader.get_shader();
	const RID rt_set = p_inputs.rt_scene.get_uniform_set(shader);
	const RID write_set = UniformSetCacheRD::get_singleton()->get_cache(shader, 2,
			Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, uniforms), buffer(1, history[current]),
			buffer(2, keys), buffer(3, sums), buffer(4, indirect_sums));
	ERR_FAIL_COND_V(rt_set.is_null() || write_set.is_null(), false);

	const auto &settings = p_inputs.environment.lumen;
	const auto &targets = p_inputs.targets;
	const RID sky = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_source_cubemap() : TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_CUBEMAP_BLACK);
	const RID sampler = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_cube_sampler() : RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	Uniform bindings[15] = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_inputs.frame_buffer),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, targets.scene_depth),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, targets.gbuffer_a),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, targets.gbuffer_b),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, targets.gbuffer_c),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, targets.gbuffer_d),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, p_inputs.blue_noise),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, sky),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 8, sampler),
		lights.directional_uniform(9),
		lights.local_uniform(10),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 11, lights.area_light_atlas),
		buffer(12, lights.get_local_count() ? light_grids.get_buffer() : lights.local_buffer),
	};
	const TraceParams params = {
		targets.region,
		uint32_t(CLAMP(settings.world_cache_path_downsample_factor, 1, 1024)),
		uint32_t(CLAMP(settings.world_cache_max_bounces, 1, 32)),
		lights.get_directional_count(),
		lights.get_local_count(),
		p_inputs.sky_params,
		CLAMP(settings.max_trace_distance, 0.01f, 10485.76f),
		uint32_t(CLAMP(settings.world_cache_max_local_light_candidate_samples, 1, 256)),
		settings.reflections_enabled ? settings.reflection_max_roughness : 0.0f,
		settings.reflection_fade_length,
		settings.world_cache_russian_roulette,
	};
	RD *rd = RD::get_singleton();
	auto dispatch = [&](uint32_t p_groups_x, uint32_t p_groups_y, uint32_t p_binding_count) {
		const ScopedGpuLabel label(pipeline.dispatch_label.span());
		const auto list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, pipeline.pipeline);
		rd->compute_list_push_descriptors(list, VectorView<Uniform>(bindings, p_binding_count), 0);
		rd->compute_list_bind_uniform_set(list, rt_set, 1);
		rd->compute_list_bind_uniform_set(list, write_set, 2);
		rd->compute_list_set_push_constant(list, &params, sizeof(params));
		rd->compute_list_dispatch(list, p_groups_x, p_groups_y, 1);
		rd->compute_list_end();
	};
	const uint32_t paths_x = Math::division_round_up(uint32_t(targets.region.size.x), params.path_downsample_factor);
	const uint32_t paths_y = Math::division_round_up(uint32_t(targets.region.size.y), params.path_downsample_factor);
	const uint32_t groups_x = Math::division_round_up(paths_x, 8u);
	const uint32_t groups_y = Math::division_round_up(paths_y, 8u);
	if (!light_functions) {
		dispatch(groups_x, groups_y, 13);
		return true;
	}

	// The final continuation only reads history. Reserve one record for every
	// other vertex, batching 8x8 spatial tile groups instead of dropping hits.
	const uint32_t vertices = MAX(1u, params.max_bounces - 1u);
	const uint32_t groups = groups_x * groups_y;
	const uint32_t batch_groups = MIN(groups, MAX(1u, (1u << 20) / (64u * vertices)));
	if (!light_functions->queue.ensure_capacity(sizeof(WorldCacheLightQueue), "Lumen Light Function Queue") ||
			!light_functions->samples.ensure_capacity(batch_groups * 64u * vertices * LIGHT_SAMPLE_STRIDE, "Lumen Light Function Samples")) {
		return false;
	}
	const RID queue = light_functions->queue.get_buffer();
	const RID samples = light_functions->samples.get_buffer();
	bindings[13] = buffer(13, queue);
	bindings[14] = buffer(14, samples);
	for (uint32_t start = 0; start < groups; start += batch_groups) {
		const uint32_t count = MIN(groups - start, batch_groups);
		const WorldCacheLightQueue header = { 0, light_mask, start, groups_x };
		ERR_FAIL_COND_V(rd->buffer_update(queue, 0, sizeof(header), &header) != OK, false);
		dispatch(count, 1, 15);

		const LightFunctionPass::WorldCacheInputs inputs = { p_inputs.frame_buffer, uniforms, queue, samples, sums, count * vertices };
		for (const auto &material : materials) {
			if (!p_inputs.light_function_pass->render_world_cache(inputs, material, lights.directional_lights[material.light_index], *p_inputs.material_system)) {
				return false;
			}
		}
	}
	return true;
}

void LumenWorldCache::update_entries(uint32_t p_groups_x, uint32_t p_groups_y) {
	// A separate RD list exposes the atomic writes to the render graph before
	// resolve. The consumers only bind the completed, read-only history.
	const Uniform bindings[] = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, uniforms),
		buffer(1, history[current]),
		buffer(2, keys),
		buffer(3, sums),
		buffer(4, indirect_sums),
		buffer(5, history[current ^ 1u]),
	};
	RD *rd = RD::get_singleton();
	const ScopedGpuLabel label(pipelines.resolve.dispatch_label.span());
	const auto list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, pipelines.resolve.pipeline);
	rd->compute_list_push_descriptors(list, bindings, 0);
	rd->compute_list_dispatch(list, p_groups_x, p_groups_y, 1);
	rd->compute_list_end();
	current ^= 1u;
}

bool LumenWorldCache::update(IndirectLightingInputs &r_inputs) {
	RENDER_TIMESTAMP("Yutrel Lumen World Cache");
	const ScopedGpuLabel label("Lumen World Cache");
	const auto &settings = r_inputs.environment.lumen;
	const auto &frame = r_inputs.frame;
	const uint32_t bits = CLAMP(settings.world_cache_max_entries_log2, 4, 23);
	if (entry_count != (1u << bits) && !allocate(1u << bits)) {
		return false;
	}
	const double finest = 2.56 / CLAMP(settings.world_cache_cell_density, 1.0f, 63.0f);
	bool wrap_jump = false;
	if (valid) {
		const double half_period = 128.0 * finest;
		for (int i = 0; i < 3; ++i) {
			if (Math::abs(double(frame.camera_position[i]) - last_camera[i]) >= half_period) {
				wrap_jump = true;
				break;
			}
		}
	}
	r_inputs.reset |= !valid || wrap_jump || last_frame + 1u != frame.frame_index || last_density != settings.world_cache_cell_density ||
			last_bounces != settings.world_cache_max_bounces || last_boost != settings.diffuse_color_boost;
	valid = false;
	if (!pipelines.resolve.prepare("lumen/lumen_world_cache_update.slang", nullptr, 0)) {
		return false;
	}
	RD *rd = RD::get_singleton();
	if (r_inputs.reset) {
		// The destination history is fully overwritten, including empty slots.
		if (rd->buffer_clear(keys, 0, entry_count * 4) != OK || rd->buffer_clear(history[current], 0, entry_count * 16) != OK ||
				rd->buffer_clear(sums, 0, entry_count * 16) != OK || rd->buffer_clear(indirect_sums, 0, entry_count * 12) != OK) {
			return false;
		}
	}

	// Hit Lighting reuses this view's grid and the same light snapshot.
	if (!upload_light_grids(light_grids, r_inputs.light_snapshot.local_lights)) {
		return false;
	}

	WorldCacheParams params = {};
	for (int i = 0; i < 3; ++i) {
		const double camera = frame.camera_position[i];
		const double cell = Math::floor(camera / finest);
		params.camera[i] = frame.camera_position[i];
		params.snapped_cell[i] = uint32_t(int64_t(cell));
		params.prev_snapped_cell[i] = r_inputs.reset ? params.snapped_cell[i] : last_snapped_cell[i];
		params.camera_in_cell[i] = float(camera - cell * finest);
		params.previous_camera_offset[i] = r_inputs.reset ? 0.0f : frame.prev_camera_position[i] - frame.camera_position[i];
		last_snapped_cell[i] = params.snapped_cell[i];
		last_camera[i] = camera;
	}
	params.cell_size = float(finest);
	params.index_shift = 32u - bits;
	params.frame_index = frame.frame_index;
	params.filter_lookup = settings.world_cache_filter_lookup;
	params.exposure = MAX(frame.exposure, 0.0001f);
	params.max_ray_intensity = CLAMP(settings.world_cache_max_ray_intensity, 0.01f, 1000.0f);
	params.diffuse_color_boost = 1.0f / MAX(1.0f, settings.diffuse_color_boost);
	params.sample_limit = UINT32_MAX / (2u * (uint32_t(params.max_ray_intensity * 1000.0f) + 1u));
	params.max_frames_accumulated = CLAMP(settings.world_cache_max_frames_accumulated, 1, 255);
	params.max_frames_unused = CLAMP(settings.world_cache_max_frames_unused, 1, 255);
	params.entry_count = entry_count;
	const uint32_t groups = Math::division_round_up(entry_count, 64u);
	params.groups_x = MIN(groups, 32768u);
	if (rd->buffer_update(uniforms, 0, sizeof(params), &params) != OK || (r_inputs.has_opaque_draws && !trace(r_inputs))) {
		return false;
	}
	update_entries(params.groups_x, Math::division_round_up(groups, params.groups_x));
	last_frame = frame.frame_index;
	last_density = settings.world_cache_cell_density;
	last_bounces = settings.world_cache_max_bounces;
	last_boost = settings.diffuse_color_boost;
	valid = true;
	return true;
}

} // namespace yutrel
