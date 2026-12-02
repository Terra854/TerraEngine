// Shared physical up-normal consumed by actual optics and optional witnesses.
// Keep this math identical to the authoritative field-gradient convention.
#ifndef TERRAENGINE_WATER_SURFACE_SAMPLE
#define TERRAENGINE_WATER_SURFACE_SAMPLE
#include "WaterSurfaceCommon.hlsli"
float3 WaterSurfaceUpNormal(WaterSurfaceVertex input)
{
	float3 normal=normalize(float3(-input.surfaceGradient.x,1,-input.surfaceGradient.y));
#if WATER_SPILL_NORMALS
	if(input.fullNormal.w>0.5f) {float lengthSquared=dot(input.fullNormal.xyz,input.fullNormal.xyz);if(!all(isfinite(input.fullNormal))||lengthSquared<1e-6)discard;normal=input.fullNormal.xyz*rsqrt(lengthSquared);}
#endif
	return normal;
}
#endif
