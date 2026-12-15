// Shared VolumetricFogSample struct with zero binding dependencies so both
// engine fog passes and user `@domain(volumetric_fog)` shaders share one type.

public struct VolumetricFogSample
{
	public float3 rayleigh_scattering; // Wavelength-dependent scattering coefficient (1/m), Rayleigh phase.
	public float3 mie_scattering; // Aerosol scattering coefficient (1/m), Henyey-Greenstein phase.
	public float3 absorption; // Absorption coefficient (1/m); total extinction = rayleigh + mie + absorption.
	public float3 emissive; // Volumetric self-emission (linear radiance / m).
	public float phase_g; // Henyey-Greenstein phase anisotropy in [-0.95, 0.95] for mie_scattering.
	public float light_function_weight; // 0..1 modulation weight for directional LightFunction shadow mask.
	public float main_light_scale; // Multiplier for primary directional light inscattering (default 1.0).
};

public VolumetricFogSample default_volumetric_fog_sample()
{
	VolumetricFogSample s;
	s.rayleigh_scattering = float3(0.0);
	s.mie_scattering = float3(0.0);
	s.absorption = float3(0.0);
	s.emissive = float3(0.0);
	s.phase_g = 0.2;
	s.light_function_weight = 1.0;
	s.main_light_scale = 1.0;
	return s;
}
