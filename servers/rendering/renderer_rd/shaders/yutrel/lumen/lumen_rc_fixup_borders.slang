import lumen_rc_update_common;
import lumen_lighting_common;
[[vk::binding(1)]] StructuredBuffer<float4> trace_data;
[[vk::binding(2)]] Texture2D<float3> temp_radiance_atlas;
[[vk::binding(3)]] RWTexture2D<float4> final_radiance_atlas;
[[vk::binding(4)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> curr_indirection;

[shader("compute")]
[numthreads(8, 8, 1)]
void FixupBordersAndGenerateMipsCS(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= RC_FINAL_PROBE_RESOLUTION))
		return;
	ProbeTrace probe = unpack_probe_trace(trace_data[id.z]);
	uint index = probe.probe_index;
	uint2 wrapped = octahedral_map_wrap_border(id.xy, RC_FINAL_PROBE_RESOLUTION, RC_FINAL_PROBE_BORDER);
	uint2 input_pixel = temp_probe_coord(rc, id.z) * RC_PROBE_RESOLUTION + wrapped;
	float3 lighting = temp_radiance_atlas.Load(int3(input_pixel, 0));
	uint2 final_pixel = probe_atlas_coord(index) * RC_FINAL_PROBE_RESOLUTION + id.xy;
	// Match UE6 (78002b635913): pure texel copy — omit redundant re-quantization dithering.
	final_radiance_atlas[final_pixel] = float4(lighting, 0);
	if (all(id.xy == 0u))
	{
		int3 coord = int3(floor(probe_coord_float(rc, probe.center, probe.clipmap)));
		if (in_clipmap(coord))
		{
			uint3 cell = indirection_coord(coord, probe.clipmap);
			ProbeIndirection pi = decode_probe_indirection_allocated(curr_indirection[cell]);
			if (pi.probe_index == index)
			{
				pi.ready = true;
				curr_indirection[cell] = encode_probe_indirection(pi);
			}
		}
	}
}
