/**************************************************************************/
/*  lumen_mesh_cards_builder.cpp                                          */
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

#include "lumen_mesh_cards_builder.h"

#include "core/io/marshalls.h"
#include "core/math/vector3i.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_rt_scene.h"
#include "servers/rendering/rendering_server.h"

#ifdef YUTREL_LUMEN_USE_EMBREE
#include <embree4/rtcore.h>
#endif

#include <algorithm>
#include <cmath>
#include <limits>

namespace RendererSceneRenderImplementation {

Vector3 LumenMeshCardsBuilder::axis_aligned_direction(uint32_t p_direction) {
	ERR_FAIL_UNSIGNED_INDEX_V(p_direction, 6u, Vector3());
	Vector3 normal;
	normal[p_direction / 2] = (p_direction & 1) ? 1 : -1;
	return normal;
}

namespace {

constexpr uint32_t SAMPLE_COUNT = LumenConstants::CARD_BUILD_SAMPLES_PER_CELL;
constexpr real_t BOUNDS_PADDING = LumenConstants::UE_TO_METERS;
constexpr real_t SURFACE_RAY_BIAS = 0.1f * LumenConstants::UE_TO_METERS;
constexpr real_t CLUSTER_MARGIN_Z = 10.0f * LumenConstants::UE_TO_METERS;
constexpr real_t FALLBACK_OFFSET = 5.0f * LumenConstants::UE_TO_METERS;
constexpr float MIN_CLUSTER_COVERAGE = 15.0f;
constexpr real_t INF_DISTANCE = std::numeric_limits<real_t>::infinity();

void write_vector(uint8_t *&r_dst, const Vector3 &p_value) {
	for (int axis = 0; axis < 3; ++axis) {
		r_dst += encode_real(p_value[axis], r_dst);
	}
}

uint64_t settings_hash(const LumenMeshCardsBuildSettings &p_settings) {
	uint8_t bytes[6 * sizeof(uint32_t) + 1];
	uint8_t *dst = bytes;
	dst += encode_uint32(p_settings.max_lumen_mesh_cards, dst);
	dst += encode_float(p_settings.target_voxel_size, dst);
	dst += encode_uint32(p_settings.max_voxels_per_axis, dst);
	dst += encode_uint32(p_settings.target_num_surfels, dst);
	dst += encode_float(p_settings.normal_threshold, dst);
	dst += encode_float(p_settings.min_density, dst);
	*dst = uint8_t(p_settings.generate_as_if_two_sided);
	return rt_hash_bytes(UINT64_C(14695981039346656037), bytes, sizeof(bytes));
}

struct Primitive {
	Vector3 normal;
	bool two_sided;
	// The input span outlives the scene for the duration of build_from_triangles.
	const LumenMeshTriangleInput *input;
};

struct Hit {
	uint32_t prim_id = UINT32_MAX;
	real_t distance = INF_DISTANCE;
};

#ifdef YUTREL_LUMEN_USE_EMBREE
static_assert(RTC_VERSION_MAJOR == 4);
struct EmbreeRayContext {
	RTCRayQueryContext base;
	uint32_t skip_prim_id = RTC_INVALID_GEOMETRY_ID;
};
static_assert(offsetof(EmbreeRayContext, base) == 0);

void filter_primitive(const RTCFilterFunctionNArguments *p_args) {
	// rtcIntersect1 invokes the geometry filter for a single lane.
	if (p_args->valid[0]) {
		const auto *ctx = reinterpret_cast<const EmbreeRayContext *>(p_args->context);
		const auto *hit = reinterpret_cast<const RTCHit *>(p_args->hit);
		if (hit->primID == ctx->skip_prim_id) {
			p_args->valid[0] = 0;
		}
	}
}

void embree_error(void *, RTCError p_code, const char *p_message) {
	if (p_code != RTC_ERROR_NONE) {
		ERR_PRINT("Lumen Embree error " + itos(p_code) + ": " + String::utf8(p_message ? p_message : ""));
	}
}
#endif

class TriangleScene {
	LocalVector<Primitive> primitives;
#ifdef YUTREL_LUMEN_USE_EMBREE
	RTCDevice device = nullptr;
	RTCScene scene = nullptr;
	RTCGeometry geometry = nullptr;
#endif

public:
	TriangleScene() = default;
	TriangleScene(const TriangleScene &) = delete;
	TriangleScene &operator=(const TriangleScene &) = delete;

	void add(const LumenMeshTriangleInput &p_input, const Vector3 &p_normal, bool p_two_sided) {
		primitives.push_back({ p_normal, p_two_sided, &p_input });
	}

	const Primitive &primitive(uint32_t p_id) const { return primitives[p_id]; }

	bool build() {
		if (primitives.is_empty()) {
			return false;
		}
#ifdef YUTREL_LUMEN_USE_EMBREE
		ERR_FAIL_COND_V(primitives.size() > UINT32_MAX / 3, false);
		device = rtcNewDevice("threads=1");
		if (!device) {
			const RTCError code = rtcGetDeviceError(nullptr);
			embree_error(nullptr, code, rtcGetDeviceLastErrorMessage(nullptr));
			return false;
		}
		rtcSetDeviceErrorFunction(device, embree_error, nullptr);
		scene = rtcNewScene(device);
		if (!scene) {
			return false;
		}
		rtcSetSceneFlags(scene, RTC_SCENE_FLAG_ROBUST);
		geometry = rtcNewGeometry(device, RTC_GEOMETRY_TYPE_TRIANGLE);
		if (!geometry) {
			return false;
		}
		const uint32_t vertex_count = primitives.size() * 3;
		float *vertices = static_cast<float *>(rtcSetNewGeometryBuffer(geometry, RTC_BUFFER_TYPE_VERTEX, 0, RTC_FORMAT_FLOAT3, 3 * sizeof(float), vertex_count));
		uint32_t *indices = static_cast<uint32_t *>(rtcSetNewGeometryBuffer(geometry, RTC_BUFFER_TYPE_INDEX, 0, RTC_FORMAT_UINT3, 3 * sizeof(uint32_t), primitives.size()));
		if (!vertices || !indices) {
			return false;
		}
		uint32_t index = 0;
		for (const Primitive &prim : primitives) {
			const LumenMeshTriangleInput &t = *prim.input;
			for (const Vector3 &v : { t.v0, t.v1, t.v2 }) {
				*vertices++ = float(v.x);
				*vertices++ = float(v.y);
				*vertices++ = float(v.z);
				*indices++ = index++;
			}
		}
		rtcSetGeometryIntersectFilterFunction(geometry, &filter_primitive);
		rtcCommitGeometry(geometry);
		if (rtcAttachGeometry(scene, geometry) == RTC_INVALID_GEOMETRY_ID) {
			return false;
		}
		rtcCommitScene(scene);
		return rtcGetDeviceError(device) == RTC_ERROR_NONE;
#else
		return true;
#endif
	}

	Hit trace(const Vector3 &p_origin, const Vector3 &p_direction, real_t p_near, uint32_t p_skip_prim_id = UINT32_MAX) const {
#ifdef YUTREL_LUMEN_USE_EMBREE
		EmbreeRayContext context;
		rtcInitRayQueryContext(&context.base);
		context.skip_prim_id = p_skip_prim_id;
		RTCIntersectArguments args;
		rtcInitIntersectArguments(&args);
		args.context = &context.base;
		RTCRayHit query = {};
		query.ray.org_x = float(p_origin.x);
		query.ray.org_y = float(p_origin.y);
		query.ray.org_z = float(p_origin.z);
		query.ray.dir_x = float(p_direction.x);
		query.ray.dir_y = float(p_direction.y);
		query.ray.dir_z = float(p_direction.z);
		query.ray.tnear = float(p_near);
		query.ray.tfar = std::numeric_limits<float>::infinity();
		query.ray.mask = UINT32_MAX;
		query.hit.geomID = query.hit.primID = RTC_INVALID_GEOMETRY_ID;
		rtcIntersect1(scene, &query, &args);
		if (query.hit.geomID == RTC_INVALID_GEOMETRY_ID) {
			return {};
		}
		return { query.hit.primID, query.ray.tfar };
#else
		// Builds without bundled Embree retain the same card fitting algorithm.
		Hit hit;
		for (uint32_t id = 0; id < primitives.size(); ++id) {
			if (id == p_skip_prim_id) {
				continue;
			}
			const auto &t = *primitives[id].input;
			const Vector3 ab = t.v1 - t.v0, ac = t.v2 - t.v0;
			const Vector3 p = p_direction.cross(ac);
			const real_t det = ab.dot(p);
			if (det == 0) {
				continue;
			}
			const Vector3 offset = p_origin - t.v0;
			const Vector3 q = offset.cross(ab);
			const real_t u = offset.dot(p) / det, v = p_direction.dot(q) / det;
			const real_t distance = ac.dot(q) / det;
			if (u >= 0 && v >= 0 && u + v <= 1 && distance >= p_near && distance < hit.distance) {
				hit = { id, distance };
			}
		}
		return hit;
#endif
	}

	~TriangleScene() {
#ifdef YUTREL_LUMEN_USE_EMBREE
		if (geometry) {
			rtcReleaseGeometry(geometry);
		}
		if (scene) {
			rtcReleaseScene(scene);
		}
		if (device) {
			rtcReleaseDevice(device);
		}
#endif
	}
};

struct SamplingPattern {
	Vector2 jitter[SAMPLE_COUNT];
	Vector3 hemisphere[SAMPLE_COUNT];

	SamplingPattern() {
		static_assert(SAMPLE_COUNT == 4 * 8);
		uint32_t seed = 0;
		const auto fraction = [&seed]() {
			seed = seed * 196314165u + 907633515u;
			return real_t(seed >> 9) / 8388608;
		};
		for (uint32_t i = 0; i < SAMPLE_COUNT; ++i) {
			// Radical inverse in base two, equivalent to reverse_bits(i) / 2^32.
			real_t radical_inverse = 0, place = 0.5f;
			for (uint32_t bits = i; bits; bits >>= 1, place *= 0.5f) {
				radical_inverse += real_t(bits & 1) * place;
			}
			jitter[i] = Vector2((real_t(i) + 0.5f) / SAMPLE_COUNT, radical_inverse);

			// Stratify the square into exactly 32 bins, then use the equal-area
			// concentric disk to hemisphere mapping from MeshRepresentationCommon.
			const real_t x = 2 * (real_t(i / 8) + fraction()) / 4 - 1;
			const real_t y = 2 * (real_t(i % 8) + fraction()) / 8 - 1;
			const bool use_x = Math::abs(x) > Math::abs(y);
			const real_t r = use_x ? x : y;
			const real_t quarter_pi = real_t(Math::PI / 4);
			const real_t phi = r == 0 ? 0 : (use_x ? quarter_pi * y / x : 2 * quarter_pi - quarter_pi * x / y);
			const real_t scale = r * Math::sqrt(2 - r * r);
			hemisphere[i] = Vector3(scale * Math::cos(phi), scale * Math::sin(phi), 1 - r * r);
		}
	}
};

void get_tangent_basis_frisvad(const Vector3 &p_n, Vector3 &r_x, Vector3 &r_y) {
	if (p_n.z < -0.9999999f) {
		r_x = Vector3(0, -1, 0);
		r_y = Vector3(-1, 0, 0);
	} else {
		const real_t a = 1 / (1 + p_n.z);
		const real_t b = -p_n.x * p_n.y * a;
		r_x = Vector3(1 - p_n.x * p_n.x * a, b, -p_n.x);
		r_y = Vector3(b, 1 - p_n.y * p_n.y * a, -p_n.y);
	}
}

struct Sample {
	Vector3 position, normal;
	int z, min_ray_z;

	bool operator<(const Sample &p_other) const {
		if (z != p_other.z) {
			return z < p_other.z;
		}
		if (min_ray_z != p_other.min_ray_z) {
			return min_ray_z > p_other.min_ray_z;
		}
		return position < p_other.position;
	}
};

struct Surfel {
	Vector3i coord;
	int min_ray_z;
	float coverage, weighted_coverage;

	bool visible_from(int p_plane) const { return min_ray_z <= p_plane && p_plane <= coord.z; }
};

struct Cluster {
	Vector3i lower, upper;
	float coverage = 0, weighted_coverage = 0;

	bool is_valid(float p_min_coverage, float p_min_density) const {
		const float area = float(upper.x - lower.x + 1) * float(upper.y - lower.y + 1);
		return weighted_coverage >= p_min_coverage && coverage > p_min_density * area;
	}

	bool operator<(const Cluster &p_other) const {
		if (weighted_coverage != p_other.weighted_coverage) {
			return weighted_coverage > p_other.weighted_coverage;
		}
		return lower + upper < p_other.lower + p_other.upper;
	}
};

struct DirectionGrid {
	LumenCardOBB basis;
	Vector3 grid_x;
	Vector3 corner;
	Vector3i size;
	LocalVector<Surfel> surfels;
	LocalVector<Cluster> clusters;

	// UE enumerates both transverse grid coordinates in positive mesh-axis order.
	// The stored card frame is right-handed and its Z points back toward the viewer.
	Vector3 grid_to_mesh(const Vector3 &p_v) const { return grid_x * p_v.x + basis.axis_y * p_v.y - basis.axis_z * p_v.z; }
	Vector3 mesh_to_grid(const Vector3 &p_v) const { return Vector3(p_v.dot(grid_x), p_v.dot(basis.axis_y), -p_v.dot(basis.axis_z)); }

	void init(uint32_t p_direction, const Vector3i &p_dims, const Vector3 &p_center, real_t p_voxel_size) {
		const int depth_axis = int(p_direction / 2);
		const int x_axis = depth_axis == 0 ? 1 : 0;
		const int y_axis = depth_axis == 2 ? 1 : 2;
		basis.axis_z = LumenMeshCardsBuilder::axis_aligned_direction(p_direction);
		basis.axis_y = Vector3();
		basis.axis_y[y_axis] = 1;
		basis.axis_x = basis.axis_y.cross(basis.axis_z);
		grid_x = basis.axis_x.abs();
		size = Vector3i(p_dims[x_axis], p_dims[y_axis], p_dims[depth_axis]);
		corner = p_center - grid_to_mesh(Vector3(size) * (0.5f * p_voxel_size));
		surfels.clear();
	}
};

// A negative visibility means the neighborhood is predominantly inside solid geometry.
float compute_surfel_visibility(const TriangleScene &p_scene, const Sample *p_span, uint32_t p_count, const SamplingPattern &p_pattern) {
	uint32_t hits = 0, backfaces = 0;
	for (uint32_t i = 0; i < SAMPLE_COUNT; ++i) {
		const Sample &sample = p_span[i % p_count];
		Vector3 tangent, bitangent;
		get_tangent_basis_frisvad(sample.normal, tangent, bitangent);
		const Vector3 &h = p_pattern.hemisphere[i];
		const Vector3 direction = tangent * h.x + bitangent * h.y + sample.normal * h.z;
		const Hit hit = p_scene.trace(sample.position, direction, SURFACE_RAY_BIAS);
		if (hit.prim_id != UINT32_MAX) {
			++hits;
			const Primitive &t = p_scene.primitive(hit.prim_id);
			if (!t.two_sided && direction.dot(t.normal) > 0) {
				++backfaces;
			}
		}
	}
	if (float(hits) > 0.8f * SAMPLE_COUNT && float(backfaces) > 0.2f * SAMPLE_COUNT) {
		return -1;
	}
	return float(SAMPLE_COUNT - hits) / SAMPLE_COUNT;
}

void generate_surfels(DirectionGrid &r_grid, const TriangleScene &p_scene, const SamplingPattern &p_pattern, real_t p_voxel_size, float p_normal_threshold) {
	const Vector3 &outward = r_grid.basis.axis_z;
	const real_t pullback = 2 * p_voxel_size;
	LocalVector<Sample> samples;
	for (int y = 0; y < r_grid.size.y; ++y) {
		for (int x = 0; x < r_grid.size.x; ++x) {
			samples.clear();
			for (const Vector2 &jitter : p_pattern.jitter) {
				const Vector3 origin = r_grid.corner + r_grid.grid_to_mesh(Vector3((real_t(x) + jitter.x) * p_voxel_size, (real_t(y) + jitter.y) * p_voxel_size, -pullback));
				int last_z = -2;
				real_t t_near = 0;
				uint32_t skip_prim_id = UINT32_MAX;
				while (last_z + 1 < r_grid.size.z) {
					const Hit hit = p_scene.trace(origin, -outward, t_near, skip_prim_id);
					if (hit.prim_id == UINT32_MAX) {
						break;
					}
					const int z = int(CLAMP((hit.distance - pullback) / p_voxel_size, real_t(0), real_t(r_grid.size.z - 1)));
					const Primitive &t = p_scene.primitive(hit.prim_id);
					Vector3 normal = t.normal;
					real_t ndotd = outward.dot(normal);
					if (t.two_sided && ndotd < 0) {
						ndotd = -ndotd;
						normal = -normal;
					}
					if (ndotd >= p_normal_threshold && z > last_z + 1) {
						samples.push_back({ origin - outward * hit.distance, normal, z, MAX(0, last_z + 1) });
					}
					last_z = z;
					const real_t safe_t_far = MAX(t_near, hit.distance);
					t_near = std::nextafter(float(MAX(pullback + real_t(last_z + 1) * p_voxel_size, safe_t_far)), std::numeric_limits<float>::infinity());
					skip_prim_id = hit.prim_id;
				}
			}

			// Absolute span indices preserve the cell offset for every depth layer,
			// including the last (possibly single-sample) span in each cell.
			samples.sort();
			for (uint32_t begin = 0; begin < samples.size();) {
				const Sample &first = samples[begin];
				uint32_t end = begin + 1;
				while (end < samples.size() && samples[end].z == first.z && samples[end].min_ray_z == first.min_ray_z) {
					++end;
				}
				const float visibility = compute_surfel_visibility(p_scene, samples.ptr() + begin, end - begin, p_pattern);
				if (visibility >= 0) {
					const float coverage = float(end - begin) / SAMPLE_COUNT;
					r_grid.surfels.push_back({ Vector3i(x, y, first.z), first.min_ray_z, coverage, coverage * (1 + visibility) });
				}
				begin = end;
			}
		}
	}
}

Cluster build_cluster(const LocalVector<Surfel> &p_remaining, int p_plane) {
	Cluster result;
	for (const Surfel &surfel : p_remaining) {
		if (surfel.visible_from(p_plane)) {
			if (result.coverage == 0) {
				result.lower = result.upper = surfel.coord;
			} else {
				result.lower = result.lower.min(surfel.coord);
				result.upper = result.upper.max(surfel.coord);
			}
			result.coverage += surfel.coverage;
			result.weighted_coverage += surfel.weighted_coverage;
		}
	}
	return result;
}

void commit_cluster(DirectionGrid &r_grid, const Cluster &p_cluster, int p_plane) {
	r_grid.clusters.push_back(p_cluster);
	// Compact in generation order so subsequent coverage sums are reproducible.
	uint32_t remaining = 0;
	for (const Surfel &surfel : r_grid.surfels) {
		if (!surfel.visible_from(p_plane)) {
			r_grid.surfels[remaining++] = surfel;
		}
	}
	r_grid.surfels.resize(remaining);
}

void build_clusters(DirectionGrid &r_grid, float p_outer_coverage, float p_min_density, bool p_mostly_two_sided) {
	const Cluster outer = build_cluster(r_grid.surfels, 0);
	if (outer.is_valid(p_outer_coverage, p_min_density)) {
		commit_cluster(r_grid, outer, 0);
	}
	while (!p_mostly_two_sided && !r_grid.surfels.is_empty()) {
		Cluster best;
		int best_plane = -1;
		for (int plane = 1; plane < r_grid.size.z; ++plane) {
			const Cluster candidate = build_cluster(r_grid.surfels, plane);
			if (candidate.weighted_coverage > best.weighted_coverage && candidate.is_valid(MIN_CLUSTER_COVERAGE, p_min_density)) {
				best = candidate;
				best_plane = plane;
			}
		}
		if (best_plane < 0) {
			break;
		}
		commit_cluster(r_grid, best, best_plane);
	}
	r_grid.clusters.sort();
}

void limit_clusters(DirectionGrid (&r_grids)[6], uint32_t p_budget) {
	uint32_t total = 0;
	for (const DirectionGrid &grid : r_grids) {
		total += grid.clusters.size();
	}
	while (total > p_budget) {
		float smallest = std::numeric_limits<float>::infinity();
		uint32_t direction = 0;
		for (uint32_t i = 0; i < 6; ++i) {
			const auto &clusters = r_grids[i].clusters;
			if (!clusters.is_empty() && clusters[clusters.size() - 1].weighted_coverage < smallest) {
				direction = i;
				smallest = clusters[clusters.size() - 1].weighted_coverage;
			}
		}
		auto &clusters = r_grids[direction].clusters;
		clusters.resize(clusters.size() - 1);
		--total;
	}
}

void emit_cards(const DirectionGrid &p_grid, uint8_t p_direction, real_t p_voxel_size, LumenMeshCardsBuildData &r_data) {
	const Vector3 center = p_grid.mesh_to_grid(r_data.bounds.get_center() - p_grid.corner);
	const Vector3 extent = p_grid.mesh_to_grid(r_data.bounds.size * 0.5f).abs() + Vector3(0, 0, CLUSTER_MARGIN_Z);
	for (const Cluster &cluster : p_grid.clusters) {
		const Vector3 lower = ((Vector3(cluster.lower) - Vector3(0, 0, 0.5f)) * p_voxel_size).max(center - extent);
		const Vector3 upper = ((Vector3(cluster.upper) + Vector3(1, 1, 1.5f)) * p_voxel_size).min(center + extent);
		LumenCardOBB obb = p_grid.basis;
		obb.origin = p_grid.corner + p_grid.grid_to_mesh((upper + lower) * 0.5f);
		obb.extent = (upper - lower) * 0.5f;
		if (obb.extent[obb.extent.min_axis_index()] > 0) {
			r_data.cards.push_back({ obb, p_direction });
		}
	}
}

} // namespace

LumenMeshCardsBuildData LumenMeshCardsBuilder::build_from_triangles(Span<const LumenMeshTriangleInput> p_triangles, const LumenMeshCardsBuildSettings &p_settings) {
	LumenMeshCardsBuildData data;
	data.content_hash = settings_hash(p_settings);
	data.mostly_two_sided = p_settings.generate_as_if_two_sided;
	TriangleScene scene;
	uint64_t two_sided_triangles = 0;
	Vector3 lower, upper;
	bool have_bounds = false;
	for (const LumenMeshTriangleInput &t : p_triangles) {
		two_sided_triangles += uint64_t(t.two_sided);
		uint8_t bytes[9 * sizeof(real_t) + 1];
		uint8_t *dst = bytes;
		write_vector(dst, t.v0);
		write_vector(dst, t.v1);
		write_vector(dst, t.v2);
		*dst = uint8_t(t.two_sided);
		data.content_hash = rt_hash_bytes(data.content_hash, bytes, sizeof(bytes));
		if (!t.v0.is_finite() || !t.v1.is_finite() || !t.v2.is_finite()) {
			continue;
		}
		const Vector3 tri_lower = t.v0.min(t.v1).min(t.v2);
		const Vector3 tri_upper = t.v0.max(t.v1).max(t.v2);
		lower = have_bounds ? lower.min(tri_lower) : tri_lower;
		upper = have_bounds ? upper.max(tri_upper) : tri_upper;
		have_bounds = true;

		// Godot front faces wind clockwise, matching cross(ac, ab) in rt_scene.slang.
		const Vector3 normal = (t.v2 - t.v0).cross(t.v1 - t.v0);
		const real_t double_area = normal.length();
		if (double_area > 0 && Math::is_finite(double_area)) {
			scene.add(t, normal / double_area, t.two_sided || p_settings.generate_as_if_two_sided);
		}
	}
	data.mostly_two_sided |= !p_triangles.is_empty() && two_sided_triangles * 4 >= p_triangles.size();
	if (!have_bounds) {
		return data;
	}
	const Vector3 size = upper - lower;
	const Vector3 center = lower + size * 0.5f;
	const Vector3 extent = size * 0.5f + Vector3(BOUNDS_PADDING, BOUNDS_PADDING, BOUNDS_PADDING);
	data.bounds = AABB(center - extent, extent * 2);
	if (!data.bounds.is_finite() || !data.bounds.get_end().is_finite()) {
		data.bounds = AABB();
		return data;
	}
	const uint32_t budget = MIN(p_settings.max_lumen_mesh_cards, LumenConstants::MAX_LOOKUP_CARDS);
	if (budget == 0) {
		return data;
	}
	if (scene.build()) {
		static const SamplingPattern pattern;
		DirectionGrid grids[6];
		const real_t longest = data.bounds.size[data.bounds.size.max_axis_index()];
		const real_t target = p_settings.target_voxel_size > 0 && Math::is_finite(p_settings.target_voxel_size) ? p_settings.target_voxel_size : LumenConstants::CARD_BUILD_VOXEL_SIZE_M;
		uint32_t max_voxels = CLAMP(p_settings.max_voxels_per_axis, 1u, uint32_t(INT32_MAX / 2));
		real_t voxel_size;
		Vector3i dims;
		while (true) {
			const real_t max_size = CLAMP(longest / target + 0.5f, real_t(1), real_t(max_voxels));
			voxel_size = MAX(target, longest / max_size);
			for (int axis = 0; axis < 3; ++axis) {
				dims[axis] = CLAMP(int(Math::round(data.bounds.size[axis] / voxel_size)), 1, int(max_voxels));
			}
			uint64_t total_surfels = 0;
			for (uint32_t dir = 0; dir < 6; ++dir) {
				grids[dir].init(dir, dims, center, voxel_size);
				generate_surfels(grids[dir], scene, pattern, voxel_size, p_settings.normal_threshold);
				total_surfels += grids[dir].surfels.size();
			}
			if (total_surfels <= p_settings.target_num_surfels || max_voxels == 1) {
				break;
			}
			max_voxels /= 2;
		}

		const float average_area = (float(dims.x) * float(dims.y) + float(dims.x) * float(dims.z) + float(dims.y) * float(dims.z)) / 3.0f;
		const float outer_coverage = MIN(MIN_CLUSTER_COVERAGE, average_area * 0.5f);
		for (DirectionGrid &grid : grids) {
			build_clusters(grid, outer_coverage, p_settings.min_density / 3.0f, data.mostly_two_sided);
		}
		limit_clusters(grids, budget);
		for (uint8_t dir = 0; dir < 6; ++dir) {
			emit_cards(grids[dir], dir, voxel_size, data);
		}
	}
	if (data.cards.is_empty()) {
		set_cards_from_bounds(data, true);
		if (budget < data.cards.size()) {
			// Preserve the largest projected faces when the explicit budget is below six.
			std::sort(data.cards.ptr(), data.cards.ptr() + data.cards.size(), [](const LumenCardBuildData &a, const LumenCardBuildData &b) {
				const real_t area_a = a.obb.extent.x * a.obb.extent.y, area_b = b.obb.extent.x * b.obb.extent.y;
				return area_a == area_b ? a.axis_aligned_direction_index < b.axis_aligned_direction_index : area_a > area_b;
			});
			data.cards.resize(budget);
		}
	}
	return data;
}

void LumenMeshCardsBuilder::set_cards_from_bounds(LumenMeshCardsBuildData &r_data, bool p_cover_half_bounds) {
	const Vector3 center = r_data.bounds.get_center();
	Vector3 extent = r_data.bounds.size * 0.5f;
	if (!r_data.bounds.has_volume()) {
		// Direct callers may supply an unpadded plane or point.
		extent = extent.abs().maxf(BOUNDS_PADDING);
		r_data.bounds = AABB(center - extent, extent * 2);
	}
	r_data.cards.resize(6);
	for (uint8_t dir = 0; dir < 6; ++dir) {
		LumenCardOBB &obb = r_data.cards[dir].obb;
		obb.axis_z = axis_aligned_direction(dir);
		obb.axis_x = dir / 2 == 2 ? Vector3(1, 0, 0) : Vector3(0, 0, 1);
		obb.axis_y = obb.axis_z.cross(obb.axis_x);
		obb.extent = obb.rotate_local_to_card(extent).abs();
		obb.extent.z = obb.extent.z * (p_cover_half_bounds ? 0.5f : 1.0f) + FALLBACK_OFFSET;
		obb.origin = center + obb.axis_z * (p_cover_half_bounds ? obb.extent.z : FALLBACK_OFFSET);
		r_data.cards[dir].axis_aligned_direction_index = dir;
	}
}

void LumenMeshCardsBuilder::build_card_lookup(const LumenMeshCardsBuildData &p_data, uint32_t (&r_lookup)[6]) {
	std::fill_n(r_lookup, 6, 0u);
	ERR_FAIL_COND(p_data.cards.size() > LumenConstants::MAX_LOOKUP_CARDS);
	for (uint32_t i = 0; i < p_data.cards.size(); ++i) {
		const uint8_t dir = p_data.cards[i].axis_aligned_direction_index;
		ERR_FAIL_UNSIGNED_INDEX(dir, 6u);
		r_lookup[dir] |= 1u << i;
	}
}

namespace {

constexpr uint16_t BINARY_VERSION = 1;
using MeshGeometryView = YutrelRayTracingScene::MeshGeometryView;

enum class SurfaceMode : uint8_t {
	SKIP,
	FRONT,
	BACK,
	TWO_SIDED,
};

// Native Yutrel material edits can change culling without notifying the mesh.
// Resolve just the card-relevant surface flags before reusing cached geometry.
LocalVector<SurfaceMode> get_surface_modes(RID p_mesh, YutrelMaterialBridge &p_bridge, const RenderGeometryInstanceBase *p_geometry = nullptr) {
	auto *storage = RendererRD::MeshStorage::get_singleton();
	LocalVector<SurfaceMode> modes;
	modes.resize(uint32_t(storage->mesh_get_surface_count(p_mesh)));
	for (uint32_t i = 0; i < modes.size(); ++i) {
		modes[i] = SurfaceMode::SKIP;
		void *surface = storage->mesh_get_surface(p_mesh, i);
		const uint64_t format = storage->mesh_surface_get_format(surface);
		constexpr uint64_t required = RSE::ARRAY_FORMAT_VERTEX;
		constexpr uint64_t unsupported = RSE::ARRAY_FLAG_USE_2D_VERTICES | RSE::ARRAY_FORMAT_BONES | RSE::ARRAY_FORMAT_WEIGHTS;
		if ((format & required) != required || (format & unsupported) || storage->mesh_surface_get_primitive(surface) != RSE::PRIMITIVE_TRIANGLES) {
			continue;
		}
		const RID material_rid = p_geometry ? p_bridge.get_surface_material(*p_geometry, p_mesh, int(i)) : storage->mesh_surface_get_material(p_mesh, int(i));
		YutrelMaterialBridge::Material material;
		if (!p_bridge.get_material(material_rid, material)) {
			continue;
		}
		if (material.is_decal() || (material.is_forward() && !material.render_config.cast_shadow)) {
			continue;
		}
		const uint32_t flags = material.data.flags;
		if (flags & YutrelMaterialData::TRANSPARENT) {
			continue;
		}
		modes[i] = (flags & YutrelMaterialData::CULL_FRONT) ? SurfaceMode::BACK : SurfaceMode::FRONT;
		if (flags & YutrelMaterialData::DOUBLE_SIDED) {
			modes[i] = SurfaceMode::TWO_SIDED;
		}
	}
	return modes;
}

LumenMeshCardsCacheKey mesh_cache_key(uint64_t p_settings_key, const LocalVector<SurfaceMode> &p_modes, Span<const MeshGeometryView::Surface> p_surfaces) {
	YutrelRTGeometryHash hash;
	uint8_t header[19];
	encode_uint64(LumenMeshCardsBuilder::CACHE_ALGO_VERSION, header);
	encode_uint16(BINARY_VERSION, header + 8);
	header[10] = sizeof(real_t);
	encode_uint64(p_settings_key, header + 11);
	hash.append(header, sizeof(header));
	for (const MeshGeometryView::Surface &surface : p_surfaces) {
		const SurfaceMode mode = p_modes[surface.mesh_surface];
		if (mode != SurfaceMode::SKIP) {
			uint8_t bytes[21];
			encode_uint32(surface.mesh_surface, bytes);
			bytes[4] = uint8_t(mode);
			encode_uint64(surface.geometry_hash_lo, bytes + 5);
			encode_uint64(surface.geometry_hash_hi, bytes + 13);
			hash.append(bytes, sizeof(bytes));
		}
	}
	return { hash.lo, hash.hi };
}

void append_triangle(LocalVector<LumenMeshTriangleInput> &r_triangles, SurfaceMode p_mode, const Vector3 &p_a, const Vector3 &p_b, const Vector3 &p_c) {
	if (p_mode == SurfaceMode::BACK) {
		r_triangles.push_back({ p_a, p_c, p_b });
	} else {
		r_triangles.push_back({ p_a, p_b, p_c, p_mode == SurfaceMode::TWO_SIDED });
	}
}

void extract_rt_triangles(const MeshGeometryView &p_view, const LocalVector<SurfaceMode> &p_modes, LocalVector<LumenMeshTriangleInput> &r_triangles) {
	for (const MeshGeometryView::Surface &surface : p_view.surfaces) {
		const SurfaceMode mode = p_modes[surface.mesh_surface];
		if (mode == SurfaceMode::SKIP) {
			continue;
		}
		const auto position = [&](uint32_t p_index) {
			const float *v = p_view.vertices[surface.first_vertex + p_view.indices[p_index]].position;
			return Vector3(v[0], v[1], v[2]);
		};
		for (uint32_t j = 0; j < surface.index_count; j += 3) {
			const uint32_t i = surface.first_index + j;
			append_triangle(r_triangles, mode, position(i), position(i + 1), position(i + 2));
		}
	}
}

bool extract_storage_triangles(RID p_mesh, const LocalVector<SurfaceMode> &p_modes, LocalVector<LumenMeshTriangleInput> &r_triangles, LocalVector<MeshGeometryView::Surface> *r_surfaces = nullptr) {
	const auto *storage = RendererRD::MeshStorage::get_singleton();
	for (uint32_t i = 0; i < p_modes.size(); ++i) {
		if (p_modes[i] == SurfaceMode::SKIP) {
			continue;
		}
		const auto sd = storage->mesh_get_surface(p_mesh, int(i));
		const uint32_t count = sd.index_count ? sd.index_count : sd.vertex_count;
		if (!count || count % 3) {
			continue;
		}
		const Array arrays = RS::get_singleton()->mesh_create_arrays_from_surface_data(sd);
		ERR_FAIL_COND_V(arrays.size() != RSE::ARRAY_MAX, false);
		const PackedVector3Array positions = arrays[RSE::ARRAY_VERTEX];
		const PackedInt32Array indices = arrays[RSE::ARRAY_INDEX];
		ERR_FAIL_COND_V(positions.size() != sd.vertex_count || indices.size() != sd.index_count, false);
		YutrelRTGeometryHash hash(count / 3);
		const uint32_t first_index = r_triangles.size() * 3;
		// Match the RT vertex buffer's float positions even in a double-precision build.
		const auto position = [&](uint32_t p_index) {
			const Vector3 &v = positions[p_index];
			return r_surfaces ? Vector3(float(v.x), float(v.y), float(v.z)) : v;
		};
		for (uint32_t j = 0; j < count; j += 3) {
			uint32_t a = j, b = j + 1, c = j + 2;
			if (sd.index_count) {
				a = uint32_t(indices[a]);
				b = uint32_t(indices[b]);
				c = uint32_t(indices[c]);
				ERR_FAIL_COND_V(MAX(a, MAX(b, c)) >= sd.vertex_count, false);
			}
			const Vector3 v0 = position(a), v1 = position(b), v2 = position(c);
			if (r_surfaces) {
				hash.add_position(v0);
				hash.add_position(v1);
				hash.add_position(v2);
			}
			append_triangle(r_triangles, p_modes[i], v0, v1, v2);
		}
		if (r_surfaces) {
			r_surfaces->push_back({ int(i), first_index, count, hash.lo, hash.hi });
		}
	}
	return true;
}

} // namespace

LumenMeshCardsBuildData LumenMeshCardsBuilder::build_from_mesh(RID p_mesh, YutrelMaterialBridge &p_bridge, const LumenMeshCardsBuildSettings &p_settings, const RenderGeometryInstanceBase *p_geometry) {
	auto *storage = RendererRD::MeshStorage::get_singleton();
	LumenMeshCardsBuildData data;
	ERR_FAIL_COND_V(!storage || !storage->owns_mesh(p_mesh), data);
	LocalVector<LumenMeshTriangleInput> triangles;
	if (!extract_storage_triangles(p_mesh, get_surface_modes(p_mesh, p_bridge, p_geometry), triangles)) {
		return data;
	}
	return build_from_triangles({ triangles.ptr(), triangles.size() }, p_settings);
}

struct LumenMeshCardsCache::VariantEntry {
	uint64_t variant_id = 0;
	LocalVector<SurfaceMode> surface_modes;
	LumenMeshCardsBuildData data;
	uint64_t settings_key = 0;
	uint64_t version = 0;
	uint64_t request_generation = 0;
	LumenMeshCardsCacheKey active_key;
	LumenMeshCardsCacheKey pending_key;
	bool has_data = false;
	bool in_flight = false;
	bool build_failed = false;
	bool dirty = true;
};

struct LumenMeshCardsCache::MeshEntry {
	LumenMeshCardsCache *cache;
	DependencyTracker dependency;
	LocalVector<VariantEntry *> variants;
	uint64_t completion_revision = 0;

	VariantEntry *find_variant(uint64_t p_settings_key, const LocalVector<SurfaceMode> &p_modes) const {
		for (VariantEntry *variant : variants) {
			if (variant->settings_key == p_settings_key && variant->surface_modes.span() == p_modes.span()) {
				return variant;
			}
		}
		return nullptr;
	}

	void invalidate() {
		for (VariantEntry *variant : variants) {
			variant->dirty = true;
		}
	}

	explicit MeshEntry(LumenMeshCardsCache *p_cache) :
			cache(p_cache) {
		dependency.userdata = this;
		dependency.changed_callback = [](Dependency::DependencyChangedNotification change, DependencyTracker *tracker) {
			if (change == Dependency::DEPENDENCY_CHANGED_MESH || change == Dependency::DEPENDENCY_CHANGED_MATERIAL) {
				static_cast<MeshEntry *>(tracker->userdata)->invalidate();
			}
		};
		dependency.deleted_callback = [](const RID &mesh, DependencyTracker *tracker) {
			MeshEntry *entry = static_cast<MeshEntry *>(tracker->userdata);
			// Dependency::deleted_notify still iterates the tracker after this callback.
			entry->cache->entries.erase(mesh);
			entry->cache->retired.push_back(entry);
		};
	}

	~MeshEntry() {
		for (VariantEntry *variant : variants) {
			memdelete(variant);
		}
	}
};

struct LumenMeshCardsCache::AsyncBuildTask {
	LumenMeshCardsCache *owner = nullptr;
	WorkerThreadPool::TaskID task_id = WorkerThreadPool::INVALID_TASK_ID;
	RID mesh;
	uint64_t variant_id = 0;
	uint64_t generation = 0;
	LumenMeshCardsCacheKey cache_key;
	LumenMeshCardsBuildSettings settings;
	LocalVector<LumenMeshTriangleInput> triangles;
	LumenMeshCardsBuildData result;
	PackedByteArray serialized;
	bool success = false;
};

LumenMeshCardsCache::QueryStatus LumenMeshCardsCache::request_or_get(RID p_mesh, YutrelMaterialBridge &p_bridge, const YutrelRayTracingScene *p_rt_scene,
		const LumenMeshCardsBuildData *&r_data, const LumenMeshCardsBuildSettings &p_settings, bool p_allow_async,
		const RenderGeometryInstanceBase *p_geometry, uint64_t *r_version, uint64_t *r_variant_id) {
	release_retired();
	if (allow_disk_cache) {
		disk_cache.ensure_initialized(LumenMeshCardsBuilder::CACHE_ALGO_VERSION);
	}
	static const bool force_sync = OS::get_singleton()->get_environment("YUTREL_LUMEN_SYNC_CARD_BUILD") == "1";
	r_data = nullptr;
	if (r_version) {
		*r_version = 0;
	}
	if (r_variant_id) {
		*r_variant_id = 0;
	}
	auto *storage = RendererRD::MeshStorage::get_singleton();
	if (!storage || !storage->owns_mesh(p_mesh)) {
		return QueryStatus::FAILED;
	}
	MeshEntry **found = entries.getptr(p_mesh);
	MeshEntry *mesh = found ? *found : nullptr;
	if (!mesh) {
		mesh = memnew(MeshEntry(this));
		mesh->dependency.update_dependency(storage->mesh_get_dependency(p_mesh));
		entries.insert(p_mesh, mesh);
	}
	LocalVector<SurfaceMode> modes = get_surface_modes(p_mesh, p_bridge, p_geometry);
	const uint64_t settings_key = settings_hash(p_settings);
	VariantEntry *variant = mesh->find_variant(settings_key, modes);
	if (!variant) {
		variant = memnew(VariantEntry);
		variant->variant_id = next_variant_id++;
		variant->settings_key = settings_key;
		variant->surface_modes = std::move(modes);
		mesh->variants.push_back(variant);
	}
	if (r_variant_id) {
		*r_variant_id = variant->variant_id;
	}
	auto ready = [&]() {
		r_data = &variant->data;
		if (r_version) {
			*r_version = variant->version;
		}
		return QueryStatus::READY;
	};
	if (!variant->dirty && variant->has_data) {
		return ready();
	}
	MeshGeometryView view;
	LocalVector<MeshGeometryView::Surface> fallback_surfaces;
	LocalVector<LumenMeshTriangleInput> triangles;
	const bool have_rt_geometry = p_rt_scene && p_rt_scene->get_mesh_geometry(p_mesh, view);
	if (!have_rt_geometry) {
		if (!extract_storage_triangles(p_mesh, variant->surface_modes, triangles, &fallback_surfaces)) {
			variant->dirty = true;
			variant->has_data = false;
			return QueryStatus::FAILED;
		}
		view.surfaces = { fallback_surfaces.ptr(), fallback_surfaces.size() };
	}
	const LumenMeshCardsCacheKey key = mesh_cache_key(settings_key, variant->surface_modes, view.surfaces);
	if (variant->has_data && variant->active_key == key) {
		variant->dirty = false;
		return ready();
	}
	variant->has_data = false;
	if (disk_cache.lookup(key, variant->data)) {
		++wave_disk_hits;
	} else {
		const bool async = p_allow_async && !force_sync;
		if (async && variant->pending_key == key) {
			if (variant->in_flight) {
				variant->dirty = false;
				return QueryStatus::PENDING;
			}
			if (!variant->dirty && variant->build_failed) {
				return QueryStatus::FAILED;
			}
		}
		if (have_rt_geometry) {
			extract_rt_triangles(view, variant->surface_modes, triangles);
		}
		if (async && !triangles.is_empty()) {
			AsyncBuildTask *task = memnew(AsyncBuildTask);
			task->owner = this;
			task->mesh = p_mesh;
			task->cache_key = key;
			task->variant_id = variant->variant_id;
			task->settings = p_settings;
			task->triangles = std::move(triangles);
			task->generation = ++variant->request_generation;
			variant->in_flight = true;
			variant->build_failed = false;
			variant->pending_key = key;
			variant->dirty = false;
			if (wave_queued++ == 0) {
				wave_start_usec = OS::get_singleton()->get_ticks_usec();
				wave_worker_end_usec.store(wave_start_usec, std::memory_order_relaxed);
			}
			task->task_id = WorkerThreadPool::get_singleton()->add_native_task(&worker_build_task, task, false, "LumenMeshCardsBuild");
			active_tasks.insert(task);
			return QueryStatus::PENDING;
		}
		variant->data = LumenMeshCardsBuilder::build_from_triangles({ triangles.ptr(), triangles.size() }, p_settings);
		const PackedByteArray bytes = LumenMeshCardsBuilder::serialize(variant->data);
		if (bytes.is_empty()) {
			variant->dirty = true;
			return QueryStatus::FAILED;
		}
		disk_cache.stage(key, bytes);
	}
	if (variant->version) {
		// A disk hit or synchronous rebuild also replaces cards for instances
		// whose own material override did not change in the current delta.
		mesh->completion_revision = ++completion_revision;
	}
	variant->active_key = key;
	variant->dirty = false;
	variant->in_flight = false;
	variant->build_failed = false;
	variant->has_data = true;
	++variant->request_generation;
	++variant->version;
	return ready();
}

const LumenMeshCardsBuildData *LumenMeshCardsCache::get_or_build(RID p_mesh, YutrelMaterialBridge &p_bridge, const LumenMeshCardsBuildSettings &p_settings, const YutrelRayTracingScene *p_rt_scene, const RenderGeometryInstanceBase *p_geometry) {
	const LumenMeshCardsBuildData *data = nullptr;
	request_or_get(p_mesh, p_bridge, p_rt_scene, data, p_settings, false, p_geometry);
	return data;
}

void LumenMeshCardsCache::worker_build_task(void *p_userdata) {
	AsyncBuildTask *task = static_cast<AsyncBuildTask *>(p_userdata);
	LumenMeshCardsCache *owner = task->owner;
	if (!owner->shutting_down.load(std::memory_order_relaxed)) {
		task->result = LumenMeshCardsBuilder::build_from_triangles({ task->triangles.ptr(), task->triangles.size() }, task->settings);
		task->serialized = LumenMeshCardsBuilder::serialize(task->result);
		task->success = !task->serialized.is_empty();
		const uint64_t done_usec = OS::get_singleton()->get_ticks_usec();
		uint64_t prev = owner->wave_worker_end_usec.load(std::memory_order_relaxed);
		while (done_usec > prev && !owner->wave_worker_end_usec.compare_exchange_weak(prev, done_usec, std::memory_order_relaxed)) {
		}
	}
	task->triangles.reset(); // clear() retains the backing allocation.
	MutexLock lock(owner->completed_mutex);
	owner->completed_tasks.push_back(task);
}

uint64_t LumenMeshCardsCache::poll_completed() {
	release_retired();
	LocalVector<AsyncBuildTask *> completed;
	{
		MutexLock lock(completed_mutex);
		completed = std::move(completed_tasks);
		completed_tasks.clear();
	}
	for (AsyncBuildTask *task : completed) {
		WorkerThreadPool::get_singleton()->wait_for_task_completion(task->task_id);
		active_tasks.erase(task);
		if (task->success) {
			disk_cache.stage(task->cache_key, task->serialized);
			++wave_built;
		}
		MeshEntry **found = entries.getptr(task->mesh);
		if (found) {
			for (VariantEntry *variant : (*found)->variants) {
				if (variant->variant_id != task->variant_id || variant->request_generation != task->generation) {
					continue;
				}
				variant->in_flight = false;
				variant->build_failed = !task->success;
				if (!variant->dirty && task->success) {
					variant->data = std::move(task->result);
					variant->has_data = true;
					variant->active_key = task->cache_key;
					++variant->version;
				}
				// A dirty or failed result also wakes slots to retry their current variant.
				(*found)->completion_revision = ++completion_revision;
				break;
			}
		}
		memdelete(task);
	}
	if (disk_cache.get_pending_write_count() >= 64 || (active_tasks.is_empty() && disk_cache.get_pending_write_count())) {
		disk_cache.flush();
	}
	return completion_revision;
}

bool LumenMeshCardsCache::mesh_completed_since(RID p_mesh, uint64_t p_revision) const {
	MeshEntry *const *mesh = entries.getptr(p_mesh);
	return mesh && (*mesh)->completion_revision > p_revision;
}

void LumenMeshCardsCache::finish_frame_telemetry() {
	if (!wave_logged_start && wave_queued > 0) {
		print_line(vformat("Lumen: Mesh Cards cache loaded %d from disk, building %d asynchronously...", wave_disk_hits, wave_queued));
		wave_logged_start = true;
	}
	if (!active_tasks.is_empty()) {
		return;
	}
	disk_cache.flush(); // Includes synchronous builds and repairs of a corrupt tail.
	if (wave_logged_start) {
		const uint64_t end_usec = wave_worker_end_usec.load(std::memory_order_relaxed);
		const double elapsed_ms = end_usec > wave_start_usec ? (end_usec - wave_start_usec) / 1000.0 : 0.0;
		print_line(vformat("Lumen: Mesh Cards build complete (%d built, %d cached, %.1f ms).", wave_built, wave_disk_hits, elapsed_ms));
		wave_logged_start = false;
		wave_queued = 0;
		wave_built = 0;
	} else if (wave_disk_hits) {
		print_line(vformat("Lumen: Mesh Cards loaded %d from disk cache (%s).", wave_disk_hits, disk_cache.get_file_path()));
	}
	wave_disk_hits = 0;
}

bool LumenMeshCardsCache::is_ready(RID p_mesh, const RenderGeometryInstanceBase *p_geometry, YutrelMaterialBridge *p_bridge, const LumenMeshCardsBuildSettings &p_settings) const {
	return get_version(p_mesh, p_geometry, p_bridge, p_settings) != 0;
}

uint64_t LumenMeshCardsCache::get_version(RID p_mesh, const RenderGeometryInstanceBase *p_geometry, YutrelMaterialBridge *p_bridge, const LumenMeshCardsBuildSettings &p_settings) const {
	MeshEntry *const *mesh = entries.getptr(p_mesh);
	if (!mesh) {
		return 0;
	}
	const uint64_t settings_key = settings_hash(p_settings);
	if (p_bridge) {
		const VariantEntry *variant = (*mesh)->find_variant(settings_key, get_surface_modes(p_mesh, *p_bridge, p_geometry));
		return variant && variant->has_data && !variant->dirty ? variant->version : 0;
	}
	for (const VariantEntry *variant : (*mesh)->variants) {
		if (variant->settings_key == settings_key && variant->has_data && !variant->dirty) {
			return variant->version;
		}
	}
	return 0;
}

void LumenMeshCardsCache::invalidate(RID p_mesh) {
	if (MeshEntry **mesh = entries.getptr(p_mesh)) {
		(*mesh)->invalidate();
	}
}

void LumenMeshCardsCache::release_retired() {
	for (MeshEntry *entry : retired) {
		memdelete(entry);
	}
	retired.clear();
}

void LumenMeshCardsCache::erase(RID p_mesh) {
	release_retired();
	if (MeshEntry **entry = entries.getptr(p_mesh)) {
		memdelete(*entry);
		entries.erase(p_mesh);
	}
}

void LumenMeshCardsCache::clear() {
	release_retired();
	for (const KeyValue<RID, MeshEntry *> &entry : entries) {
		memdelete(entry.value);
	}
	entries.clear();
}

LumenMeshCardsCache::~LumenMeshCardsCache() {
	shutting_down.store(true, std::memory_order_relaxed);
	for (AsyncBuildTask *task : active_tasks) {
		WorkerThreadPool::get_singleton()->wait_for_task_completion(task->task_id);
	}
	{
		MutexLock lock(completed_mutex);
		completed_tasks.clear();
	}
	for (AsyncBuildTask *task : active_tasks) {
		if (task->success) {
			disk_cache.stage(task->cache_key, task->serialized);
		}
		memdelete(task);
	}
	active_tasks.clear();
	disk_cache.reset_for_shutdown();
	clear();
}

namespace {

// Little-endian LMC1. Scalar width identifies the build's coordinate precision.
// Store individual components so compiler padding never becomes part of the format.
constexpr uint32_t BINARY_MAGIC = 0x31434d4c;
constexpr int HEADER_SIZE = 20 + 6 * sizeof(real_t);
constexpr int CARD_SIZE = 1 + 15 * sizeof(real_t);
constexpr int CHECKSUM_SIZE = sizeof(uint64_t);

Vector3 read_vector(const uint8_t *&r_src) {
	Vector3 value;
	for (int axis = 0; axis < 3; ++axis) {
#ifdef REAL_T_IS_DOUBLE
		value[axis] = decode_double(r_src);
#else
		value[axis] = decode_float(r_src);
#endif
		r_src += sizeof(real_t);
	}
	return value;
}

bool valid_card(const LumenCardBuildData &p_card) {
	const LumenCardOBB &obb = p_card.obb;
	return p_card.axis_aligned_direction_index < 6 && obb.origin.is_finite() && obb.extent.is_finite() &&
			obb.extent[obb.extent.min_axis_index()] > 0 && obb.axis_x.is_normalized() && obb.axis_y.is_normalized() &&
			obb.axis_z == LumenMeshCardsBuilder::axis_aligned_direction(p_card.axis_aligned_direction_index) &&
			Math::is_zero_approx(obb.axis_x.dot(obb.axis_y)) && obb.axis_x.cross(obb.axis_y).is_equal_approx(obb.axis_z);
}

bool valid_bounds(const AABB &p_bounds, uint32_t p_count) {
	return p_bounds.is_finite() && p_bounds.get_end().is_finite() && (p_bounds.has_volume() || (p_count == 0 && p_bounds.size == Vector3()));
}

uint64_t payload_checksum(const uint8_t *p_src, size_t p_count) {
	return rt_hash_bytes(UINT64_C(14695981039346656037), p_src, p_count);
}

} // namespace

PackedByteArray LumenMeshCardsBuilder::serialize(const LumenMeshCardsBuildData &p_data) {
	const uint32_t count = p_data.cards.size();
	PackedByteArray bytes;
	ERR_FAIL_COND_V(count > LumenConstants::MAX_LOOKUP_CARDS || !valid_bounds(p_data.bounds, count), bytes);
	bytes.resize(HEADER_SIZE + CARD_SIZE * count + CHECKSUM_SIZE);
	uint8_t *const start = bytes.ptrw();
	uint8_t *dst = start;
	dst += encode_uint32(BINARY_MAGIC, dst);
	dst += encode_uint16(BINARY_VERSION, dst);
	*dst++ = sizeof(real_t);
	*dst++ = uint8_t(p_data.mostly_two_sided);
	dst += encode_uint32(count, dst);
	dst += encode_uint64(p_data.content_hash, dst);
	write_vector(dst, p_data.bounds.position);
	write_vector(dst, p_data.bounds.size);
	for (const LumenCardBuildData &card : p_data.cards) {
		ERR_FAIL_COND_V(!valid_card(card), PackedByteArray());
		*dst++ = card.axis_aligned_direction_index;
		write_vector(dst, card.obb.origin);
		write_vector(dst, card.obb.extent);
		write_vector(dst, card.obb.axis_x);
		write_vector(dst, card.obb.axis_y);
		write_vector(dst, card.obb.axis_z);
	}
	encode_uint64(payload_checksum(start, size_t(dst - start)), dst);
	return bytes;
}

bool LumenMeshCardsBuilder::deserialize(const PackedByteArray &p_bytes, LumenMeshCardsBuildData &r_out) {
	if (p_bytes.size() < HEADER_SIZE + CHECKSUM_SIZE) {
		return false;
	}
	const uint8_t *const start = p_bytes.ptr();
	const uint32_t count = decode_uint32(start + 8);
	if (decode_uint32(start) != BINARY_MAGIC || decode_uint16(start + 4) != BINARY_VERSION || start[6] != sizeof(real_t) ||
			start[7] > 1 || count > LumenConstants::MAX_LOOKUP_CARDS || p_bytes.size() != HEADER_SIZE + CARD_SIZE * count + CHECKSUM_SIZE) {
		return false;
	}
	const size_t payload_size = size_t(p_bytes.size()) - CHECKSUM_SIZE;
	if (decode_uint64(start + payload_size) != payload_checksum(start, payload_size)) {
		return false;
	}

	LumenMeshCardsBuildData data;
	data.mostly_two_sided = start[7] != 0;
	data.content_hash = decode_uint64(start + 12);
	const uint8_t *src = start + 20;
	data.bounds.position = read_vector(src);
	data.bounds.size = read_vector(src);
	if (!valid_bounds(data.bounds, count)) {
		return false;
	}
	data.cards.resize(count);
	for (LumenCardBuildData &card : data.cards) {
		card.axis_aligned_direction_index = *src++;
		card.obb.origin = read_vector(src);
		card.obb.extent = read_vector(src);
		card.obb.axis_x = read_vector(src);
		card.obb.axis_y = read_vector(src);
		card.obb.axis_z = read_vector(src);
		if (!valid_card(card)) {
			return false;
		}
	}
	r_out = std::move(data);
	return true;
}

#ifdef DEV_ENABLED
namespace {

// Build CW quads explicitly. X and Y are half-edges with X cross Y facing out.
void add_quad(LocalVector<LumenMeshTriangleInput> &r_triangles, const Vector3 &p_center, const Vector3 &p_x, const Vector3 &p_y) {
	const Vector3 a = p_center - p_x - p_y, b = p_center + p_x - p_y;
	const Vector3 c = p_center + p_x + p_y, d = p_center - p_x + p_y;
	r_triangles.push_back({ a, c, b });
	r_triangles.push_back({ a, d, c });
}

void add_box(LocalVector<LumenMeshTriangleInput> &r_triangles, const Vector3 &p_min, const Vector3 &p_max) {
	const Vector3 center = (p_max + p_min) * 0.5f;
	const Vector3 extent = (p_max - p_min) * 0.5f;
	const Vector3 x(extent.x, 0, 0), y(0, extent.y, 0), z(0, 0, extent.z);
	add_quad(r_triangles, center + x, y, z);
	add_quad(r_triangles, center - x, z, y);
	add_quad(r_triangles, center + y, z, x);
	add_quad(r_triangles, center - y, x, z);
	add_quad(r_triangles, center + z, x, y);
	add_quad(r_triangles, center - z, y, x);
}

bool same_vector_bits(const Vector3 &p_a, const Vector3 &p_b) {
	return memcmp(&p_a, &p_b, sizeof(Vector3)) == 0;
}

bool same_build(const LumenMeshCardsBuildData &p_a, const LumenMeshCardsBuildData &p_b) {
	if (!same_vector_bits(p_a.bounds.position, p_b.bounds.position) || !same_vector_bits(p_a.bounds.size, p_b.bounds.size) ||
			p_a.mostly_two_sided != p_b.mostly_two_sided || p_a.content_hash != p_b.content_hash || p_a.cards.size() != p_b.cards.size()) {
		return false;
	}
	for (uint32_t i = 0; i < p_a.cards.size(); ++i) {
		const auto &a = p_a.cards[i], &b = p_b.cards[i];
		if (a.axis_aligned_direction_index != b.axis_aligned_direction_index || !same_vector_bits(a.obb.origin, b.obb.origin) ||
				!same_vector_bits(a.obb.extent, b.obb.extent) || !same_vector_bits(a.obb.axis_x, b.obb.axis_x) ||
				!same_vector_bits(a.obb.axis_y, b.obb.axis_y) || !same_vector_bits(a.obb.axis_z, b.obb.axis_z)) {
			return false;
		}
	}
	return true;
}

} // namespace

bool LumenMeshCardsBuilder::run_self_tests(String &r_report) {
#ifdef YUTREL_LUMEN_USE_EMBREE
	const String backend = "backend=embree4";
#else
	const String backend = "backend=scalar";
#endif
	LocalVector<LumenMeshTriangleInput> triangles;
	LumenMeshCardsBuildSettings settings;
	const auto build = [&]() { return build_from_triangles({ triangles.ptr(), triangles.size() }, settings); };
	const auto fail = [&](const String &p_message) {
		r_report = backend + ", " + p_message;
		return false;
	};

	{
		const LumenMeshTriangleInput layers[] = {
			{ Vector3(0, 0, 1), Vector3(0, 1, 1), Vector3(1, 0, 1) },
			{ Vector3(0, 0, 0), Vector3(0, 1, 0), Vector3(1, 0, 0) },
		};
		TriangleScene scene;
		for (const auto &t : layers) {
			scene.add(t, Vector3(0, 0, 1), false);
		}
		const Vector3 origin(0.25f, 0.25f, 2), inward(0, 0, -1);
		if (!scene.build() || scene.trace(origin, inward, 0).prim_id != 0 || scene.trace(origin, inward, 0, 0).prim_id != 1) {
			return fail("Closest hit or skipped primitive");
		}
	}

	add_box(triangles, Vector3(-0.5f, -0.5f, -0.5f), Vector3(0.5f, 0.5f, 0.5f));
	const LumenMeshCardsBuildData cube = build();
	if (cube.cards.size() != 6 || cube.mostly_two_sided || !cube.bounds.size.is_equal_approx(Vector3(1.02f, 1.02f, 1.02f))) {
		return fail("Unit cube bounds, sidedness or card count");
	}
	uint32_t lookup[6];
	build_card_lookup(cube, lookup);
	for (uint32_t i = 0; i < 6; ++i) {
		const auto &card = cube.cards[i];
		if (!valid_card(card) || card.axis_aligned_direction_index != i || lookup[i] != (1u << i) ||
				card.obb.origin.dot(card.obb.axis_z) < 0.4f) {
			return fail("Unit cube outward face, frame or lookup at direction " + itos(i));
		}
	}

	triangles.clear();
	// Floor, ceiling, side and back walls, two jambs and a lintel. The doorway
	// is 1 m wide and 2 m tall, with all cavity faces wound toward the room.
	add_box(triangles, Vector3(-2, 0, -2), Vector3(2, 0.2f, 2));
	add_box(triangles, Vector3(-2, 2.8f, -2), Vector3(2, 3, 2));
	add_box(triangles, Vector3(-2, 0.2f, -2), Vector3(-1.8f, 2.8f, 2));
	add_box(triangles, Vector3(1.8f, 0.2f, -2), Vector3(2, 2.8f, 2));
	add_box(triangles, Vector3(-1.8f, 0.2f, -2), Vector3(1.8f, 2.8f, -1.8f));
	add_box(triangles, Vector3(-1.8f, 0.2f, 1.8f), Vector3(-0.5f, 2.8f, 2));
	add_box(triangles, Vector3(0.5f, 0.2f, 1.8f), Vector3(1.8f, 2.8f, 2));
	add_box(triangles, Vector3(-0.5f, 2.2f, 1.8f), Vector3(0.5f, 2.8f, 2));
	const LumenMeshCardsBuildData room = build();
	if (room.cards.size() <= 6 || room.cards.size() > settings.max_lumen_mesh_cards || room.mostly_two_sided) {
		return fail("Doorway room generated " + itos(room.cards.size()) + " cards");
	}
	bool interior = false;
	for (const auto &card : room.cards) {
		if (!valid_card(card)) {
			return fail("Invalid room card");
		}
		interior |= (card.obb.origin - room.bounds.get_center()).dot(card.obb.axis_z) < 0;
	}
	if (!interior || !same_build(room, build())) {
		return fail("Interior wall coverage or deterministic room rebuild");
	}

	triangles.clear();
	add_quad(triangles, Vector3(), Vector3(1, 0, 0), Vector3(0, 1, 0));
	const LumenMeshCardsBuildData plane = build();
	if (plane.cards.size() != 1 || plane.mostly_two_sided || !valid_card(plane.cards[0]) ||
			plane.cards[0].axis_aligned_direction_index != 5 || !Math::is_equal_approx(plane.bounds.size.z, 2 * BOUNDS_PADDING)) {
		return fail("CW single-sided plane");
	}
	for (auto &tri : triangles) {
		tri.two_sided = true;
	}
	const LumenMeshCardsBuildData two_sided = build();
	build_card_lookup(two_sided, lookup);
	if (two_sided.cards.size() != 2 || !two_sided.mostly_two_sided || !lookup[4] || !lookup[5] || plane.content_hash == two_sided.content_hash) {
		return fail("Two-sided plane coverage or content hash");
	}

	LumenMeshCardsBuildData fallback;
	fallback.bounds = AABB(Vector3(1, 2, 3), Vector3(2, 4, 6));
	for (bool half : { false, true }) {
		set_cards_from_bounds(fallback, half);
		if (fallback.cards.size() != 6) {
			return fail("Bounds fallback card count");
		}
		for (uint32_t i = 0; i < fallback.cards.size(); ++i) {
			const auto &card = fallback.cards[i];
			const real_t depth = fallback.bounds.size[i / 2] * (half ? 0.25f : 0.5f) + FALLBACK_OFFSET;
			const Vector3 origin = fallback.bounds.get_center() + axis_aligned_direction(i) * (half ? depth : FALLBACK_OFFSET);
			if (card.axis_aligned_direction_index != i || !valid_card(card) || !Math::is_equal_approx(card.obb.extent.z, depth) || !card.obb.origin.is_equal_approx(origin)) {
				return fail("Bounds fallback orientation, offset or depth");
			}
		}
	}
	triangles.clear();
	add_quad(triangles, Vector3(), Vector3(0.0001f, 0, 0), Vector3(0, 0.0001f, 0));
	const LumenMeshCardsBuildData tiny = build();
	fallback.bounds = tiny.bounds;
	fallback.content_hash = tiny.content_hash;
	set_cards_from_bounds(fallback, true);
	if (!same_build(tiny, fallback)) {
		return fail("Automatic fallback for sub-voxel geometry");
	}

	PackedByteArray bytes = serialize(two_sided);
	LumenMeshCardsBuildData restored;
	if (bytes.is_empty() || !deserialize(bytes, restored) || !same_build(two_sided, restored) || serialize(restored) != bytes) {
		return fail("Binary card round-trip");
	}
	bytes.ptrw()[HEADER_SIZE + 1] ^= 1u;
	if (deserialize(bytes, restored)) {
		return fail("Accepted a corrupt card record");
	}
	bytes = serialize(room);
	bytes.resize(bytes.size() - 1);
	if (deserialize(bytes, restored) || !same_build(two_sided, restored)) {
		return fail("Truncated card record or partially overwritten output");
	}
	String pack_report;
	if (!LumenMeshCardsDiskCache::run_self_tests(pack_report)) {
		return fail(pack_report);
	}
	r_report = backend + ", cube 6, doorway room " + itos(room.cards.size()) + ", plane 1/2, bounds fallback, binary round-trip and determinism, " + pack_report;
	return true;
}
#endif

} // namespace RendererSceneRenderImplementation
