import common;
import pbr;

public struct SingleLightingTargets
{
	public float4 scene_color : SV_Target0;
};

public struct SplitLightingTargets
{
	public float4 scene_color : SV_Target0;
	public float4 sss_diffuse : SV_Target1;
};

public interface IOpaqueLightingOutput
{
	associatedtype Targets;
	static bool splits_subsurface();
	static ShadingData prepare(SurfaceData surface, FrameData frame, float3 world, Texture2D<float2> dfg_lut, SamplerState dfg_sampler);
	static Targets pack(LightingContribution value, float minimum);
}

float4 pack_lighting_color(float3 color, float minimum)
{
	return float4(clamp(sanitize_finite(color), minimum, 65504.0), 0.0);
}

public struct SingleLightingOutput : IOpaqueLightingOutput
{
	public typealias Targets = SingleLightingTargets;
	public static bool splits_subsurface() { return false; }

	public static ShadingData prepare(SurfaceData surface, FrameData frame, float3 world, Texture2D<float2> dfg_lut, SamplerState dfg_sampler)
	{
		return prepare_shading(surface, frame, world, dfg_lut, dfg_sampler, splits_subsurface());
	}

	public static Targets pack(LightingContribution value, float minimum)
	{
		return { pack_lighting_color(value.scene_color, minimum) };
	}
};

public struct SplitSSSLightingOutput : IOpaqueLightingOutput
{
	public typealias Targets = SplitLightingTargets;
	public static bool splits_subsurface() { return true; }

	public static ShadingData prepare(SurfaceData surface, FrameData frame, float3 world, Texture2D<float2> dfg_lut, SamplerState dfg_sampler)
	{
		ShadingData p = prepare_shading(surface, frame, world, dfg_lut, dfg_sampler, splits_subsurface());
		if (p.is_subsurface && p.shading_model_id == SHADING_SUBSURFACE_PROFILE)
			p.diffuse = sqrt(max(p.diffuse, 0.0));
		return p;
	}

	public static Targets pack(LightingContribution value, float minimum)
	{
		return { pack_lighting_color(value.scene_color, minimum), pack_lighting_color(value.sss_diffuse, minimum) };
	}
};
