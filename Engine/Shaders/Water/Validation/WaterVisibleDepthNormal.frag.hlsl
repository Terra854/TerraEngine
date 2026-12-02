// Testing-only original-pass MRT wrapper: actual material/discards execute,
// then the same invocation exposes input position and the shared optical normal.
#define WATER_OPTICS_ENABLED 1
#define main TerraWaterActualMaterial
#include "../WaterSurface.frag.hlsl"
#undef main
#ifndef WATER_WITNESS_MSAA
#define WATER_WITNESS_MSAA 0
#endif
[[vk::constant_id(27042)]] const uint waterVisibleDepthNormalAbi=0x57444e32u;
struct WaterVisibleWitnessOutput
{
	float4 color:SV_Target0;
	uint4 identity:SV_Target1;
	float4 inputPositionDepth:SV_Target2;
	float4 surfaceNormalSample:SV_Target3;
	uint4 rasterFrame:SV_Target4;
};
WaterVisibleWitnessOutput main(WaterSurfaceVertex input
#if WATER_WITNESS_MSAA
 ,uint physicalSample:SV_SampleIndex
#endif
)
{
	if(waterVisibleDepthNormalAbi!=0x57444e32u)discard;
	WaterColorOutput actual=TerraWaterActualMaterial(input);
	WaterVisibleWitnessOutput result=(WaterVisibleWitnessOutput)0;
	result.color=actual.color;result.identity=actual.identity;
	result.inputPositionDepth=float4(input.currentLocal,input.position.z);
#if WATER_WITNESS_MSAA
	result.surfaceNormalSample=float4(WaterSurfaceUpNormal(input),float(physicalSample));
#else
	result.surfaceNormalSample=float4(WaterSurfaceUpNormal(input),0);
#endif
	result.rasterFrame=uint4(asuint(input.position.xy),waterViews[0].motion.recordingTokens.xy);
	return result;
}
