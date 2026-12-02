// Linear-HDR finite-volume math. No color target is sampled by these passes.
#ifndef TERRA_WATER_VOLUME_COMMON
#define TERRA_WATER_VOLUME_COMMON
#pragma pack_matrix(column_major)
#if TERRAENGINE_WATER_OCEAN_SHAPES
#include "WaterOceanShape.hlsli"
#endif
struct WaterVolumeViewGpu
{
	column_major float4x4 inverseRasterViewProjection;
	float4 cameraAndImmersion;
	float4 surfacePlane; // dot(normal,localPosition)+w <=0 is beneath current top.
	float4 absorptionAndVisibility;
	float4 scatterAndBottom;
	float4 limits;
	float4 footprintOrigin; // XZ local origin of cached canonical boundary edges.
	uint4 shape; // width,height,physical samples,edge count.
};
[[vk::binding(0,0)]] StructuredBuffer<WaterVolumeViewGpu> volumeViews;
[[vk::binding(1,0)]] StructuredBuffer<float4> volumeEdges; // Oriented outerCCW/holesCW.
float VolumeCross(float2 a,float2 b) {return a.x*b.y-a.y*b.x;}
float VolumeFootprintWinding(float2 p,uint count)
{
	float winding=0;
	[loop] for(uint i=0;i<count;++i) {float4 e=volumeEdges[i];float2 a=e.xy,b=e.zw;
		if(a.y<=p.y && b.y>p.y && VolumeCross(b-a,p-a)>0) winding+=1;
		if(a.y>p.y && b.y<=p.y && VolumeCross(b-a,p-a)<0) winding-=1;
	} return clamp(winding,0,1);
}
// Integrate the oriented polygon indicator without a variable-size sort array.
// Each crossing changes winding by +/-1, so its remaining interval contributes
// delta*(end-crossing). This handles any number of authored dry holes exactly.
float VolumeFootprintLength(float3 camera,float3 direction,float begin,float end,uint count)
{
	float2 p=camera.xz+direction.xz*begin,d=direction.xz;
	float length=VolumeFootprintWinding(p,count)*(end-begin);
	[loop] for(uint i=0;i<count;++i) {float4 edge=volumeEdges[i];float2 a=edge.xy-p,b=edge.zw-p,e=b-a;
		float sideA=VolumeCross(d,a),sideB=VolumeCross(d,b);
		if(!((sideA<=0 && sideB>0)||(sideB<=0 && sideA>0))) continue;
		float denominator=VolumeCross(d,e);if(abs(denominator)<1e-12) continue;
		float hit=VolumeCross(a,e)/denominator;
		if(hit>0 && hit<end-begin) length+=sign(VolumeCross(e,d))*(end-begin-hit);
	} return clamp(length,0,end-begin);
}
bool VolumeClipHalfspace(float origin,float speed,inout float begin,inout float end)
{
	if(abs(speed)<1e-10) return origin<=0;
	float hit=-origin/speed;if(speed>0) end=min(end,hit);else begin=max(begin,hit);
	return end>begin;
}
float VolumeWetLength(WaterVolumeViewGpu view,float3 direction,float distance)
{
	float begin=0,end=min(distance,view.limits.x);float3 camera=view.cameraAndImmersion.xyz;
	if(!VolumeClipHalfspace(dot(view.surfacePlane.xyz,camera)+view.surfacePlane.w,
		dot(view.surfacePlane.xyz,direction),begin,end)) return 0;
	if(!VolumeClipHalfspace(view.scatterAndBottom.w-camera.y,-direction.y,begin,end)) return 0;
	#if TERRAENGINE_WATER_OCEAN_SHAPES
	if(view.limits.y!=0){if(!OceanShapeMarkerValid())return 0;if(view.limits.y==1)return max(end-max(begin,0),0);
#if TERRAENGINE_WATER_OCEAN_RECTANGLES
		if(view.limits.y!=2||view.shape.w>8)return 0;float4 rectangles[8];[loop]for(uint i=0;i<view.shape.w;++i)rectangles[i]=volumeEdges[i];return OceanUnionWetLength(camera.xz,direction.xz,max(begin,0),end,rectangles,view.shape.w);
#else
		return 0;
#endif
	}
#endif
	return VolumeFootprintLength(camera-float3(view.footprintOrigin.x,0,view.footprintOrigin.y),direction,max(begin,0),end,view.shape.w);
}
#endif
