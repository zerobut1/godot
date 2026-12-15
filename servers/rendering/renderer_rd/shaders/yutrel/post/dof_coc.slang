import common;
import camera_post_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float> scene_depth;
[[vk::binding(2, 0)]] [[vk::image_format("r16f")]] RWTexture2D<float> coc_full;
struct CocParams
{
	int2 size, render_size;
	float focus_distance, fstop, sensor_height_mm, max_radius;
};
[[vk::push_constant]] ConstantBuffer<CocParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	int2 pixel = int2(tid.xy);
	if (any(pixel >= params.size)) return;
	float coc = 0.0;
	if (abs(frame.projection[3].z) > 0.5)
	{
		int2 raster = camera_raster_pixel(pixel, params.size, params.render_size, frame);
		float d = camera_distance(scene_depth.Load(int3(raster, 0)), frame);
		float sensor = params.sensor_height_mm * 0.001;
		float f = sensor * 0.5 * abs(frame.projection[1].y);
		float aperture = f / max(params.fstop, 0.7);
		float coc_m = aperture * f * (d - params.focus_distance) /
				max(d * max(params.focus_distance - f, 0.01), 1e-5);
		coc = coc_m / sensor * float(params.size.y);
	}
	coc_full[pixel] = isfinite(coc) ? clamp(coc, -params.max_radius, params.max_radius) : 0.0;
}
