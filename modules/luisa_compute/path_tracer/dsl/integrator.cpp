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
SssWalk sample_subsurface(const RTScene &scene, BufferVar<LcSubsurfaceProfile> &profiles, SurfaceParams &surf,
		Expr<float3> world, Expr<float3> view, const Var<LcPTParams> &params, Expr<bool> has_tlas, UInt &rng) noexcept {
	SssWalk walk;
	auto eye = surf.model == kShadingEye;
	$if(has_tlas & ((surf.model == kShadingSubsurfaceProfile) | eye) & (surf.p_spec < 1.0f)) {
		auto blend = ite(eye, 1.0f - saturate(surf.custom.z), burley_opacity_blend(surf.custom.w));
		$if(blend > 0.0f) {
			auto scatter = random_f(rng) < blend;
			// The iris caustic was prepared with the continuous mask. Select
			// iris or sclera once, including when a sclera probe finds an open
			// sheet. The corneal GGX lobe is independent of this decision.
			$if(eye) {
				surf.custom.z = ite(scatter, 0.0f, 1.0f);
			};
			$if(scatter) {
				auto id = cast<uint>(round(saturate(ite(eye, surf.aux, surf.custom.x)) * 255.0f));
				auto profile = profiles.read(id);
				// Bracket the raster depth, including orthographic quantization.
				auto scale = max(length(world), length(world - params.camera_position.xyz()));
				auto depth_span = length(make_float3(params.inv_vp0.z, params.inv_vp1.z, params.inv_vp2.z));
				auto tolerance = max(max(5e-5f, scale * 2e-6f), ite(params.camera_forward.w != 0.0f, depth_span * 1.1920929e-7f, 0.0f));
				walk = sss_random_walk(scene, profile, surf.base_color, world, view, tolerance, rng);
				auto diffuse = ite(eye, 1.0f, 1.0f - surf.metallic) * saturate(1.0f - surf.specular_albedo);
				walk.diffuse.weight *= diffuse;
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
							  ImageFloat subsurface_diffuse,
							  ImageFloat specular_hit_dist,
							  ImageFloat accum_img,
							  ImageFloat area_light_atlas,
							  ImageFloat gbuffer_d,
							  ImageFloat dfg_lut,
							  BufferVar<LcSubsurfaceProfile> sss_profiles,
							  BufferFloat sky_cdf,
							  ImageFloat blue_noise,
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
		auto has_sss_diffuse = (bitflags & 128u) != 0u;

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
		Float3 accum_sss = make_float3(0.0f);
		Float sss_coverage = 0.0f;
		Float spec_hit_sum = 0.0f;
		Float spec_hit_weight = 0.0f;

		auto emit_sample = [&](Expr<uint> sample_index) noexcept {
			PrimarySampler sampler{ blue_noise, pixel, frame_seed * spp + sample_index, (bitflags & 64u) != 0u };
			const PrimarySampler *primary = p_progressive ? nullptr : &sampler;
			Float3 radiance = make_float3(0.0f);
			Float3 sss_radiance = make_float3(0.0f);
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
			auto accept_hit = [&](const PathHit &hit, Expr<float3> incident, Float3 &path_radiance) noexcept {
				const auto &sh = hit.surface;
				path_radiance += throughput * ite(sh.unlit, sh.emissive + sh.base, sh.emissive);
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
					accept_hit(hit, cam_dir, radiance);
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
			BSDFSample continuation;
			BSDFSample reflection;
			Float3 continuation_origin = cur_origin;
			Float3 reflection_origin = cur_origin;
			Bool has_diffuse = false;
			$if(alive) {
				SurfaceParams surf;
				set_surface(surf);
				surf.model = ite(hit_trans_primary, kShadingStandard, shading_model);
				$if(surf.model != kShadingStandard) {
					surf.aux = gb_b.w;
					surf.custom = gbuffer_d.read(pixel);
				};
				prepare_bsdf(surf, cur_V, dfg_lut, has_dfg);
				auto can_continue = max_bounces >= 1u;
				auto shade_site = [&](Expr<uint> site, Expr<float> branch, Expr<bool> selected, Expr<float2> rates) noexcept {
					auto direct = lighting.evaluate_nee(surf, cur_world, cur_origin, cur_Ng, cur_V, can_continue, branch, rng, primary, site);
					radiance += throughput * direct.scene_color;
					if (!p_progressive) {
						sss_radiance += throughput * direct.sss_diffuse;
					}

					auto sample_ray = [&](Expr<bool> specular) noexcept {
						Float3 xi;
						if (p_progressive) {
							auto choice = random_f(rng);
							auto u = sample_pair(rng, nullptr, 0u);
							xi = make_float3(u, choice);
						} else {
							xi = sampler.next3(rng, ite(specular, 4u, 5u));
						}
						auto sample = bsdf_sample(surf, cur_V, xi, !p_progressive, specular);
						sample.pdf *= branch;
						sample.weight /= max(branch, 1e-8f);
						Float3 origin = cur_origin;
						$if(dot(sample.L, cur_Ng) <= 0.0f) {
							auto transmission = (surf.model == kShadingTwoSidedFoliage) | (surf.model == kShadingHair);
							sample.valid = sample.valid & transmission;
							origin = wachter_offset_origin(cur_world, -cur_Ng);
						};
						$if(specular) {
							// A rejected VNDF sample is a zero-radiance event. Use
							// its ray slot for a geometric reflection distance so
							// RR still gets a measured guide at grazing angles.
							$if(!sample.valid) {
								sample.L = reflect(-cur_V, cur_Ng);
								sample.weight = make_float3(0.0f);
								sample.valid = true;
								origin = cur_origin;
							};
							reflection = sample;
							reflection_origin = origin;
						}
						$else {
							continuation = sample;
							continuation_origin = origin;
						};
					};
					$if(can_continue) {
						if (p_progressive) {
							$if(selected) {
								sample_ray(def(false));
							};
						} else {
							auto specular = rates.x > 0.0f;
							auto diffuse = rates.y > 0.0f;
							auto count = ite(specular, 1u, 0u) + ite(diffuse, 1u, 0u);
							$for(i, count) {
								sample_ray(specular & (i == 0u));
							};
						}
					};
				};

				if (p_progressive) {
					// Only the progressive kernel emits volume queries. Keep both
					// NEE sites and the original one-path mixture for the walk.
					auto walk = sample_subsurface(scene, sss_profiles, surf, cur_world, cur_V, params, has_tlas, rng);
					auto has_exit = walk.valid & any(walk.diffuse.weight > 0.0f);
					Float entry_probability = 1.0f;
					UInt selected = 0u;
					$if(walk.valid) {
						surf.diffuse = make_float3(0.0f);
						entry_probability = surf.p_spec;
						surf.p_spec = 1.0f;
						$if(can_continue) {
							selected = ite(random_f(rng) < entry_probability, 0u, 1u);
						};
					};
					auto rates = prepare_proposals(surf, false);
					$for(site, ite(has_exit, 2u, 1u)) {
						auto at_exit = site != 0u;
						auto branch = ite(at_exit, 1.0f - entry_probability, entry_probability);
						$if(branch <= 0.0f) {
							$continue;
						};
						surf.diffuse_only = at_exit;
						$if(at_exit) {
							cur_world = walk.diffuse.world;
							cur_Ng = walk.diffuse.geo_normal;
							cur_origin = sss_offset_origin(cur_world, cur_Ng);
							surf.N = walk.diffuse.normal;
							surf.base_color = walk.diffuse.weight;
						};
						shade_site(site, branch, site == selected, rates);
					};
				} else {
					auto skin = (surf.model == kShadingSubsurfaceProfile) & (burley_opacity_blend(surf.custom.w) > 0.0f);
					auto sclera = (surf.model == kShadingEye) & (1.0f - saturate(surf.custom.z) > 0.0f);
					surf.split_sss = has_sss_diffuse & (skin | sclera);
					sss_coverage += ite(surf.split_sss, 1.0f, 0.0f);
					auto rates = prepare_proposals(surf, true);
					has_diffuse = rates.y > 0.0f;
					shade_site(0u, 1.0f, true, rates);
				}
			};

			// Share traversal, hit shading and roulette between the rays.
			// Only the compact ray records live across the loop.
			// On mixed materials only diffuse carries the deeper chain. Pure
			// specular surfaces retain the full bounce budget.
			Float3 camera_weight = throughput;
			auto trace_path = [&](Expr<bool> specular, Float3 &path_radiance) noexcept {
				auto sample = continuation;
				Float3 origin = continuation_origin;
				if (!p_progressive) {
					$if(specular) {
						sample = reflection;
						origin = reflection_origin;
					};
				}
				throughput = camera_weight * sample.weight;
				auto limit = ite(specular & has_diffuse, 1u, max_bounces);
				$for(bounce, 1u, limit + 1u) {
					PathHit hit;
					$if(has_tlas) {
						hit = scene.walk_translucent(origin, sample.L, 1e20f, false, has_transparent, def(false), rng, throughput, path_radiance);
					};
					$if((bounce == 1u) & sample.is_specular) {
						auto dist = hit.distance;
						auto finite = !luisa::compute::dsl::isnan(dist) & !luisa::compute::dsl::isinf(dist);
						spec_hit_sum += ite(hit.valid & finite, clamp(dist, 0.0f, 65504.0f), 65504.0f);
						spec_hit_weight += 1.0f;
					};
					$if(!hit.valid) {
						$if(has_sky) {
							// The BSDF is the only sky strategy after bounce one.
							Float mis = 1.0f;
							$if(bounce == 1u) {
								mis = power_heuristic(sample.pdf, sky.sky_is_pdf(sample.L));
							};
							path_radiance += throughput * sky.radiance(sample.L) * mis;
						};
						$break;
					};
					accept_hit(hit, sample.L, path_radiance);
					$if(hit.surface.unlit | !any(throughput > 0.0f)) {
						$break;
					};

					StandardParams surf;
					set_surface(surf);
					prepare_standard_only(surf, cur_V, dfg_lut, has_dfg);
					auto direct = lighting.evaluate_nee<false, true>(surf, cur_world, cur_origin, cur_Ng, cur_V, def(false), 1.0f, rng);
					path_radiance += throughput * direct.scene_color;
					$if(bounce >= limit) {
						$break;
					};

					auto next = sample_standard_only(surf, cur_V, rng);
					$if(!next.valid | (dot(next.L, cur_Ng) <= 0.0f)) {
						$break;
					};
					throughput *= next.weight;
					auto survival = clamp(max(throughput.x, max(throughput.y, throughput.z)), 0.05f, 0.95f);
					$if(random_f(rng) >= survival) {
						$break;
					};
					throughput /= survival;
					origin = cur_origin;
					sample.L = next.L;
				};
			};
			if (p_progressive) {
				$if(continuation.valid) {
					trace_path(def(false), radiance);
				};
			} else {
				$for(path, ite(reflection.valid, 2u, 1u)) {
					$if((path == 0u) & !continuation.valid) {
						$continue;
					};
					Float3 path_radiance = make_float3(0.0f);
					trace_path(path != 0u, path_radiance);
					auto share = ite(path == 0u, continuation.sss_fraction, 0.0f);
					sss_radiance += path_radiance * share;
					radiance += path_radiance * (1.0f - share);
				};
			}

			// Clamp the combined sample once. Keep subtractive camera layers
			// out of the filter unless they extinguish the diffuse itself.
			radiance = sanitize_finite(radiance);
			if (!p_progressive) {
				sss_radiance = max(sanitize_finite(sss_radiance) + min(radiance, make_float3(0.0f)), make_float3(0.0f));
			}
			radiance = max(radiance, make_float3(0.0f));
			$if(firefly_clamp > 0.0f) {
				auto total = radiance + sss_radiance;
				auto max_c = max(total.x, max(total.y, total.z));
				$if(max_c > firefly_clamp) {
					radiance *= firefly_clamp / max_c;
					sss_radiance *= firefly_clamp / max_c;
				};
			};
			accum_frame += radiance;
			accum_sss += sss_radiance;
		};

		Float3 frame_color;
		if (p_single_sample) {
			emit_sample(0u);
			frame_color = accum_frame;
		} else {
			$for(s_idx, spp) {
				emit_sample(s_idx);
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
		if (!p_progressive) {
			$if(sss_coverage > 0.0f) {
				// BSDF transport includes A and (1 - E_spec). Remove just
				// sqrt(A) here for Burley to restore after convolution.
				auto albedo = primary_base_color * ite(shading_model == kShadingEye, 1.0f, 1.0f - primary_metallic);
				auto post = sqrt(max(albedo, make_float3(0.0f)));
				auto encoded = accum_sss / ite(post > 0.0f, post, make_float3(1.0f));
				auto average = make_float4(encoded, sss_coverage) / cast<float>(spp);
				subsurface_diffuse.write(pixel, clamp(average, make_float4(0.0f), make_float4(65504.0f)));
			};
		}
		specular_hit_dist.write(tid, make_float4(clamp(spec_hit_out, 0.0f, 65504.0f), 0.0f, 0.0f, 0.0f));
	};

	return p_device.compile(kernel);
}

} // namespace luisa_pt
