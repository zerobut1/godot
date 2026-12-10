__exported import common;
__exported import gbuffer;
__exported import lumen_common;

public struct LumenScreenProbeUniforms
{
	public uint2 viewport_origin, viewport_size;
	public uint2 view_size, atlas_size;
	public uint downsample_factor, tracing_oct_res, gather_oct_res, gather_oct_res_with_border;
	public uint num_uniform, max_adaptive, frame_index_mod8, ray_dir_frame_index;
	public float max_trace_distance, sky_light_leaking;
	public uint rc_enabled, probe_history_valid;
	public float2 hzb_uv_factor, hzb_inv_uv_factor;
	public float2 hzb_base_texel_size;
	public float depth_thickness_scale;
	public uint padding;
	public float3 sky_params;
	public float sky_prefilter_max_mip;
	public float3 quantization_error;
	public float padding2;
	public uint state_frame_index, temporal_history_valid;
	public float full_res_jitter_width, spatial_filter_max_angle;
	public float2 sample_radiance_atlas_uv_mul, sample_radiance_probe_uv_mul;
	public float2 sample_radiance_probe_uv_add;
	public float max_frames_accumulated, inv_fraction_moving;
	public float3 prev_camera_forward;
	public float max_fast_update_amount;
	public uint srao_enabled, srao_history_valid, srao_apply_during_integration;
	public float srao_neighborhood_clamp_scale;
	public uint2 srao_size;
	public uint srao_downsample_factor, padding3;
};

[[vk::binding(0)]] public ConstantBuffer<LumenScreenProbeUniforms> sp;
[[vk::binding(1)]] public ConstantBuffer<FrameData> frame;
[[vk::binding(2)]] public Texture2D<uint> probe_depth;
[[vk::binding(3)]] public Texture2D<float4> probe_position;
[[vk::binding(4)]] public Texture2D<float2> probe_normal;
[[vk::binding(5)]] [[vk::image_format("r16ui")]] public Texture2D<uint> probe_speed;
[[vk::binding(6)]] public StructuredBuffer<uint> num_adaptive;
[[vk::binding(7)]] public StructuredBuffer<uint> adaptive_data;
[[vk::binding(8)]] [[vk::image_format("r16ui")]] public Texture2D<uint> ray_infos;
[[vk::binding(9)]] public Texture2D<float> scene_depth;
[[vk::binding(10)]] public Texture2D<float4> gbuffer_c;
[[vk::binding(11)]] public Texture2D<float4> gbuffer_b;
[[vk::binding(12)]] public Texture2D<float4> velocity;

public float2 hammersley16(uint index, uint count, uint2 seed)
{
	return float2(frac(float(index) / count + seed.x / 65536.0), ((reversebits(index) >> 16) ^ seed.y) / 65536.0);
}

public uint2 get_screen_tile_jitter(uint temporal_index)
{
	return lumen_screen_tile_jitter(temporal_index, sp.downsample_factor);
}

public uint encode_screen_probe_data(uint2 pixel) { return (pixel.x & 0xffffu) | ((pixel.y & 0xffffu) << 16); }
public uint2 decode_screen_probe_data(uint data) { return uint2(data & 0xffffu, data >> 16); }

public uint encode_screen_probe_speed(float speed, bool foliage, bool hair)
{
	return (f32tof16(speed) & 0x7ffeu) | (foliage ? 0x8000u : 0u) | uint(hair);
}
public float decode_screen_probe_speed(uint data) { return f16tof32(data & 0x7ffeu); }
public bool decode_screen_probe_is_foliage(uint data) { return (data & 0x8000u) != 0u; }
public bool decode_screen_probe_is_hair(uint data) { return (data & 1u) != 0u; }

public uint encode_screen_probe_trace_texel(uint index, uint2 coord)
{
	return (index & 0xfffffu) | ((coord.x & 31u) << 20) | ((coord.y & 31u) << 25);
}
public void decode_screen_probe_trace_texel(uint data, out uint index, out uint2 coord)
{
	index = data & 0xfffffu;
	coord = uint2(data >> 20, data >> 25) & 31u;
}

public uint encode_probe_ray_distance(float distance, bool hit, bool moving, bool reached_cache)
{
	return (asuint(max(distance, 0.0)) & 0x7ffffffcu) | uint(hit) | (uint(moving) << 1) | (uint(reached_cache) << 31);
}
// Reserve zero for a gather texel that received no rays. Both storage formats
// round-trip that sentinel, including when the minimum valid distance is zero.
public float encode_probe_hit_distance_for_filtering(float d)
{
	return d < 0.0 ? 0.0 : sqrt(saturate(d / SPG_PROBE_MAX_HIT_DISTANCE_M)) * (254.0 / 255.0) + 1.0 / 255.0;
}
public float decode_probe_hit_distance_for_filtering(float e)
{
	float t = saturate((e - 1.0 / 255.0) * (255.0 / 254.0));
	return e < 0.5 / 255.0 ? -1.0 : t * t * SPG_PROBE_MAX_HIT_DISTANCE_M;
}
public struct ProbeRayDistance { public float distance; public bool hit, moving, reached_cache; };
public ProbeRayDistance decode_probe_ray_distance(uint data)
{
	ProbeRayDistance result = { asfloat(data & 0x7ffffffcu), (data & 1u) != 0, (data & 2u) != 0, (data >> 31) != 0 };
	return result;
}
public uint pack_ray_info(uint2 coord, uint level) { return (coord.x & 63u) | ((coord.y & 63u) << 6) | ((level & 15u) << 12); }
public void unpack_ray_info(uint data, out uint2 coord, out uint level)
{
	coord = uint2(data, data >> 6) & 63u;
	level = (data >> 12) & 15u;
}

public uint probe_count() { return sp.num_uniform + min(num_adaptive[0], sp.max_adaptive); }
public uint probe_index(uint2 atlas) { return atlas.y * sp.view_size.x + atlas.x; }
public uint2 atlas_coord(uint index) { return uint2(index % sp.view_size.x, index / sp.view_size.x); }
public bool active_probe(uint2 atlas) { return atlas.x < sp.view_size.x && probe_index(atlas) < probe_count(); }

// Packed positions include the viewport origin, as in UE's ViewRectMin convention.
// All screen-pixel helpers below return viewport-local coordinates.
public uint2 probe_pixel(uint index)
{
	if (index >= sp.num_uniform)
		return decode_screen_probe_data(adaptive_data[index - sp.num_uniform]) - sp.viewport_origin;
	return atlas_coord(index) * sp.downsample_factor + get_screen_tile_jitter(sp.frame_index_mod8);
}
public uint2 screen_tile(uint2 pixel)
{
	int2 offset = int2(pixel) - int2(get_screen_tile_jitter(sp.frame_index_mod8)) + int(sp.downsample_factor >> 1u);
	return uint2(clamp(offset / int(sp.downsample_factor), int2(0), int2(sp.view_size) - 1));
}
public float2 probe_screen_uv(uint index)
{
	return (min(probe_pixel(index), sp.viewport_size - 1u) + 0.5) / float2(sp.viewport_size);
}
public uint2 adaptive_list_coord(uint2 tile, uint slot)
{
	return tile + uint2(slot % sp.downsample_factor, slot / sp.downsample_factor) * sp.view_size;
}
public int2 adaptive_sample_coord(uint2 tile, uint sample_index)
{
	uint2 seed = rand3d_pcg16(uint3(tile, sp.frame_index_mod8)).xy;
	int2 offset = int2(min(hammersley16(sample_index, 8, seed) * sp.downsample_factor, float(sp.downsample_factor - 1u)));
	return int2(tile * sp.downsample_factor + get_screen_tile_jitter(sp.frame_index_mod8)) - int(sp.downsample_factor >> 1u) + offset;
}
public float2 get_probe_texel_center(uint2 tile, Texture2D<float4> stbn)
{
	return sample_blue_noise_vec2(stbn, tile, sp.ray_dir_frame_index);
}
public float2 get_probe_texel_center(uint2 tile)
{
	return hammersley16(sp.ray_dir_frame_index, 8, rand3d_pcg16(uint3(tile, 0)).xy);
}
public float2 get_probe_tracing_uv(uint ray_info, float2 center, out float cone_half_angle, out uint trace_resolution)
{
	uint2 coord;
	uint level;
	unpack_ray_info(ray_info, coord, level);
	trace_resolution = (sp.tracing_oct_res * 2u) >> level;
	float inv_res = 1.0 / float(trace_resolution);
	cone_half_angle = acos_fast(1.0 - inv_res * inv_res);
	return (coord + center) * inv_res;
}
public float2 get_probe_tracing_uv(uint ray_info, float2 center, out float cone_half_angle)
{
	uint trace_resolution;
	return get_probe_tracing_uv(ray_info, center, cone_half_angle, trace_resolution);
}
public float get_screen_probe_depth(uint2 coord, Texture2D<uint> depth_texture) { return asfloat(depth_texture.Load(int3(coord, 0))); }
public float3 get_screen_probe_normal(uint2 coord) { return unpack_octahedral_normal(probe_normal.Load(int3(coord, 0))); }
public bool is_trace_moving(uint2 atlas, float scene_z, float3 hit_velocity)
{
	return abs(decode_screen_probe_speed(probe_speed.Load(int3(atlas, 0))) - length(hit_velocity)) / max(scene_z, 1.0) > 0.005;
}
public float3 world_from_uv(float2 uv, float device_z)
{
	return reconstruct_world_position(sp.viewport_origin + uv * sp.viewport_size, device_z, frame);
}
public float view_depth(float3 position) { return dot(frame.camera_position.xyz - position, frame.camera_forward.xyz); }
public float2 previous_uv(float2 uv, float3 motion) { return uv + motion.xy + (frame.prev_jitter_uv - frame.jitter_uv); }

public struct ProbeMaterial { public float3 normal, position; public float scene_z, device_z; public bool valid, is_hair, is_foliage; };
public ProbeMaterial make_probe_material(float2 uv, float device_z, SurfaceData surface)
{
	ProbeMaterial m;
	m.device_z = device_z;
	m.normal = surface.normal_ws;
	m.position = m.device_z > 0 ? world_from_uv(uv, m.device_z) : frame.camera_position.xyz;
	m.scene_z = view_depth(m.position);
	m.valid = m.device_z > 0 && is_lit_shading_model(surface.shading_model_id);
	m.is_hair = surface.shading_model_id == SHADING_HAIR;
	m.is_foliage = surface.shading_model_id == SHADING_TWO_SIDED_FOLIAGE;
	return m;
}
public ProbeMaterial read_probe_material(uint2 pixel, float2 uv)
{
	int3 p = int3(pixel + sp.viewport_origin, 0);
	return make_probe_material(uv, scene_depth.Load(p), decode_gbuffer(float4(0), gbuffer_b.Load(p), gbuffer_c.Load(p)));
}
public ProbeMaterial read_probe_material(uint2 pixel) { return read_probe_material(pixel, (pixel + 0.5) / float2(sp.viewport_size)); }

public void write_probe_material(RWTexture2D<uint> out_depth, RWTexture2D<float2> out_normal, RWTexture2D<uint> out_speed,
		RWTexture2D<float4> out_position, uint2 atlas, uint2 pixel, ProbeMaterial m)
{
	float3 world_velocity = 0;
	if (m.device_z > 0 && frame.history_valid != 0)
	{
		float2 uv = (pixel + 0.5) / float2(sp.viewport_size);
		float3 motion = velocity.Load(int3(pixel + sp.viewport_origin, 0)).xyz;
		world_velocity = m.position - reconstruct_prev_world_position(previous_uv(uv, motion), m.device_z + motion.z, frame);
	}
	float signed_depth = m.valid ? m.scene_z : -max(m.scene_z, 1.0);
	out_depth[atlas] = asuint(signed_depth);
	out_normal[atlas] = pack_octahedral_normal(m.normal);
	out_speed[atlas] = encode_screen_probe_speed(length(world_velocity), m.is_foliage, m.is_hair);
	out_position[atlas] = float4(m.position, signed_depth);
}

public float2 plane_weights(float3 sample_position, ProbeMaterial m, bool foliage)
{
	float relative = dot(sample_position - m.position, m.normal) / m.scene_z;
	return exp2(float2(foliage ? -2500.0 : -10000.0, -1000.0) * (relative * relative));
}
public float2 get_adaptive_probe_interpolation_weight(float2 pixel, ProbeMaterial m, uint2 other_pixel, float3 position, bool foliage)
{
	float2 delta = abs(float2(other_pixel) - pixel);
	float2 tent = 1.0 - saturate(delta / float(sp.downsample_factor));
	return plane_weights(position, m, foliage) * (tent.x * tent.y);
}

public struct ProbeSample { public uint2 coords[4]; public float4 weights, fallback; };
public uint2 first_corner(uint2 local)
{
	return min(local / sp.downsample_factor, uint2(max(int2(sp.view_size) - 2, 0)));
}
public uint2 corner_coord(uint2 base, uint corner)
{
	return min(base + uint2(corner & 1u, corner >> 1), sp.view_size - 1u);
}
public ProbeSample calculate_uniform_upsample_interpolation_weights(float2 pixel, float2 noise_offset, ProbeMaterial m, bool foliage)
{
	uint2 local = uint2(clamp(pixel - get_screen_tile_jitter(sp.frame_index_mod8) + noise_offset, 0.0, float2(sp.viewport_size - 1u)));
	uint2 base = first_corner(local);
	// Clamp tile offset to [0, downsample_factor] so bottom/right border pixels (where base is capped at
	// view_size - 2) stay within UE's [1/(D+2), (D+1)/(D+2)] bilinear range instead of extrapolating negative
	// corner weights that cancel out and blow up during normalization.
	float2 f = (float2(min(local - base * sp.downsample_factor, sp.downsample_factor)) + 1.0) / float(sp.downsample_factor + 2u);
	ProbeSample result;
	float4 bilinear = float4(1-f.x, f.x, 1-f.x, f.x) * float4(1-f.y, 1-f.y, f.y, f.y);
	[unroll] for (uint i = 0; i < 4; ++i)
	{
		uint2 coord = corner_coord(base, i);
		result.coords[i] = coord;
		float2 w = 0;
		float4 pos_depth = probe_position.Load(int3(coord, 0));
		if (pos_depth.w > 0)
			w = plane_weights(pos_depth.xyz, m, foliage) * bilinear[i];
		result.weights[i] = w.x;
		result.fallback[i] = w.y;
	}
	return result;
}

public ProbeSample calculate_upsample_interpolation_weights(Texture2D<uint> adaptive_header, Texture2D<uint> adaptive_indices,
		uint2 pixel, float2 noise_offset, ProbeMaterial m)
{
	ProbeSample result = calculate_uniform_upsample_interpolation_weights(pixel, noise_offset, m, m.is_foliage);
	float2 adaptive_query = clamp(float2(pixel) + noise_offset, 0.0, float2(sp.viewport_size - 1u));
	[unroll] for (uint i = 0; i < 4; ++i)
	{
		uint2 tile = result.coords[i];
		if (result.weights[i] >= 0.01)
			continue;
		uint count = adaptive_header.Load(int3(tile, 0));
		for (uint j = 0; j < count; ++j)
		{
			uint index = sp.num_uniform + adaptive_indices.Load(int3(adaptive_list_coord(tile, j), 0));
			uint2 coord = atlas_coord(index);
			float2 w = get_adaptive_probe_interpolation_weight(adaptive_query, m, probe_pixel(index), probe_position.Load(int3(coord, 0)).xyz, m.is_foliage);
			if (w.x > result.weights[i])
			{
				result.weights[i] = w.x;
				result.fallback[i] = w.y;
				result.coords[i] = coord;
			}
		}
	}
	return result;
}
public ProbeSample calculate_upsample_interpolation_weights(Texture2D<uint> adaptive_header, Texture2D<uint> adaptive_indices,
		uint2 pixel, ProbeMaterial m)
{
	return calculate_upsample_interpolation_weights(adaptive_header, adaptive_indices, pixel, 0, m);
}

public struct SH3 { public float4 v0, v1; public float v2; };
public SH3 sh_basis_function3(float3 n)
{
	SH3 sh;
	sh.v0 = float4(0.282095, -0.488603*n.y, 0.488603*n.z, -0.488603*n.x);
	sh.v1 = float4(1.092548*n.x*n.y, -1.092548*n.y*n.z, 0.315392*(3*n.z*n.z-1), -1.092548*n.x*n.z);
	sh.v2 = 0.546274*(n.x*n.x-n.y*n.y);
	return sh;
}
public SH3 calc_diffuse_transfer_sh3(float3 n)
{
	SH3 sh = sh_basis_function3(n);
	sh.v0 *= 3.14159265359 * float4(1, 2.0/3, 2.0/3, 2.0/3);
	sh.v1 *= 3.14159265359 / 4;
	sh.v2 *= 3.14159265359 / 4;
	return sh;
}
public SH3 scale_sh3(SH3 sh, float w) { SH3 result = { sh.v0 * w, sh.v1 * w, sh.v2 * w }; return result; }
public SH3 add_sh3(SH3 a, SH3 b) { SH3 sum = { a.v0+b.v0, a.v1+b.v1, a.v2+b.v2 }; return sum; }
public float dot_sh3(SH3 a, SH3 b) { return dot(a.v0,b.v0) + dot(a.v1,b.v1) + a.v2*b.v2; }
