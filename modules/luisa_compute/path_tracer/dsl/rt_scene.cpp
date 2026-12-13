/**************************************************************************/
/*  rt_scene.cpp                                                          */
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

#include "rt_scene.h"

namespace luisa_pt {

namespace {

constexpr uint32_t kMaskShadow = yutrel::RayTracingScene::MASK_SHADOW;
constexpr uint32_t kMaskSurface = yutrel::RayTracingScene::MASK_SURFACE;
constexpr uint32_t kMaskTranslucent = yutrel::RayTracingScene::MASK_TRANSLUCENT;
constexpr uint32_t kMaskSubsurface = yutrel::RayTracingScene::MASK_SUBSURFACE;

constexpr uint32_t kBlendMix = 0u;
constexpr uint32_t kBlendSub = 2u;
constexpr uint32_t kBlendMul = 3u;

// MaterialData::Flags (matches common.slang / material_system.h).
constexpr uint32_t kMatHasNormalMap = 1u << 0;
constexpr uint32_t kMatAlphaScissor = 1u << 1;
constexpr uint32_t kMatDoubleSided = 1u << 2;
constexpr uint32_t kMatVertexColor = 1u << 3;
constexpr uint32_t kMatSrgbVertexColor = 1u << 4;
constexpr uint32_t kMatEmissionOpMultiply = 1u << 5;
constexpr uint32_t kMatHasEmissionTex = 1u << 6;
constexpr uint32_t kMatUnlit = 1u << 7;
constexpr uint32_t kMatCullFront = 1u << 8;
constexpr uint32_t kMatTransparent = 1u << 9;
constexpr uint32_t kMatHasAlbedoTex = 1u << 10;
constexpr uint32_t kMatHasRoughnessTex = 1u << 11;
constexpr uint32_t kMatHasMetallicTex = 1u << 12;
constexpr uint32_t kMatMetallicSharesRoughness = 1u << 14;

} // namespace

Var<LcRTVertex> RTScene::load_vertex(Expr<uint> idx, Expr<bool> is_dynamic) const noexcept {
	Var<LcRTVertex> v;
	$if(is_dynamic) {
		v = dynamic_vertices.read(idx);
	}
	$else {
		v = vertices.read(idx);
	};
	return v;
}

Bool RTScene::accept_candidate(Expr<uint> inst_id, Expr<uint> geom_idx, Expr<uint> prim_idx,
		Expr<float2> bary, Expr<float3> ray_dir, bool is_shadow, Expr<bool> include_transparent, bool volume) const noexcept {
	Bool accepted = false;
	auto inst = instances.read(inst_id);
	auto s = surfaces.read(inst.meta.x + geom_idx);
	auto s_flags = s.data.w;
	auto skip_surface = ((s_flags & yutrel::RTSurface::SKIP) != 0u);
	if (!is_shadow) {
		skip_surface = skip_surface | ((inst.meta.z & 2u) != 0u);
	}
	if (volume) {
		skip_surface = skip_surface | ((s_flags & yutrel::RTSurface::SUBSURFACE) == 0u);
	}
	$if(!skip_surface) {
		auto mat_id = s.data.z;
		auto mat = materials.read(mat_id);
		auto m_flags = mat.extra.y;
		auto is_trans = (m_flags & kMatTransparent) != 0u;
		$if(include_transparent | !is_trans) {
			auto double_sided = (m_flags & kMatDoubleSided) != 0u;
			auto cull_front = (m_flags & kMatCullFront) != 0u;
			auto alpha_scissor = (!is_trans) & ((m_flags & kMatAlphaScissor) != 0u);
			// Interior queries must also see the far side of single-sided geometry.
			Bool check_side = (!double_sided) & (is_shadow ? cull_front : def(!volume));
			$if(!check_side & !alpha_scissor) {
				accepted = true;
			}
			$else {
				auto has_albedo_tex = (m_flags & kMatHasAlbedoTex) != 0u;
				auto has_vcolor = (m_flags & kMatVertexColor) != 0u;
				auto thresh = as<float>(mat.extra.x);
				$if(!check_side & !has_albedo_tex & !has_vcolor) {
					accepted = mat.albedo.w >= thresh;
				}
				$else {
					auto first = s.data.y + 3u * prim_idx;
					auto voff = s.data.x;
					auto is_dyn = (s_flags & yutrel::RTSurface::DYNAMIC) != 0u;
					auto va = load_vertex(voff + indices.read(first), is_dyn);
					auto vb = load_vertex(voff + indices.read(first + 1u), is_dyn);
					auto vc = load_vertex(voff + indices.read(first + 2u), is_dyn);
					auto w0 = 1.0f - bary.x - bary.y;
					auto w1 = bary.x;
					auto w2 = bary.y;

					Bool side_ok = true;
					$if(check_side) {
						auto ab = mul_normal_3x3(inst.model0, inst.model1, inst.model2, vb.pos_u.xyz() - va.pos_u.xyz());
						auto ac = mul_normal_3x3(inst.model0, inst.model1, inst.model2, vc.pos_u.xyz() - va.pos_u.xyz());
						auto mirror_sign = ite((inst.meta.z & 1u) != 0u, -1.0f, 1.0f);
						auto face = cross(ac, ab) * mirror_sign;
						side_ok = (dot(face, ray_dir) < 0.0f) != cull_front;
					};
					$if(side_ok) {
						$if(!alpha_scissor) {
							accepted = true;
						}
						$else {
							Float alpha = mat.albedo.w;
							$if(has_albedo_tex) {
								auto uv0 = make_float2(
										w0 * va.pos_u.w + w1 * vb.pos_u.w + w2 * vc.pos_u.w,
										w0 * va.norm_v.w + w1 * vb.norm_v.w + w2 * vc.norm_v.w);
								auto uv = uv0 * mat.uv_transform.xy() + mat.uv_transform.zw();
								auto albedo_slot = material_textures.read(mat_id).slots0.x;
								alpha *= textures->tex2d(albedo_slot, true, false).sample(uv, 0.0f).w;
							};
							$if(has_vcolor) {
								alpha *= (w0 * va.color.w + w1 * vb.color.w + w2 * vc.color.w);
							};
							accepted = alpha >= thresh;
						};
					};
				};
			};
		};
	};
	return accepted;
}

EvaluatedHit RTScene::evaluate_hit_surface(const TriangleIntersection &hit, Expr<bool> front_face, Expr<bool> apply_lighting_only) const noexcept {
	const auto &face = hit.face;
	const auto &bary = hit.bary;
	EvaluatedHit h;
	auto inst = instances.read(hit.instance);
	auto s = surfaces.read(inst.meta.x + hit.geometry);
	auto mat_id = s.data.z;
	auto mat = materials.read(mat_id);
	auto m_flags = mat.extra.y;
	auto m_tex = material_textures.read(mat_id);
	auto first = s.data.y + 3u * hit.primitive;
	auto voff = s.data.x;
	auto is_dyn = (s.data.w & yutrel::RTSurface::DYNAMIC) != 0u;
	auto va = load_vertex(voff + indices.read(first), is_dyn);
	auto vb = load_vertex(voff + indices.read(first + 1u), is_dyn);
	auto vc = load_vertex(voff + indices.read(first + 2u), is_dyn);

	auto w0 = 1.0f - bary.x - bary.y;
	auto w1 = bary.x;
	auto w2 = bary.y;
	auto uv0 = make_float2(
			w0 * va.pos_u.w + w1 * vb.pos_u.w + w2 * vc.pos_u.w,
			w0 * va.norm_v.w + w1 * vb.norm_v.w + w2 * vc.norm_v.w);
	auto uv = uv0 * mat.uv_transform.xy() + mat.uv_transform.zw();

	Float3 hit_N = hit.smooth_normal;

	$if((m_flags & kMatHasNormalMap) != 0u) {
		auto tan_interp = va.tangent * w0 + vb.tangent * w1 + vc.tangent * w2;
		$if(abs(tan_interp.w) > 0.0001f) {
			auto t_ws = mul_normal_3x3(inst.model0, inst.model1, inst.model2, tan_interp.xyz());
			$if(dot(t_ws, t_ws) > 1e-12f) {
				auto bin_sign = ite((inst.meta.z & 1u) != 0u, -tan_interp.w, tan_interp.w);
				auto bin = cross(hit_N, t_ws) * bin_sign;
				auto t_ortho = normalize_or(t_ws - hit_N * dot(hit_N, t_ws), make_float3(0.0f));
				auto b_ortho = cross(hit_N, t_ortho);
				b_ortho = ite(dot(b_ortho, bin) < 0.0f, -b_ortho, b_ortho);
				auto nm = textures->tex2d(m_tex.slots0.y, true, false).sample(uv, 0.0f).xy() * 2.0f - 1.0f;
				auto nz = sqrt(saturate(1.0f - dot(nm, nm)));
				nm *= mat.pbr_params.w;
				hit_N = normalize_or(t_ortho * nm.x + b_ortho * nm.y + hit_N * nz, hit_N);
			};
		};
	};

	auto flip_n = (!front_face) & ((m_flags & (kMatDoubleSided | kMatCullFront)) != 0u);
	h.N = ite(flip_n, -hit_N, hit_N);
	h.Ng = ite(front_face, face, -face);

	Float4 albedo_tex = make_float4(1.0f);
	$if((m_flags & kMatHasAlbedoTex) != 0u) {
		albedo_tex = textures->tex2d(m_tex.slots0.x, true, false).sample(uv, 0.0f);
	};
	Float4 base = mat.albedo * albedo_tex;
	$if((m_flags & kMatVertexColor) != 0u) {
		auto ca = va.color;
		auto cb = vb.color;
		auto cc = vc.color;
		$if((m_flags & kMatSrgbVertexColor) != 0u) {
			ca = make_float4(srgb_to_linear(ca.xyz()), ca.w);
			cb = make_float4(srgb_to_linear(cb.xyz()), cb.w);
			cc = make_float4(srgb_to_linear(cc.xyz()), cc.w);
		};
		base *= (ca * w0 + cb * w1 + cc * w2);
	};
	h.base = saturate(base.xyz());
	h.alpha = saturate(base.w);

	Float3 hit_emissive = mat.emission_energy.xyz();
	$if((m_flags & kMatHasEmissionTex) != 0u) {
		auto etex = textures->tex2d(m_tex.slots1.y, true, false).sample(uv, 0.0f).xyz();
		hit_emissive = ite((m_flags & kMatEmissionOpMultiply) != 0u, hit_emissive * etex, hit_emissive + etex);
	};
	h.emissive = hit_emissive * mat.emission_energy.w;
	h.unlit = (m_flags & kMatUnlit) != 0u;
	h.blend_mode = mat.extra.w;

	auto has_rough_tex = (m_flags & kMatHasRoughnessTex) != 0u;
	auto need_metal_tex = ((m_flags & kMatHasMetallicTex) != 0u) & (mat.pbr_params.y > 0.0f);
	auto metal_shares_r = (m_flags & kMatMetallicSharesRoughness) != 0u;
	Float4 rough_s = make_float4(1.0f);
	$if(has_rough_tex & ((mat.pbr_params.x > 0.0f) | (need_metal_tex & metal_shares_r))) {
		rough_s = textures->tex2d(m_tex.slots0.z, true, false).sample(uv, 0.0f);
	};
	Float4 metal_s = make_float4(1.0f);
	$if(need_metal_tex) {
		$if(metal_shares_r) {
			metal_s = rough_s;
		}
		$else {
			metal_s = textures->tex2d(m_tex.slots0.w, true, false).sample(uv, 0.0f);
		};
	};
	h.rough = saturate(mat.pbr_params.x * dot(rough_s, mat.roughness_channel));
	h.metal = saturate(mat.pbr_params.y * dot(metal_s, mat.metallic_channel));
	h.spec = saturate(mat.pbr_params.z);

	$if(apply_lighting_only) {
		h.base = make_float3(0.5f);
		h.metal = 0.0f;
		h.emissive = make_float3(0.0f);
	};
	return h;
}

Bool RTScene::trace_shadow_ray(Expr<float3> origin, Expr<float3> dir, Expr<float> t_min, Expr<float> t_max) const noexcept {
	auto ray = make_ray(origin, dir, t_min, t_max);
	auto hit = tlas.traverse_any(ray, { .visibility_mask = kMaskShadow })
					   .on_surface_candidate([&](SurfaceCandidate &cand) noexcept {
						   auto ch = cand.hit();
						   auto cinst = cand.instance_custom_index();
						   auto cgeom = cand.geometry_index();
						   $if(accept_candidate(cinst, cgeom, ch.prim, ch.bary, dir, true, def(false))) {
							   cand.commit();
							   cand.terminate();
						   };
					   })
					   .trace();
	return hit->is_triangle();
}

TriangleIntersection RTScene::trace_closest(Expr<float3> origin, Expr<float3> dir, Expr<float> t_max,
		uint32_t mask, Expr<bool> include_transparent, bool volume, Expr<float> t_min) const noexcept {
	TriangleIntersection hit;
	auto ray = make_ray(origin, dir, t_min, t_max);
	auto query = tlas.query(ray, { .visibility_mask = mask });
	$while(query.proceed()) {
		$if(query.is_surface_candidate()) {
			auto cand = query.surface_candidate();
			auto ch = cand.hit();
			$if(accept_candidate(cand.instance_custom_index(), cand.geometry_index(), ch.prim, ch.bary, dir, false, include_transparent, volume)) {
				cand.commit();
			};
		};
	};
	auto ch = query.committed_hit();
	$if(ch->is_triangle()) {
		auto cinst = query.committed_instance_custom_index();
		auto cgeom = query.committed_geometry_index();
		auto inst = instances.read(cinst);
		auto s = surfaces.read(inst.meta.x + cgeom);
		auto first = s.data.y + 3u * ch.prim;
		auto voff = s.data.x;
		auto is_dyn = (s.data.w & yutrel::RTSurface::DYNAMIC) != 0u;
		auto va = load_vertex(voff + indices.read(first), is_dyn);
		auto vb = load_vertex(voff + indices.read(first + 1u), is_dyn);
		auto vc = load_vertex(voff + indices.read(first + 2u), is_dyn);
		auto ab = mul_normal_3x3(inst.model0, inst.model1, inst.model2, vb.pos_u.xyz() - va.pos_u.xyz());
		auto ac = mul_normal_3x3(inst.model0, inst.model1, inst.model2, vc.pos_u.xyz() - va.pos_u.xyz());
		auto mirror_sign = ite((inst.meta.z & 1u) != 0u, -1.0f, 1.0f);
		// The cross product has units of area. Applying the unit-vector
		// epsilon here turned both sides of fine triangles into front faces.
		auto winding = cross(ac, ab) * mirror_sign;
		auto extent = max(abs(winding.x), max(abs(winding.y), abs(winding.z)));
		auto face = normalize_or(winding / max(extent, 1e-30f), -dir);
		auto w0 = 1.0f - ch.bary.x - ch.bary.y;
		auto n_local = va.norm_v.xyz() * w0 + vb.norm_v.xyz() * ch.bary.x + vc.norm_v.xyz() * ch.bary.y;
		auto local_p = va.pos_u.xyz() + (vb.pos_u.xyz() - va.pos_u.xyz()) * ch.bary.x + (vc.pos_u.xyz() - va.pos_u.xyz()) * ch.bary.y;
		auto world_p = mul_3x4(inst.model0, inst.model1, inst.model2, make_float4(local_p, 1.0f));
		hit.valid = true;
		hit.instance = cinst;
		hit.geometry = cgeom;
		hit.primitive = ch.prim;
		hit.bary = ch.bary;
		hit.distance = ch.committed_ray_t;
		hit.world = world_p;
		hit.face = face;
		hit.smooth_normal = normalize_or(mul_normal_3x3(inst.normal0, inst.normal1, inst.normal2, n_local), face);
		hit.material_flags = materials.read(s.data.z).extra.y;
		if (volume) {
			// Opaque triangles in a mixed BLAS bypass accept_candidate.
			hit.subsurface = (s.data.w & yutrel::RTSurface::SUBSURFACE) != 0u;
			hit.face = ite((hit.material_flags & kMatCullFront) != 0u, -face, face);
		}
	};
	return hit;
}

TriangleIntersection RTScene::trace_sss_entry(Expr<float3> world, Expr<float3> view, Expr<float> tolerance) const noexcept {
	// The raster GBuffer has no instance ID. Recover it and anchor the walk
	// on the actual deformed triangle, even at a depth discontinuity.
	auto entry = trace_closest(world + view * tolerance, -view, 2.0f * tolerance, kMaskSubsurface, def(false), true);
	entry.valid = entry.valid & entry.subsurface & (dot(entry.face, view) > 0.0f);
	return entry;
}

SssProbeHit RTScene::trace_sss_probe(const TriangleIntersection &entry, Expr<float3> origin, Expr<float3> dir,
		Expr<float> t_max, Int &interface_counter, UInt *queries_left) const noexcept {
	SssProbeHit result;
	Float t_min = 0.0f;
	// An interface belongs to the receiver, not to an arbitrary overlapping
	// object. Different surfaces can form one shell across a material seam.
	$while(t_min < t_max) {
		// Only the interactive kernel budgets individual traversals. Passing
		// through an internal interface is not a scattering event.
		if (queries_left) {
			$if(*queries_left == 0u) {
				$break;
			};
			*queries_left -= 1u;
		}
		auto hit = trace_closest(origin, dir, t_max, kMaskSubsurface, def(false), true, t_min);
		// Some drivers can return the same interface exactly at the new
		// lower bound. Require forward progress before counting it again.
		$if(!hit.valid | !(hit.distance > t_min)) {
			$break;
		};
		auto same_profile = ((hit.material_flags ^ entry.material_flags) & yutrel::MaterialData::SUBSURFACE_PROFILE_MASK) == 0u;
		$if(hit.subsurface & (hit.instance == entry.instance) & same_profile) {
			interface_counter += ite(dot(hit.face, dir) < 0.0f, 1, -1);
			$if(interface_counter == 0) {
				result.valid = true;
				result.distance = hit.distance;
				result.world = hit.world;
				result.geo_normal = hit.face;
				result.smooth_normal = ite(dot(hit.smooth_normal, hit.face) < 0.0f, -hit.smooth_normal, hit.smooth_normal);
				$break;
			};
		};
		// Advance the lower bound one ULP on the original ray. Repeated
		// normal offsets change its line and lose part of the optical depth.
		t_min = max(1e-30f, as<float>(as<uint>(abs(hit.distance)) + 1u));
	};
	return result;
}

PathHit RTScene::walk_translucent(Expr<float3> origin, Expr<float3> dir, Expr<float> t_max, bool primary,
		Expr<bool> include_transparent, Expr<bool> lighting_only, UInt &rng, Float3 &throughput, Float3 &radiance) const noexcept {
	// The camera only needs layers in front of the rasterized GBuffer. Indirect
	// rays also resolve the nearest opaque surface in the same bounded walk.
	PathHit result;
	Float3 start = origin;
	Float remaining = t_max;
	const uint32_t mask = primary ? kMaskTranslucent : kMaskSurface | kMaskTranslucent;
	$for(layer, 8u) {
		$if(remaining <= 1e-5f) {
			$break;
		};
		auto hit = trace_closest(start, dir, remaining, mask, include_transparent);
		$if(!hit.valid) {
			$break;
		};
		auto front = dot(hit.face, dir) < 0.0f;
		auto pass_n = ite(front, -hit.face, hit.face);
		auto flags = hit.material_flags;
		auto transparent = (flags & kMatTransparent) != 0u;
		result.distance += hit.distance;
		remaining = max(remaining - hit.distance, 0.0f);
		start = wachter_offset_origin(hit.world, pass_n);

		// Opaque BLAS triangles may have bypassed the candidate callback.
		$if(((flags & kMatDoubleSided) == 0u) & (front == ((flags & kMatCullFront) != 0u))) {
			$continue;
		};
		if (primary) {
			$if(!transparent) {
				$break;
			};
		}
		auto material = evaluate_hit_surface(hit, front, lighting_only);
		$if(transparent) {
			$if(material.blend_mode == kBlendMix) {
				$if(material.alpha <= 0.0f | random_f(rng) >= material.alpha) {
					$continue;
				};
			}
			$elif(material.blend_mode == kBlendMul) {
				auto color = clamp(sanitize_finite(material.base), make_float3(0.0f), make_float3(65504.0f));
				throughput *= lerp(make_float3(1.0f), color, material.alpha);
				$continue;
			}
			$else {
				auto color = ite(material.unlit, material.emissive + material.base, material.emissive);
				auto add = clamp(sanitize_finite(color), make_float3(0.0f), make_float3(65504.0f));
				radiance += throughput * add * ite(material.blend_mode == kBlendSub, -material.alpha, material.alpha);
				$continue;
			};
		};
		result.valid = true;
		result.world = hit.world;
		result.surface = material;
		$break;
	};
	return result;
}

} // namespace luisa_pt
