import common;

// Resolved HDR pixels are viewport-local. Depth and velocity still follow
// the jittered internal raster, including the render region's atlas origin.
public int2 camera_raster_pixel(int2 pixel, int2 size, int2 render_size, FrameData frame)
{
	float2 uv = (pixel + 0.5) / float2(size) + frame.jitter_uv;
	return int2(frame.viewport_origin) + clamp(int2(uv * render_size), 0, render_size - 1);
}

public float camera_distance(float depth, FrameData frame)
{
	if (!isfinite(depth) || depth <= 1e-7) return 1e6;
	if (abs(frame.projection[3].z) < 0.5)
		return lerp(frame.z_far, frame.z_near, depth);
	// For view z = -d, reverse-Z depth = -P22 + P23 / d.
	return frame.projection[2].w / max(depth + frame.projection[2].z, 1e-8);
}

public struct MotionParams
{
	public int2 hdr_origin, size, render_size;
	public float amount, max_px;
	public int sample_count;
	public uint pad;
};

public float2 shutter_velocity(float2 velocity, int2 size, float amount, float max_px)
{
	// Backward UV displacement. Reject invalid reprojections (10, 10).
	if (!all(isfinite(velocity)) || max(abs(velocity.x), abs(velocity.y)) > 5.0) return 0;
	float2 v = velocity * float2(size) * amount;
	return v * min(1.0, max_px / max(length(v), 1e-5));
}
