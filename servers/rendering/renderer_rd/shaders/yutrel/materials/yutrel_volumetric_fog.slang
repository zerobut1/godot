__exported import yutrel_material;
__exported import yutrel_volumetric_fog_types;

// Input passed to user-defined `evaluate_volumetric_fog(VolumetricFogInput input, MaterialParams params)`.
// Note: Volumetric fog shaders execute in a 3D froxel compute pass, so sample
// Tex2D / Tex2DArray / Tex3D with SampleLevel(), SampleGrad(), or Load().
public struct VolumetricFogInput
{
	public float3 world_pos; // Froxel cell-center world-space position.
	public float3 slice_front_pos; // World-space position at froxel front boundary (z = cell.z).
	public float3 slice_back_pos; // World-space position at froxel back boundary (z = cell.z + 1).
	public float slice_thickness; // Euclidean thickness of this froxel slice along the view ray (meters).
	public float3 view_dir; // Normalized world-space ray from camera toward world_pos.
	public float view_distance; // Distance from camera to world_pos (meters).
	public float linear_depth; // Linear view-space Z depth along camera forward (meters).
	public float3 froxel_uvw; // Normalized froxel grid coordinate in [0, 1]^3.
	public float3 camera_pos; // Camera world-space position.
	public float3 sun_dir; // Unit vector pointing toward the primary directional light.
	public float3 sun_color; // Primary directional light linear radiance (color * energy, or 0 if none).
	public float time; // Elapsed time in seconds.
	public float delta_time; // Frame delta time in seconds.
	public uint frame_index; // Frame counter.
	public bool has_sun; // True when a scene DirectionalLight3D is active.
	public SamplerState sampler; // Linear repeat sampler.
	public SamplerState linear_clamp; // Linear clamp-to-edge sampler.
	public VolumetricFogSample base_sample; // Built-in global height fog + heightmap + noise medium (local YutrelFogVolumes apply after evaluate_volumetric_fog).
};
