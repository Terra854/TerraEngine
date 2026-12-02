// Receiver normals derive only from immutable resolved opaque depth. A separate
// full-resolution image prevents feedback through the target Water later writes.
#pragma pack_matrix(column_major)
#include "WaterSurfaceCommon.hlsli"
[[vk::binding(1,1)]] Texture2D<float> opticalOpaqueDepth;
[[vk::binding(0,2),vk::image_format("rgba32f")]] RWTexture2D<float4> receiverNormal;
bool ReconstructReceiver(uint2 p,uint2 extent,out float3 position)
{
	position=0;if(any(p>=extent)) return false;float depth=opticalOpaqueDepth.Load(int3(p,0));
	if(!isfinite(depth)||depth<0||depth>=0.9999999f) return false;
	float2 uv=(float2(p)+0.5)/float2(extent);float4 value=mul(waterViews[0].inverseCurrentRasterViewProjection,float4(uv*2-1,depth,1));
	if(!all(isfinite(value))||abs(value.w)<1e-7) return false;position=value.xyz/value.w;return all(isfinite(position));
}
[numthreads(8,8,1)]
void main(uint3 tid:SV_DispatchThreadID)
{
	uint width,height;receiverNormal.GetDimensions(width,height);uint2 pixel=tid.xy;if(any(pixel>=uint2(width,height))) return;
	receiverNormal[pixel]=0;uint count,stride;waterViews.GetDimensions(count,stride);if(count!=1||stride!=256) return;
	uint dw,dh;opticalOpaqueDepth.GetDimensions(dw,dh);if(dw!=width||dh!=height) return;
	float3 center,left,right,up,down;if(!ReconstructReceiver(pixel,uint2(width,height),center)) return;
	bool l=pixel.x>0&&ReconstructReceiver(pixel-uint2(1,0),uint2(width,height),left);
	bool r=pixel.x+1<width&&ReconstructReceiver(pixel+uint2(1,0),uint2(width,height),right);
	bool u=pixel.y>0&&ReconstructReceiver(pixel-uint2(0,1),uint2(width,height),up);
	bool d=pixel.y+1<height&&ReconstructReceiver(pixel+uint2(0,1),uint2(width,height),down);
	if(!(l||r)||!(u||d)) return;
	float3 dx=(!r||(l&&length(left-center)<length(right-center)))?center-left:right-center;
	float3 dy=(!d||(u&&length(up-center)<length(down-center)))?center-up:down-center;
	// Reject depth discontinuities rather than invent a receiver across foreground.
	float scale=max(0.05,length(center)*0.025);if(length(dx)>scale||length(dy)>scale) return;
	float3 normal=cross(dx,dy);float magnitude=length(normal);if(!isfinite(magnitude)||magnitude<1e-8) return;
	receiverNormal[pixel]=float4(normal/magnitude,1);
}
