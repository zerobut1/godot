/**************************************************************************/
/*  integrator.cpp                                                        */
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

#include "lighting.h"

#include "integrator.h"
#include "sss_random_walk.h"

namespace luisa_pt {

namespace {

constexpr uint32_t kShadingUnlit = 0u;
constexpr uint32_t kShadingForwardLit = 8u;

// Pick the material's diffuse transport once for both NEE and continuation.
SssWalk sample_subsurface(const RTScene &scene, BufferVar<LcSubsurfaceProfile> &profiles, const SurfaceParams &surf,
		Expr<float3> world, Expr<float3> view, const Var<LcPTParams> &params, Expr<bool> has_tlas, bool progressive, UInt &rng) noexcept {
	SssWalk walk;
	$if(has_tlas & (surf.model == kShadingSubsurfaceProfile) & (surf.p_spec < 1.0f)) {
		auto blend = burley_opacity_blend(surf.custom.w);
		$if(blend > 0.0f) {
			$if(random_f(rng) < blend) {
				auto id = cast<uint>(round(surf.custom.x * 255.0f));
				// Bracket the raster depth, including orthographic quantization.
				auto scale = max(length(world), length(world - params.camera_position.xyz()));
				auto depth_span = length(make_float3(params.inv_vp0.z, params.inv_vp1.z, params.inv_vp2.z));
				auto tolerance = max(max(5e-5f, scale * 2e-6f), ite(params.camera_forward.w != 0.0f, depth_span * 1.1920929e-7f, 0.0f));
				walk = sss_random_walk(scene, profiles.read(id), surf.base_color, world, view, tolerance, progressive, rng);
				auto diffuse = (1.0f - surf.metallic) * saturate(1.0f - surf.specular_albedo);
				walk.diffuse.weight *= diffuse;
				if (!progressive) {
					walk.transmission.weight *= diffuse;
				}
			};
		};
	};
	return walk;
}

} // namespace

PTShader compile_pt_shader(Device &p_device, bool p_progressive, bool p_single_sample) {
	Kernel2D kernel = [p_progressive, p_single_sample](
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
							  ImageFloat gbuffer_d,
							  ImageFloat dfg_lut,
							  BufferVar<LcSubsurfaceProfile> sss_profiles,
							  BufferFloat sky_cdf,
							  Var<LcPTParams> params) noexcept {
		set_block_size(8u, 8u, 1u);

		auto tid = dispatch_id().xy();
		auto region_size = params.region_rect.zw();
		$if(any(tid >= region_size)) {
			$return();
		};
		auto region_origin = params.region_rect.xy();
		auto pixel = tid + region_origin;
		RTScene scene{ tlas, vertices, dynamic_vertices, indices, instances, surfaces, materials, material_textures, textures };
		SkyLight sky{ sky_equirect, sky_cdf, params };
		Lighting lighting{ scene, sky, dir_lights, local_lights, area_light_atlas, params };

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

		// --- Primary GBuffer Unpack ---
		auto bitflags = params.flags.w;
		auto has_sky = (bitflags & 1u) != 0u;
		auto has_tlas = (bitflags & 2u) != 0u;
		auto lighting_only = (bitflags & 4u) != 0u;
		auto has_transparent = (bitflags & 8u) != 0u;
		auto draw_sky_bg = (bitflags & 16u) != 0u;
		auto has_dfg = (bitflags & 32u) != 0u;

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

		auto emit_sample = [&]() noexcept {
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
			Bool hit_trans_primary = false;

			// Camera translucency and all continuation hits use RT MaterialData.
			// No mesh-light sampling strategy competes with their emission.
			auto accept_hit = [&](const PathHit &hit, Expr<float3> incident) noexcept {
				const auto &sh = hit.surface;
				radiance += throughput * ite(sh.unlit, sh.emissive + sh.base, sh.emissive);
				cur_world = hit.world;
				cur_origin = wachter_offset_origin(hit.world, sh.Ng);
				cur_N = sh.N;
				cur_Ng = sh.Ng;
				cur_V = -incident;
				cur_base = sh.base;
				cur_rough = sh.rough;
				cur_metal = sh.metal;
				cur_spec = sh.spec;
			};
			auto set_surface = [&](StandardParams &surf) noexcept {
				surf.N = ite(dot(cur_N, cur_V) <= kMinNdotV, cur_Ng, cur_N);
				surf.base_color = cur_base;
				surf.roughness = cur_rough;
				surf.metallic = cur_metal;
				surf.specular = cur_spec;
			};

			$if(has_transparent) {
				auto hit = scene.walk_translucent(cam_origin, cam_dir, primary_cam_t, true, def(true), lighting_only, rng, throughput, radiance);
				$if(hit.valid) {
					accept_hit(hit, cam_dir);
					alive = !hit.surface.unlit;
					hit_trans_primary = true;
				};
			};

			$if(!hit_trans_primary) {
				$if(primary_is_opaque) {
					radiance += throughput * primary_emission;
					alive = !primary_is_passthrough;
				}
				$else {
					$if(draw_sky_bg & has_sky) {
						radiance += throughput * sky.radiance(cam_dir);
					}
					$else {
						radiance += throughput * primary_emission;
					};
					alive = false;
					spec_hit_sum += 65504.0f;
					spec_hit_weight += 1.0f;
				};
			};

			// Only a rasterized primary hit owns the model-specific payload.
			Bool has_indirect = false;
			$if(alive) {
				SurfaceParams surf;
				set_surface(surf);
				surf.model = ite(hit_trans_primary, kShadingStandard, shading_model);
				$if(surf.model != kShadingStandard) {
					surf.aux = gb_b.w;
					surf.custom = gbuffer_d.read(pixel);
				};
				prepare_bsdf(surf, cur_V, dfg_lut, has_dfg);
				auto walk = sample_subsurface(scene, sss_profiles, surf, cur_world, cur_V, params, has_tlas, p_progressive, rng);
				auto can_continue = max_bounces >= 1u;
				auto has_exit = walk.valid & any(walk.diffuse.weight > 0.0f);
				UInt site_count = ite(has_exit, 2u, 1u);
				if (!p_progressive) {
					site_count += ite(has_exit & (walk.p_transmit > 0.0f), 1u, 0u);
				}
				UInt continuation = 0u;
				$if(can_continue & walk.valid) {
					auto choice = random_f(rng);
					continuation = ite(choice < surf.p_spec, 0u, 1u);
					if (!p_progressive) {
						auto p_back = (1.0f - surf.p_spec) * walk.p_transmit;
						continuation = ite(choice >= 1.0f - p_back, 2u, continuation);
					}
				};

				// An open sheet keeps the entry BSDF. A closed volume always
				// keeps entry specular, but absorption removes the diffuse site.
				// The one continuation's selection probability participates in
				// both sky MIS weights, never in analytical NEE.
				BSDFSample sample;
				Float3 ray_origin = cur_origin;
				$for(site, site_count) {
					auto at_exit = site != 0u;
					surf.specular_only = walk.valid & !at_exit;
					surf.diffuse_only = at_exit;
					Float exit_probability = 1.0f - surf.p_spec;
					auto exit = walk.diffuse;
					if (!p_progressive) {
						auto back = site == 2u;
						exit_probability *= ite(back, walk.p_transmit, 1.0f - walk.p_transmit);
						$if(back) {
							exit = walk.transmission;
						};
					}
					auto branch = ite(walk.valid, ite(at_exit, exit_probability, surf.p_spec), 1.0f);
					$if(branch <= 0.0f) {
						$continue;
					};
					auto transport = ite(at_exit, exit.weight, make_float3(1.0f));
					$if(at_exit) {
						cur_world = exit.world;
						cur_Ng = exit.geo_normal;
						cur_origin = sss_offset_origin(cur_world, cur_Ng);
						cur_V = exit.normal;
						surf.N = exit.normal;
						surf.base_color = make_float3(1.0f);
					};
					auto direct = lighting.evaluate_nee(surf, cur_world, cur_origin, cur_Ng, cur_V, can_continue, branch, rng);
					radiance += throughput * transport * direct;

					$if(can_continue & (site == continuation)) {
						sample = bsdf_sample(surf, cur_V, rng);
						sample.pdf *= branch;
						sample.weight *= transport / max(branch, 1e-8f);
						ray_origin = cur_origin;
						$if(dot(sample.L, cur_Ng) <= 0.0f) {
							auto transmission = (surf.model == kShadingTwoSidedFoliage) | (surf.model == kShadingHair);
							sample.valid = sample.valid & transmission;
							ray_origin = wachter_offset_origin(cur_world, -cur_Ng);
						};
					};
				};
				$if(can_continue & sample.valid) {
					throughput *= sample.weight;
					PathHit hit;
					$if(has_tlas) {
						hit = scene.walk_translucent(ray_origin, sample.L, 1e20f, false, has_transparent, def(false), rng, throughput, radiance);
					};
					$if(sample.is_specular) {
						spec_hit_sum += ite(hit.valid, min(hit.distance, 65504.0f), 65504.0f);
						spec_hit_weight += 1.0f;
					};
					$if(hit.valid) {
						accept_hit(hit, sample.L);
						has_indirect = !hit.surface.unlit;
					}
					$elif(has_sky) {
						auto mis = power_heuristic(sample.pdf, sky.sky_is_pdf(sample.L));
						radiance += throughput * sky.radiance(sample.L) * mis;
					};
				};
			};

			$if(has_indirect) {
				$for(bounce, 1u, max_bounces + 1u) {
					StandardParams surf;
					set_surface(surf);
					prepare_standard_only(surf, cur_V, dfg_lut, has_dfg);
					auto direct = lighting.evaluate_nee<false, true>(surf, cur_world, cur_origin, cur_Ng, cur_V, def(false), 1.0f, rng);
					radiance += throughput * direct;
					$if(bounce >= max_bounces) {
						$break;
					};

					auto sample = sample_standard_only(surf, cur_V, rng);
					$if(!sample.valid | (dot(sample.L, cur_Ng) <= 0.0f)) {
						$break;
					};
					throughput *= sample.weight;
					auto survival = clamp(max(throughput.x, max(throughput.y, throughput.z)), 0.05f, 0.95f);
					$if(random_f(rng) >= survival) {
						$break;
					};
					throughput /= survival;

					auto hit = scene.walk_translucent(cur_origin, sample.L, 1e20f, false, has_transparent, def(false), rng, throughput, radiance);
					$if(!hit.valid) {
						// Indirect NEE samples analytical lights only. The BSDF
						// is the sole sky strategy and carries full weight.
						$if(has_sky) {
							radiance += throughput * sky.radiance(sample.L);
						};
						$break;
					};
					accept_hit(hit, sample.L);
					$if(hit.surface.unlit) {
						$break;
					};
				};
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

		Float3 frame_color;
		if (p_single_sample) {
			emit_sample();
			frame_color = accum_frame;
		} else {
			$for(s_idx, spp) {
				emit_sample();
			};
			frame_color = accum_frame / cast<float>(spp);
		}
		auto spec_hit_out = ite(spec_hit_weight > 0.0f, spec_hit_sum / max(spec_hit_weight, 1.0f), 0.0f);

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

} // namespace luisa_pt
