import common;
import rtao_common;

// Misses carry no information about blocker distance. A zero radius is a real contact.
public static const float SHADOW_MISS = 65504.0;

// Work and history textures are region-local. G-buffer and output coordinates are absolute.
public struct ShadowGrid
{
	public int2 full_size;
	public uint pixel_scale;
	public uint padding;

	public int2 work_size() { return (full_size + int(pixel_scale) - 1) / int(pixel_scale); }

	// World-space width of one working texel, including orthographic cameras.
	public float footprint(float3 world, FrameData frame)
	{
		float clip_w = dot(frame.view_projection[3], float4(world, 1.0));
		return max(1e-6, abs(2.0 * clip_w * frame.inv_viewport_size.x / frame.projection[0].x) * pixel_scale);
	}

	public int2 frame_pixel(int2 texel, FrameData frame)
	{
		return rtao_frame_pixel(texel, pixel_scale, full_size, frame.viewport_origin);
	}
};
