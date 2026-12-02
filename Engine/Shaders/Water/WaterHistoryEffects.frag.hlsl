// Repeat the visible metric capsules in the camera depth pass. There is no
// color, identity or motion output. Each covered native sample only adds its
// class and current/prior lane to the private temporal coverage image.
#include "WaterStreamCommon.hlsli"
#ifndef WATER_HISTORY_MSAA
#define WATER_HISTORY_MSAA 0
#endif
[[vk::binding(0,1),vk::image_format("r32ui")]] RWTexture2D<uint> waterCoverage;
[[vk::binding(1,1)]] StructuredBuffer<uint4> waterCoverageRows;

[earlydepthstencil]
void main(WaterStreamVertex input
#if WATER_HISTORY_MSAA
	,uint physicalSample:SV_SampleIndex
#endif
)
{
	uint width,height,count,stride,segmentCount,segmentStride;
	waterCoverage.GetDimensions(width,height);
	waterCoverageRows.GetDimensions(count,stride);
	effectSegments.GetDimensions(segmentCount,segmentStride);
	if(input.row>=count||input.row>=segmentCount||stride!=16u||segmentStride!=96u
		||!all(isfinite(input.position.xy)))return;
	uint2 pixel=uint2(input.position.xy);
	if(any(pixel>=uint2(width,height)))return;
	uint4 row=waterCoverageRows[input.row];
#if WATER_HISTORY_MSAA
	const uint samples=4u;
#else
	const uint samples=1u,physicalSample=0u;
#endif
	if(row.x!=samples||physicalSample>=samples||row.y>1u||row.w>1u
		||row.z==0u||(row.z&~0x00001c00u)!=0u)
	{
		InterlockedOr(waterCoverage[pixel],(1u<<27)|(1u<<31));
		return;
	}
	WaterEffectSegmentGpu segment=effectSegments[input.row];
	float3 toCamera=effectViews[0].cameraLocal.xyz-input.localPosition;
	float normalLength=dot(input.normal,input.normal);
	float distanceSquared=dot(toCamera,toCamera);
	if(!isfinite(normalLength)||normalLength<1e-12f||!isfinite(distanceSquared)
		||(row.w==1u&&distanceSquared<1e-12f))return;
	// The color shaders both reject the far shell. Contact's soft alpha
	// remains positive for any front-facing fragment with a visible material.
	if(dot(input.normal,toCamera)<=0.0f||!isfinite(segment.colorOpacity.w)||segment.colorOpacity.w<=0.0f)return;
	uint unused;
	InterlockedOr(waterCoverage[pixel],(1u<<(physicalSample+row.y*4u))|row.z,unused);
}
