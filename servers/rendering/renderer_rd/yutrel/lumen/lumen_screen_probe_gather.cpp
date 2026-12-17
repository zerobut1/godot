#include "lumen_screen_probe_gather.h"

#include "lumen_constants.h"
#include "lumen_radiance_cache.h"
#include "lumen_translucency_volume.h"
#include "lumen_types.h"
#include "lumen_world_cache.h"

#include "core/math/math_funcs_binary.h"
#include "servers/rendering/multi_uma_buffer.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/yutrel/passes/ibl_pass.h"
#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"
#include "servers/rendering/renderer_rd/yutrel/ray_tracing_scene.h"
#include "servers/rendering/rendering_server_globals.h"

namespace yutrel {

using namespace LumenConstants;

namespace {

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

Size2i divide_up(Size2i p_size, int p_divisor) {
	return (p_size + Size2i(p_divisor - 1, p_divisor - 1)) / p_divisor;
}

} // namespace

struct LumenScreenProbeGather::Pool {
	LocalVector<RID> owned;
	bool packed = false, r8_frames = false, allocation_failed = false;
	MultiUmaBuffer<1, 4> uniform_buffer{ "Lumen Screen Probe Uniforms" };
	ScreenProbeUniformsGPU last_params = {};
	RID resume_distances, probe_trace_data;

	RID probe_depth[2], probe_position[2], gather_radiance[2], probe_radiance_history;
	RID hit_distance, trace_moving, probe_moving, probe_disocclusion, sh_ambient, sh_directional, radiance_with_border;
	uint32_t probe_slot = 0, last_probe_frame = 0;
	bool probe_history_valid = false;

	RID raw_diffuse, raw_backface_diffuse, raw_rough_specular, light_is_moving;
	RID diffuse_history[2], backface_diffuse_history[2], rough_specular_history[2], num_frames_history[2];
	RID normal_history[2];
	RID short_range_ao_history[2], hzb_sampler;
	uint32_t temporal_slot = 0, last_temporal_frame = 0;
	bool temporal_history_valid = false;
	uint32_t last_srao_frame = 0;
	bool srao_history_valid = false;
	float prev_camera_forward[3] = {};

	DynamicStorageBuffer previous_models;
	struct InstanceHistory {
		const RenderGeometryInstanceBase *geometry = nullptr;
		uint32_t sub_index = 0;
		uint32_t generation = 0;
		uint64_t pose_revision = 0;
		Transform3D transform;
	};
	LocalVector<InstanceHistory> instances;
	uint32_t last_frame = UINT32_MAX;

	RID own(RID p_rid, const char *p_name) {
		if (p_rid.is_valid()) {
			owned.push_back(p_rid);
			RD::get_singleton()->set_resource_name(p_rid, p_name);
		} else {
			allocation_failed = true;
		}
		return p_rid;
	}

	RID make_image(RD::DataFormat p_format, Size2i p_size, const char *p_name, bool p_atomic = false) {
		RD::TextureFormat format;
		format.format = p_format;
		format.width = p_size.x;
		format.height = p_size.y;
		format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
		if (p_atomic) {
			format.usage_bits |= RD::TEXTURE_USAGE_STORAGE_ATOMIC_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
		}
		return own(RD::get_singleton()->texture_create(format, {}), p_name);
	}

	RID make_buffer(uint32_t p_bytes, const char *p_name, bool p_indirect = false) {
		BitField<RD::StorageBufferUsage> usage = 0;
		if (p_indirect) {
			usage.set_flag(RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
		}
		return own(RD::get_singleton()->storage_buffer_create(p_bytes, {}, usage), p_name);
	}

	bool create(Outputs &r, const LumenWorldCache &p_cache) {
		packed = p_cache.uses_packed_lighting();
		r8_frames = p_cache.uses_r8_frames();
		const RD::DataFormat lighting = packed ? RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32 : RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		const RD::DataFormat scalar = r8_frames ? RD::DATA_FORMAT_R8_UNORM : RD::DATA_FORMAT_R16_SFLOAT;
		const Size2i gather_size = r.atlas_size * r.gather_oct_res;
		RD *rd = RD::get_singleton();
		ERR_FAIL_COND_V(!rd->texture_is_format_supported_for_usage(RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32, RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT), false);
		const RD::DataFormat spg_rgb = RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32;
		const Size2i trace_size = r.atlas_size * r.tracing_oct_res;
		const uint64_t texels = uint64_t(trace_size.x) * trace_size.y;
		ERR_FAIL_COND_V(texels > UINT32_MAX / sizeof(uint32_t), false);
		uniform_buffer.set_uniform_size(0, sizeof(ScreenProbeUniformsGPU));
		r.uniform_buffer = RID();
		r.screen_probe_world_normal = make_image(RD::DATA_FORMAT_R8G8_UNORM, r.atlas_size, "Lumen Screen Probe Normal");
		r.screen_probe_world_speed = make_image(RD::DATA_FORMAT_R16_UINT, r.atlas_size, "Lumen Screen Probe Speed");
		r.adaptive_probe_placement_mask = make_image(RD::DATA_FORMAT_R16_UINT, r.view_size, "Lumen Adaptive Placement Mask");
		r.screen_tile_adaptive_probe_header = make_image(RD::DATA_FORMAT_R32_UINT, r.view_size, "Lumen Adaptive Probe Header", true);
		r.screen_tile_adaptive_probe_indices = make_image(RD::DATA_FORMAT_R16_UINT, r.view_size * r.downsample_factor, "Lumen Adaptive Probe Indices");
		r.num_adaptive_probes = make_buffer(4, "Lumen Adaptive Probe Count");
		r.adaptive_probe_data = make_buffer(4 * MAX(r.max_num_adaptive_probes, 1u), "Lumen Adaptive Probe Data");
		r.probe_indirect_args = make_buffer(ARG_COUNT * sizeof(LumenDispatchIndirectArgs), "Lumen Probe Indirect Args", true);
		probe_trace_data = make_buffer(4 * sizeof(uint32_t) * r.atlas_size.x * r.atlas_size.y, "Lumen Probe Trace Data");
		r.brdf_pdf_sh = make_buffer(9 * sizeof(float) * r.atlas_size.x * r.atlas_size.y, "Lumen Probe BRDF PDF SH3");
		r.lighting_pdf = make_image(RD::DATA_FORMAT_R16_SFLOAT, trace_size, "Lumen Probe Lighting PDF");
		r.structured_is_ray_infos = make_image(RD::DATA_FORMAT_R16_UINT, trace_size, "Lumen Probe Ray Infos");
		r.trace_radiance = make_image(lighting, trace_size, "Lumen Probe Trace Radiance");
		r.trace_hit = make_image(RD::DATA_FORMAT_R32_UINT, trace_size, "Lumen Probe Trace Hit");
		r.compacted_trace_allocator = make_buffer(sizeof(uint32_t), "Lumen Compacted Trace Count");
		r.compacted_trace_data = make_buffer(uint32_t(texels * 4), "Lumen Compacted Traces");
		r.compacted_trace_indirect_args = make_buffer(sizeof(LumenDispatchIndirectArgs), "Lumen Compacted Trace Args", true);
		resume_distances = make_buffer(uint32_t(texels * 4), "Lumen Compacted Trace Resume Distances");

		for (uint32_t i = 0; i < 2; ++i) {
			probe_depth[i] = make_image(RD::DATA_FORMAT_R32_UINT, r.atlas_size, "Lumen Screen Probe Depth");
			probe_position[i] = make_image(RD::DATA_FORMAT_R32G32B32A32_SFLOAT, r.atlas_size, "Lumen Screen Probe Position");
			gather_radiance[i] = make_image(lighting, gather_size, "Lumen Screen Probe Gather Radiance");
			diffuse_history[i] = make_image(spg_rgb, r.viewport_size, "Lumen Diffuse Indirect History");
			backface_diffuse_history[i] = make_image(spg_rgb, r.viewport_size, "Lumen Backface Diffuse Indirect History");
			rough_specular_history[i] = make_image(spg_rgb, r.viewport_size, "Lumen Rough Specular History");
			num_frames_history[i] = make_image(scalar, r.viewport_size, "Lumen Fast Update and Frame Count History");
			normal_history[i] = make_image(RD::DATA_FORMAT_R8G8B8A8_UNORM, r.viewport_size, "Lumen Temporal Normal History");
			short_range_ao_history[i] = make_image(RD::DATA_FORMAT_R32_UINT, r.viewport_size, "Lumen Short Range AO History");
		}
		probe_radiance_history = make_image(lighting, gather_size, "Lumen Screen Probe Radiance History");
		hit_distance = make_image(scalar, gather_size, "Lumen Screen Probe Filter Hit Distance");
		trace_moving = make_image(scalar, gather_size, "Lumen Screen Probe Trace Moving");
		probe_moving = make_image(scalar, r.atlas_size, "Lumen Screen Probe Moving");
		probe_disocclusion = make_image(scalar, r.atlas_size, "Lumen Screen Probe Disocclusion");
		sh_ambient = make_image(lighting, r.atlas_size, "Lumen Screen Probe SH Ambient");
		sh_directional = make_image(RD::DATA_FORMAT_R16G16B16A16_SFLOAT, Size2i(r.atlas_size.x * 6, r.atlas_size.y), "Lumen Screen Probe SH Directional");
		radiance_with_border = make_image(lighting, r.atlas_size * (r.gather_oct_res + 2), "Lumen Screen Probe Radiance With Border");
		raw_diffuse = make_image(spg_rgb, r.viewport_size, "Lumen Diffuse Indirect");
		raw_backface_diffuse = make_image(spg_rgb, r.viewport_size, "Lumen Backface Diffuse Indirect");
		raw_rough_specular = make_image(spg_rgb, r.viewport_size, "Lumen Rough Specular Indirect");
		light_is_moving = make_image(scalar, r.viewport_size, "Lumen Light Is Moving");
		hzb_sampler = own(rd->sampler_create(RD::SamplerState()), "Lumen Screen Probe HZB Sampler");
		return !allocation_failed;
	}

	bool can_reproject_temporal(const IndirectLightingInputs &p_inputs) const {
		return !p_inputs.reset && p_inputs.frame.history_valid && p_inputs.frame_history.valid &&
				temporal_history_valid && last_temporal_frame + 1 == p_inputs.frame.frame_index;
	}

	bool upload_previous_models(const IndirectLightingInputs &p_inputs) {
		const auto &snapshot = p_inputs.rt_scene.get_snapshot();
		struct Model {
			float rows[12];
			uint32_t geometry_changed;
			uint32_t padding[3];
		};
		static_assert(sizeof(Model) == 64);
		LocalVector<Model> models;
		models.resize_initialized(MAX(snapshot.instances.size(), 1u));
		instances.resize(snapshot.instances.size());
		const bool continuous = !p_inputs.reset && p_inputs.frame.history_valid && last_frame != UINT32_MAX && last_frame + 1 == p_inputs.frame.frame_index;
		for (uint32_t i = 0; i < snapshot.instances.size(); ++i) {
			const auto &instance = snapshot.instances[i];
			InstanceHistory &previous = instances[i];
			const bool reuse = continuous && instance.active && previous.geometry == instance.geometry && previous.sub_index == instance.sub_index && previous.generation == instance.generation;
			RendererRD::MaterialStorage::store_transform_transposed_3x4(reuse ? previous.transform : instance.transform, models[i].rows);
			// A rigid transform of this frame's deformed vertices cannot recover their previous pose.
			models[i].geometry_changed = continuous && (!reuse || previous.pose_revision != instance.pose_revision);
			previous = { instance.geometry, instance.sub_index, instance.generation, instance.pose_revision, instance.transform };
		}
		last_frame = p_inputs.frame.frame_index;
		return previous_models.upload(models, "Lumen Screen Probe Previous Instance Transforms");
	}

	~Pool() {
		uniform_buffer.uninit();
		for (RID rid : owned) {
			RD::get_singleton()->free_rid(rid);
		}
	}
};

LumenScreenProbeGather::~LumenScreenProbeGather() {
	disable();
	if (inactive_short_range_ao.is_valid()) {
		RD::get_singleton()->free_rid(inactive_short_range_ao);
	}
}

RID LumenScreenProbeGather::get_inactive_short_range_ao() {
	if (inactive_short_range_ao.is_null()) {
		RD::TextureFormat format;
		format.format = RD::DATA_FORMAT_R32_UINT;
		format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		RD *rd = RD::get_singleton();
		inactive_short_range_ao = rd->texture_create(format, {});
		ERR_FAIL_COND_V(inactive_short_range_ao.is_null(), RID());
		rd->set_resource_name(inactive_short_range_ao, "Lumen Inactive Short Range AO");
	}
	return inactive_short_range_ao;
}

void LumenScreenProbeGather::disable() {
	if (pool) {
		memdelete(pool);
		pool = nullptr;
	}
	outputs = {};
	diffuse_indirect = RID();
	backface_diffuse_indirect = RID();
	rough_specular_indirect = RID();
	short_range_ao = RID();
	short_range_ao_applied_in_integrate = false;
	filter_ready = false;
	ready = false;
	updated_radiance_cache = false;
}

ComputePipeline &LumenScreenProbeGather::get_pipeline(Pass p_pass) {
	if (p_pass == LIGHTING_PDF) {
		if (outputs.tracing_oct_res == 4) {
			return pipelines.lighting_pdf_4;
		}
		if (outputs.tracing_oct_res == 16) {
			return pipelines.lighting_pdf_16;
		}
	} else if (p_pass == GENERATE_RAYS) {
		if (outputs.tracing_oct_res == 4) {
			return pipelines.generate_rays_4;
		}
		if (outputs.tracing_oct_res == 16) {
			return pipelines.generate_rays_16;
		}
	}
	return pipelines.shaders[p_pass];
}

bool LumenScreenProbeGather::prepare(const IndirectLightingInputs &p_inputs, const LumenWorldCache &p_cache) {
	const Size2i size = p_inputs.targets.region.size;
	ERR_FAIL_COND_V(size.x <= 0 || size.y <= 0, false);
	const float quality = MAX(p_inputs.environment.lumen.final_gather_quality, 0.0f);
	const uint32_t resolution = CLAMP(Math::next_power_of_2(uint32_t(Math::sqrt(quality) * SPG_OCT_RESOLUTION)), 4u, 16u);
	const int max_dimension = int(RD::get_singleton()->limit_get(RD::LIMIT_MAX_TEXTURE_SIZE_2D));
	// Fit whole bordered probes, including the final partial adaptive row.
	const int max_probe_cols = max_dimension / int(resolution + 2);
	const int max_uniform_rows = (max_probe_cols * 2) / 3;
	ERR_FAIL_COND_V(max_uniform_rows == 0, false);
	const int min_x = (size.x + max_probe_cols - 1) / max_probe_cols;
	const int min_y = (size.y + max_uniform_rows - 1) / max_uniform_rows;
	const uint32_t min_downsample = Math::next_power_of_2(uint32_t(MAX(min_x, min_y)));
	const uint32_t downsample = CLAMP(SPG_DOWNSAMPLE_FACTOR / (quality >= 6.0f ? 2u : 1u), MAX(4u, min_downsample), 64u);
	if (!pool || outputs.viewport_size != size || outputs.downsample_factor != downsample ||
			outputs.tracing_oct_res != resolution ||
			pool->packed != p_cache.uses_packed_lighting() || pool->r8_frames != p_cache.uses_r8_frames()) {
		disable();
		outputs.viewport_size = size;
		outputs.view_size = divide_up(size, downsample);
		outputs.downsample_factor = downsample;
		outputs.tracing_oct_res = outputs.gather_oct_res = resolution;
		const uint32_t uniform_count = outputs.view_size.x * outputs.view_size.y;
		// Tile list entries are 16 bit. Preserve the half-probe budget for odd heights by reserving the final partial row.
		outputs.max_num_adaptive_probes = MIN(uint32_t(uniform_count * SPG_ADAPTIVE_ALLOCATION_FRACTION), 65536u);
		ERR_FAIL_COND_V(uniform_count + outputs.max_num_adaptive_probes > (1u << 20), false);
		outputs.atlas_size = outputs.view_size;
		outputs.atlas_size.y += (outputs.max_num_adaptive_probes + outputs.view_size.x - 1) / outputs.view_size.x;
		pool = memnew(Pool);
		if (!pool->create(outputs, p_cache)) {
			disable();
			return false;
		}
	}
	static const char *const paths[] = {
		"lumen/lumen_spg_place.slang", "lumen/lumen_spg_adaptive_mark.slang", "lumen/lumen_spg_adaptive_spawn.slang",
		"lumen/lumen_spg_setup_args.slang", "lumen/lumen_spg_gather_screen_data.slang", "lumen/lumen_spg_mark_radiance_cache.slang",
		"lumen/lumen_spg_lighting_pdf.slang", "lumen/lumen_spg_generate_rays.slang", "lumen/lumen_spg_compact_traces.slang", "lumen/lumen_spg_compact_args.slang"
	};
	static_assert(sizeof(paths) / sizeof(paths[0]) == CLEAR_TRACES);
	RD *rd = RD::get_singleton();
	const uint64_t min_subgroup = rd->limit_get(RD::LIMIT_SUBGROUP_MIN_SIZE);
	const uint64_t subgroup_size = min_subgroup ? min_subgroup : rd->limit_get(RD::LIMIT_SUBGROUP_SIZE);
	const bool wave32_gather = subgroup_size >= 32 &&
			(rd->limit_get(RD::LIMIT_SUBGROUP_IN_SHADERS) & RD::SHADER_STAGE_COMPUTE_BIT) &&
			(rd->limit_get(RD::LIMIT_SUBGROUP_OPERATIONS) & RD::SUBGROUP_ARITHMETIC_BIT);
	for (int i = 0; i < CLEAR_TRACES; ++i) {
		const char *entry = nullptr;
		if (i == SCREEN_DATA) {
			entry = wave32_gather ? "ScreenProbeGatherScreenDataWave32CS" : "ScreenProbeGatherScreenDataCS";
		} else if (i == LIGHTING_PDF) {
			entry = resolution == 4 ? "ScreenProbeComputeLightingPDF4CS" : (resolution == 16 ? "ScreenProbeComputeLightingPDF16CS" : "ScreenProbeComputeLightingPDF8CS");
		} else if (i == GENERATE_RAYS) {
			entry = resolution == 4 ? "ScreenProbeGenerateRays4CS" : (resolution == 16 ? "ScreenProbeGenerateRays16CS" : "ScreenProbeGenerateRays8CS");
		}
		if (!get_pipeline(Pass(i)).prepare(paths[i], entry, 0)) {
			return false;
		}
	}
	return get_pipeline(CLEAR_TRACES).prepare("lumen/lumen_spg_clear_traces.slang", nullptr, 0) &&
			get_pipeline(TRACE_SCREEN).prepare("lumen/lumen_spg_trace_screen.slang", nullptr, 0) &&
			get_pipeline(HWRT).prepare("lumen/lumen_spg_hwrt.slang", nullptr, 0) &&
			get_pipeline(APPLY_SKY).prepare("lumen/lumen_spg_apply_rc_sky.slang", nullptr, 0);
}

bool LumenScreenProbeGather::dispatch(Pass p_pass, const LocalVector<RD::Uniform> &p_uniforms, Size2i p_groups,
		RID p_args, uint32_t p_index, RID p_rt_set, const void *p_push, uint32_t p_push_size, RID p_cache_set, RID p_rc_set) {
	RD *rd = RD::get_singleton();
	const ComputePipeline &shader = get_pipeline(p_pass);
	const ScopedGpuLabel dispatch_label(shader.dispatch_label.span());
	const auto list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, shader.pipeline);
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
	if (p_args.is_valid()) {
		rd->compute_list_dispatch_indirect(list, p_args, p_index * sizeof(LumenDispatchIndirectArgs));
	} else {
		rd->compute_list_dispatch(list, p_groups.x, p_groups.y, 1);
	}
	rd->compute_list_end();
	return true;
}

bool LumenScreenProbeGather::compact(bool p_for_sky) {
	const Outputs &o = outputs;
	const uint32_t sky = p_for_sky;
	return RD::get_singleton()->buffer_clear(o.compacted_trace_allocator, 0, sizeof(uint32_t)) == OK &&
			dispatch(COMPACT, { ubo(0, o.uniform_buffer), texture(2, o.screen_probe_scene_depth), buffer(6, o.num_adaptive_probes), texture(13, o.trace_hit), buffer(14, o.compacted_trace_allocator), buffer(15, o.compacted_trace_data), buffer(16, pool->resume_distances) },
					{}, o.probe_indirect_args, TRACE_COMPACTION, {}, &sky, sizeof(sky)) &&
			dispatch(COMPACT_ARGS, { buffer(0, o.compacted_trace_allocator), buffer(1, o.compacted_trace_indirect_args) });
}

bool LumenScreenProbeGather::trace(const IndirectLightingInputs &p_inputs, const LumenWorldCache &p_cache,
		LumenRadianceCache &p_radiance_cache, bool p_radiance_cache_enabled, LumenTranslucencyVolume *p_translucency_volume) {
	diffuse_indirect = RID();
	backface_diffuse_indirect = RID();
	rough_specular_indirect = RID();
	short_range_ao = RID();
	short_range_ao_applied_in_integrate = false;
	filter_ready = false;
	ready = false;
	updated_radiance_cache = false;
	// The provider can mark the shared cache directly for a translucent-only view.
	if (p_translucency_volume && !p_inputs.has_opaque_draws) {
		return false;
	}
	if (!prepare(p_inputs, p_cache)) {
		return false;
	}
	const ScopedGpuLabel label("Lumen Screen Probe Gather");
	outputs.screen_probe_scene_depth = pool->probe_depth[pool->probe_slot];
	outputs.screen_probe_world_position = pool->probe_position[pool->probe_slot];
	Outputs &o = outputs;
	const auto &targets = p_inputs.targets;
	const auto &settings = p_inputs.environment.lumen;
	const uint32_t prev_slot = pool->probe_slot ^ 1u;
	const bool continuous = !p_inputs.reset && p_inputs.frame.history_valid;
	const bool use_history = continuous && pool->probe_history_valid && pool->last_probe_frame + 1 == p_inputs.frame.frame_index;
	RD *rd = RD::get_singleton();
	ScreenProbeUniformsGPU params = {};
	params.viewport_origin = targets.region.position;
	params.viewport_size = o.viewport_size;
	params.view_size = o.view_size;
	params.atlas_size = o.atlas_size;
	params.downsample_factor = o.downsample_factor;
	params.tracing_oct_res = o.tracing_oct_res;
	params.gather_oct_res = o.gather_oct_res;
	params.gather_oct_res_with_border = o.gather_oct_res + 2;
	params.num_uniform = o.view_size.x * o.view_size.y;
	params.max_adaptive = o.max_num_adaptive_probes;
	params.frame_index_mod8 = params.ray_dir_frame_index = p_inputs.frame.frame_index & 7u;
	params.max_trace_distance = CLAMP(settings.max_trace_distance, 0.0001f, 10485.76f);
	params.sky_prefilter_max_mip = IBLPass::get_prefilter_max_mip();
	params.sky_light_leaking = settings.sky_light_leaking;
	params.rc_enabled = p_radiance_cache_enabled;
	params.probe_history_valid = use_history;
	params.state_frame_index = p_inputs.frame.frame_index;
	params.temporal_history_valid = pool->can_reproject_temporal(p_inputs);
	params.full_res_jitter_width = settings.final_gather_quality >= 4.0f ? 0.5f : SPG_FULL_RES_JITTER_WIDTH;
	params.spatial_filter_max_angle = Math::deg_to_rad(SPG_SPATIAL_FILTER_MAX_ANGLE_DEG);
	for (int axis = 0; axis < 2; ++axis) {
		const float inv_extent = 1.0f / float(o.atlas_size[axis] * params.gather_oct_res_with_border);
		params.sample_radiance_atlas_uv_mul[axis] = params.gather_oct_res_with_border * inv_extent;
		params.sample_radiance_probe_uv_mul[axis] = o.gather_oct_res * inv_extent;
		params.sample_radiance_probe_uv_add[axis] = inv_extent;
	}
	params.max_frames_accumulated = float(SPG_TEMPORAL_MAX_FRAMES);
	params.inv_fraction_moving = 1.0f / SPG_TEMPORAL_FRACTION_MOVING;
	params.max_fast_update_amount = SPG_TEMPORAL_MAX_FAST_UPDATE;
	memcpy(params.prev_camera_forward, pool->prev_camera_forward, sizeof(params.prev_camera_forward));
	params.hzb_uv_factor[0] = p_inputs.hzb.uv_factor.x;
	params.hzb_uv_factor[1] = p_inputs.hzb.uv_factor.y;
	params.hzb_inv_uv_factor[0] = p_inputs.hzb.inv_uv_factor.x;
	params.hzb_inv_uv_factor[1] = p_inputs.hzb.inv_uv_factor.y;
	params.hzb_base_texel_size[0] = p_inputs.hzb.base_texel_size.x;
	params.hzb_base_texel_size[1] = p_inputs.hzb.base_texel_size.y;
	params.depth_thickness_scale = 1.0f;
	if (p_inputs.frame.camera_forward[3] != 0.0f) {
		const float depth_span_cm = MAX(1.0f, (p_inputs.frame.z_far - p_inputs.frame.z_near) * METERS_TO_UE);
		const int exponent = int(CLAMP(Math::log(depth_span_cm) / Math::log(10.0f), 0.0f, 9.0f));
		params.depth_thickness_scale = Math::pow(10.0f, -float(exponent));
	}
	memcpy(params.sky_params, &p_inputs.sky_params, sizeof(params.sky_params));
	params.quantization_error[0] = params.quantization_error[1] = 1.0f / 64.0f;
	params.quantization_error[2] = 1.0f / 32.0f;
	pool->last_params = params;
	pool->uniform_buffer.prepare_for_upload();
	pool->uniform_buffer.upload(0, &params, sizeof(params));
	o.uniform_buffer = pool->uniform_buffer._get(0);
	ERR_FAIL_COND_V(o.uniform_buffer.is_null(), false);

	const RD::Uniform sp = ubo(0, o.uniform_buffer), frame = ubo(1, p_inputs.frame_buffer);
	const RD::Uniform depth = texture(2, o.screen_probe_scene_depth), position = texture(3, o.screen_probe_world_position);
	const RD::Uniform normal = texture(4, o.screen_probe_world_normal), speed = texture(5, o.screen_probe_world_speed);
	const RD::Uniform count = buffer(6, o.num_adaptive_probes), adaptive = buffer(7, o.adaptive_probe_data);
	const RD::Uniform rays = texture(8, o.structured_is_ray_infos), z = texture(9, targets.scene_depth);
	const RD::Uniform c = texture(10, targets.gbuffer_c), b = texture(11, targets.gbuffer_b), velocity = texture(12, targets.velocity);
	const RD::Uniform write_depth = image(13, o.screen_probe_scene_depth), write_normal = image(14, o.screen_probe_world_normal);
	const RD::Uniform write_speed = image(15, o.screen_probe_world_speed), write_position = image(16, o.screen_probe_world_position);
	const RID args = o.probe_indirect_args;
	const Size2i adaptive_groups = divide_up(Size2i(o.view_size.x * 4, o.view_size.y * 2), 8);
	RENDER_TIMESTAMP("Yutrel Lumen SPG Placement");
	if (!dispatch(DOWNSAMPLE, { sp, frame, z, c, b, velocity, write_depth, write_normal, write_speed, write_position }, divide_up(o.view_size, 8)) ||
			rd->texture_clear(o.screen_tile_adaptive_probe_header, Color(0, 0, 0, 0), 0, 1, 0, 1) != OK ||
			rd->buffer_clear(o.num_adaptive_probes, 0, 4) != OK) {
		return false;
	}
	const uint32_t prev_temporal_slot = pool->temporal_slot ^ 1u;
	const RID prev_z = p_inputs.frame_history.valid ? p_inputs.frame_history.prev_scene_depth : targets.scene_depth;
	if (!dispatch(MARK, { sp, frame, position, z, c, b, image(17, o.adaptive_probe_placement_mask) }, adaptive_groups) ||
			!dispatch(SPAWN, { sp, frame, z, c, b, velocity, write_depth, write_normal, write_speed, write_position, texture(17, o.adaptive_probe_placement_mask), image(18, o.screen_tile_adaptive_probe_header), image(19, o.screen_tile_adaptive_probe_indices), buffer(20, o.num_adaptive_probes), buffer(21, o.adaptive_probe_data) }, adaptive_groups) ||
			!dispatch(SETUP_ARGS, { sp, count, buffer(13, args) }) ||
			!dispatch(SCREEN_DATA, { sp, frame, position, count, adaptive, z, c, b, velocity, buffer(13, o.brdf_pdf_sh), image(14, pool->probe_disocclusion), texture(15, prev_z), texture(16, pool->num_frames_history[prev_temporal_slot]), texture(17, pool->normal_history[prev_temporal_slot]) }, {}, args, GROUP_PER_PROBE)) {
		return false;
	}
	if (p_radiance_cache_enabled) {
		RENDER_TIMESTAMP("Yutrel Lumen Radiance Cache");
		if (!p_radiance_cache.begin_mark(p_inputs, p_cache) ||
				!dispatch(MARK_RC, { sp, depth, position, count, ubo(30, p_radiance_cache.get_uniform_buffer()), image(31, p_radiance_cache.get_current_indirection()) },
						{}, args, THREAD_PER_PROBE) ||
				(p_translucency_volume && !p_translucency_volume->mark_radiance_probes(p_inputs, p_radiance_cache)) ||
				!p_radiance_cache.update_after_mark(p_inputs, p_cache)) {
			return false;
		}
		updated_radiance_cache = true;
	}

	const RID point = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RID sky = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_source_cubemap() : RID();
	const RID cube = sky.is_valid() ? sky : RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_CUBEMAP_BLACK);
	const RD::Uniform sky_texture = texture(26, cube), sky_sampler = sampler(27, sky.is_valid() ? p_inputs.ibl_pass.get_cube_sampler() : point);
	const RID filtered = sky.is_valid() ? p_inputs.ibl_pass.get_prefilter_cubemap() : cube;
	const RD::Uniform filtered_sky = texture(28, filtered);
	const RID pdf_rc_set = p_radiance_cache.get_read_uniform_set(get_pipeline(LIGHTING_PDF).shader.get_shader(), updated_radiance_cache);
	const RID sky_rc_set = p_radiance_cache.get_read_uniform_set(get_pipeline(APPLY_SKY).shader.get_shader(), updated_radiance_cache);
	ERR_FAIL_COND_V(pdf_rc_set.is_null() || sky_rc_set.is_null(), false);
	const RD::Uniform trace_data = buffer(30, pool->probe_trace_data);
	const RD::Uniform stbn = texture(48, p_inputs.blue_noise);
	const RD::Uniform write_radiance = image(13, o.trace_radiance), write_hit = image(14, o.trace_hit);
	RENDER_TIMESTAMP("Yutrel Lumen SPG RayGen");
	if (!dispatch(LIGHTING_PDF, { sp, frame, depth, position, normal, speed, count, adaptive, velocity, image(13, o.lighting_pdf), texture(14, pool->probe_depth[prev_slot]), texture(15, pool->probe_position[prev_slot]), texture(16, pool->probe_radiance_history), buffer(17, pool->probe_trace_data), stbn },
				{}, args, GROUP_PER_PROBE, RID(), nullptr, 0, RID(), pdf_rc_set) ||
			!dispatch(GENERATE_RAYS, { sp, depth, count, buffer(13, o.brdf_pdf_sh), texture(14, o.lighting_pdf), image(15, o.structured_is_ray_infos) },
					{}, args, GROUP_PER_PROBE) ||
			!dispatch(CLEAR_TRACES, { sp, write_radiance, write_hit }, {}, args, THREAD_PER_TRACE)) {
		return false;
	}
	if (!p_inputs.reset && settings.screen_traces_enabled && p_inputs.frame_history.valid && p_inputs.hzb.is_valid()) {
		RENDER_TIMESTAMP("Yutrel Lumen SPG Screen Trace");
		if (!dispatch(TRACE_SCREEN, { sp, frame, depth, position, normal, count, adaptive, rays, z, velocity, write_radiance, write_hit, texture(15, p_inputs.hzb.closest_hzb), texture(16, p_inputs.frame_history.prev_scene_color), texture(17, p_inputs.frame_history.prev_scene_depth), sampler(19, pool->hzb_sampler), sky_texture, sky_sampler, filtered_sky, trace_data }, {}, args, THREAD_PER_TRACE)) {
			return false;
		}
	}

	const RID hwrt_shader = get_pipeline(HWRT).shader.get_shader();
	const RID rt_set = p_inputs.rt_scene.get_uniform_set(hwrt_shader);
	const RID cache_set = p_cache.get_read_uniform_set(hwrt_shader);
	RENDER_TIMESTAMP("Yutrel Lumen SPG HWRT");
	if (rt_set.is_null() || cache_set.is_null() || !pool->upload_previous_models(p_inputs) || !compact(false)) {
		return false;
	}
	const RD::Uniform compact_count = buffer(20, o.compacted_trace_allocator), compact_data = buffer(21, o.compacted_trace_data);
	if (!dispatch(HWRT, { sp, frame, position, normal, rays, write_radiance, write_hit, compact_count, compact_data, buffer(22, pool->resume_distances), buffer(23, pool->previous_models.get_buffer()), sky_sampler, filtered_sky, trace_data },
				{}, o.compacted_trace_indirect_args, 0, rt_set, nullptr, 0, cache_set) ||
			!compact(true)) {
		return false;
	}
	RENDER_TIMESTAMP("Yutrel Lumen SPG Apply Sky");
	ready = dispatch(APPLY_SKY, { sp, frame, position, rays, write_radiance, write_hit, compact_count, compact_data, sky_texture, sky_sampler, filtered_sky, trace_data },
			{}, o.compacted_trace_indirect_args, 0, RID(), nullptr, 0, RID(), sky_rc_set);
	return ready;
}

bool LumenScreenProbeGather::filter(const IndirectLightingInputs &p_inputs) {
	ERR_FAIL_COND_V(!ready || filter_ready, false);
	const ScopedGpuLabel label("Lumen Screen Probe Filtering");
	if (!get_pipeline(COMPOSITE_TRACES).prepare("lumen/lumen_spg_composite_traces.slang", nullptr, 0) ||
			!get_pipeline(CALCULATE_MOVING).prepare("lumen/lumen_spg_calculate_moving.slang", nullptr, 0) ||
			!get_pipeline(FILTER_TRACES).prepare("lumen/lumen_spg_filter_traces.slang", nullptr, 0) ||
			!get_pipeline(CONVERT_IRRADIANCE).prepare("lumen/lumen_spg_convert_irradiance.slang", nullptr, 0) ||
			!get_pipeline(FIXUP_BORDERS).prepare("lumen/lumen_spg_fixup_borders.slang", nullptr, 0)) {
		return false;
	}
	const Outputs &o = outputs;
	const RD::Uniform sp = ubo(0, o.uniform_buffer), depth = texture(2, o.screen_probe_scene_depth);
	const RD::Uniform count = buffer(6, o.num_adaptive_probes), adaptive = buffer(7, o.adaptive_probe_data);
	const RD::Uniform stbn = texture(48, p_inputs.blue_noise);
	const RID args = o.probe_indirect_args;
	RENDER_TIMESTAMP("Yutrel Lumen SPG Filter");
	if (!dispatch(COMPOSITE_TRACES, { sp, depth, count, adaptive, texture(8, o.structured_is_ray_infos), texture(13, o.trace_radiance), texture(14, o.trace_hit), image(15, pool->gather_radiance[0]), image(16, pool->hit_distance), image(17, pool->trace_moving), stbn }, {}, args, GROUP_PER_PROBE) ||
			!dispatch(CALCULATE_MOVING, { sp, depth, count, texture(13, pool->trace_moving), image(14, pool->probe_moving) }, {}, args, GROUP_PER_PROBE)) {
		return false;
	}
	uint32_t src = 0;
	for (uint32_t pass = 0; pass < SPG_SPATIAL_FILTER_PASSES; ++pass) {
		if (!dispatch(FILTER_TRACES, { sp, depth, texture(3, o.screen_probe_world_position), count, adaptive, texture(13, pool->gather_radiance[src]), texture(14, pool->hit_distance), texture(15, pool->probe_moving), image(16, pool->gather_radiance[src ^ 1u]), texture(17, pool->probe_disocclusion), stbn },
					{}, args, THREAD_PER_GATHER, {}, &pass, sizeof(pass))) {
			return false;
		}
		src ^= 1u;
	}
	RID &filtered_radiance = pool->gather_radiance[src];
	const RD::Uniform radiance = texture(13, filtered_radiance);
	if (!dispatch(CONVERT_IRRADIANCE, { sp, depth, count, radiance, image(14, pool->sh_ambient), image(15, pool->sh_directional) }, {}, args, GROUP_PER_PROBE) ||
			!dispatch(FIXUP_BORDERS, { sp, depth, count, radiance, image(14, pool->radiance_with_border) }, {}, args, THREAD_PER_GATHER_WITH_BORDER)) {
		return false;
	}

	// The current depth/position outputs stay published for integration and debug.
	// Their write slot changes only at the start of the next trace.
	SWAP(pool->probe_radiance_history, filtered_radiance);
	pool->probe_slot ^= 1u;
	pool->last_probe_frame = p_inputs.frame.frame_index;
	pool->probe_history_valid = true;
	filter_ready = true;
	return true;
}

bool LumenScreenProbeGather::integrate_and_temporal(const IndirectLightingInputs &p_inputs, RID p_raw_short_range_ao, bool p_apply_during_integration, Size2i p_raw_srao_size, uint32_t p_raw_srao_downsample) {
	ERR_FAIL_COND_V(!filter_ready || has_indirect_lighting(), false);
	const ScopedGpuLabel label("Lumen Screen Probe Integration and Temporal Reprojection");
	if (!get_pipeline(INTEGRATE).prepare("lumen/lumen_spg_integrate.slang", nullptr, 0) ||
			!get_pipeline(TEMPORAL).prepare("lumen/lumen_spg_temporal.slang", nullptr, 0)) {
		return false;
	}
	Outputs &o = outputs;
	const auto &targets = p_inputs.targets;
	const RD::Uniform frame = ubo(1, p_inputs.frame_buffer);
	const RD::Uniform z = texture(9, targets.scene_depth), c = texture(10, targets.gbuffer_c), b = texture(11, targets.gbuffer_b);
	const RID linear = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const Size2i groups = divide_up(o.viewport_size, 8);
	const bool use_srao = p_raw_short_range_ao.is_valid();
	const RID raw_srao = use_srao ? p_raw_short_range_ao : get_inactive_short_range_ao();
	ERR_FAIL_COND_V(raw_srao.is_null(), false);
	const uint32_t srao_ds = (use_srao && p_raw_srao_downsample >= 2) ? 2u : 1u;
	const Size2i srao_sz = (use_srao && p_raw_srao_size.x > 0 && p_raw_srao_size.y > 0) ? p_raw_srao_size : o.viewport_size;
	ScreenProbeUniformsGPU &params = pool->last_params;
	params.srao_enabled = use_srao;
	params.srao_history_valid = use_srao && pool->can_reproject_temporal(p_inputs) && pool->srao_history_valid && pool->last_srao_frame + 1 == p_inputs.frame.frame_index;
	params.srao_apply_during_integration = use_srao && p_apply_during_integration;
	params.srao_neighborhood_clamp_scale = SRAO_NEIGHBORHOOD_CLAMP_SCALE;
	params.srao_size[0] = uint32_t(srao_sz.x);
	params.srao_size[1] = uint32_t(srao_sz.y);
	params.srao_downsample_factor = srao_ds;
	pool->uniform_buffer.prepare_for_upload();
	pool->uniform_buffer.upload(0, &params, sizeof(params));
	o.uniform_buffer = pool->uniform_buffer._get(0);
	ERR_FAIL_COND_V(o.uniform_buffer.is_null(), false);
	const RD::Uniform sp = ubo(0, o.uniform_buffer);
	const RD::Uniform stbn = texture(48, p_inputs.blue_noise);
	RENDER_TIMESTAMP("Yutrel Lumen SPG Integrate");
	if (!dispatch(INTEGRATE, { sp, frame, texture(3, o.screen_probe_world_position), buffer(7, o.adaptive_probe_data), z, c, b, texture(13, pool->sh_ambient), texture(14, pool->sh_directional), texture(15, targets.gbuffer_a), texture(16, pool->probe_moving), texture(17, o.screen_tile_adaptive_probe_header), texture(18, o.screen_tile_adaptive_probe_indices), texture(19, pool->radiance_with_border), sampler(20, linear), image(21, pool->raw_diffuse), image(22, pool->raw_rough_specular), image(23, pool->light_is_moving), texture(24, raw_srao), texture(25, targets.gbuffer_d), image(26, pool->raw_backface_diffuse), stbn }, groups)) {
		return false;
	}
	const uint32_t dst = pool->temporal_slot, src = dst ^ 1u;
	const RID prev_z = p_inputs.frame_history.valid ? p_inputs.frame_history.prev_scene_depth : targets.scene_depth;
	const RID point = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RENDER_TIMESTAMP("Yutrel Lumen SPG Temporal");
	if (!dispatch(TEMPORAL, { sp, frame, z, c, b, texture(12, targets.velocity), texture(13, pool->raw_diffuse), texture(14, pool->raw_rough_specular), texture(15, pool->light_is_moving), texture(16, prev_z), texture(17, pool->diffuse_history[src]), texture(18, pool->rough_specular_history[src]), texture(19, pool->num_frames_history[src]), image(20, pool->diffuse_history[dst]), image(21, pool->rough_specular_history[dst]), image(22, pool->num_frames_history[dst]), texture(23, raw_srao), texture(24, pool->short_range_ao_history[src]), image(25, pool->short_range_ao_history[dst]), texture(26, pool->normal_history[src]), image(27, pool->normal_history[dst]), sampler(28, point), sampler(29, linear), texture(30, pool->raw_backface_diffuse), texture(31, pool->backface_diffuse_history[src]), image(32, pool->backface_diffuse_history[dst]), stbn }, groups)) {
		return false;
	}
	diffuse_indirect = pool->diffuse_history[dst];
	backface_diffuse_indirect = pool->backface_diffuse_history[dst];
	rough_specular_indirect = pool->rough_specular_history[dst];
	pool->srao_history_valid = use_srao;
	if (use_srao) {
		short_range_ao = pool->short_range_ao_history[dst];
		short_range_ao_applied_in_integrate = p_apply_during_integration;
		pool->last_srao_frame = p_inputs.frame.frame_index;
	}
	memcpy(pool->prev_camera_forward, p_inputs.frame.camera_forward, sizeof(pool->prev_camera_forward));
	pool->last_temporal_frame = p_inputs.frame.frame_index;
	pool->temporal_history_valid = true;
	pool->temporal_slot ^= 1u;
	return true;
}

bool LumenScreenProbeGather::render_debug_view(const IndirectLightingInputs &p_inputs) {
	if (!filter_ready) {
		return false;
	}
	if (refresh_shader(pipelines.debug_shader, "lumen/lumen_spg_visualize.slang", false, {}, 0)) {
		pipelines.debug_pipeline.setup(pipelines.debug_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, RD::PipelineColorBlendState::create_disabled());
	}
	ERR_FAIL_COND_V(pipelines.debug_shader.get_shader().is_null(), false);
	const auto &targets = p_inputs.targets;
	const Outputs &o = outputs;
	const RD::Uniform debug_uniforms[] = {
		ubo(0, o.uniform_buffer), ubo(1, p_inputs.frame_buffer), texture(3, o.screen_probe_world_position),
		buffer(7, o.adaptive_probe_data), texture(9, targets.scene_depth), texture(10, targets.gbuffer_c), texture(11, targets.gbuffer_b), texture(13, pool->sh_ambient), texture(14, pool->sh_directional),
		texture(17, o.screen_tile_adaptive_probe_header), texture(18, o.screen_tile_adaptive_probe_indices),
	};
	struct DebugParams {
		Rect2i output_region;
		uint32_t output_linear;
	};
	static_assert(sizeof(DebugParams) == 20);
	const DebugParams debug_params = { targets.output_region, targets.output_linear };
	draw_fullscreen_push("Lumen Screen Probe Irradiance", Color(0.55, 0.7, 0.9), targets.output_region, targets.output_framebuffer,
			pipelines.debug_pipeline, debug_uniforms, &debug_params, sizeof(debug_params));
	return true;
}

} // namespace yutrel
