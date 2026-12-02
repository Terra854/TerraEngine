// Two fixed-function blend variants preserve each original native color sample.
#include "WaterVolumeCommon.hlsli"
#ifndef WATER_VOLUME_MSAA
#define WATER_VOLUME_MSAA 0
#endif
#ifndef WATER_VOLUME_ADD_SCATTER
#define WATER_VOLUME_ADD_SCATTER 0
#endif
#if WATER_VOLUME_MSAA
[[vk::binding(2,0)]] Texture2DMS<float> opaqueNativeDepth;
#else
[[vk::binding(2,0)]] Texture2D<float> opaqueNativeDepth;
#endif
float4 main(float4 position:SV_Position
#if WATER_VOLUME_MSAA
	,uint sampleIndex:SV_SampleIndex
#endif
):SV_Target0
{
	uint count,stride;volumeViews.GetDimensions(count,stride);
	if(count!=1 || stride!=176) discard;WaterVolumeViewGpu view=volumeViews[0];
	#if TERRAENGINE_WATER_OCEAN_SHAPES
	volumeEdges.GetDimensions(count,stride);if(stride!=16)discard;
	if(view.limits.y==0){if(count!=view.shape.w||count==0)discard;}else{if(view.shape.w>8||count!=max(view.shape.w,1u))discard;}
#else
	volumeEdges.GetDimensions(count,stride);if(stride!=16 || count!=view.shape.w || count==0) discard;
#endif
	uint width,height;
#if WATER_VOLUME_MSAA
	uint samples;opaqueNativeDepth.GetDimensions(width,height,samples);
	if(samples!=4 || view.shape.z!=4 || sampleIndex>=samples) discard;
#else
	opaqueNativeDepth.GetDimensions(width,height);if(view.shape.z!=1) discard;
#endif
	uint2 pixel=uint2(position.xy);if(any(pixel>=uint2(width,height)) || any(view.shape.xy!=uint2(width,height))) discard;
#if WATER_VOLUME_MSAA
	float depth=opaqueNativeDepth.Load(pixel,sampleIndex);
#else
	float depth=opaqueNativeDepth.Load(int3(pixel,0));
#endif
	float2 uv=position.xy/float2(width,height);float4 clip=float4(uv*2-1,depth,1);
	float4 local=mul(view.inverseRasterViewProjection,clip);
	if(!all(isfinite(local)) || abs(local.w)<1e-8) discard;
	float3 delta=local.xyz/local.w-view.cameraAndImmersion.xyz;float distance=length(delta);
	if(!isfinite(distance) || distance<=1e-7) discard;
	float wet=VolumeWetLength(view,delta/distance,distance)*saturate(view.cameraAndImmersion.w);
	// Visibility adds a neutral extinction term; absorption remains per-channel.
	float3 sigma=max(view.absorptionAndVisibility.rgb,0)+1/max(view.absorptionAndVisibility.w,0.01);
	float3 transmission=exp(-sigma*max(wet,0));
#if WATER_VOLUME_ADD_SCATTER
	return float4(max(view.scatterAndBottom.rgb,0)*(1-transmission),0);
#else
	return float4(transmission,1);
#endif
}
