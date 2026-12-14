#include "lumen_reflections.h"

#include "lumen_constants.h"
#include "lumen_radiance_cache.h"
#include "lumen_scene.h"
#include "lumen_world_cache.h"

#include "servers/rendering/multi_uma_buffer.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/yutrel/light_snapshot.h"
#include "servers/rendering/renderer_rd/yutrel/passes/ibl_pass.h"
#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"
#include "servers/rendering/renderer_rd/yutrel/ray_tracing_scene.h"
#include "servers/rendering/rendering_server_globals.h"

namespace yutrel {

using namespace LumenConstants;

namespace {

struct alignas(16) ReflectionUniformsGPU {
	uint32_t viewport_origin[2], viewport_size[2];
	uint32_t tile_grid_size[2], state_frame_index, frame_index_mod8;
	float max_roughness_to_trace, inv_roughness_fade_length, max_trace_distance, depth_thickness_scale;
	float hzb_uv_factor[2], hzb_inv_uv_factor[2];
	float hzb_base_texel_size[2];
	uint32_t rc_enabled, history_valid;
	float sky_params[3], sky_prefilter_max_mip;
	float quantization_error[3], one_over_tonemap_range;
	float prev_camera_forward[3];
	uint32_t max_hwrt_groups_x;
	uint32_t write_feedback, screen_traces_enabled, directional_light_count, local_light_count;
	uint32_t max_reflection_bounces;
	float sky_light_leaking;
	uint32_t has_sky_sh, bypass_denoiser;
};
static_assert(alignof(ReflectionUniformsGPU) == 16 && sizeof(ReflectionUniformsGPU) == 160);
static_assert(offsetof(ReflectionUniformsGPU, tile_grid_size) == 16);
static_assert(offsetof(ReflectionUniformsGPU, max_roughness_to_trace) == 32);
static_assert(offsetof(ReflectionUniformsGPU, hzb_uv_factor) == 48);
static_assert(offsetof(ReflectionUniformsGPU, hzb_base_texel_size) == 64);
static_assert(offsetof(ReflectionUniformsGPU, sky_params) == 80);
static_assert(offsetof(ReflectionUniformsGPU, quantization_error) == 96);
static_assert(offsetof(ReflectionUniformsGPU, prev_camera_forward) == 112);
static_assert(offsetof(ReflectionUniformsGPU, max_hwrt_groups_x) == 124);
static_assert(offsetof(ReflectionUniformsGPU, write_feedback) == 128);
static_assert(offsetof(ReflectionUniformsGPU, directional_light_count) == 136);
static_assert(offsetof(ReflectionUniformsGPU, local_light_count) == 140);
static_assert(offsetof(ReflectionUniformsGPU, max_reflection_bounces) == 144);
static_assert(offsetof(ReflectionUniformsGPU, sky_light_leaking) == 148);
static_assert(offsetof(ReflectionUniformsGPU, has_sky_sh) == 152);
static_assert(offsetof(ReflectionUniformsGPU, bypass_denoiser) == 156);

// A separable world-space grid per 32 consecutive lights. Each axis stores
// the light mask of each slab. Intersecting three masks conservatively tests
// all 32 range boxes without reordering floating-point light accumulation.
struct ReflectionLightGrid {
	float lower[3], pad0;
	float scale[3], pad1;
	uint32_t masks[3][32];
};
static_assert(sizeof(ReflectionLightGrid) == 416);

struct DebugParams {
	Rect2i region, output_region;
	uint32_t linear_output, reflections_ready;
	float max_roughness, fade_length;
};
static_assert(sizeof(DebugParams) == 48);

RD::Uniform ubo(int p_slot, RID p_rid) {
	return RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, p_slot, p_rid);
}
RD::Uniform buffer(int p_slot, RID p_rid) {
	return RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, p_slot, p_rid);
}
RD::Uniform texture(int p_slot, RID p_rid) {
	return RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, p_slot, p_rid);
}
RD::Uniform image(int p_slot, RID p_rid) {
	return RD::Uniform(RD::UNIFORM_TYPE_IMAGE, p_slot, p_rid);
}
RD::Uniform sampler(int p_slot, RID p_rid) {
	return RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, p_slot, p_rid);
}

enum ReflectionPass { CLASSIFY,
	SETUP_ARGS,
	CLEAR_TILES,
	GENERATE_RAYS,
	TRACE_SCREEN,
	COMPACT,
	HWRT,
	HWRT_HIT_LIGHTING,
	RESOLVE,
	TEMPORAL,
	SPATIAL,
	PASS_COUNT };
enum DispatchSlot { DIRECT = -1,
	ACTIVE_TILES,
	CLEAR_LIST,
	COMPACTED_RAYS };

} // namespace

struct LumenReflections::Pool {
	ComputePipeline shaders[PASS_COUNT];
	LocalVector<RID> owned;
	Size2i size, tile_grid_size;
	bool packed = false, r8_frames = false, allocation_failed = false;
	MultiUmaBuffer<1, 4> uniform_buffer{ "Lumen Reflection Uniforms" };
	DynamicStorageBuffer light_grids;
	RID tile_indirect_args, active_tiles, clear_tiles, compact_count, compact_data;
	RID ray_depth, ray_buffer, ray_trace_distance, trace_radiance, trace_hit;
	RID resolved_radiance, resolved_hit_distance, final_specular;
	RID specular_and_second_moment[2], num_frames_history[2];
	RID hzb_sampler;
	uint32_t temporal_slot = 0, last_temporal_frame = 0;
	uint32_t last_hit_lighting_bounces = 0;
	bool temporal_history_valid = false;
	float prev_camera_forward[3] = {};

	RID own(RID p_rid, const char *p_name) {
		if (p_rid.is_null()) {
			allocation_failed = true;
		} else {
			owned.push_back(p_rid);
			RD::get_singleton()->set_resource_name(p_rid, p_name);
		}
		return p_rid;
	}

	RID make_image(RD::DataFormat p_format, const char *p_name) {
		RD::TextureFormat format;
		format.format = p_format;
		format.width = size.x;
		format.height = size.y;
		format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
		return own(RD::get_singleton()->texture_create(format, {}), p_name);
	}

	bool create(Size2i p_size, const LumenCacheLookup &p_cache) {
		size = p_size;
		tile_grid_size = (size + Size2i(REFLECTION_TILE_SIZE - 1, REFLECTION_TILE_SIZE - 1)) / REFLECTION_TILE_SIZE;
		const uint64_t pixels = uint64_t(size.x) * size.y;
		ERR_FAIL_COND_V(size.x > 65536 || size.y > 65536 || pixels > UINT32_MAX / 4, false);
		packed = p_cache.uses_packed_lighting();
		r8_frames = p_cache.uses_r8_frames();
		const RD::DataFormat lighting = packed ? RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32 : RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		const RD::DataFormat scalar = r8_frames ? RD::DATA_FORMAT_R8_UNORM : RD::DATA_FORMAT_R16_SFLOAT;
		RD *rd = RD::get_singleton();
		uniform_buffer.set_uniform_size(0, sizeof(ReflectionUniformsGPU));
		tile_indirect_args = own(rd->storage_buffer_create(3 * sizeof(LumenDispatchIndirectArgs), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT), "Lumen Reflection Dispatch Args");
		active_tiles = own(rd->storage_buffer_create(tile_grid_size.x * tile_grid_size.y * 4), "Lumen Active Reflection Tiles");
		clear_tiles = own(rd->storage_buffer_create(tile_grid_size.x * tile_grid_size.y * 4), "Lumen Unused Reflection Tiles");
		compact_count = own(rd->storage_buffer_create(8), "Lumen Reflection Dispatch Counts");
		compact_data = own(rd->storage_buffer_create(uint32_t(pixels * 4)), "Lumen Compacted Reflection Rays");
		ray_depth = make_image(RD::DATA_FORMAT_R32_SFLOAT, "Lumen Reflection Ray Depth");
		ray_buffer = make_image(RD::DATA_FORMAT_R16G16B16A16_SFLOAT, "Lumen Reflection Ray Direction and Cone");
		ray_trace_distance = make_image(RD::DATA_FORMAT_R16_UINT, "Lumen Reflection Ray Trace Distance");
		trace_radiance = make_image(lighting, "Lumen Reflection Trace Radiance");
		trace_hit = make_image(RD::DATA_FORMAT_R32_SFLOAT, "Lumen Reflection Trace Hit");
		resolved_radiance = make_image(lighting, "Lumen Resolved Reflections");
		resolved_hit_distance = make_image(RD::DATA_FORMAT_R16_SFLOAT, "Lumen Reflection Hit Distance");
		for (uint32_t i = 0; i < 2; ++i) {
			specular_and_second_moment[i] = make_image(RD::DATA_FORMAT_R16G16B16A16_SFLOAT, "Lumen Reflection History");
			num_frames_history[i] = make_image(scalar, "Lumen Reflection History Length");
		}
		final_specular = make_image(lighting, "Lumen Filtered Reflections");
		hzb_sampler = own(rd->sampler_create(RD::SamplerState()), "Lumen Reflection HZB Sampler");
		return !allocation_failed;
	}

	bool upload_light_grids(Span<LocalLightData> p_lights) {
		LocalVector<ReflectionLightGrid> grids;
		const uint32_t count = uint32_t(p_lights.size());
		grids.reserve((count + 31u) / 32u);
		for (uint32_t base = 0; base < count; base += 32u) {
			const uint32_t end = MIN(base + 32u, count);
			ReflectionLightGrid grid = {};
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
					const double reach = light.get_influence_radius();
					const int first = MAX(0, int(CLAMP((pos - reach) * grid.scale[axis], 0.0, 31.0)) - 1);
					const int last = MIN(31, int(CLAMP((pos + reach) * grid.scale[axis], 0.0, 31.0)) + 1);
					for (int slab = first; slab <= last; ++slab) {
						grid.masks[axis][slab] |= 1u << (i - base);
					}
				}
			}
			grids.push_back(grid);
		}
		return light_grids.upload(grids, "Lumen Reflection Light Grids");
	}

	bool prepare(bool p_hit_lighting, bool p_world_cache) {
		const char *entry = p_world_cache ? "trace_world_cache" : "trace_surface_cache";
		return shaders[CLASSIFY].prepare("lumen/lumen_refl_classify_tiles.slang", nullptr, 0) &&
				shaders[SETUP_ARGS].prepare("lumen/lumen_refl_hwrt_args.slang", nullptr, 0) &&
				shaders[COMPACT].prepare("lumen/lumen_refl_compact.slang", nullptr, 0) &&
				shaders[CLEAR_TILES].prepare("lumen/lumen_refl_clear_tiles.slang", nullptr, 0) &&
				shaders[GENERATE_RAYS].prepare("lumen/lumen_refl_generate_rays.slang", nullptr, 0) &&
				shaders[TRACE_SCREEN].prepare("lumen/lumen_refl_trace_screen.slang", nullptr, 0) &&
				(p_hit_lighting ? shaders[HWRT_HIT_LIGHTING].prepare("lumen/lumen_refl_hwrt_hit_lighting.slang", entry, 0) : shaders[HWRT].prepare("lumen/lumen_refl_hwrt.slang", entry, 0)) &&
				shaders[RESOLVE].prepare("lumen/lumen_refl_resolve.slang", nullptr, 0) &&
				shaders[TEMPORAL].prepare("lumen/lumen_refl_temporal.slang", nullptr, 0) &&
				shaders[SPATIAL].prepare("lumen/lumen_refl_spatial.slang", nullptr, 0);
	}

	bool dispatch(ReflectionPass p_pass, const LocalVector<RD::Uniform> &p_uniforms, DispatchSlot p_slot,
			const void *p_push = nullptr, uint32_t p_push_size = 0, RID p_rt_set = RID(), RID p_cache_set = RID(), RID p_rc_set = RID()) {
		RD *rd = RD::get_singleton();
		const ScopedGpuLabel dispatch_label(shaders[p_pass].dispatch_label.span());
		const auto list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, shaders[p_pass].pipeline);
		rd->compute_list_push_descriptors(list, p_uniforms, 0);
		if (p_rt_set.is_valid()) {
			rd->compute_list_bind_uniform_set(list, p_rt_set, 1);
		}
		if (p_cache_set.is_valid()) {
			rd->compute_list_bind_uniform_set(list, p_cache_set, 2);
		}
		if (p_rc_set.is_valid()) {
			rd->compute_list_bind_uniform_set(list, p_rc_set, 3);
		}
		if (p_push_size) {
			rd->compute_list_set_push_constant(list, p_push, p_push_size);
		}
		if (p_slot == DIRECT) {
			const Size2i groups = p_pass == CLASSIFY ? tile_grid_size : Size2i(1, 1);
			rd->compute_list_dispatch(list, groups.x, groups.y, 1);
		} else {
			rd->compute_list_dispatch_indirect(list, tile_indirect_args, uint32_t(p_slot) * sizeof(LumenDispatchIndirectArgs));
		}
		rd->compute_list_end();
		return true;
	}

	~Pool() {
		uniform_buffer.uninit();
		for (RID rid : owned) {
			RD::get_singleton()->free_rid(rid);
		}
	}
};

void LumenReflections::disable() {
	ready = false;
	if (pool) {
		memdelete(pool);
		pool = nullptr;
	}
}

RID LumenReflections::get_specular_indirect() const {
	return ready ? pool->final_specular : RID();
}

RID LumenReflections::get_specular_hit_distance() const {
	return ready ? pool->resolved_hit_distance : RID();
}

bool LumenReflections::render(const IndirectLightingInputs &p_inputs, const LumenCacheLookup &p_cache,
		const LumenRadianceCache &p_radiance_cache, bool p_radiance_cache_enabled, bool p_allow_feedback_submit,
		bool p_bypass_denoiser) {
	ready = false;
	const auto &targets = p_inputs.targets;
	const Size2i size = targets.region.size;
	ERR_FAIL_COND_V(size.x <= 0 || size.y <= 0, false);
	if (!pool || pool->size != size || pool->packed != p_cache.uses_packed_lighting() || pool->r8_frames != p_cache.uses_r8_frames()) {
		disable();
		pool = memnew(Pool);
		if (!pool->create(size, p_cache)) {
			disable();
			return false;
		}
	}
	const auto &settings = p_inputs.environment.lumen;
	// Depth, GBuffer B/C/D, sky, blue noise and three probe textures. Card lookups add two textures.
	const uint32_t pass_textures = p_cache.world ? 9 : 11;
	if (!RayTracingScene::is_supported(pass_textures)) {
		return false;
	}
	// Hit lighting adds DFG and the area light atlas.
	const bool hit_lighting = settings.reflection_hit_lighting && p_inputs.dfg_lut.is_valid() && RayTracingScene::is_supported(pass_textures + 2);
	if (!pool->prepare(hit_lighting, p_cache.world != nullptr)) {
		return false;
	}

	const ScopedGpuLabel label("Lumen Reflections");
	RD *rd = RD::get_singleton();
	const auto &history = p_inputs.frame_history;
	ReflectionUniformsGPU params = {};
	params.directional_light_count = p_inputs.light_snapshot.get_directional_count();
	params.local_light_count = p_inputs.light_snapshot.get_local_count();
	params.max_reflection_bounces = CLAMP(settings.reflection_max_bounces, 1, 4);
	const uint32_t hit_lighting_bounces = hit_lighting ? params.max_reflection_bounces : 0;
	const bool continuous = history.valid && p_inputs.frame.history_valid && !p_inputs.reset && pool->last_hit_lighting_bounces == hit_lighting_bounces;
	for (int i = 0; i < 2; ++i) {
		params.viewport_origin[i] = targets.region.position[i];
		params.viewport_size[i] = size[i];
		params.tile_grid_size[i] = pool->tile_grid_size[i];
		params.hzb_uv_factor[i] = p_inputs.hzb.uv_factor[i];
		params.hzb_inv_uv_factor[i] = p_inputs.hzb.inv_uv_factor[i];
		params.hzb_base_texel_size[i] = p_inputs.hzb.base_texel_size[i];
	}
	params.state_frame_index = p_inputs.frame.frame_index;
	params.frame_index_mod8 = params.state_frame_index & 7u;
	params.max_roughness_to_trace = settings.reflection_max_roughness;
	params.inv_roughness_fade_length = 1.0f / MAX(settings.reflection_fade_length, 1e-4f);
	params.max_trace_distance = CLAMP(settings.max_trace_distance, 0.002f, 65504.0f);
	params.depth_thickness_scale = 1.0f;
	if (p_inputs.frame.camera_forward[3] != 0.0f) {
		const float depth_span_cm = MAX(1.0f, (p_inputs.frame.z_far - p_inputs.frame.z_near) * METERS_TO_UE);
		const int exponent = int(CLAMP(Math::log(depth_span_cm) / Math::log(10.0f), 0.0f, 9.0f));
		params.depth_thickness_scale = Math::pow(10.0f, -float(exponent));
	}
	params.rc_enabled = p_radiance_cache_enabled;
	params.history_valid = continuous && pool->temporal_history_valid && pool->last_temporal_frame + 1 == params.state_frame_index;
	pool->temporal_history_valid = false;
	memcpy(params.sky_params, &p_inputs.sky_params, sizeof(params.sky_params));
	params.sky_prefilter_max_mip = IBLPass::get_prefilter_max_mip();
	params.quantization_error[0] = params.quantization_error[1] = pool->packed ? 1.0f / 64 : 1.0f / 1024;
	params.quantization_error[2] = pool->packed ? 1.0f / 32 : 1.0f / 1024;
	params.one_over_tonemap_range = 1.0f / REFLECTION_DENOISER_TONEMAP_RANGE;
	memcpy(params.prev_camera_forward, pool->prev_camera_forward, sizeof(params.prev_camera_forward));
	params.max_hwrt_groups_x = uint32_t(rd->limit_get(RD::LIMIT_MAX_COMPUTE_WORKGROUP_COUNT_X));
	const bool use_feedback = !p_cache.world && !hit_lighting;
	params.write_feedback = use_feedback && p_allow_feedback_submit;
	params.screen_traces_enabled = continuous && settings.screen_traces_enabled && p_inputs.hzb.is_valid();
	params.sky_light_leaking = MAX(settings.sky_light_leaking, 0.0f);
	params.has_sky_sh = p_inputs.ibl_ready ? 1u : 0u;
	params.bypass_denoiser = p_bypass_denoiser ? 1u : 0u;
	pool->uniform_buffer.prepare_for_upload();
	pool->uniform_buffer.upload(0, &params, sizeof(params));
	const RID active_ubo = pool->uniform_buffer._get(0);
	ERR_FAIL_COND_V(active_ubo.is_null(), false);
	ERR_FAIL_COND_V(rd->buffer_clear(pool->tile_indirect_args, 0, 3 * sizeof(LumenDispatchIndirectArgs)) != OK ||
					rd->buffer_clear(pool->compact_count, 0, 8) != OK,
			false);

	const RD::Uniform rf = ubo(0, active_ubo), frame = ubo(1, p_inputs.frame_buffer);
	const RD::Uniform z = texture(2, targets.scene_depth), d = texture(3, targets.gbuffer_d), b = texture(4, targets.gbuffer_b), c = texture(7, targets.gbuffer_c);
	const RD::Uniform tiles = buffer(5, pool->active_tiles), counts = buffer(6, pool->compact_count), args = buffer(8, pool->tile_indirect_args);
	const RID rc_ubo = p_radiance_cache_enabled ? p_radiance_cache.get_uniform_buffer() : p_radiance_cache.get_inactive_uniform_buffer();
	const RID rc_indirection_rid = p_radiance_cache_enabled ? p_radiance_cache.get_current_indirection() : p_radiance_cache.get_inactive_indirection();
	ERR_FAIL_COND_V(rc_ubo.is_null() || rc_indirection_rid.is_null(), false);
	const RD::Uniform rc = ubo(30, rc_ubo);
	const RD::Uniform rc_ind = texture(31, rc_indirection_rid);
	const RD::Uniform stbn = texture(48, p_inputs.blue_noise);
	const RD::Uniform out_radiance = image(11, pool->trace_radiance), out_hit = image(12, pool->trace_hit);
	const uint32_t dst = pool->temporal_slot, src = dst ^ 1u;
	const uint32_t setup_tiles = 1, setup_rays = 0;
	RENDER_TIMESTAMP("Yutrel Lumen Refl Setup");
	if (!pool->dispatch(CLASSIFY, { rf, z, d, c, args, buffer(9, pool->active_tiles), buffer(10, pool->clear_tiles) }, DIRECT) ||
			!pool->dispatch(SETUP_ARGS, { rf, counts, args }, DIRECT, &setup_tiles, sizeof(setup_tiles)) ||
			!pool->dispatch(CLEAR_TILES, { rf, buffer(5, pool->clear_tiles), counts, image(8, pool->ray_depth), image(9, pool->specular_and_second_moment[dst]), image(10, pool->num_frames_history[dst]), image(11, pool->final_specular), image(12, pool->resolved_radiance), image(13, pool->resolved_hit_distance) }, CLEAR_LIST) ||
			!pool->dispatch(GENERATE_RAYS, { rf, frame, z, d, b, tiles, counts, c, image(8, pool->ray_depth), image(9, pool->ray_buffer), image(10, pool->ray_trace_distance), out_radiance, out_hit, rc, rc_ind, stbn }, ACTIVE_TILES)) {
		return false;
	}
	const RID trilinear = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RD::Uniform depth = texture(8, pool->ray_depth), rays = texture(9, pool->ray_buffer);
	if (params.screen_traces_enabled) {
		RENDER_TIMESTAMP("Yutrel Lumen Refl Screen Trace");
		if (!pool->dispatch(TRACE_SCREEN, { rf, frame, z, d, b, tiles, counts, c, depth, rays, texture(10, pool->ray_trace_distance), out_radiance, out_hit, texture(15, p_inputs.hzb.closest_hzb), texture(16, history.prev_scene_color), texture(17, history.prev_scene_depth), texture(18, targets.velocity), sampler(19, pool->hzb_sampler) }, ACTIVE_TILES)) {
			return false;
		}
	}

	RENDER_TIMESTAMP("Yutrel Lumen Refl Compact");
	if (!pool->dispatch(COMPACT, { rf, tiles, counts, depth, texture(9, pool->trace_hit), buffer(10, pool->compact_data) }, ACTIVE_TILES) ||
			!pool->dispatch(SETUP_ARGS, { rf, counts, args }, DIRECT, &setup_rays, sizeof(setup_rays))) {
		return false;
	}

	const ReflectionPass hwrt_pass = hit_lighting ? HWRT_HIT_LIGHTING : HWRT;
	const RID hwrt_shader = pool->shaders[hwrt_pass].shader.get_shader();
	const RID rt_set = p_inputs.rt_scene.get_uniform_set(hwrt_shader);
	using TextureStorage = RendererRD::TextureStorage;
	auto *textures = TextureStorage::get_singleton();
	const RID cache_set = p_cache.get_lookup_uniform_set(hwrt_shader, hit_lighting, settings.radiosity_enabled);
	const RID rc_set = p_radiance_cache.get_read_uniform_set(hwrt_shader, p_radiance_cache_enabled);
	ERR_FAIL_COND_V(rt_set.is_null() || cache_set.is_null() || rc_set.is_null(), false);
	// The reflection ray already samples the material lobe. Use incident sky
	// radiance on a miss, preserving the full resolution for smooth surfaces.
	const RID sky = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_source_cubemap() : textures->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_CUBEMAP_BLACK);
	LocalVector<RD::Uniform> hwrt_uniforms = {
		rf, frame, z, d, b, counts, c, buffer(8, pool->compact_data), image(9, pool->ray_buffer), image(10, pool->ray_trace_distance), out_radiance, out_hit,
		texture(26, sky), sampler(27, p_inputs.ibl_ready ? p_inputs.ibl_pass.get_cube_sampler() : trilinear),
		buffer(28, p_inputs.ibl_ready ? p_inputs.ibl_pass.get_sh_buffer() : p_inputs.light_snapshot.local_buffer), stbn
	};
	LumenSurfaceCacheFeedback::Params feedback_params = {};
	if (use_feedback) {
		LumenSurfaceCacheFeedback &feedback = p_cache.scene->get_feedback();
		const uint32_t pages = p_cache.scene->page_count();
		if (!(p_allow_feedback_submit ? feedback.begin(size, pages) : feedback.ensure_resources(size, pages))) {
			return false;
		}
		feedback_params = feedback.get_params(p_cache.scene->get_update_frame_index());
		hwrt_uniforms.push_back(buffer(49, feedback.get_allocator()));
		hwrt_uniforms.push_back(buffer(50, feedback.get_feedback()));
		hwrt_uniforms.push_back(buffer(52, feedback.get_last_used()));
	}
	if (hit_lighting) {
		hwrt_uniforms.push_back(p_inputs.light_snapshot.directional_uniform(13));
		hwrt_uniforms.push_back(texture(14, p_inputs.dfg_lut));
		hwrt_uniforms.push_back(p_inputs.light_snapshot.local_uniform(16));
		ERR_FAIL_COND_V(!pool->upload_light_grids(p_inputs.light_snapshot.local_lights), false);
		hwrt_uniforms.push_back(buffer(17, params.local_light_count ? pool->light_grids.get_buffer() : p_inputs.light_snapshot.local_buffer));
		hwrt_uniforms.push_back(texture(18, p_inputs.light_snapshot.area_light_atlas));
	}
	RENDER_TIMESTAMP(hit_lighting ? "Yutrel Lumen Refl HWRT HitLight" : "Yutrel Lumen Refl HWRT");
	if (!pool->dispatch(hwrt_pass, hwrt_uniforms, COMPACTED_RAYS, &feedback_params, use_feedback ? sizeof(feedback_params) : 0, rt_set, cache_set, rc_set) ||
			(params.write_feedback && !p_cache.scene->get_feedback().submit(p_cache.scene->get_card_mapping_generation()))) {
		return false;
	}

	RENDER_TIMESTAMP("Yutrel Lumen Refl Resolve");
	const RID resolve_out = p_bypass_denoiser ? pool->final_specular : pool->resolved_radiance;
	if (!pool->dispatch(RESOLVE, { rf, frame, z, d, b, tiles, counts, c, depth, rays, texture(10, pool->trace_hit), texture(11, pool->trace_radiance), image(12, resolve_out), image(13, pool->resolved_hit_distance) }, ACTIVE_TILES)) {
		return false;
	}
	if (!p_bypass_denoiser) {
		RENDER_TIMESTAMP("Yutrel Lumen Refl Temporal");
		if (!pool->dispatch(TEMPORAL, { rf, frame, z, d, b, tiles, counts, c, texture(8, pool->resolved_radiance), texture(9, pool->resolved_hit_distance), texture(10, targets.velocity), texture(11, history.valid ? history.prev_scene_depth : targets.scene_depth), texture(12, pool->specular_and_second_moment[src]), texture(13, pool->num_frames_history[src]), image(14, pool->specular_and_second_moment[dst]), image(15, pool->num_frames_history[dst]) }, ACTIVE_TILES)) {
			return false;
		}
		RENDER_TIMESTAMP("Yutrel Lumen Refl Spatial");
		if (!pool->dispatch(SPATIAL, { rf, frame, z, d, b, tiles, counts, c, texture(8, pool->specular_and_second_moment[dst]), texture(9, pool->num_frames_history[dst]), image(10, pool->final_specular) }, ACTIVE_TILES)) {
			return false;
		}
		pool->temporal_slot ^= 1u;
		pool->temporal_history_valid = true;
		pool->last_temporal_frame = params.state_frame_index;
	}
	pool->last_hit_lighting_bounces = hit_lighting_bounces;
	memcpy(pool->prev_camera_forward, p_inputs.frame.camera_forward, sizeof(pool->prev_camera_forward));
	ready = true;
	return true;
}

bool LumenReflections::render_debug_view(const IndirectLightingInputs &p_inputs) {
	if (refresh_shader(debug_shader, "lumen/lumen_refl_visualize.slang", false, {}, 0)) {
		debug_pipeline.setup(debug_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, RD::PipelineColorBlendState::create_disabled());
	}
	ERR_FAIL_COND_V(debug_shader.get_shader().is_null(), false);
	const auto &targets = p_inputs.targets;
	const auto &settings = p_inputs.environment.lumen;
	const RID specular = ready ? pool->final_specular : RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	const RD::Uniform debug_uniforms[] = {
		texture(0, targets.scene_depth),
		texture(1, targets.gbuffer_d),
		texture(2, targets.gbuffer_b),
		texture(3, targets.gbuffer_c),
		texture(4, specular),
	};
	const DebugParams params = { targets.region, targets.output_region, targets.output_linear, ready, settings.reflection_max_roughness, settings.reflection_fade_length };
	draw_fullscreen_push("Lumen Reflections", Color(0.55, 0.7, 0.9), targets.output_region, targets.output_framebuffer, debug_pipeline, debug_uniforms, &params, sizeof(params));
	return true;
}

} // namespace yutrel
