import common;

public struct CloudViewParams
{
	public uint2 size;
	public uint2 trace_size;
	public uint scale;
	public uint noise_frame;
	public float history_weight;
	public uint padding;
};

public uint2 cloud_subpixel(CloudViewParams params)
{
	// 2x2 Bayer order 00, 11, 10, 01. Full resolution never offsets the ray.
	uint bit = params.noise_frame & 1u;
	return (params.scale - 1u) * uint2(bit ^ ((params.noise_frame >> 1u) & 1u), bit);
}

// Trace and reconstruction must agree about the actual observation even at
// silhouettes and on the last partial quad of an odd-sized viewport.
public uint2 cloud_trace_pixel(uint2 trace_coord, uint2 origin, CloudViewParams params,
		Texture2D<float> scene_depth, out float depth)
{
	uint2 base = trace_coord * params.scale;
	uint2 pixel = min(base + cloud_subpixel(params), params.size - 1u);
	depth = scene_depth.Load(int3(pixel + origin, 0));
	if (params.scale == 2u && depth > 0.0)
	{
		// Reverse Z. Prefer the far side (sky = 0), keeping the Bayer phase
		// on continuous surfaces.
		[unroll]
		for (uint i = 0u; i < 4u; ++i)
		{
			uint2 candidate = min(base + uint2(i & 1u, i >> 1u), params.size - 1u);
			float z = scene_depth.Load(int3(candidate + origin, 0));
			if (z < 0.98 * depth)
			{
				depth = z;
				pixel = candidate;
			}
		}
	}
	return pixel;
}

public struct CloudRay
{
	public float3 origin;
	public float3 dir;
	public float opaque_m;
};

public CloudRay cloud_view_ray(float2 pixel, float depth, FrameData frame)
{
	CloudRay ray;
	if (frame.camera_forward.w != 0.0)
	{
		ray.dir = -frame.camera_forward.xyz;
		ray.origin = reconstruct_world_position(pixel, 1.0, frame) - ray.dir * frame.z_near;
	}
	else
	{
		ray.origin = frame.camera_position.xyz;
		ray.dir = normalize_or(reconstruct_world_position(pixel, 0.5, frame) - ray.origin, -frame.camera_forward.xyz);
	}
	ray.opaque_m = depth > 0.0 ? length(reconstruct_world_position(pixel, depth, frame) - ray.origin) : 1e9;
	return ray;
}
