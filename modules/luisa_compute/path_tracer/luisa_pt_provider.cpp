/**************************************************************************/
/*  luisa_pt_provider.cpp                                                 */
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

#include <luisa/dsl/func.h>
#include <luisa/dsl/rtx/accel.h>
#include <luisa/dsl/sugar.h>
#include <luisa/runtime/device.h>
#include <luisa/runtime/shader.h>
#include <luisa/runtime/stream.h>

#include "../luisa_compute.h"
#include "../luisa_rd_bridge.h"
#include "../luisa_vulkan_config_ext.h"
#include "luisa_pt_provider.h"
#include "luisa_scene_bridge.h"

#include "core/config/engine.h"
#include "core/templates/hash_map.h"
#include "core/templates/hashfuncs.h"
#include "drivers/vulkan/rendering_device_driver_vulkan.h"
#include "servers/display/display_server.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_rd/yutrel/passes/ibl_pass.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"
#include "servers/rendering/rendering_server_default.h"
#include "servers/rendering/rendering_server_globals.h"

namespace lcompute = luisa::compute;

namespace luisa_pt {

namespace {

using PTShader = lcompute::Shader2D<
		lcompute::Accel, // 0: tlas
		lcompute::Buffer<LcRTVertex>, // 1: vertices
		lcompute::Buffer<LcRTVertex>, // 2: dynamic_vertices
		lcompute::Buffer<uint32_t>, // 3: indices
		lcompute::Buffer<LcRTInstance>, // 4: instances
		lcompute::Buffer<LcRTSurface>, // 5: surfaces
		lcompute::Buffer<LcMaterialData>, // 6: materials
		lcompute::Buffer<LcRTMaterialTextures>, // 7: material_textures
		lcompute::BindlessArray, // 8: textures
		lcompute::Buffer<LcDirectionalLight>, // 9: dir_lights
		lcompute::Buffer<LcLocalLight>, // 10: local_lights
		lcompute::Image<float>, // 11: sky_equirect
		lcompute::Image<uint32_t>, // 12: curr_surface (R32G32_UINT)
		lcompute::Image<float>, // 13: gbuffer_a (RGBA8_SRGB)
		lcompute::Image<float>, // 14: gbuffer_b (RGBA16_UNORM)
		lcompute::Image<float>, // 15: gbuffer_c (RGBA8_UNORM)
		lcompute::Image<float>, // 16: scene_color (RGBA16F, read-write)
		lcompute::Image<float>, // 17: specular_hit_dist (R16F, write)
		lcompute::Image<float>, // 18: accum_img (RGBA32F, read-write)
		lcompute::Image<float>, // 19: area_light_atlas
		LcPTParams>; // 20: params

constexpr float kPi = 3.14159265358979323846f;
constexpr float kInvPi = 1.0f / kPi;
constexpr float kTwoPi = 2.0f * kPi;
constexpr float kMinNdotV = 1e-4f;
constexpr float kMinPerceptualRoughness = 0.045f;

constexpr uint32_t kMaskShadow = 1u;
constexpr uint32_t kMaskSurface = 2u;
constexpr uint32_t kMaskTranslucent = 4u;

constexpr uint32_t kBlendMix = 0u;
constexpr uint32_t kBlendAdd = 1u;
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

constexpr uint32_t kShadingUnlit = 0u;
constexpr uint32_t kShadingForwardLit = 8u;

constexpr uint32_t kLocalLightIsSpot = yutrel::LocalLightData::IS_SPOT;
constexpr uint32_t kLocalLightHasShadow = yutrel::LocalLightData::HAS_SHADOW;
constexpr uint32_t kLocalLightIsRect = yutrel::LocalLightData::IS_RECT;
constexpr uint32_t kRectHasTexture = yutrel::LocalLightData::RECT_HAS_TEXTURE;

PTShader compile_pt_shader(lcompute::Device &p_device) {
	using namespace lcompute;

	Kernel2D kernel = [](
							  AccelVar tlas,
							  BufferVar<LcRTVertex> vertices,
							  BufferVar<LcRTVertex> dynamic_vertices,
							  BufferVar<uint> indices,
							  BufferVar<LcRTInstance> instances,
							  BufferVar<LcRTSurface> surfaces,
							  BufferVar<LcMaterialData> materials,
							  BufferVar<LcRTMaterialTextures> material_textures,
							  BindlessVar textures,
							  BufferVar<LcDirectionalLight> dir_lights,
							  BufferVar<LcLocalLight> local_lights,
							  ImageFloat sky_equirect,
							  ImageUInt curr_surface,
							  ImageFloat gbuffer_a,
							  ImageFloat gbuffer_b,
							  ImageFloat gbuffer_c,
							  ImageFloat scene_color,
							  ImageFloat specular_hit_dist,
							  ImageFloat accum_img,
							  ImageFloat area_light_atlas,
							  Var<LcPTParams> params) noexcept {
		set_block_size(8u, 8u, 1u);

		auto tid = dispatch_id().xy();
		auto region_size = params.region_rect.zw();
		$if(any(tid >= region_size)) {
			$return();
		};
		auto region_origin = params.region_rect.xy();
		auto pixel = tid + region_origin;

		// --- Math & Utility Lambdas (matching common.slang / brdf.slang / rt_scene_core.slang) ---
		auto normalize_or = [](Expr<float3> v, Expr<float3> fallback) noexcept -> Float3 {
			auto len_sq = dot(v, v);
			return ite(len_sq > 1e-12f, v * rsqrt(max(len_sq, 1e-12f)), fallback);
		};

		auto sanitize_finite = [](Expr<float3> c) noexcept -> Float3 {
			auto bad_x = lcompute::dsl::isnan(c.x) | lcompute::dsl::isinf(c.x);
			auto bad_y = lcompute::dsl::isnan(c.y) | lcompute::dsl::isinf(c.y);
			auto bad_z = lcompute::dsl::isnan(c.z) | lcompute::dsl::isinf(c.z);
			return make_float3(
					ite(bad_x, 0.0f, c.x),
					ite(bad_y, 0.0f, c.y),
					ite(bad_z, 0.0f, c.z));
		};

		auto srgb_to_linear = [](Expr<float3> c) noexcept -> Float3 {
			return ite(c <= 0.04045f, c / 12.92f, pow(max((c + 0.055f) / 1.055f, 0.0f), make_float3(2.4f)));
		};

		auto mul_3x4 = [](Expr<float4> r0, Expr<float4> r1, Expr<float4> r2, Expr<float4> v) noexcept -> Float3 {
			return make_float3(dot(r0, v), dot(r1, v), dot(r2, v));
		};

		auto mul_normal_3x3 = [](Expr<float4> r0, Expr<float4> r1, Expr<float4> r2, Expr<float3> v) noexcept -> Float3 {
			auto v4 = make_float4(v, 0.0f);
			return make_float3(dot(r0, v4), dot(r1, v4), dot(r2, v4));
		};

		auto reconstruct_world = [&](Expr<float2> px_center, Expr<float> depth) noexcept -> Float3 {
			auto ndc = (px_center - params.viewport_params.xy()) * params.viewport_params.zw() * 2.0f - 1.0f;
			auto clip = make_float4(ndc, depth, 1.0f);
			auto w = make_float4(
					dot(params.inv_vp0, clip),
					dot(params.inv_vp1, clip),
					dot(params.inv_vp2, clip),
					dot(params.inv_vp3, clip));
			return w.xyz() / w.w;
		};

		auto wachter_offset_origin = [](Expr<float3> p, Expr<float3> n) noexcept -> Float3 {
			auto steps = make_int3(256.0f * n);
			auto off_i = as<int3>(p) + ite(p < 0.0f, -steps, steps);
			auto off = as<float3>(off_i);
			return ite(abs(p) < (1.0f / 32.0f), p + n * (1.0f / 65536.0f), off);
		};

		auto random_f = [](UInt &rng) noexcept -> Float {
			rng = rng * 747796405u + 2891336453u;
			auto word = ((rng >> ((rng >> 28u) + 4u)) ^ rng) * 277803737u;
			return cast<float>(((word >> 22u) ^ word) >> 8u) * (1.0f / 16777216.0f);
		};

		auto pow5 = [](Expr<float> x) noexcept -> Float {
			auto x2 = x * x;
			return x2 * x2 * x;
		};

		auto F_Schlick = [&](Expr<float3> f0, Expr<float> f90, Expr<float> lh) noexcept -> Float3 {
			return lerp(f0, make_float3(f90), pow5(saturate(1.0f - lh)));
		};

		auto D_GGX = [](Expr<float> alpha, Expr<float> nh) noexcept -> Float {
			auto a = nh * alpha;
			auto k = min(alpha / max(1.0f - nh * nh + a * a, 1e-8f), 453.5f);
			return k * k * kInvPi;
		};

		auto V_SmithGGX = [](Expr<float> alpha, Expr<float> nv, Expr<float> nl) noexcept -> Float {
			auto a2 = alpha * alpha;
			auto gv = nl * sqrt((nv - a2 * nv) * nv + a2);
			auto gl = nv * sqrt((nl - a2 * nl) * nl + a2);
			return 0.5f / max(gv + gl, 1e-5f);
		};

		auto evaluate_brdf = [&](Expr<float3> diffuse, Expr<float3> f0, Expr<float> f90,
									 Expr<float> alpha, Expr<float> nv, Expr<float> nl,
									 Expr<float> nh, Expr<float> lh) noexcept -> Float3 {
			auto spec = D_GGX(alpha, nh) * V_SmithGGX(alpha, nv, nl) * F_Schlick(f0, f90, lh);
			return diffuse * kInvPi + spec;
		};

		auto sample_sun_disk = [&](Expr<float3> light_dir, Expr<float> tan_ang, Expr<float2> u) noexcept -> Float3 {
			auto up = ite(abs(light_dir.z) < 0.99f, make_float3(0.0f, 0.0f, 1.0f), make_float3(0.0f, 1.0f, 0.0f));
			auto tangent = normalize_or(cross(up, light_dir), make_float3(1.0f, 0.0f, 0.0f));
			auto angle = kTwoPi * u.y;
			auto r = tan_ang * sqrt(u.x);
			return normalize(light_dir + r * (cos(angle) * tangent + sin(angle) * cross(light_dir, tangent)));
		};

		// Ureña et al. (2013), matching rect_light_common.slang. Use the same
		// endpoint-accurate asin fit to avoid cancellation for distant lights.
		auto rect_asin = [](Expr<float> x) noexcept -> Float {
			auto a = saturate(abs(x));
			auto inner = a < 0.5f;
			auto a2 = ite(inner, a * a, 0.5f - 0.5f * a);
			auto r = ((0.100323f * a2 + 0.163288f) * a2 + 1.00011f) * ite(inner, a, sqrt(a2));
			return ite(x < 0.0f, -1.0f, 1.0f) * ite(inner, r, 0.5f * kPi - 2.0f * r);
		};
		auto sample_spherical_rect = [&](Expr<float2> center, Expr<float> z, Expr<float2> extent,
											 Expr<float2> xi, Float &inv_pdf) noexcept -> Float2 {
			auto lo = center - extent;
			auto hi = center + extent;
			auto z2 = z * z;
			auto n0 = -lo.y * rsqrt(z2 + lo.y * lo.y);
			auto n1 = hi.x * rsqrt(z2 + hi.x * hi.x);
			auto n2 = hi.y * rsqrt(z2 + hi.y * hi.y);
			auto n3 = -lo.x * rsqrt(z2 + lo.x * lo.x);
			auto k = rect_asin(n2 * n3) + rect_asin(n3 * n0);
			auto omega = rect_asin(n0 * n1) + rect_asin(n1 * n2) + k;
			Float2 point;
			$if(omega > 1e-3f) {
				auto au = xi.x * omega - k;
				auto sa = sin(au);
				auto fu = (cos(au) * n0 + n2) / ite(abs(sa) > 1e-8f, sa, 1e-8f);
				auto cu = rsqrt(max(fu * fu + n0 * n0, 1e-16f)) * ite(fu > 0.0f, 1.0f, -1.0f);
				auto x = clamp(z * cu * rsqrt(max(1.0f - cu * cu, 1e-16f)), lo.x, hi.x);
				auto d2 = x * x + z2;
				auto h0 = lo.y * rsqrt(d2 + lo.y * lo.y);
				auto h1 = hi.y * rsqrt(d2 + hi.y * hi.y);
				auto h = lerp(h0, h1, xi.y);
				auto y = h * sqrt(d2 / max(1.0f - h * h, 1e-16f));
				point = make_float2(x, clamp(y, lo.y, hi.y));
				inv_pdf = omega;
			}
			$else {
				// Tiny solid angles use uniform area sampling with the area-to-solid-angle Jacobian.
				point = lerp(lo, hi, xi);
				auto r2 = dot(point, point) + z2;
				inv_pdf = 4.0f * extent.x * extent.y * z * rsqrt(r2) / r2;
			};
			return point;
		};
		auto evaluate_rect_texture = [&](Expr<uint> offset, Expr<uint> scale, Expr<float2> uv) noexcept -> Float3 {
			auto unpack = [](Expr<uint> v) noexcept {
				return make_float2(cast<float>(v & 65535u), cast<float>(v >> 16u)) * (1.0f / 65535.0f);
			};
			auto size = cast<float2>(area_light_atlas.size());
			auto tile_origin = round(unpack(offset) * size);
			auto tile_size = round(unpack(scale) * size);
			auto pixel_in_tile = clamp(uv * tile_size, make_float2(0.5f), tile_size - 0.5f);
			return area_light_atlas.sample((tile_origin + pixel_in_tile) / size, 0.0f, SamplerFilter::LINEAR_POINT, SamplerAddress::EDGE).xyz();
		};

		auto sample_vndf = [&](Expr<float3> v, Expr<float> alpha, Expr<float2> u) noexcept -> Float3 {
			auto vh = normalize(make_float3(alpha * v.xy(), v.z));
			auto t = normalize_or(make_float3(-vh.y, vh.x, 0.0f), make_float3(1.0f, 0.0f, 0.0f));
			auto angle = kTwoPi * u.y;
			auto r = sqrt(u.x);
			auto disk_x = r * cos(angle);
			auto disk_y = r * sin(angle);
			disk_y = lerp(sqrt(saturate(1.0f - disk_x * disk_x)), disk_y, 0.5f * (1.0f + vh.z));
			auto h = t * disk_x + cross(vh, t) * disk_y + vh * sqrt(saturate(1.0f - disk_x * disk_x - disk_y * disk_y));
			return normalize_or(make_float3(alpha * h.xy(), max(h.z, 0.0f)), make_float3(0.0f, 0.0f, 1.0f));
		};

		auto sample_sky = [&](Expr<float3> dir) noexcept -> Float3 {
			auto sin_r = params.sky_params.y;
			auto cos_r = params.sky_params.z;
			auto sky_dir = make_float3(
					cos_r * dir.x - sin_r * dir.z,
					dir.y,
					sin_r * dir.x + cos_r * dir.z);
			auto u = atan2(sky_dir.x, -sky_dir.z) * (1.0f / kTwoPi) + 0.5f;
			auto v = clamp(acos(clamp(sky_dir.y, -1.0f, 1.0f)) * kInvPi, 0.001f, 0.999f);
			return sky_equirect.sample(make_float2(u, v), 0.0f, SamplerFilter::LINEAR_POINT, SamplerAddress::REPEAT).xyz() * params.sky_params.x;
		};

		// --- RT Scene Helpers (matching rt_scene_core.slang + surface_evaluation.slang) ---
		auto load_vertex = [&](Expr<uint> idx, Expr<bool> is_dynamic) noexcept -> Var<LcRTVertex> {
			Var<LcRTVertex> v;
			$if(is_dynamic) {
				v = dynamic_vertices.read(idx);
			}
			$else {
				v = vertices.read(idx);
			};
			return v;
		};

		auto accept_candidate = [&](Expr<uint> inst_id, Expr<uint> geom_idx, Expr<uint> prim_idx,
										Expr<float2> bary, Expr<float3> ray_dir, bool is_shadow, Expr<bool> include_transparent) noexcept -> Bool {
			Bool accepted = false;
			auto inst = instances.read(inst_id);
			auto s = surfaces.read(inst.meta.x + geom_idx);
			auto s_flags = s.data.w;
			auto skip_surface = ((s_flags & 1u) != 0u);
			if (!is_shadow) {
				skip_surface = skip_surface | ((inst.meta.z & 2u) != 0u);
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
					Bool check_side = (!double_sided) & (is_shadow ? cull_front : def(true));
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
							auto is_dyn = (s_flags & 2u) != 0u;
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
		};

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
			Bool transparent = false;
			UInt blend_mode = 0u;
		};

		auto evaluate_hit_surface = [&](Expr<uint> inst_id, Expr<uint> geom_idx, Expr<uint> prim_idx,
											Expr<float2> bary, Expr<float3> face, Expr<bool> front_face,
											Expr<bool> apply_lighting_only) noexcept -> EvaluatedHit {
			EvaluatedHit h;
			auto inst = instances.read(inst_id);
			auto s = surfaces.read(inst.meta.x + geom_idx);
			auto mat_id = s.data.z;
			auto mat = materials.read(mat_id);
			auto m_flags = mat.extra.y;
			auto m_tex = material_textures.read(mat_id);
			auto first = s.data.y + 3u * prim_idx;
			auto voff = s.data.x;
			auto is_dyn = (s.data.w & 2u) != 0u;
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

			auto n_local = va.norm_v.xyz() * w0 + vb.norm_v.xyz() * w1 + vc.norm_v.xyz() * w2;
			Float3 hit_N = normalize_or(mul_normal_3x3(inst.normal0, inst.normal1, inst.normal2, n_local), face);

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
			h.transparent = (m_flags & kMatTransparent) != 0u;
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
		};

		auto trace_shadow_ray = [&](Expr<float3> origin, Expr<float3> dir, Expr<float> t_min, Expr<float> t_max) noexcept -> Bool {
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
		};

		// Evaluate direct NEE (directional + local lights) at a surface point.
		auto evaluate_nee = [&](Expr<float3> world, Expr<float3> ray_origin, Expr<float3> N, Expr<float3> Ng,
									Expr<float3> V, Expr<float> nv, Expr<float3> diffuse, Expr<float3> f0,
									Expr<float> f90, Expr<float> alpha, UInt &rng) noexcept -> Float3 {
			Float3 direct = make_float3(0.0f);
			auto dir_count = params.counts.x;
			$for(i, dir_count) {
				auto dl = dir_lights.read(i);
				auto L = dl.direction.xyz();
				auto nl = dot(N, L);
				$if(nl > 0.0f) {
					Float3 shadow_dir = L;
					$if(dl.direction.w > 0.0f) {
						auto u1 = random_f(rng);
						auto u2 = random_f(rng);
						shadow_dir = sample_sun_disk(L, tan(dl.direction.w), make_float2(u1, u2));
					};
					$if(dot(Ng, shadow_dir) > 0.0f) {
						auto occluded = trace_shadow_ray(ray_origin, shadow_dir, 0.0f, 1e20f);
						$if(!occluded) {
							auto H = normalize_or(V + L, N);
							auto brdf = evaluate_brdf(diffuse, f0, f90, alpha, nv, nl, saturate(dot(N, H)), saturate(dot(L, H)));
							direct += brdf * dl.radiance_flags.xyz() * nl;
						};
					};
				};
			};

			auto local_count = params.counts.y;
			$for(i, local_count) {
				auto ll = local_lights.read(i);
				auto to_light = ll.pos_inv_range.xyz() - world;
				auto l_flags = ll.extra.w;
				auto inv_range = ll.pos_inv_range.w;
				auto is_rect = (l_flags & kLocalLightIsRect) != 0u;
				Float3 rad = ll.rad_attenuation.xyz();
				Float3 L;
				Float dist;
				Float atten;
				$if(is_rect) {
					auto tangent = ll.tangent_half_width.xyz();
					auto normal = ll.dir_spot_cos_outer.xyz();
					auto bitangent = cross(tangent, normal);
					auto center = make_float2(dot(to_light, tangent), dot(to_light, bitangent));
					auto z = -dot(to_light, normal);
					auto extent = make_float2(ll.tangent_half_width.w, as<float>(ll.rect.x));
					auto q = max(abs(center) - extent, make_float2(0.0f));
					auto d2 = z * z + dot(q, q);
					auto nd2 = d2 * inv_range * inv_range;
					$if(z <= 0.0f | nd2 >= 1.0f) {
						$continue;
					};
					auto u1 = random_f(rng);
					auto u2 = random_f(rng);
					Float inv_pdf;
					auto point = sample_spherical_rect(center, z, extent, make_float2(u1, u2), inv_pdf);
					auto delta = point.x * tangent + point.y * bitangent - z * normal;
					dist = length(delta);
					L = delta / dist;
					$if(dot(Ng, L) <= 0.0f | dot(N, L) <= 0.0f) {
						$continue;
					};
					auto w = 1.0f - nd2 * nd2;
					atten = w * w * pow(max(d2, 1e-8f), 1.0f - 0.5f * ll.rad_attenuation.w) * inv_pdf;
					$if((l_flags & kRectHasTexture) != 0u) {
						// Godot's area atlas maps the +X,+Y corner to the top left.
						auto uv = 0.5f - (point - center) * 0.5f / extent;
						rad *= evaluate_rect_texture(ll.rect.y, ll.rect.z, uv);
					};
				}
				$else {
					auto dist_sq = dot(to_light, to_light);
					auto range = as<float>(ll.extra.z);
					$if(dist_sq >= range * range | dist_sq <= 1e-10f | dot(N, to_light) <= 0.0f) {
						$continue;
					};
					auto inv_dist = rsqrt(dist_sq);
					dist = dist_sq * inv_dist;
					L = to_light * inv_dist;
					Float spot_factor = 1.0f;
					$if((l_flags & kLocalLightIsSpot) != 0u) {
						auto scos = dot(-L, ll.dir_spot_cos_outer.xyz());
						auto cos_outer = ll.dir_spot_cos_outer.w;
						$if(scos <= cos_outer) {
							$continue;
						};
						auto rim = max(1e-4f, (1.0f - scos) / max(1.0f - cos_outer, 1e-4f));
						spot_factor = saturate(1.0f - pow(rim, as<float>(ll.extra.x)));
					};
					auto nd2 = dist_sq * (inv_range * inv_range);
					auto nd = max(1.0f - nd2 * nd2, 0.0f);
					atten = nd * nd * pow(max(dist, 0.0001f), -ll.rad_attenuation.w) * spot_factor;
				};
				auto nl = saturate(dot(N, L));
				auto shadow_op = as<float>(ll.extra.y);
				auto has_shadow = ((l_flags & kLocalLightHasShadow) != 0u) & (shadow_op > 0.0f);
				auto max_rad = max(abs(rad.x), max(abs(rad.y), abs(rad.z)));
				$if(atten <= 0.0f | nl <= 0.0f | (!is_rect & has_shadow & (max_rad * atten * nl < 1e-3f))) {
					$continue;
				};
				Float vis = 1.0f;
				$if(has_shadow) {
					$if(dot(Ng, L) <= 0.0f) {
						vis = 1.0f - shadow_op;
					}
					$else {
						auto occluded = trace_shadow_ray(ray_origin, L, 0.0f, max(0.0f, dist - 0.01f));
						vis = ite(occluded, 1.0f - shadow_op, 1.0f);
					};
				};
				auto H = normalize_or(V + L, N);
				auto brdf = evaluate_brdf(diffuse, f0, f90, alpha, nv, nl, saturate(dot(N, H)), saturate(dot(L, H)));
				direct += brdf * rad * (nl * atten * vis);
			};
			return direct;
		};

		// --- Primary GBuffer Unpack ---
		auto bitflags = params.flags.w;
		auto has_sky = (bitflags & 1u) != 0u;
		auto has_tlas = (bitflags & 2u) != 0u;
		auto lighting_only = (bitflags & 4u) != 0u;
		auto has_transparent = (bitflags & 8u) != 0u;
		auto draw_sky_bg = (bitflags & 16u) != 0u;

		auto surf_packed = curr_surface.read(tid).xy();
		auto primary_depth = as<float>(surf_packed.y);
		auto primary_is_opaque = primary_depth > 0.0f;

		$if(!primary_is_opaque & !has_transparent) {
			specular_hit_dist.write(tid, make_float4(65504.0f, 0.0f, 0.0f, 0.0f));
			$return();
		};

		auto gb_c = gbuffer_c.read(pixel);
		auto shading_model = cast<uint>(round(gb_c.w * 255.0f));
		auto primary_is_passthrough = (shading_model == kShadingUnlit) | (shading_model == kShadingForwardLit);
		$if(primary_is_opaque & primary_is_passthrough & !has_transparent) {
			specular_hit_dist.write(tid, make_float4(0.0f));
			$return();
		};

		auto gb_a = gbuffer_a.read(pixel);
		auto gb_b = gbuffer_b.read(pixel);
		auto primary_emission = scene_color.read(pixel).xyz();

		Float3 primary_base_color = gb_a.xyz();
		Float primary_roughness = gb_c.x;
		Float primary_metallic = gb_c.y;
		Float primary_specular = gb_c.z;
		Float3 primary_N = normalize_or(gb_b.xyz() * 2.0f - 1.0f, make_float3(0.0f, 1.0f, 0.0f));

		$if(lighting_only) {
			primary_base_color = make_float3(0.5f);
			primary_metallic = 0.0f;
			primary_emission = make_float3(0.0f);
		};

		auto cam_origin = reconstruct_world(make_float2(pixel) + 0.5f, 1.0f);
		auto cam_dir = ite(params.camera_forward.w != 0.0f,
				-params.camera_forward.xyz(),
				normalize_or(cam_origin - params.camera_position.xyz(), make_float3(0.0f, 0.0f, -1.0f)));

		Float3 primary_world = make_float3(0.0f);
		Float3 primary_V = -cam_dir;
		Float3 primary_Ng = primary_N;
		Float3 primary_ray_origin = make_float3(0.0f);
		Float primary_cam_t = 1e20f;

		$if(primary_is_opaque) {
			primary_world = reconstruct_world(make_float2(pixel) + 0.5f, primary_depth);
			primary_V = ite(params.camera_forward.w != 0.0f,
					params.camera_forward.xyz(),
					normalize_or(params.camera_position.xyz() - primary_world, primary_N));
			primary_cam_t = max(dot(primary_world - cam_origin, cam_dir), 0.0f);

			// Reconstruct primary geometric normal Ng from 4-neighbor curr_surface depth (rtao_common.slang).
			auto has_l = tid.x > 0u;
			auto has_r = tid.x + 1u < region_size.x;
			auto has_u = tid.y > 0u;
			auto has_d = tid.y + 1u < region_size.y;
			auto zl = ite(has_l, as<float>(curr_surface.read(make_uint2(ite(has_l, tid.x - 1u, 0u), tid.y)).y), 0.0f);
			auto zr = ite(has_r, as<float>(curr_surface.read(make_uint2(ite(has_r, tid.x + 1u, tid.x), tid.y)).y), 0.0f);
			auto zu = ite(has_u, as<float>(curr_surface.read(make_uint2(tid.x, ite(has_u, tid.y - 1u, 0u))).y), 0.0f);
			auto zd = ite(has_d, as<float>(curr_surface.read(make_uint2(tid.x, ite(has_d, tid.y + 1u, tid.y))).y), 0.0f);
			auto dl = ite(zl > 0.0f, abs(zl - primary_depth), 1e30f);
			auto dr = ite(zr > 0.0f, abs(zr - primary_depth), 1e30f);
			auto du = ite(zu > 0.0f, abs(zu - primary_depth), 1e30f);
			auto dd = ite(zd > 0.0f, abs(zd - primary_depth), 1e30f);
			$if(min(dl, dr) < 1e29f & min(du, dd) < 1e29f) {
				auto use_l = dl < dr;
				auto use_u = du < dd;
				auto px_x = make_float2(pixel) + make_float2(ite(use_l, -0.5f, 1.5f), 0.5f);
				auto px_y = make_float2(pixel) + make_float2(0.5f, ite(use_u, -0.5f, 1.5f));
				auto dx = reconstruct_world(px_x, ite(use_l, zl, zr)) - primary_world;
				dx = ite(use_l, -dx, dx);
				auto dy = reconstruct_world(px_y, ite(use_u, zu, zd)) - primary_world;
				dy = ite(use_u, -dy, dy);
				auto footprint = reconstruct_world(make_float2(pixel) + 1.5f, primary_depth) - primary_world;
				auto limit_sq = max(0.0004f, 256.0f * dot(footprint, footprint));
				$if(max(dot(dx, dx), dot(dy, dy)) < limit_sq) {
					auto ng = normalize_or(cross(normalize_or(dx, make_float3(0.0f)), normalize_or(dy, make_float3(0.0f))), primary_N);
					primary_Ng = ite(dot(ng, primary_N) < 0.0f, -ng, ng);
				};
			};
			// Ensure primary_Ng faces the camera so depth-quantized grazing edges never invert.
			$if(dot(primary_Ng, primary_V) < 0.0f) {
				primary_Ng = primary_N;
			};
			auto cam_dist = length(params.camera_position.xyz() - primary_world);
			auto primary_bias = max(1e-4f, cam_dist * 2e-4f);
			primary_ray_origin = wachter_offset_origin(primary_world + primary_Ng * primary_bias, primary_Ng);
		};

		auto accumulate = params.flags.z != 0u;
		auto sample_count = params.flags.y;
		auto frame_seed = ite(accumulate, sample_count, params.flags.x);
		auto max_bounces = params.counts.z;
		auto spp = max(params.counts.w, 1u);
		auto firefly_clamp = params.sky_params.w;

		UInt rng = pixel.x * 1973u + pixel.y * 9277u + frame_seed * 26699u + 1u;

		Float3 accum_frame = make_float3(0.0f);
		Float spec_hit_sum = 0.0f;
		Float spec_hit_weight = 0.0f;

		$for(s_idx, spp) {
			Float3 radiance = make_float3(0.0f);
			Float3 throughput = make_float3(1.0f);

			Float3 cur_world = primary_world;
			Float3 cur_origin = primary_ray_origin;
			Float3 cur_N = primary_N;
			Float3 cur_Ng = primary_Ng;
			Float3 cur_V = primary_V;
			Float3 cur_base = primary_base_color;
			Float cur_rough = primary_roughness;
			Float cur_metal = primary_metallic;
			Float cur_spec = primary_specular;
			Bool alive = false;
			Bool first_bounce_is_spec = false;
			Bool hit_trans_primary = false;

			// Walk MASK_TRANSLUCENT layers in front of the opaque GBuffer surface (or sky).
			$if(has_transparent) {
				Float3 t_orig = cam_origin;
				Float rem_t = primary_cam_t;
				$for(t_layer, 8u) {
					$if(rem_t <= 1e-5f) {
						$break;
					};
					auto t_ray = make_ray(t_orig, cam_dir, 0.0f, rem_t);
					auto tq = tlas.query(t_ray, { .visibility_mask = kMaskTranslucent });
					$while(tq.proceed()) {
						$if(tq.is_surface_candidate()) {
							auto cand = tq.surface_candidate();
							auto ch = cand.hit();
							auto cinst = cand.instance_custom_index();
							auto cgeom = cand.geometry_index();
							$if(accept_candidate(cinst, cgeom, ch.prim, ch.bary, cam_dir, false, def(true))) {
								cand.commit();
							};
						};
					};
					auto ch = tq.committed_hit();
					UInt cinst = 0u;
					UInt cgeom = 0u;
					$if(ch->is_triangle()) {
						cinst = tq.committed_instance_custom_index();
						cgeom = tq.committed_geometry_index();
					};
					$if(!ch->is_triangle()) {
						$break;
					};
					auto inst = instances.read(cinst);
					auto s = surfaces.read(inst.meta.x + cgeom);
					auto first = s.data.y + 3u * ch.prim;
					auto voff = s.data.x;
					auto is_dyn = (s.data.w & 2u) != 0u;
					auto va = load_vertex(voff + indices.read(first), is_dyn);
					auto vb = load_vertex(voff + indices.read(first + 1u), is_dyn);
					auto vc = load_vertex(voff + indices.read(first + 2u), is_dyn);
					auto ab = mul_normal_3x3(inst.model0, inst.model1, inst.model2, vb.pos_u.xyz() - va.pos_u.xyz());
					auto ac = mul_normal_3x3(inst.model0, inst.model1, inst.model2, vc.pos_u.xyz() - va.pos_u.xyz());
					auto mirror_sign = ite((inst.meta.z & 1u) != 0u, -1.0f, 1.0f);
					auto face = normalize_or(cross(ac, ab) * mirror_sign, -cam_dir);
					auto front = dot(face, cam_dir) < 0.0f;
					auto local_p = va.pos_u.xyz() + (vb.pos_u.xyz() - va.pos_u.xyz()) * ch.bary.x + (vc.pos_u.xyz() - va.pos_u.xyz()) * ch.bary.y;
					auto world_p = mul_3x4(inst.model0, inst.model1, inst.model2, make_float4(local_p, 1.0f));
					auto pass_n = ite(dot(face, cam_dir) >= 0.0f, face, -face);

					auto th = evaluate_hit_surface(cinst, cgeom, ch.prim, ch.bary, face, front, lighting_only);
					$if(th.blend_mode == kBlendMix) {
						$if(th.alpha > 0.0f & (th.alpha >= 1.0f | random_f(rng) < th.alpha)) {
							auto self_illum = ite(th.unlit, th.emissive + th.base, th.emissive);
							radiance += throughput * self_illum;
							cur_world = world_p;
							cur_origin = wachter_offset_origin(world_p, th.Ng);
							cur_N = th.N;
							cur_Ng = th.Ng;
							cur_V = -cam_dir;
							cur_base = th.base;
							cur_rough = th.rough;
							cur_metal = th.metal;
							cur_spec = th.spec;
							alive = !th.unlit;
							hit_trans_primary = true;
							$break;
						}
						$else {
							t_orig = wachter_offset_origin(world_p, pass_n);
							rem_t = max(rem_t - ch.committed_ray_t, 0.0f);
						};
					}
					$elif(th.blend_mode == kBlendMul) {
						auto mul_c = clamp(sanitize_finite(th.base), make_float3(0.0f), make_float3(65504.0f));
						throughput *= lerp(make_float3(1.0f), mul_c, th.alpha);
						t_orig = wachter_offset_origin(world_p, pass_n);
						rem_t = max(rem_t - ch.committed_ray_t, 0.0f);
					}
					$else {
						auto add_c = clamp(sanitize_finite(ite(th.unlit, th.emissive + th.base, th.emissive)), make_float3(0.0f), make_float3(65504.0f));
						radiance += throughput * add_c * ite(th.blend_mode == kBlendSub, -th.alpha, th.alpha);
						t_orig = wachter_offset_origin(world_p, pass_n);
						rem_t = max(rem_t - ch.committed_ray_t, 0.0f);
					};
				};
			};

			$if(!hit_trans_primary) {
				$if(primary_is_opaque) {
					radiance += throughput * primary_emission;
					alive = !primary_is_passthrough;
				}
				$else {
					$if(draw_sky_bg & has_sky) {
						radiance += throughput * sample_sky(cam_dir);
					}
					$else {
						radiance += throughput * primary_emission;
					};
					alive = false;
					spec_hit_sum += 65504.0f;
					spec_hit_weight += 1.0f;
				};
			};

			$for(bounce, max_bounces + 1u) {
				$if(!alive) {
					$break;
				};

				$if(dot(cur_N, cur_V) <= kMinNdotV) {
					cur_N = cur_Ng;
				};
				auto nv = max(dot(cur_N, cur_V), kMinNdotV);
				auto rough = max(kMinPerceptualRoughness, cur_rough);
				auto alpha = rough * rough;
				auto f0 = lerp(make_float3(0.08f * cur_spec), cur_base, cur_metal);
				auto f90 = saturate(dot(f0, make_float3(16.5f)));
				auto fv = F_Schlick(f0, f90, nv);
				auto diffuse = cur_base * (1.0f - cur_metal) * (1.0f - fv);

				// Next-event estimation (Direct + Local lights) when TLAS is available.
				$if(has_tlas) {
					radiance += throughput * evaluate_nee(cur_world, cur_origin, cur_N, cur_Ng, cur_V, nv, diffuse, f0, f90, alpha, rng);
				};

				$if(bounce >= max_bounces) {
					$break;
				};

				// BSDF Importance Sampling (VNDF GGX Specular + Cosine Hemisphere Diffuse).
				auto up = ite(abs(cur_N.z) < 0.99f, make_float3(0.0f, 0.0f, 1.0f), make_float3(0.0f, 1.0f, 0.0f));
				auto T = normalize_or(cross(up, cur_N), make_float3(1.0f, 0.0f, 0.0f));
				auto B = cross(cur_N, T);
				auto p_spec = ite(cur_metal >= 1.0f, 1.0f, clamp(max(fv.x, max(fv.y, fv.z)), 0.05f, 0.95f));
				auto choice = random_f(rng);
				auto u1 = random_f(rng);
				auto u2 = random_f(rng);

				Float3 next_dir = make_float3(0.0f);
				Bool is_spec_sample = choice < p_spec;
				$if(bounce == 0u) {
					first_bounce_is_spec = is_spec_sample;
				};

				$if(is_spec_sample) {
					auto h_local = sample_vndf(make_float3(dot(T, cur_V), dot(B, cur_V), nv), alpha, make_float2(u1, u2));
					auto H = T * h_local.x + B * h_local.y + cur_N * h_local.z;
					next_dir = reflect(-cur_V, H);
					auto nl = dot(cur_N, next_dir);
					$if(nl <= 0.0f) {
						alive = false;
					}
					$else {
						auto av = sqrt(nv * nv + alpha * alpha * (1.0f - nv * nv)) / nv;
						auto al = sqrt(nl * nl + alpha * alpha * (1.0f - nl * nl)) / nl;
						throughput *= F_Schlick(f0, f90, saturate(dot(cur_V, H))) * ((1.0f + av) / (av + al)) / p_spec;
					};
				}
				$else {
					auto phi = kTwoPi * u2;
					next_dir = sqrt(u1) * (T * cos(phi) + B * sin(phi)) + cur_N * sqrt(saturate(1.0f - u1));
					throughput *= diffuse / (1.0f - p_spec);
				};

				$if(!alive | (dot(next_dir, cur_Ng) <= 0.0f)) {
					$break;
				};

				// Russian Roulette after bounce 1 (matches path_tracer.slang:122-128).
				$if(bounce >= 1u) {
					auto survival = clamp(max(throughput.x, max(throughput.y, throughput.z)), 0.05f, 0.95f);
					$if(random_f(rng) >= survival) {
						$break;
					};
					throughput /= survival;
				};

				// Trace indirect bounce ray against TLAS (skipping single-sided backfaces if hit on opaque BLAS).
				Bool hit_valid = false;
				Float hit_t_total = 0.0f;
				UInt hit_inst_id = 0u;
				UInt hit_geom_idx = 0u;
				UInt hit_prim_idx = 0u;
				Float2 hit_bary = make_float2(0.0f);
				Float3 hit_face = make_float3(0.0f, 1.0f, 0.0f);
				Float3 hit_world = make_float3(0.0f);
				Bool hit_front_face = true;

				$if(has_tlas) {
					Float3 trace_origin = cur_origin;
					$for(skip_iter, 8u) {
						auto ray = make_ray(trace_origin, next_dir, 0.0f, 1e20f);
						auto q = tlas.query(ray, { .visibility_mask = kMaskSurface | kMaskTranslucent });
						$while(q.proceed()) {
							$if(q.is_surface_candidate()) {
								auto cand = q.surface_candidate();
								auto ch = cand.hit();
								auto cinst = cand.instance_custom_index();
								auto cgeom = cand.geometry_index();
								$if(accept_candidate(cinst, cgeom, ch.prim, ch.bary, next_dir, false, has_transparent)) {
									cand.commit();
								};
							};
						};
						auto ch = q.committed_hit();
						UInt cinst = 0u;
						UInt cgeom = 0u;
						$if(ch->is_triangle()) {
							cinst = q.committed_instance_custom_index();
							cgeom = q.committed_geometry_index();
						};
						$if(!ch->is_triangle()) {
							$break;
						};
						auto inst = instances.read(cinst);
						auto s = surfaces.read(inst.meta.x + cgeom);
						auto mat = materials.read(s.data.z);
						auto m_flags = mat.extra.y;
						auto first = s.data.y + 3u * ch.prim;
						auto voff = s.data.x;
						auto is_dyn = (s.data.w & 2u) != 0u;
						auto va = load_vertex(voff + indices.read(first), is_dyn);
						auto vb = load_vertex(voff + indices.read(first + 1u), is_dyn);
						auto vc = load_vertex(voff + indices.read(first + 2u), is_dyn);
						auto ab = mul_normal_3x3(inst.model0, inst.model1, inst.model2, vb.pos_u.xyz() - va.pos_u.xyz());
						auto ac = mul_normal_3x3(inst.model0, inst.model1, inst.model2, vc.pos_u.xyz() - va.pos_u.xyz());
						auto mirror_sign = ite((inst.meta.z & 1u) != 0u, -1.0f, 1.0f);
						auto face = normalize_or(cross(ac, ab) * mirror_sign, -next_dir);
						auto front = dot(face, next_dir) < 0.0f;
						auto local_p = va.pos_u.xyz() + (vb.pos_u.xyz() - va.pos_u.xyz()) * ch.bary.x + (vc.pos_u.xyz() - va.pos_u.xyz()) * ch.bary.y;
						auto world_p = mul_3x4(inst.model0, inst.model1, inst.model2, make_float4(local_p, 1.0f));
						hit_t_total += ch.committed_ray_t;

						auto double_sided = (m_flags & kMatDoubleSided) != 0u;
						auto cull_front = (m_flags & kMatCullFront) != 0u;
						auto visible_side = double_sided | (front != cull_front);
						auto pass_n = ite(dot(face, next_dir) >= 0.0f, face, -face);
						$if(visible_side) {
							$if((m_flags & kMatTransparent) == 0u) {
								hit_valid = true;
								hit_inst_id = cinst;
								hit_geom_idx = cgeom;
								hit_prim_idx = ch.prim;
								hit_bary = ch.bary;
								hit_face = face;
								hit_world = world_p;
								hit_front_face = front;
								$break;
							}
							$else {
								auto th = evaluate_hit_surface(cinst, cgeom, ch.prim, ch.bary, face, front, def(false));
								$if(th.blend_mode == kBlendMix) {
									$if(th.alpha > 0.0f & (th.alpha >= 1.0f | random_f(rng) < th.alpha)) {
										hit_valid = true;
										hit_inst_id = cinst;
										hit_geom_idx = cgeom;
										hit_prim_idx = ch.prim;
										hit_bary = ch.bary;
										hit_face = face;
										hit_world = world_p;
										hit_front_face = front;
										$break;
									}
									$else {
										trace_origin = wachter_offset_origin(world_p, pass_n);
									};
								}
								$elif(th.blend_mode == kBlendMul) {
									auto mul_c = clamp(sanitize_finite(th.base), make_float3(0.0f), make_float3(65504.0f));
									throughput *= lerp(make_float3(1.0f), mul_c, th.alpha);
									trace_origin = wachter_offset_origin(world_p, pass_n);
								}
								$else {
									auto add_c = clamp(sanitize_finite(ite(th.unlit, th.emissive + th.base, th.emissive)), make_float3(0.0f), make_float3(65504.0f));
									radiance += throughput * add_c * ite(th.blend_mode == kBlendSub, -th.alpha, th.alpha);
									trace_origin = wachter_offset_origin(world_p, pass_n);
								};
							};
						}
						$else {
							// Pass through single-sided opaque backface (matches rt_scene_core.slang retry).
							trace_origin = wachter_offset_origin(world_p, pass_n);
						};
					};
				};

				$if(!hit_valid) {
					$if(bounce == 0u & first_bounce_is_spec) {
						spec_hit_sum += 65504.0f;
						spec_hit_weight += 1.0f;
					};
					$if(has_sky) {
						radiance += throughput * sample_sky(next_dir);
					};
					$break;
				};

				$if(bounce == 0u & first_bounce_is_spec) {
					spec_hit_sum += min(hit_t_total, 65504.0f);
					spec_hit_weight += 1.0f;
				};

				// Evaluate secondary RT hit surface (matching rt_scene_core.slang + surface_evaluation.slang).
				auto sh = evaluate_hit_surface(hit_inst_id, hit_geom_idx, hit_prim_idx, hit_bary, hit_face, hit_front_face, def(false));
				auto self_illum = ite(sh.unlit, sh.emissive + sh.base, sh.emissive);
				radiance += throughput * self_illum;

				$if(sh.unlit) {
					$break;
				};

				cur_world = hit_world;
				cur_origin = wachter_offset_origin(hit_world, sh.Ng);
				cur_N = sh.N;
				cur_Ng = sh.Ng;
				cur_V = -next_dir;
				cur_base = sh.base;
				cur_rough = sh.rough;
				cur_metal = sh.metal;
				cur_spec = sh.spec;
			};

			radiance = max(sanitize_finite(radiance), make_float3(0.0f));
			$if(firefly_clamp > 0.0f) {
				auto max_c = max(radiance.x, max(radiance.y, radiance.z));
				$if(max_c > firefly_clamp) {
					radiance *= firefly_clamp / max_c;
				};
			};
			accum_frame += radiance;
		};

		auto frame_color = accum_frame / cast<float>(spp);
		auto spec_hit_out = ite(spec_hit_weight > 0.0f, spec_hit_sum / spec_hit_weight, 0.0f);

		Float3 final_color = frame_color;
		$if(accumulate) {
			$if(sample_count > 0u) {
				auto prev = accum_img.read(tid).xyz();
				final_color = lerp(prev, frame_color, 1.0f / cast<float>(sample_count + 1u));
			};
			accum_img.write(tid, make_float4(final_color, 1.0f));
		};

		scene_color.write(pixel, make_float4(clamp(sanitize_finite(final_color), make_float3(0.0f), make_float3(65504.0f)), 1.0f));
		specular_hit_dist.write(tid, make_float4(clamp(spec_hit_out, 0.0f, 65504.0f), 0.0f, 0.0f, 0.0f));
	};

	return p_device.compile(kernel);
}

} // namespace

struct LuisaPathTracerState::Impl {
	RD *rd = nullptr;
	GodotVulkanConfigExt *config = nullptr;
	lcompute::Device *device = nullptr;
	lcompute::Stream *stream = nullptr;
	LuisaRDBridge *bridge = nullptr;

	LuisaSceneBridge scene_bridge;
	PTShader pt_shader;
	bool shader_compile_attempted = false;

	// 1x1 dummy FLOAT4 accumulation image bound when accumulate == false.
	std::shared_ptr<lcompute::Image<float>> dummy_accum;

	struct ViewportData {
		std::shared_ptr<lcompute::Image<float>> accum;
		Size2i accum_size;
		uint64_t state_hash = 0;
		uint32_t sample_count = 0;
		uint32_t frame_index = 0;
	};
	HashMap<uint64_t, ViewportData> viewports;

	template <typename T>
	struct CachedTarget {
		RID rid;
		uint64_t vk_handle = 0;
		uint32_t width = 0;
		uint32_t height = 0;
		uint32_t mip_levels = 1;
		RD::DataFormat format = RD::DATA_FORMAT_MAX;
		std::shared_ptr<lcompute::Image<T>> image;
	};
	CachedTarget<uint32_t> cached_curr_surface;
	CachedTarget<float> cached_gbuffer_a;
	CachedTarget<float> cached_gbuffer_b;
	CachedTarget<float> cached_gbuffer_c;
	CachedTarget<float> cached_scene_color;
	CachedTarget<float> cached_spec_hit;

	struct FrameJob {
		Impl *owner = nullptr;
		LuisaSceneBridge::Snapshot scene;
		std::shared_ptr<lcompute::Image<uint32_t>> curr_surface;
		std::shared_ptr<lcompute::Image<float>> gbuffer_a;
		std::shared_ptr<lcompute::Image<float>> gbuffer_b;
		std::shared_ptr<lcompute::Image<float>> gbuffer_c;
		std::shared_ptr<lcompute::Image<float>> scene_color;
		std::shared_ptr<lcompute::Image<float>> spec_hit;
		std::shared_ptr<lcompute::Image<float>> accum_img;
		LcPTParams params = {};
		luisa::uint2 dispatch_size = {};
		LocalVector<RD::CallbackResource> callback_resources;
		luisa::vector<LuisaRDBridge::Usage> usages;

		static void record(RDD *p_driver, RDD::CommandBufferID p_cmd_buf, void *p_userdata) {
			FrameJob *job = static_cast<FrameJob *>(p_userdata);
			Impl &s = *job->owner;
			const VkCommandBuffer cmd = static_cast<RenderingDeviceDriverVulkan *>(p_driver)->get_command_buffer_vk_handle(p_cmd_buf);
			s.config->begin_inline_recording(cmd, job->usages, job->usages);
			lcompute::CommandList cl;
			if (job->scene.bindless_needs_update && s.scene_bridge.get_bindless_textures().dirty()) {
				cl << s.scene_bridge.get_bindless_textures().update();
			}
			cl << s.pt_shader(
						  *job->scene.tlas,
						  *job->scene.vertices,
						  *job->scene.dynamic_vertices,
						  *job->scene.indices,
						  *job->scene.instances,
						  *job->scene.surfaces,
						  *job->scene.materials,
						  *job->scene.material_textures,
						  s.scene_bridge.get_bindless_textures(),
						  *job->scene.directional_lights,
						  *job->scene.local_lights,
						  *job->scene.sky_equirect,
						  *job->curr_surface,
						  *job->gbuffer_a,
						  *job->gbuffer_b,
						  *job->gbuffer_c,
						  *job->scene_color,
						  *job->spec_hit,
						  *job->accum_img,
						  *job->scene.area_light_atlas,
						  job->params)
						  .dispatch(job->dispatch_size);
			*s.stream << cl.commit();
			s.config->end_inline_recording();
			delete job;
		}
	};

	Impl(RD *p_rd, GodotVulkanConfigExt *p_config, lcompute::Device *p_device,
			lcompute::Stream *p_stream, LuisaRDBridge *p_bridge) :
			rd(p_rd), config(p_config), device(p_device), stream(p_stream), bridge(p_bridge),
			scene_bridge(p_rd, p_device, p_bridge) {
		dummy_accum = std::make_shared<lcompute::Image<float>>(device->create_image<float>(lcompute::PixelStorage::FLOAT4, 1u, 1u));
	}

	template <typename T>
	void prune_target(RID p_rid, CachedTarget<T> &r_cache) {
		if (!r_cache.image) {
			return;
		}
		bool same = false;
		if (p_rid.is_valid() && p_rid == r_cache.rid && rd->texture_is_valid(p_rid)) {
			const uint64_t vk_img = rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_rid);
			const RD::TextureFormat fmt = rd->texture_get_format(p_rid);
			same = (vk_img == r_cache.vk_handle && fmt.width == r_cache.width && fmt.height == r_cache.height &&
					MAX(1u, fmt.mipmaps) == r_cache.mip_levels && fmt.format == r_cache.format);
		}
		if (!same) {
			r_cache = {};
		}
	}

	template <typename T>
	std::shared_ptr<lcompute::Image<T>> wrap_target(RID p_rid, lcompute::PixelStorage p_storage, CachedTarget<T> &r_cache) {
		if (p_rid.is_null() || !rd->texture_is_valid(p_rid)) {
			r_cache = {};
			return nullptr;
		}
		const uint64_t vk_img = rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_rid);
		const RD::TextureFormat fmt = rd->texture_get_format(p_rid);
		if (vk_img == 0 || fmt.width == 0 || fmt.height == 0) {
			r_cache = {};
			return nullptr;
		}
		const uint32_t mips = MAX(1u, fmt.mipmaps);
		if (!r_cache.image || r_cache.rid != p_rid || r_cache.vk_handle != vk_img ||
				r_cache.width != fmt.width || r_cache.height != fmt.height ||
				r_cache.mip_levels != mips || r_cache.format != fmt.format) {
			// Release old wrapper BEFORE wrapping so LC's _native_image_states drops
			// any expired entry if Vulkan recycled the VkImage pointer address.
			r_cache = {};
			auto wrapped = bridge->wrap_texture<T>(p_rid, fmt, p_storage);
			if (!wrapped) {
				return nullptr;
			}
			r_cache.rid = p_rid;
			r_cache.vk_handle = vk_img;
			r_cache.width = fmt.width;
			r_cache.height = fmt.height;
			r_cache.mip_levels = mips;
			r_cache.format = fmt.format;
			r_cache.image = std::make_shared<lcompute::Image<T>>(std::move(wrapped));
		}
		return r_cache.image;
	}
};

LuisaPathTracerState::LuisaPathTracerState(RenderingDevice *p_rd, GodotVulkanConfigExt *p_config,
		lcompute::Device *p_device, lcompute::Stream *p_stream, LuisaRDBridge *p_bridge) :
		impl(std::make_unique<Impl>(p_rd, p_config, p_device, p_stream, p_bridge)) {}

LuisaPathTracerState::~LuisaPathTracerState() = default;

void LuisaPathTracerState::erase_viewport(uint64_t p_viewport_id) {
	if (impl) {
		impl->viewports.erase(p_viewport_id);
	}
}

void LuisaPathTracerState::reset_viewport(uint64_t p_viewport_id) {
	if (impl) {
		if (Impl::ViewportData *vp = impl->viewports.getptr(p_viewport_id)) {
			vp->sample_count = 0;
			vp->state_hash = 0;
		}
	}
}

bool LuisaPathTracerState::dispatch(uint64_t p_viewport_id, RID p_curr_surface, RID p_specular_hit_distance,
		const yutrel::IndirectLightingInputs &p_inputs) {
	if (!impl || !p_inputs.is_lighting_view() || !p_inputs.rt_ready || p_curr_surface.is_null() || p_specular_hit_distance.is_null()) {
		return false;
	}
	const Rect2i &region = p_inputs.targets.region;
	if (region.size.x <= 0 || region.size.y <= 0) {
		return false;
	}

	if (!impl->shader_compile_attempted) {
		impl->shader_compile_attempted = true;
		const auto features = impl->config->create_external_device().optional_features;
		ERR_FAIL_COND_V_MSG(!features.raytracing || !features.bindless || !features.storage_image_write_without_format,
				false, "LuisaPathTracer: Vulkan device lacks required raytracing/bindless/storage-image features.");
		impl->pt_shader = compile_pt_shader(*impl->device);
		ERR_FAIL_COND_V_MSG(!impl->pt_shader, false, "LuisaPathTracer: failed to compile LuisaCompute path tracing kernel.");
	}
	if (!impl->pt_shader) {
		return false;
	}

	const RID sky_equirect = p_inputs.ibl_ready ? p_inputs.ibl_pass.get_source_equirect() : RID();

	// Phase 0: Evict ALL stale external VkImage wrappers (targets, sky, atlas, bindless textures)
	// BEFORE wrapping any new VkImage in this frame, so recycled Vulkan VkImage handles
	// never collide with an older NativeImageState during scene switches or resizes.
	impl->prune_target(p_curr_surface, impl->cached_curr_surface);
	impl->prune_target(p_inputs.targets.gbuffer_a, impl->cached_gbuffer_a);
	impl->prune_target(p_inputs.targets.gbuffer_b, impl->cached_gbuffer_b);
	impl->prune_target(p_inputs.targets.gbuffer_c, impl->cached_gbuffer_c);
	impl->prune_target(p_inputs.targets.scene_color, impl->cached_scene_color);
	impl->prune_target(p_specular_hit_distance, impl->cached_spec_hit);
	impl->scene_bridge.prune_stale_images(p_inputs.rt_scene, sky_equirect, p_inputs.light_snapshot.area_light_atlas);

	auto *job = new Impl::FrameJob();
	job->owner = impl.get();

	if (!impl->scene_bridge.sync(p_inputs.rt_scene, p_inputs.light_snapshot, sky_equirect, job->scene)) {
		delete job;
		return false;
	}

	job->curr_surface = impl->wrap_target<uint32_t>(p_curr_surface, lcompute::PixelStorage::INT2, impl->cached_curr_surface);
	job->gbuffer_a = impl->wrap_target<float>(p_inputs.targets.gbuffer_a, lcompute::PixelStorage::BYTE4_SRGB, impl->cached_gbuffer_a);
	job->gbuffer_b = impl->wrap_target<float>(p_inputs.targets.gbuffer_b, lcompute::PixelStorage::SHORT4, impl->cached_gbuffer_b);
	job->gbuffer_c = impl->wrap_target<float>(p_inputs.targets.gbuffer_c, lcompute::PixelStorage::BYTE4, impl->cached_gbuffer_c);
	job->scene_color = impl->wrap_target<float>(p_inputs.targets.scene_color, lcompute::PixelStorage::HALF4, impl->cached_scene_color);
	job->spec_hit = impl->wrap_target<float>(p_specular_hit_distance, lcompute::PixelStorage::HALF1, impl->cached_spec_hit);
	if (!job->curr_surface || !job->gbuffer_a || !job->gbuffer_b || !job->gbuffer_c || !job->scene_color || !job->spec_hit) {
		delete job;
		return false;
	}

	const yutrel::PathTracingSettings &pt = p_inputs.environment.path_tracing;
	const bool accumulate = pt.accumulate;

	Impl::ViewportData &vp = impl->viewports[p_viewport_id];
	if (accumulate) {
		if (!vp.accum || vp.accum_size != region.size) {
			vp.accum = std::make_shared<lcompute::Image<float>>(
					impl->device->create_image<float>(lcompute::PixelStorage::FLOAT4, uint32_t(region.size.x), uint32_t(region.size.y)));
			vp.accum_size = region.size;
			vp.sample_count = 0;
			vp.state_hash = 0;
		}
		job->accum_img = vp.accum;
	} else {
		vp.accum.reset();
		vp.accum_size = Size2i();
		vp.sample_count = 0;
		vp.state_hash = 0;
		job->accum_img = impl->dummy_accum;
	}

	// Accumulation invalidation hash (matching PathTracerPass + PT settings).
	const yutrel::FrameData &frame = p_inputs.frame;
	uint64_t hash = yutrel::rt_hash_bytes(p_inputs.rt_scene.get_scene_hash(), &frame.unjittered_view_projection, sizeof(frame.unjittered_view_projection));
	hash = yutrel::rt_hash_bytes(hash, &frame.inv_view_projection, sizeof(frame.inv_view_projection));
	hash = yutrel::rt_hash_bytes(hash, &frame.camera_position, sizeof(frame.camera_position));
	hash = yutrel::rt_hash_bytes(hash, &frame.camera_forward, sizeof(frame.camera_forward));
	hash = yutrel::rt_hash_bytes(hash, &frame.viewport_origin, sizeof(frame.viewport_origin));
	hash = yutrel::rt_hash_bytes(hash, &frame.inv_viewport_size, sizeof(frame.inv_viewport_size));
	hash = hash_djb2_one_64(p_inputs.light_snapshot.combined_hash, hash);
	hash = hash_djb2_one_64(p_inputs.ibl_pass.get_bake_input_hash(), hash);
	hash = hash_djb2_one_64(uint32_t(p_inputs.environment.sky_mode), hash);
	hash = hash_djb2_one_64(p_inputs.environment.sky_texture_rid.get_id(), hash);
	hash = yutrel::rt_hash_bytes(hash, &p_inputs.environment.linear_sky_color, sizeof(Color));
	hash = yutrel::rt_hash_bytes(hash, &p_inputs.sky_params, sizeof(p_inputs.sky_params));
	hash = hash_djb2_one_64(pt.max_bounces, hash);
	hash = hash_djb2_one_64(pt.samples_per_pixel, hash);
	hash = yutrel::rt_hash_bytes(hash, &pt.firefly_clamp, sizeof(float));
	hash = hash_djb2_one_64(uint32_t(p_inputs.debug_view), hash);

	if (accumulate) {
		if (p_inputs.reset || hash != vp.state_hash) {
			vp.sample_count = 0;
			vp.state_hash = hash;
		}
	}

	const uint32_t cur_sample = vp.sample_count;
	const uint32_t cur_frame = vp.frame_index++;

	// Populate kernel parameters.
	LcPTParams &p = job->params;
	p.inv_vp0 = luisa::make_float4(frame.inv_view_projection[0][0], frame.inv_view_projection[0][1], frame.inv_view_projection[0][2], frame.inv_view_projection[0][3]);
	p.inv_vp1 = luisa::make_float4(frame.inv_view_projection[1][0], frame.inv_view_projection[1][1], frame.inv_view_projection[1][2], frame.inv_view_projection[1][3]);
	p.inv_vp2 = luisa::make_float4(frame.inv_view_projection[2][0], frame.inv_view_projection[2][1], frame.inv_view_projection[2][2], frame.inv_view_projection[2][3]);
	p.inv_vp3 = luisa::make_float4(frame.inv_view_projection[3][0], frame.inv_view_projection[3][1], frame.inv_view_projection[3][2], frame.inv_view_projection[3][3]);
	p.camera_position = luisa::make_float4(frame.camera_position[0], frame.camera_position[1], frame.camera_position[2], frame.camera_position[3]);
	p.camera_forward = luisa::make_float4(frame.camera_forward[0], frame.camera_forward[1], frame.camera_forward[2], frame.camera_forward[3]);
	p.viewport_params = luisa::make_float4(frame.viewport_origin[0], frame.viewport_origin[1], frame.inv_viewport_size[0], frame.inv_viewport_size[1]);
	p.sky_params = luisa::make_float4(p_inputs.sky_params.intensity, p_inputs.sky_params.sin_rot, p_inputs.sky_params.cos_rot, MAX(0.0f, pt.firefly_clamp));
	p.region_rect = luisa::make_uint4(uint32_t(region.position.x), uint32_t(region.position.y), uint32_t(region.size.x), uint32_t(region.size.y));
	p.counts = luisa::make_uint4(
			p_inputs.light_snapshot.get_directional_count(),
			p_inputs.light_snapshot.get_local_count(),
			uint32_t(CLAMP(pt.max_bounces, 1, 16)),
			uint32_t(CLAMP(pt.samples_per_pixel, 1, 16)));
	const bool draw_sky_bg = !p_inputs.render_data.transparent_bg &&
			(p_inputs.debug_view == yutrel::DebugViewMode::FINAL ||
					p_inputs.debug_view == yutrel::DebugViewMode::AUTO_EXPOSURE ||
					p_inputs.debug_view == yutrel::DebugViewMode::DDGI_PROBES);
	const uint32_t bitflags =
			(job->scene.has_sky ? 1u : 0u) |
			(job->scene.has_tlas ? 2u : 0u) |
			(p_inputs.debug_view == yutrel::DebugViewMode::LIGHTING ? 4u : 0u) |
			((p_inputs.has_transparent_draws && job->scene.has_tlas) ? 8u : 0u) |
			(draw_sky_bg ? 16u : 0u);
	p.flags = luisa::make_uint4(cur_frame, cur_sample, accumulate ? 1u : 0u, bitflags);
	job->dispatch_size = luisa::make_uint2(uint32_t(region.size.x), uint32_t(region.size.y));

	// Combine scene + per-pass callback resources and LC before/after usages.
	job->callback_resources = job->scene.callback_resources;
	job->usages = job->scene.external_usages;

	auto add_sampled_target = [&](RID p_rid, const auto &p_img) {
		job->callback_resources.push_back({ p_rid, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE });
		job->usages.emplace_back(LuisaRDBridge::texture_usage(*p_img, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE));
	};
	auto add_storage_target = [&](RID p_rid, const auto &p_img) {
		job->callback_resources.push_back({ p_rid, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE });
		job->usages.emplace_back(LuisaRDBridge::texture_usage(*p_img, RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE));
	};
	add_sampled_target(p_curr_surface, job->curr_surface);
	add_sampled_target(p_inputs.targets.gbuffer_a, job->gbuffer_a);
	add_sampled_target(p_inputs.targets.gbuffer_b, job->gbuffer_b);
	add_sampled_target(p_inputs.targets.gbuffer_c, job->gbuffer_c);
	add_storage_target(p_inputs.targets.scene_color, job->scene_color);
	add_storage_target(p_specular_hit_distance, job->spec_hit);

	{
		RENDER_TIMESTAMP("Yutrel Luisa Path Tracer");
		const yutrel::ScopedGpuLabel pass_label("Yutrel Luisa Path Tracer", Color(0.25, 0.85, 0.65));
		if (impl->rd->driver_callback_add(&Impl::FrameJob::record, job, job->callback_resources) != OK) {
			delete job;
			return false;
		}
	}

	if (accumulate) {
		vp.sample_count++;
#ifdef TOOLS_ENABLED
		constexpr uint32_t kEditorAutoRedrawSamples = 256u;
		if (vp.sample_count < kEditorAutoRedrawSamples && Engine::get_singleton()->is_editor_hint() &&
				DisplayServer::get_singleton() && DisplayServer::get_singleton()->window_is_focused()) {
			RenderingServerDefault::redraw_request();
		}
#endif
	}
	return true;
}

// --- LuisaPathTracerProvider::History ---

LuisaPathTracerProvider::History::~History() {
	clear();
	LuisaCompute *lc = LuisaCompute::get_singleton();
	if (lc && lc->is_initialized()) {
		lc->erase_path_tracer_viewport(viewport_id);
	}
}

void LuisaPathTracerProvider::History::begin_frame(const yutrel::IndirectLightingInputs &p_inputs) {
	curr_surface = RID();
	if (p_inputs.reset) {
		LuisaCompute *lc = LuisaCompute::get_singleton();
		if (lc && lc->is_initialized()) {
			lc->reset_path_tracer_viewport(viewport_id);
		}
	}
}

void LuisaPathTracerProvider::History::clear() {
	curr_surface = RID();
	if (specular_hit_distance.is_valid()) {
		if (RD *rd = RD::get_singleton()) {
			rd->free_rid(specular_hit_distance);
		}
		specular_hit_distance = RID();
		spec_hit_size = Size2i();
	}
	LuisaCompute *lc = LuisaCompute::get_singleton();
	if (lc && lc->is_initialized()) {
		lc->reset_path_tracer_viewport(viewport_id);
	}
}

// --- LuisaPathTracerProvider ---

yutrel::IndirectLightingRequirements LuisaPathTracerProvider::get_requirements(const yutrel::IndirectLightingInputs &p_inputs) const {
	yutrel::IndirectLightingRequirements req;
	req.rt_scene = true;
	req.sky = true;
	req.full_geo = p_inputs.is_lighting_view();
	req.replaces_direct_lighting = true;
	req.replaces_transparent = true;
	req.needs_storage_scene_color = true;
	req.transparent_rt_textures = yutrel::WorldGIBindings::TEXTURE_COUNT;
	return req;
}

yutrel::IndirectLightingOutputs LuisaPathTracerProvider::prepare_indirect(
		yutrel::IndirectLightingProvider::History &r_history,
		const yutrel::IndirectLightingInputs &p_inputs,
		const yutrel::IndirectLightingRequirements &p_requirements,
		yutrel::IndirectGeometryPreparer p_prepare_geometry) {
	History &hist = static_cast<History &>(r_history);
	yutrel::IndirectLightingOutputs out;
	if (!p_inputs.is_lighting_view() || !p_inputs.rt_ready) {
		return out;
	}

	const yutrel::IndirectLightingGeometry geo = p_prepare_geometry();
	hist.curr_surface = geo.full_geo.curr_surface;

	const Size2i size = p_inputs.targets.region.size;
	if (size.x > 0 && size.y > 0 && (hist.specular_hit_distance.is_null() || hist.spec_hit_size != size)) {
		RD *rd = RD::get_singleton();
		if (hist.specular_hit_distance.is_valid()) {
			rd->free_rid(hist.specular_hit_distance);
		}
		RD::TextureFormat fmt;
		fmt.width = uint32_t(size.x);
		fmt.height = uint32_t(size.y);
		fmt.format = RD::DATA_FORMAT_R16_SFLOAT;
		fmt.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
		hist.specular_hit_distance = rd->texture_create(fmt, {});
		if (hist.specular_hit_distance.is_valid()) {
			rd->set_resource_name(hist.specular_hit_distance, "Yutrel LuisaPT SpecularHitDist");
			hist.spec_hit_size = size;
		} else {
			hist.spec_hit_size = Size2i();
		}
	}

	out.specular_hit_distance = hist.specular_hit_distance;
	out.specular_hit_in_alpha = false;
	return out;
}

void LuisaPathTracerProvider::composite_opaque(
		const yutrel::IndirectLightingProvider::History &p_history,
		const yutrel::IndirectLightingInputs &p_inputs,
		const yutrel::IndirectLightingOutputs &p_outputs) {
	if (!owner) {
		return;
	}
	const History &hist = static_cast<const History &>(p_history);
	owner->dispatch_path_tracer(hist.viewport_id, hist.curr_surface, hist.specular_hit_distance, p_inputs);
}

} // namespace luisa_pt
