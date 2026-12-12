import common;
import surface_evaluation;

public struct RTVertex
{
	public float3 position;
	public float u;
	public float3 normal;
	public float v;
	public float4 tangent;
	public float4 color;
};

public struct RTInstance
{
	public float4 model[3];
	public float4 normal[3];
	public uint first_surface, surface_count, flags, padding;
};

public struct RTSurface
{
	public uint vertex_offset, index_offset, material_id, flags;
};

public struct RTMaterialTextures
{
	public uint slots[6];
	public uint2 padding;
};

public struct RTGeometryHit
{
	public float t, double_area;
	public float3 world_pos, geometric_normal;
	public uint instance_id, geometry_index, primitive_index;
	public float2 barycentrics;
	public bool is_front_face, is_double_sided, transparent;
	public uint blend_mode;
};

public struct RTHit
{
	public SurfaceData surface;
	public float3 world_pos, geometric_normal;
	public float t;
	public uint blend_mode;
	public bool is_front_face, is_double_sided, transparent;
};

public float3 offset_ray_origin(float3 p, float3 n)
{
	// Wächter and Binder, Ray Tracing Gems, chapter 6.
	int3 steps = int3(256.0 * n);
	float3 offset = asfloat(asint(p) + select(p < 0, -steps, steps));
	return select(abs(p) < 1.0 / 32.0, p + n / 65536.0, offset);
}

public float3 sample_sun_disk(float3 light_dir, float tan_angular_radius, float2 u)
{
	float3 tangent = normalize(cross(abs(light_dir.z) < 0.99 ? float3(0, 0, 1) : float3(0, 1, 0), light_dir));
	float angle = 6.283185307 * u.y;
	return normalize(light_dir + tan_angular_radius * sqrt(u.x) * (cos(angle) * tangent + sin(angle) * cross(light_dir, tangent)));
}

public struct Triangle
{
	public RTVertex a, b, c;
	public float3 weights;

	public float2 uv(MaterialData mat)
	{
		float2 uv0 = float2(dot(weights, float3(a.u, b.u, c.u)), dot(weights, float3(a.v, b.v, c.v)));
		return uv0 * mat.uv_transform.xy + mat.uv_transform.zw;
	}

	public float3 face_normal(RTInstance inst, out float double_area)
	{
		// Godot triangles wind clockwise. Restore object orientation after a reflection.
		float3 ab = mul_normal_3x3(inst.model, b.position - a.position);
		float3 ac = mul_normal_3x3(inst.model, c.position - a.position);
		float3 cross_product = cross(ac, ab);
		double_area = length(cross_product);
		return normalize(cross_product) * ((inst.flags & 1) != 0 ? -1.0 : 1.0);
	}
};

// Must match YutrelRayTracingScene's instance visibility masks.
public static const uint MASK_SHADOW = 1;
public static const uint MASK_SURFACE = 2;
public static const uint MASK_TRANSLUCENT = 4;

struct RTSurfaceMaps : ISurfaceMaps
{
	RTMaterialTextures material_textures;
	Texture2D<float4> textures[2048];
	SamplerState sampler;
	float2 uv;
	float uv_lod;
	bool use_cone;

	float lod(SurfaceTexture slot)
	{
		if (!use_cone)
			return 0;
		uint width, height;
		textures[NonUniformResourceIndex(material_textures.slots[uint(slot)])].GetDimensions(width, height);
		return clamp(uv_lod + 0.5 * log2(float(width) * height), 0, 8);
	}

	float4 sample_texture(SurfaceTexture slot)
	{
		uint index = material_textures.slots[uint(slot)];
		return textures[NonUniformResourceIndex(index)].SampleLevel(sampler, uv, lod(slot));
	}
};

public struct RTScene
{
	public RaytracingAccelerationStructure tlas;
	public StructuredBuffer<RTVertex> vertices;
	public StructuredBuffer<uint> indices;
	public StructuredBuffer<RTInstance> instances;
	public StructuredBuffer<RTSurface> surfaces;
	public StructuredBuffer<MaterialData> materials;
	public StructuredBuffer<RTMaterialTextures> material_textures;
	public SamplerState sampler;
	public Texture2D<float4> textures[2048];
	public StructuredBuffer<RTVertex> dynamic_vertices;

	// Keep normal and tangent fields out of the optimized traversal, including alpha tests.
	RTVertex load_vertex(StructuredBuffer<RTVertex> source, uint index, bool geometry_only, uint alpha_flags)
	{
		if (!geometry_only)
			return source[index];
		RTVertex v = {};
		v.position = source[index].position;
		if ((alpha_flags & HAS_ALBEDO_TEXTURE) != 0)
		{
			v.u = source[index].u;
			v.v = source[index].v;
		}
		if ((alpha_flags & VERTEX_COLOR) != 0)
			v.color.a = source[index].color.a;
		return v;
	}

	public Triangle load_triangle(RTSurface s, uint primitive, float2 bary, bool geometry_only = false, uint alpha_flags = 0)
	{
		uint first = s.index_offset + 3 * primitive;
		uint i0 = s.vertex_offset + indices[first];
		uint i1 = s.vertex_offset + indices[first + 1];
		uint i2 = s.vertex_offset + indices[first + 2];
		Triangle tri;
		if ((s.flags & 2u) != 0u)
		{
			tri.a = load_vertex(dynamic_vertices, i0, geometry_only, alpha_flags);
			tri.b = load_vertex(dynamic_vertices, i1, geometry_only, alpha_flags);
			tri.c = load_vertex(dynamic_vertices, i2, geometry_only, alpha_flags);
		}
		else
		{
			tri.a = load_vertex(vertices, i0, geometry_only, alpha_flags);
			tri.b = load_vertex(vertices, i1, geometry_only, alpha_flags);
			tri.c = load_vertex(vertices, i2, geometry_only, alpha_flags);
		}
		tri.weights = float3(1.0 - bary.x - bary.y, bary);
		return tri;
	}

	public bool accept_candidate(uint instance, uint geometry, uint primitive, float2 bary, float3 dir, bool shadow, bool include_backfaces = false, bool include_transparent = false, bool cull_backfaces = false)
	{
		RTInstance inst = instances[instance];
		RTSurface s = surfaces[inst.first_surface + geometry];
		if ((s.flags & 1) != 0 || (!shadow && (inst.flags & 2) != 0))
			return false;
		MaterialData mat = materials[s.material_id];
		if (!include_transparent && (mat.flags & TRANSPARENT) != 0)
			return false;
		bool check_side = !include_backfaces && (mat.flags & DOUBLE_SIDED) == 0 && (!shadow || cull_backfaces || (mat.flags & CULL_FRONT) != 0);
		if (!check_side && (mat.flags & ALPHA_SCISSOR) == 0)
			return true;
		if (!check_side && (mat.flags & HAS_ALBEDO_TEXTURE) == 0 && (mat.flags & VERTEX_COLOR) == 0)
			return mat.albedo.a >= mat.alpha_scissor_threshold;
		Triangle tri = load_triangle(s, primitive, bary, true, (mat.flags & ALPHA_SCISSOR) != 0 ? mat.flags : 0u);
		float double_area;
		if (check_side && ((dot(tri.face_normal(inst, double_area), dir) < 0) == ((mat.flags & CULL_FRONT) != 0)))
			return false;
		if ((mat.flags & ALPHA_SCISSOR) == 0)
			return true;
		float alpha = mat.albedo.a;
		if ((mat.flags & HAS_ALBEDO_TEXTURE) != 0)
		{
			uint albedo = material_textures[s.material_id].slots[uint(SurfaceTexture::Albedo)];
			alpha *= textures[NonUniformResourceIndex(albedo)].SampleLevel(sampler, tri.uv(mat), 0.0).a;
		}
		if ((mat.flags & VERTEX_COLOR) != 0)
			alpha *= dot(tri.weights, float3(tri.a.color.a, tri.b.color.a, tri.c.color.a));
		return alpha >= mat.alpha_scissor_threshold;
	}

	public bool accept_card_shadow_candidate(uint instance, uint geometry, uint primitive, float2 bary, float3 dir)
	{
		RTInstance inst = instances[instance];
		RTSurface s = surfaces[inst.first_surface + geometry];
		if ((s.flags & 1) != 0)
			return false;
		MaterialData mat = materials[s.material_id];
		if ((mat.flags & TRANSPARENT) != 0)
			return false;
		bool double_sided_shadow = (inst.flags & 4) != 0 || (mat.flags & DOUBLE_SIDED) != 0;
		bool check_side = !double_sided_shadow;
		if (!check_side && (mat.flags & ALPHA_SCISSOR) == 0)
			return true;
		if (!check_side && (mat.flags & HAS_ALBEDO_TEXTURE) == 0 && (mat.flags & VERTEX_COLOR) == 0)
			return mat.albedo.a >= mat.alpha_scissor_threshold;
		Triangle tri = load_triangle(s, primitive, bary);
		if (check_side)
		{
			float double_area;
			bool front_faces_light = dot(tri.face_normal(inst, double_area), dir) > 0.0;
			bool visible_to_light = ((mat.flags & CULL_FRONT) != 0) ? !front_faces_light : front_faces_light;
			if (!visible_to_light)
				return false;
		}
		if ((mat.flags & ALPHA_SCISSOR) == 0)
			return true;
		float alpha = mat.albedo.a;
		if ((mat.flags & HAS_ALBEDO_TEXTURE) != 0)
		{
			uint albedo = material_textures[s.material_id].slots[uint(SurfaceTexture::Albedo)];
			alpha *= textures[NonUniformResourceIndex(albedo)].SampleLevel(sampler, tri.uv(mat), 0.0).a;
		}
		if ((mat.flags & VERTEX_COLOR) != 0)
			alpha *= dot(tri.weights, float3(tri.a.color.a, tri.b.color.a, tri.c.color.a));
		return alpha >= mat.alpha_scissor_threshold;
	}

	public bool trace_card_shadow_ray(float3 origin, float3 dir, float t_min, float t_max)
	{
		RayDesc ray = { origin, t_min, dir, t_max };
		RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_NON_OPAQUE> q;
		q.TraceRayInline(tlas, RAY_FLAG_NONE, MASK_SHADOW, ray);
		while (q.Proceed())
		{
			if (accept_card_shadow_candidate(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(), dir))
			{
				q.CommitNonOpaqueTriangleHit();
				q.Abort();
				return true;
			}
		}
		return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
	}

	bool is_shadow_backface_hit(uint instance, uint geometry, uint primitive, float3 dir)
	{
		RTInstance inst = instances[instance];
		RTSurface s = surfaces[inst.first_surface + geometry];
		MaterialData mat = materials[s.material_id];
		if ((mat.flags & DOUBLE_SIDED) != 0 || (mat.flags & CULL_FRONT) != 0)
			return false;
		Triangle tri = load_triangle(s, primitive, float2(0.0), true);
		float double_area;
		return dot(tri.face_normal(inst, double_area), dir) >= 0.0;
	}

	public bool trace_shadow_ray(float3 origin, float3 dir, float t_min, float t_max, float avoid_self_dist = 0.0)
	{
		RayDesc ray = { origin, t_min, dir, t_max };
		RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
		q.TraceRayInline(tlas, RAY_FLAG_NONE, MASK_SHADOW, ray);
		while (q.Proceed())
		{
			if (accept_candidate(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(), dir, true))
			{
				q.CommitNonOpaqueTriangleHit();
				q.Abort();
				return true;
			}
		}
		if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
			return false;
		if (avoid_self_dist > 0.0 && q.CommittedRayT() < avoid_self_dist &&
				is_shadow_backface_hit(q.CommittedInstanceID(), q.CommittedGeometryIndex(), q.CommittedPrimitiveIndex(), dir))
		{
			// UE 5.8.4 AvoidSelfIntersectionTrace: retry with near-field backface culling to skip
			// exiting self-intersections at curved mesh terminators while keeping all real occluders.
			RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_NON_OPAQUE> q2;
			q2.TraceRayInline(tlas, RAY_FLAG_NONE, MASK_SHADOW, ray);
			while (q2.Proceed())
			{
				bool near_cull_back = q2.CandidateTriangleRayT() < avoid_self_dist;
				if (accept_candidate(q2.CandidateInstanceID(), q2.CandidateGeometryIndex(), q2.CandidatePrimitiveIndex(), q2.CandidateTriangleBarycentrics(), dir, true, false, false, near_cull_back))
				{
					q2.CommitNonOpaqueTriangleHit();
					q2.Abort();
					return true;
				}
			}
			return q2.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
		}
		return true;
	}

	public bool trace_shadow_ray_distance(float3 origin, float3 dir, float t_min, float t_max, out float hit_t, float avoid_self_dist = 0.0)
	{
		RayDesc ray = { origin, t_min, dir, t_max };
		RayQuery<RAY_FLAG_NONE> q;
		q.TraceRayInline(tlas, RAY_FLAG_NONE, MASK_SHADOW, ray);
		while (q.Proceed())
		{
			if (accept_candidate(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(), dir, true))
				q.CommitNonOpaqueTriangleHit();
		}
		bool blocked = q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
		hit_t = blocked ? q.CommittedRayT() : 0;
		if (blocked && avoid_self_dist > 0.0 && hit_t < avoid_self_dist &&
				is_shadow_backface_hit(q.CommittedInstanceID(), q.CommittedGeometryIndex(), q.CommittedPrimitiveIndex(), dir))
		{
			RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q2;
			q2.TraceRayInline(tlas, RAY_FLAG_NONE, MASK_SHADOW, ray);
			while (q2.Proceed())
			{
				bool near_cull_back = q2.CandidateTriangleRayT() < avoid_self_dist;
				if (accept_candidate(q2.CandidateInstanceID(), q2.CandidateGeometryIndex(), q2.CandidatePrimitiveIndex(), q2.CandidateTriangleBarycentrics(), dir, true, false, false, near_cull_back))
					q2.CommitNonOpaqueTriangleHit();
			}
			blocked = q2.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
			hit_t = blocked ? q2.CommittedRayT() : 0;
		}
		return blocked;
	}

	public SurfaceData evaluate_rt_surface(RTInstance inst, RTSurface s, Triangle tri, MaterialData mat, float3 face, float double_area,
			float3 dir, float hit_t, float2 ray_cone, bool front_face, bool skip_normal_map)
	{
		float3 w = tri.weights;
		RTVertex a = tri.a, b = tri.b, c = tri.c;
		float2 uv = tri.uv(mat);
		bool use_cone = ray_cone.x > 0;
		float uv_lod = 0;
		if (use_cone)
		{
			float2 duv1 = float2(b.u - a.u, b.v - a.v) * mat.uv_transform.xy;
			float2 duv2 = float2(c.u - a.u, c.v - a.v) * mat.uv_transform.xy;
			float uv_area = abs(duv1.x * duv2.y - duv1.y * duv2.x);
			float width = (ray_cone.x + hit_t * ray_cone.y) / max(abs(dot(dir, face)), 0.1);
			uv_lod = 0.5 * log2(max(1e-30, width * width * uv_area / max(double_area, 1e-20)));
		}
		RTSurfaceMaps maps = { material_textures[s.material_id], textures, sampler, uv, uv_lod, use_cone };
		float3 n = normalize_or(mul_normal_3x3(inst.normal, a.normal * w.x + b.normal * w.y + c.normal * w.z), face);
		float3 t = 0, binormal = 0;
		if (!skip_normal_map && (mat.flags & HAS_NORMAL_MAP) != 0)
		{
			float4 tangent = a.tangent * w.x + b.tangent * w.y + c.tangent * w.z;
			if (abs(tangent.w) > 0.0001 && maps.lod(SurfaceTexture::Normal) < 2.0)
			{
				t = mul_normal_3x3(inst.model, tangent.xyz);
				binormal = cross(n, t) * ((inst.flags & 1) != 0 ? -tangent.w : tangent.w);
			}
		}
		float4 color = 1;
		if ((mat.flags & VERTEX_COLOR) != 0)
			color = linear_vertex_color(mat, a.color) * w.x + linear_vertex_color(mat, b.color) * w.y + linear_vertex_color(mat, c.color) * w.z;
		float4 albedo = (mat.flags & HAS_ALBEDO_TEXTURE) != 0 ? maps.sample_texture(SurfaceTexture::Albedo) : float4(1.0);
		float4 base = evaluate_base(mat, albedo, color);
		return evaluate_surface(mat, maps, base, n, t, binormal, front_face);
	}

	public bool trace_surface_geometry(float3 origin, float3 dir, float t_min, float t_max, out RTGeometryHit hit,
			bool include_backfaces = false, bool include_transparent = false)
	{
		hit = {};
		RayDesc ray = { origin, t_min, dir, t_max };
		RayQuery<RAY_FLAG_NONE> q;
		RTInstance inst;
		RTSurface s;
		Triangle tri;
		uint flags;
		float3 face;
		uint ray_flags = RAY_FLAG_NONE;
		for (uint attempt = 0; attempt < 2; ++attempt)
		{
			// A force-opaque BLAS can commit a back face before we see a candidate.
			// Retry only that case with candidate callbacks to find the next visible surface.
			q.TraceRayInline(tlas, ray_flags, include_transparent ? MASK_SURFACE | MASK_TRANSLUCENT : MASK_SURFACE, ray);
			while (q.Proceed())
			{
				if (accept_candidate(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(), dir, false, include_backfaces, include_transparent))
					q.CommitNonOpaqueTriangleHit();
			}
			if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
				return false;
			hit.instance_id = q.CommittedInstanceID();
			hit.geometry_index = q.CommittedGeometryIndex();
			hit.primitive_index = q.CommittedPrimitiveIndex();
			hit.barycentrics = q.CommittedTriangleBarycentrics();
			inst = instances[hit.instance_id];
			s = surfaces[inst.first_surface + hit.geometry_index];
			tri = load_triangle(s, hit.primitive_index, hit.barycentrics, true);
			face = tri.face_normal(inst, hit.double_area);
			flags = materials[s.material_id].flags;
			if (include_backfaces || (flags & DOUBLE_SIDED) != 0 || ((dot(face, dir) < 0) != ((flags & CULL_FRONT) != 0)))
				break;
			ray_flags = RAY_FLAG_FORCE_NON_OPAQUE;
		}
		hit.t = q.CommittedRayT();
		hit.is_front_face = dot(face, dir) < 0;
		hit.is_double_sided = (flags & DOUBLE_SIDED) != 0;
		float3 w = tri.weights;
		RTVertex a = tri.a, b = tri.b, c = tri.c;
		float3 local = a.position + (b.position - a.position) * w.y + (c.position - a.position) * w.z;
		hit.world_pos = mul_3x4(inst.model, float4(local, 1));
		hit.geometric_normal = hit.is_front_face ? face : -face;
		hit.transparent = (flags & TRANSPARENT) != 0;
		hit.blend_mode = materials[s.material_id].blend_mode;
		return true;
	}

	public RTHit evaluate_surface_hit(RTGeometryHit geom, float3 ray_dir, float2 ray_cone, bool skip_normal_map = false)
	{
		RTInstance inst = instances[geom.instance_id];
		RTSurface s = surfaces[inst.first_surface + geom.geometry_index];
		Triangle tri = load_triangle(s, geom.primitive_index, geom.barycentrics);
		float3 face = geom.is_front_face ? geom.geometric_normal : -geom.geometric_normal;
		RTHit hit;
		hit.t = geom.t;
		hit.is_front_face = geom.is_front_face;
		hit.is_double_sided = geom.is_double_sided;
		hit.world_pos = geom.world_pos;
		hit.geometric_normal = geom.geometric_normal;
		hit.transparent = geom.transparent;
		hit.blend_mode = geom.blend_mode;
		hit.surface = evaluate_rt_surface(inst, s, tri, materials[s.material_id], face, geom.double_area, ray_dir, geom.t, ray_cone, geom.is_front_face, skip_normal_map);
		return hit;
	}

	public bool trace_surface(float3 origin, float3 dir, float t_min, float t_max, out RTHit hit, bool include_backfaces = false, bool distance_only = false,
			float2 ray_cone = float2(0), bool skip_normal_map = false, bool include_transparent = false)
	{
		hit = {};
		RTGeometryHit geom;
		if (!trace_surface_geometry(origin, dir, t_min, t_max, geom, include_backfaces, include_transparent))
			return false;
		if (distance_only || (include_backfaces && !geom.is_front_face && !geom.is_double_sided))
		{
			hit.t = geom.t;
			hit.is_front_face = geom.is_front_face;
			hit.is_double_sided = geom.is_double_sided;
			return true;
		}
		hit = evaluate_surface_hit(geom, dir, ray_cone, skip_normal_map);
		return true;
	}
};
