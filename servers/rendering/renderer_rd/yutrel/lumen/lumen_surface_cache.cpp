/**************************************************************************/
/*  lumen_surface_cache.cpp                                             */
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

#include "lumen_surface_cache.h"

#include "lumen_scene.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_rt_scene.h"

namespace RendererSceneRenderImplementation {

namespace {

constexpr int CAPTURE_SIZE = LumenConstants::CAPTURE_SIZE;
constexpr RD::DataFormat BC_FORMATS[] = { RD::DATA_FORMAT_BC7_UNORM_BLOCK, RD::DATA_FORMAT_BC5_UNORM_BLOCK, RD::DATA_FORMAT_BC6H_UFLOAT_BLOCK };
constexpr uint32_t BC_USAGE = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
constexpr uint32_t DEPTH_USAGE = BC_USAGE | RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT;

bool supports_compression(RD *p_rd) {
	for (RD::DataFormat format : BC_FORMATS) {
		if (!p_rd->texture_is_format_supported_for_usage(format, BC_USAGE)) {
			return false;
		}
	}
	return p_rd->texture_is_format_supported_for_usage(RD::DATA_FORMAT_R16_UNORM, DEPTH_USAGE) &&
			p_rd->texture_is_format_supported_for_usage(RD::DATA_FORMAT_R32G32B32A32_UINT, RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT);
}

Projection page_projection(const LumenCardOBB &p_world, const Vector4 &p_uv) {
	const Vector3 &e = p_world.extent;
	const real_t cx = (p_uv.x + p_uv.z - 1) * e.x;
	const real_t cy = (1 - p_uv.y - p_uv.w) * e.y;
	const Basis basis(p_world.axis_x, p_world.axis_y, p_world.axis_z);
	const Transform3D camera(basis, p_world.origin + basis.xform(Vector3(cx, cy, e.z)));
	const Vector2 half_extents(e.x * (p_uv.z - p_uv.x), e.y * (p_uv.w - p_uv.y));
	return YutrelOffscreenCaptureBatch::build_ortho_view_projection(camera, half_extents, 0, 2 * e.z, true);
}

} // namespace

void LumenSurfaceCache::Atlas::clear() {
	RD *rd = RD::get_singleton();
	if (framebuffer.is_valid()) {
		rd->free_rid(framebuffer);
		framebuffer = RID();
	}
	if (depth_framebuffer.is_valid()) {
		rd->free_rid(depth_framebuffer);
		depth_framebuffer = RID();
	}
	for (RID &layer : layers) {
		if (layer.is_valid()) {
			rd->free_rid(layer);
			layer = RID();
		}
	}
}

bool LumenSurfaceCache::Atlas::create(int p_size, bool p_physical, bool p_compressed) {
	const YutrelScopedLabel label("Lumen Surface Cache Atlas Init");
	clear();
	constexpr RD::DataFormat material_formats[LAYER_COUNT] = { RD::DATA_FORMAT_R8G8B8A8_UNORM, RD::DATA_FORMAT_R8G8_UNORM, RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32, RD::DATA_FORMAT_R16_UNORM };
	constexpr RD::DataFormat capture_formats[LAYER_COUNT] = { RD::DATA_FORMAT_R8G8B8A8_UNORM, RD::DATA_FORMAT_R8G8B8A8_UNORM, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, RD::DATA_FORMAT_D32_SFLOAT };
	const char *names[LAYER_COUNT] = { "Albedo", "Normal", "Emissive", "Depth" };
	const Color clears[LAYER_COUNT] = { Color(0, 0, 0, 0), Color(0.5f, 0.5f, 0, 0), Color(0, 0, 0, 0), Color(1, 0, 0, 0) };
	RD *rd = RD::get_singleton();
	Vector<RID> attachments;
	for (int i = 0; i < LAYER_COUNT; ++i) {
		RD::TextureFormat format;
		format.width = format.height = p_size;
		format.format = p_physical ? material_formats[i] : capture_formats[i];
		format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | ((!p_physical && i == DEPTH) ? RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT);
		const bool bc_layer = p_physical && p_compressed && i != DEPTH;
		if (bc_layer) {
			format.format = BC_FORMATS[i];
			format.usage_bits = BC_USAGE;
		} else if (p_physical) {
			format.usage_bits |= RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
			if (!p_compressed && rd->texture_is_format_supported_for_usage(format.format, format.usage_bits | RD::TEXTURE_USAGE_STORAGE_BIT)) {
				format.usage_bits |= RD::TEXTURE_USAGE_STORAGE_BIT;
			}
		}
		layers[i] = rd->texture_create(format, {});
		if (layers[i].is_null()) {
			clear();
			return false;
		}
		rd->set_resource_name(layers[i], String(p_physical ? "Lumen Surface Cache " : "Lumen Capture ") + names[i]);
		if (p_physical && !bc_layer && rd->texture_clear(layers[i], clears[i], 0, 1, 0, 1) != OK) {
			clear();
			return false;
		}
		if (!bc_layer) {
			attachments.push_back(layers[i]);
		}
	}
	RID &target = p_compressed ? depth_framebuffer : framebuffer;
	target = rd->framebuffer_create(attachments);
	return target.is_valid();
}

bool LumenSurfaceCache::resample_cards(const LocalVector<ResampleRect> &p_rects, const LumenScene &p_scene) {
	if (p_rects.is_empty()) {
		return true;
	}
	if (refresh_shader(resample_shader, "lumen/lumen_card_resample.slang", false, {}, 0)) {
		RD::PipelineDepthStencilState depth;
		// Vulkan disables depth writes when depthTestEnable is false.
		depth.enable_depth_test = true;
		depth.enable_depth_write = true;
		depth.depth_compare_operator = RD::COMPARE_OP_ALWAYS;
		resample_pipeline.setup(resample_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, depth, RD::PipelineColorBlendState::create_disabled(3));
	}
	RD *rd = RD::get_singleton();
	const RID shader = resample_shader.get_shader();
	ERR_FAIL_COND_V(shader.is_null() || !resample_buffer.upload(p_rects, "Lumen Resample Rects"), false);
	const RID pipeline = resample_pipeline.get_render_pipeline(RD::INVALID_FORMAT_ID, rd->framebuffer_get_format(staging.framebuffer));
	ERR_FAIL_COND_V(pipeline.is_null(), false);
	const RID sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RD::Uniform uniforms[9] = {
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, resample_buffer.get_buffer()),
		RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, p_scene.get_uniform_buffer()),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_scene.get_card_buffer()),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_scene.get_table_buffer()),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, physical.layers[ALBEDO]),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, physical.layers[NORMAL]),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, physical.layers[EMISSIVE]),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, physical.layers[DEPTH]),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 8, sampler),
	};
	const YutrelScopedLabel label("Lumen Card Resample");
	const RD::DrawListID list = rd->draw_list_begin(staging.framebuffer);
	ERR_FAIL_COND_V(list == RD::INVALID_ID, false);
	rd->draw_list_bind_render_pipeline(list, pipeline);
	rd->draw_list_push_descriptors(list, uniforms, 0);
	rd->draw_list_draw(list, false, p_rects.size(), 6);
	rd->draw_list_end();
	return true;
}

bool LumenSurfaceCache::copy_material(uint32_t p_count) {
	YutrelShaderProgram &copy = compressed ? depth_copy_shader : copy_shader;
	PipelineCacheRD &cache = compressed ? depth_copy_pipeline : copy_pipeline;
	if (refresh_shader(copy, compressed ? "lumen/lumen_card_copy_depth.slang" : "lumen/lumen_card_copy.slang", false, {}, 0)) {
		cache.setup(copy.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, RD::PipelineColorBlendState::create_disabled(compressed ? 1 : LAYER_COUNT));
	}
	RD *rd = RD::get_singleton();
	const RID shader = copy.get_shader();
	ERR_FAIL_COND_V(shader.is_null(), false);
	const RID framebuffer = compressed ? physical.depth_framebuffer : physical.framebuffer;
	const RID pipeline = cache.get_render_pipeline(RD::INVALID_FORMAT_ID, rd->framebuffer_get_format(framebuffer));
	ERR_FAIL_COND_V(pipeline.is_null(), false);
	const RD::Uniform uniforms[5] = {
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, rect_buffer.get_buffer()),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, staging.layers[ALBEDO]),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, staging.layers[NORMAL]),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, staging.layers[EMISSIVE]),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, staging.layers[DEPTH]),
	};
	const YutrelScopedLabel label(compressed ? Span<char>("Lumen Card Copy Depth") : Span<char>("Lumen Card Copy Material"));
	const RD::DrawListID list = rd->draw_list_begin(framebuffer);
	ERR_FAIL_COND_V(list == RD::INVALID_ID, false);
	rd->draw_list_bind_render_pipeline(list, pipeline);
	rd->draw_list_push_descriptors(list, uniforms, 0);
	const float inv_size = 1.0f / atlas_size;
	rd->draw_list_set_push_constant(list, &inv_size, sizeof(inv_size));
	rd->draw_list_draw(list, false, p_count, 6);
	rd->draw_list_end();
	return true;
}

bool LumenSurfaceCache::compress_material(const LocalVector<CardCopyRect> &p_rects, bool p_clear) {
	if (!compress_shader.prepare("lumen/lumen_card_compress.slang", nullptr, 0)) {
		return false;
	}
	RD *rd = RD::get_singleton();
	if (temp_compressed.is_null()) {
		RD::TextureFormat format;
		format.width = format.height = CAPTURE_SIZE / 4;
		format.format = RD::DATA_FORMAT_R32G32B32A32_UINT;
		format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT;
		temp_compressed = rd->texture_create(format, {});
		ERR_FAIL_COND_V(temp_compressed.is_null(), false);
		rd->set_resource_name(temp_compressed, "Lumen Compressed Capture Blocks");
	}
	const RD::Uniform uniforms[6] = {
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, rect_buffer.get_buffer()),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, staging.layers[ALBEDO]),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, staging.layers[NORMAL]),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, staging.layers[EMISSIVE]),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, staging.layers[DEPTH]),
		RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 5, temp_compressed),
	};
	Size2i max_size;
	for (const auto &rect : p_rects) {
		max_size = max_size.max(Size2i(rect.size[0], rect.size[1]));
	}
	// Build non-overlapping destination copy batches once; all 3 BC layers share identical atlas rects.
	// Submitting a single multi-region vkCmdCopyImage per layer collapses ~900 copies + ~882 RDG barriers down to 3.
	struct CopyBatch {
		LocalVector<RDD::TextureCopyRegion> regions;
		LocalVector<Rect2i> dst_texel_rects;
	};
	LocalVector<CopyBatch> copy_batches;
	auto append_region = [&](const Vector3i &p_src_offset, const Vector3i &p_dst_offset, const Vector3i &p_size, const Rect2i &p_dst_texel_rect) {
		if (copy_batches.is_empty()) {
			copy_batches.push_back({});
		} else {
			const LocalVector<Rect2i> &existing = copy_batches[copy_batches.size() - 1].dst_texel_rects;
			bool overlaps = false;
			for (const Rect2i &r : existing) {
				if (r.intersects(p_dst_texel_rect)) {
					overlaps = true;
					break;
				}
			}
			if (overlaps) {
				copy_batches.push_back({});
			}
		}
		RDD::TextureCopyRegion region;
		region.src_subresources.mipmap = 0;
		region.src_subresources.base_layer = 0;
		region.src_subresources.layer_count = 1;
		region.src_offset = p_src_offset;
		region.dst_subresources.mipmap = 0;
		region.dst_subresources.base_layer = 0;
		region.dst_subresources.layer_count = 1;
		region.dst_offset = p_dst_offset;
		region.size = p_size;
		CopyBatch &copy_batch = copy_batches[copy_batches.size() - 1];
		copy_batch.regions.push_back(region);
		copy_batch.dst_texel_rects.push_back(p_dst_texel_rect);
	};
	if (p_clear) {
		for (int y = 0; y < atlas_size; y += CAPTURE_SIZE) {
			for (int x = 0; x < atlas_size; x += CAPTURE_SIZE) {
				const int w = MIN(CAPTURE_SIZE, atlas_size - x);
				const int h = MIN(CAPTURE_SIZE, atlas_size - y);
				append_region(Vector3i(0, 0, 0), Vector3i(x, y, 0), Vector3i(w / 4, h / 4, 1), Rect2i(x, y, w, h));
			}
		}
	} else {
		for (const auto &rect : p_rects) {
			append_region(Vector3i(rect.src[0] / 4, rect.src[1] / 4, 0),
					Vector3i(rect.dst[0], rect.dst[1], 0),
					Vector3i(rect.size[0] / 4, rect.size[1] / 4, 1),
					Rect2i(rect.dst[0], rect.dst[1], rect.size[0], rect.size[1]));
		}
	}

	for (uint32_t layer = ALBEDO; layer <= EMISSIVE; ++layer) {
		const YutrelScopedLabel label("Lumen Card Compress");
		const uint32_t params[] = { layer, uint32_t(p_clear) };
		const RD::ComputeListID list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, compress_shader.pipeline);
		rd->compute_list_push_descriptors(list, uniforms, 0);
		rd->compute_list_set_push_constant(list, params, sizeof(params));
		rd->compute_list_dispatch(list, (max_size.x + 31) / 32, (max_size.y + 31) / 32, p_rects.size());
		rd->compute_list_end();

		const YutrelScopedLabel copy_label(p_clear ? Span<char>("Lumen Card Clear BC Atlas") : Span<char>("Lumen Card Copy BC Blocks"));
		// VkImageCopy extent is in source texels. One UINT texel is one BC block.
		for (const CopyBatch &copy_batch : copy_batches) {
			if (rd->texture_copy_regions(temp_compressed, physical.layers[layer],
						VectorView<RDD::TextureCopyRegion>(copy_batch.regions.ptr(), copy_batch.regions.size())) != OK) {
				return false;
			}
		}
	}
	return true;
}

void LumenSurfaceCache::free_lighting() {
	for (RID *rid : { &direct_lighting, &indirect_lighting, &final_lighting, &tile_history, &radiosity_num_frames,
			&capture_direct, &capture_indirect, &capture_history, &capture_radiosity_frames }) {
		if (rid->is_valid()) {
			RD::get_singleton()->free_rid(*rid);
			*rid = RID();
		}
	}
}

bool LumenSurfaceCache::create_lighting() {
	const YutrelScopedLabel label("Lumen Surface Cache Lighting Init");
	free_lighting();
	RD *rd = RD::get_singleton();
	ERR_FAIL_COND_V_MSG(!rd->has_feature(RD::SUPPORTS_STORAGE_IMAGE_READ_WRITE_WITHOUT_FORMAT), false,
			"Yutrel Lumen requires shaderStorageImageReadWithoutFormat and shaderStorageImageWriteWithoutFormat.");
	RD::TextureFormat format;
	format.width = format.height = atlas_size;
	format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
	packed_lighting = rd->texture_is_format_supported_for_usage(RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32, format.usage_bits);
	// Direct lighting can be net-negative (negative Light3D) prior to final combine; keep it signed FP16.
	RD::TextureFormat direct_format = format;
	direct_format.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	direct_lighting = rd->texture_create(direct_format, {});
	ERR_FAIL_COND_V(direct_lighting.is_null() || rd->texture_clear(direct_lighting, Color(0, 0, 0, 0), 0, 1, 0, 1) != OK, false);
	format.format = packed_lighting ? RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32 : RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	for (RID *rid : { &indirect_lighting, &final_lighting }) {
		*rid = rd->texture_create(format, {});
		ERR_FAIL_COND_V(rid->is_null() || rd->texture_clear(*rid, Color(0, 0, 0, 0), 0, 1, 0, 1) != OK, false);
	}
	rd->set_resource_name(direct_lighting, "Lumen Direct Lighting Atlas");
	rd->set_resource_name(indirect_lighting, "Lumen Indirect Lighting Atlas");
	rd->set_resource_name(final_lighting, "Lumen Final Lighting Atlas");
	const uint32_t tiles = uint32_t(atlas_size) / LumenConstants::CARD_TILE_SIZE;
	constexpr uint32_t history_stride = LumenConstants::CARD_TILE_SHADOW_DOWNSAMPLE_DWORDS * sizeof(uint32_t);
	const uint32_t history_bytes = tiles * tiles * history_stride;
	tile_history = rd->storage_buffer_create(history_bytes);
	ERR_FAIL_COND_V(tile_history.is_null() || rd->buffer_clear(tile_history, 0, history_bytes) != OK, false);
	rd->set_resource_name(tile_history, "Lumen Tile Shadow Downsample Factor");
	direct_format.width = direct_format.height = CAPTURE_SIZE;
	direct_format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
	capture_direct = rd->texture_create(direct_format, {});
	format.width = format.height = CAPTURE_SIZE;
	format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
	capture_indirect = rd->texture_create(format, {});
	capture_history = rd->storage_buffer_create((CAPTURE_SIZE / 8) * (CAPTURE_SIZE / 8) * 32);
	format.width = format.height = tiles;
	format.usage_bits |= RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
	r8_frames = rd->texture_is_format_supported_for_usage(RD::DATA_FORMAT_R8_UNORM, format.usage_bits);
	format.format = r8_frames ? RD::DATA_FORMAT_R8_UNORM : RD::DATA_FORMAT_R16_SFLOAT;
	radiosity_num_frames = rd->texture_create(format, {});
	ERR_FAIL_COND_V(radiosity_num_frames.is_null() || rd->texture_clear(radiosity_num_frames, Color(0, 0, 0, 0), 0, 1, 0, 1) != OK, false);
	rd->set_resource_name(radiosity_num_frames, "Lumen Radiosity Frame Count");
	format.width = format.height = CAPTURE_SIZE / LumenConstants::CARD_TILE_SIZE;
	format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
	capture_radiosity_frames = rd->texture_create(format, {});
	ERR_FAIL_COND_V(capture_direct.is_null() || capture_indirect.is_null() || capture_history.is_null() || capture_radiosity_frames.is_null(), false);
	++lighting_generation;
	return true;
}

bool LumenSurfaceCache::clear_indirect_history() const {
	const YutrelScopedLabel label("Lumen Surface Cache Clear Indirect History");
	RD *rd = RD::get_singleton();
	for (RID atlas : { indirect_lighting, radiosity_num_frames }) {
		if (atlas.is_valid() && rd->texture_clear(atlas, Color(0, 0, 0, 0), 0, 1, 0, 1) != OK) {
			return false;
		}
	}
	return true;
}

bool LumenSurfaceCache::resample_lighting(const LocalVector<ResampleRect> &p_rects, const LumenScene &p_scene) {
	if (p_rects.is_empty()) {
		return true;
	}
	LocalVector<uint32_t> tiles;
	for (uint32_t i = 0; i < p_rects.size(); ++i) {
		const auto &rect = p_rects[i];
		for (uint32_t y = 0; y < uint32_t(rect.size[1]) / LumenConstants::CARD_TILE_SIZE; ++y) {
			for (uint32_t x = 0; x < uint32_t(rect.size[0]) / LumenConstants::CARD_TILE_SIZE; ++x) {
				tiles.push_back((i << 8) | (y << 4) | x);
			}
		}
	}
	ERR_FAIL_COND_V(!lighting_resample_buffer.upload(p_rects, "Lumen Lighting Resample Rects") ||
			!resample_tile_buffer.upload(tiles, "Lumen Lighting Resample Tiles") ||
			!history_resample.prepare("lumen/lumen_resample_lighting.slang", nullptr, 0), false);
	RD *rd = RD::get_singleton();
	const RID sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RD::Uniform uniforms[14] = {
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, lighting_resample_buffer.get_buffer()),
		RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, p_scene.get_uniform_buffer()),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_scene.get_card_buffer()),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_scene.get_table_buffer()),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, direct_lighting),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, tile_history),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 6, sampler),
		RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 7, capture_direct),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, capture_history),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, resample_tile_buffer.get_buffer()),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 10, indirect_lighting),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 11, radiosity_num_frames),
		RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 12, capture_indirect),
		RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 13, capture_radiosity_frames),
	};
	const YutrelScopedLabel label("Lumen Card Resample Lighting");
	const auto list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, history_resample.pipeline);
	rd->compute_list_push_descriptors(list, uniforms, 0);
	rd->compute_list_dispatch(list, tiles.size(), 1, 1);
	rd->compute_list_end();
	return true;
}

bool LumenSurfaceCache::copy_lighting(const LocalVector<CardCopyRect> &p_rects, float p_boost) {
	ERR_FAIL_COND_V(!lighting_copy.prepare("lumen/lumen_copy_lighting.slang", nullptr, 0), false);
	const RD::Uniform uniforms[12] = {
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, rect_buffer.get_buffer()),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, staging.layers[ALBEDO]),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, staging.layers[EMISSIVE]),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, capture_direct),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, capture_history),
		RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 5, direct_lighting),
		RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 6, final_lighting),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, tile_history),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 8, capture_indirect),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 9, capture_radiosity_frames),
		RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 10, indirect_lighting),
		RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 11, radiosity_num_frames),
	};
	struct Params {
		uint32_t width;
		float boost;
	} params = { uint32_t(atlas_size), p_boost };
	Size2i size;
	for (const auto &rect : p_rects) {
		size = size.max(Size2i(rect.size[0], rect.size[1]));
	}
	RD *rd = RD::get_singleton();
	const YutrelScopedLabel label("Lumen Card Copy Lighting");
	const auto list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, lighting_copy.pipeline);
	rd->compute_list_push_descriptors(list, uniforms, 0);
	rd->compute_list_set_push_constant(list, &params, sizeof(params));
	rd->compute_list_dispatch(list, size.x / 8, size.y / 8, p_rects.size());
	rd->compute_list_end();
	return true;
}

bool LumenSurfaceCache::capture_pages(const IndirectLightingInputs &p_inputs, LumenScene &r_scene) {
	const auto &captures = r_scene.get_captures();
	if (captures.is_empty()) {
		return true;
	}
	batch.clear();
	LocalVector<CardCopyRect> rects;
	LocalVector<ResampleRect> material_resamples;
	LocalVector<ResampleRect> lighting_resamples;
	const auto &instances = p_inputs.rt_scene.get_snapshot().instances;
	for (const auto &capture : captures) {
		const auto &page = r_scene.get_page(capture.page_index);
		const Rect2i &src = capture.capture_rect;
		const Rect2i &dst = page.allocation.phys_atlas_rect;
		rects.push_back({ { src.position.x, src.position.y }, { dst.position.x, dst.position.y }, { src.size.x, src.size.y }, 0, uint32_t(capture.resample_last_lighting) });
		const Vector4 &uv = page.card_uv_rect;
		if (capture.copy_card_index >= 0) {
			material_resamples.push_back({ { src.position.x, src.position.y }, { src.size.x, src.size.y },
					{ float(uv.x), float(uv.y), float(uv.z), float(uv.w) }, uint32_t(capture.copy_card_index), uint32_t(capture.copy_axis_x_flipped), {} });
		} else {
			const LumenCard &card = r_scene.get_card(page.card_index);
			const uint32_t view = batch.add_view(page_projection(card.world, page.card_uv_rect), src, false, capture.page_index, p_inputs.frame.frame_index);
			batch.add_instance(view, instances[card.instance_slot], *p_inputs.material_bridge);
		}
		if (capture.resample_last_lighting) {
			lighting_resamples.push_back({ { src.position.x, src.position.y }, { src.size.x, src.size.y },
					{ float(uv.x), float(uv.y), float(uv.z), float(uv.w) }, page.card_index, 0, {} });
		}
	}

	YutrelOffscreenCaptureBatch::Config config;
	config.pass_type = CustomPass::CARD;
	if (batch.has_draws() && !batch.prepare(config)) {
		return false;
	}
	const Vector<Color> clears = { Color(0, 0, 0, 0), Color(0.5f, 0.5f, 0, 0), Color(0, 0, 0, 0) };
	if (!batch.render(staging.framebuffer, RD::DRAW_CLEAR_ALL, clears, 0.0f, "Lumen Card Capture") || !resample_cards(material_resamples, r_scene)) {
		return false;
	}
	if (!resample_lighting(lighting_resamples, r_scene) || !rect_buffer.upload(rects, "Lumen Card Copy Rects") ||
			(compressed && !compress_material(rects, false)) || !copy_material(rects.size()) ||
			!copy_lighting(rects, 1.0f / MAX(1.0f, p_inputs.environment.lumen.diffuse_color_boost))) {
		return false;
	}
	for (const auto &capture : captures) {
		r_scene.mark_captured(capture.page_index);
	}
	return true;
}

bool LumenSurfaceCache::update_and_capture(const IndirectLightingInputs &p_inputs, LumenScene &r_scene) {
	if (staging.framebuffer.is_null() && !staging.create(CAPTURE_SIZE, false)) {
		return false;
	}
	const bool requested = p_inputs.environment.lumen.surface_cache_compress;
	if (atlas_size != r_scene.get_atlas_size() || (physical.framebuffer.is_null() && physical.depth_framebuffer.is_null()) || requested != compress_requested) {
		atlas_size = r_scene.get_atlas_size();
		compress_requested = requested;
		compressed = requested && supports_compression(RD::get_singleton());
		if (!physical.create(atlas_size, true, compressed) || !create_lighting()) {
			physical.clear();
			return false;
		}
		if (compressed) {
			const LocalVector<CardCopyRect> clear_rect = { { { 0, 0 }, { 0, 0 }, { CAPTURE_SIZE, CAPTURE_SIZE } } };
			if (!rect_buffer.upload(clear_rect, "Lumen Atlas Clear Rect") || !compress_material(clear_rect, true)) {
				physical.clear();
				return false;
			}
		}
	}
	if (!capture_pages(p_inputs, r_scene) || !r_scene.upload()) {
		return false;
	}
#ifdef DEV_ENABLED
	r_scene.log_stats(compressed);
#endif
	return true;
}

RID LumenSurfaceCache::get_lookup_uniform_set(RID p_shader, const LumenScene &p_scene, RID p_lighting_atlas, uint32_t p_set) const {
	ERR_FAIL_COND_V(p_shader.is_null() || p_lighting_atlas.is_null(), RID());
	const RID sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	return UniformSetCacheRD::get_singleton()->get_cache(p_shader, p_set,
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_scene.get_uniform_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_scene.get_mesh_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_scene.get_card_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_scene.get_page_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_scene.get_table_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_scene.get_instance_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, physical.layers[DEPTH]),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 7, sampler),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 8, p_lighting_atlas));
}

RID LumenSurfaceCache::get_read_uniform_set(RID p_shader, const LumenScene &p_scene, uint32_t p_set) const {
	ERR_FAIL_COND_V(p_shader.is_null() || final_lighting.is_null(), RID());
	const RID sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	return UniformSetCacheRD::get_singleton()->get_cache(p_shader, p_set,
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_scene.get_uniform_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_scene.get_mesh_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_scene.get_card_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_scene.get_page_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_scene.get_table_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_scene.get_instance_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, physical.layers[DEPTH]),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 7, sampler),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 8, final_lighting),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 9, physical.layers[ALBEDO]),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 10, physical.layers[NORMAL]),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 11, physical.layers[EMISSIVE]),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 12, direct_lighting),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 13, indirect_lighting));
}

LumenSurfaceCache::~LumenSurfaceCache() {
	free_lighting();
	if (temp_compressed.is_valid()) {
		RD::get_singleton()->free_rid(temp_compressed);
	}
}

} // namespace RendererSceneRenderImplementation
