// Same retained mesh for color and equal-depth motion. Native state controls
// real 1x/4x coverage and fine fragment shading; no primitive rate is fabricated.
#include "WaterSurfaceCommon.hlsli"
#ifndef WATER_MOTION_PASS
#define WATER_MOTION_PASS 0
#endif
#ifndef WATER_CAMERA_ONLY
#define WATER_CAMERA_ONLY 1
#endif
#if WATER_MOTION_PASS
struct WaterMotionOutput
{
	float4 motion:SV_Target0;
#if WATER_CAMERA_ONLY
	float4 cameraOnly:SV_Target1;
#endif
};
WaterMotionOutput main(WaterSurfaceVertex input
#if WATER_SAMPLE_ZERO
	,uint physicalSample : SV_SampleIndex
#endif
)
{
	WaterMotionOutput result=(WaterMotionOutput)0;
#if WATER_SAMPLE_ZERO
	// The native pipeline also masks sample zero. Explicit SampleId and sample
	// interpolation preserve the exact source coverage contract in SPIR-V.
	if(physicalSample!=0u) return result;
#endif
	uint count,stride;waterViews.GetDimensions(count,stride);
	if(count!=1u || stride!=256u) return result;
	MotionViewData view=waterViews[0].motion;
	result.motion=MotionEvaluateRaster(view,input.position.xy,input.previousRasterClip,input.invalidity);
#if WATER_CAMERA_ONLY
	result.cameraOnly=MotionEvaluateRaster(view,input.position.xy,input.cameraPreviousRasterClip,input.cameraInvalidity);
#endif
	return result;
}
#else
// These images are immutable resolved opaque inputs, never attached for writes
// in this water pass. Integer Load needs no sampler and cannot cross the edge.
[[vk::binding(0,1)]] Texture2D<float4> opaqueColor;
[[vk::binding(1,1)]] Texture2D<float> opaqueDepth;
#ifndef WATER_OPTICS_ENABLED
#define WATER_OPTICS_ENABLED 0
#endif
#if WATER_OPTICS_ENABLED
#include "WaterSurfaceOptics.hlsli"
#endif
struct WaterColorOutput
{
	float4 color:SV_Target0;
	uint4 identity:SV_Target1;
};
WaterColorOutput main(WaterSurfaceVertex input)
{
	WaterColorOutput result=(WaterColorOutput)0;
	uint count,stride;waterViews.GetDimensions(count,stride);
	if(count!=1u || stride!=256u) discard;
	waterBodies.GetDimensions(count,stride);if(input.bodyRow>=count || stride!=96u) discard;
	WaterViewGpu view=waterViews[0];WaterBodyGpu body=waterBodies[input.bodyRow];
	uint width,height;opaqueColor.GetDimensions(width,height);
	uint depthWidth,depthHeight;opaqueDepth.GetDimensions(depthWidth,depthHeight);
	uint2 pixel=uint2(input.position.xy);
	if(any(view.motion.extents.xy!=uint2(width,height)) || width!=depthWidth || height!=depthHeight
		|| any(pixel>=uint2(width,height)) || !all(isfinite(body.scatterAndOpacity)) || !all(isfinite(body.absorptionAndIor))) discard;
	float3 background=opaqueColor.Load(int3(pixel,0)).rgb;
	float depth=opaqueDepth.Load(int3(pixel,0));
	float2 uv=input.position.xy/float2(width,height);
	float4 opaqueLocal=mul(view.inverseCurrentRasterViewProjection,float4(uv*2-1,depth,1));
	float distance=0;
	if(all(isfinite(opaqueLocal)) && abs(opaqueLocal.w)>1e-7f)
		distance=length(opaqueLocal.xyz/opaqueLocal.w-input.currentLocal);
	// The foundation variant keeps its commissioned metric absorption. The
	// separately qualified optical variant below replaces only this color.
	float3 transmission=exp(-max(body.absorptionAndIor.rgb,0)*max(distance,0));
	float3 absorbed=background*transmission+max(body.scatterAndOpacity.rgb,0)*(1-transmission);
	float3 color=lerp(background,absorbed,saturate(body.scatterAndOpacity.a));
	if(!all(isfinite(color))) discard;
#if WATER_OPTICS_ENABLED
	color=EvaluateWaterOptics(view,body,input);
	if(!all(isfinite(color))) discard;
#endif
	// Foam converts the transmitted/specular response to diffuse white
	// scattering without changing depth, sample coverage or selection.
	float foam=WaterDiffuseFoam(input);
	if(foam>0.0f)
		color=lerp(color,float3(0.80f,0.83f,0.85f),saturate(foam));
	result.color=float4(color,1);
	// Color-only commissioning deliberately has no selectable record. Keep all
	// four lanes zero even for later triangles; never impersonate an opaque mesh.
	if((body.nativeIdentity.y&0x80000000u)!=0u && (body.nativeIdentity.y&0x7fffffffu)!=0u && body.nativeIdentity.w==0x57415452u)
	{
		result.identity=body.nativeIdentity;result.identity.x=input.primitiveId;
	}
	return result;
}
#endif
