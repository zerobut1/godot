/**************************************************************************/
/*  rt_scene.h                                                            */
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

#include "math.h"

#include "../types.h"

namespace luisa_pt {

struct EvaluatedHit {
	Float3 N = make_float3(0.0f, 1.0f, 0.0f);
	Float3 Ng = make_float3(0.0f, 1.0f, 0.0f);
	Float3 base = make_float3(0.0f);
	Float3 emissive = make_float3(0.0f);
	Float alpha = 1.0f;
	Float rough = 0.5f;
	Float metal = 0.0f;
	Float spec = 0.5f;
	Bool unlit = false;
	UInt blend_mode = 0u;
};

struct TriangleIntersection {
	Bool valid = false;
	UInt instance = 0u;
	UInt geometry = 0u;
	UInt primitive = 0u;
	Float2 bary = make_float2(0.0f);
	Float distance = 0.0f;
	Float3 world = make_float3(0.0f);
	Float3 face = make_float3(0.0f); // Unflipped world-space winding, including mirrored instances.
	Float3 smooth_normal;
	UInt material_flags = 0u;
	Bool subsurface = false;
};

struct SssProbeHit {
	Bool valid = false;
	Float distance = 0.0f;
	Float3 world;
	Float3 geo_normal;
	Float3 smooth_normal;
};

struct PathHit {
	Bool valid = false;
	Float distance = 0.0f;
	Float3 world = make_float3(0.0f);
	EvaluatedHit surface;
};

// References to this dispatch's DSL arguments. No captured device bindings.
struct RTScene {
	AccelVar &tlas;
	BufferVar<LcRTVertex> &vertices;
	BufferVar<LcRTVertex> &dynamic_vertices;
	BufferVar<uint> &indices;
	BufferVar<LcRTInstance> &instances;
	BufferVar<LcRTSurface> &surfaces;
	BufferVar<LcMaterialData> &materials;
	BufferVar<LcRTMaterialTextures> &material_textures;
	BindlessVar &textures;

	Bool trace_shadow_ray(Expr<float3> origin, Expr<float3> dir, Expr<float> t_min, Expr<float> t_max) const noexcept;
	TriangleIntersection trace_sss_entry(Expr<float3> world, Expr<float3> view, Expr<float> tolerance) const noexcept;
	SssProbeHit trace_sss_probe(const TriangleIntersection &entry, Expr<float3> origin, Expr<float3> dir,
			Expr<float> t_max, Int &interface_counter, UInt *queries_left = nullptr) const noexcept;
	PathHit walk_translucent(Expr<float3> origin, Expr<float3> dir, Expr<float> t_max, bool primary,
			Expr<bool> include_transparent, Expr<bool> lighting_only, UInt &rng, Float3 &throughput, Float3 &radiance) const noexcept;

private:
	Var<LcRTVertex> load_vertex(Expr<uint> idx, Expr<bool> is_dynamic) const noexcept;
	Bool accept_candidate(Expr<uint> inst_id, Expr<uint> geom_idx, Expr<uint> prim_idx, Expr<float2> bary,
			Expr<float3> ray_dir, bool is_shadow, Expr<bool> include_transparent, bool volume = false) const noexcept;
	TriangleIntersection trace_closest(Expr<float3> origin, Expr<float3> dir, Expr<float> t_max,
			uint32_t mask, Expr<bool> include_transparent, bool volume = false, Expr<float> t_min = 0.0f) const noexcept;
	EvaluatedHit evaluate_hit_surface(const TriangleIntersection &hit, Expr<bool> front_face, Expr<bool> apply_lighting_only) const noexcept;
};

} // namespace luisa_pt
