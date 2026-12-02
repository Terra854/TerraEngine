// Renderer-owned actual transient coverage. This stage never writes color,
// identity, depth or sample-zero motion. The pipeline selects EQUAL for current
// geometry and near-or-equal for accepted previous geometry in the current view.
#include "WaterSurfaceCommon.hlsli"
#ifndef WATER_HISTORY_MSAA
#define WATER_HISTORY_MSAA 0
#endif
[[vk::binding(0,1),vk::image_format("r32ui")]] RWTexture2D<uint> waterCoverage;
[[vk::binding(1,1)]] StructuredBuffer<uint4> waterCoverageRows;
[earlydepthstencil]
void main(WaterSurfaceVertex input
#if WATER_HISTORY_MSAA
 ,uint physicalSample:SV_SampleIndex
#endif
)
{
	uint width,height,count,stride;waterCoverage.GetDimensions(width,height);waterCoverageRows.GetDimensions(count,stride);
	if(stride!=16||input.bodyRow>=count||!all(isfinite(input.position.xy)))return;
	uint2 pixel=uint2(input.position.xy);if(any(pixel>=uint2(width,height)))return;uint4 row=waterCoverageRows[input.bodyRow];
#if WATER_HISTORY_MSAA
	if(row.x!=4||physicalSample>=4){InterlockedOr(waterCoverage[pixel],(1u<<27)|(1u<<31));return;}
#else
	if(row.x!=1){InterlockedOr(waterCoverage[pixel],(1u<<27)|(1u<<31));return;}uint physicalSample=0;
#endif
	// x=native samples, y=current0/acceptedPrevious1, z=typed effect tags,
	// w=real producer reactivity reasons. There is no CPU image/mask input.
	if(row.y>1||(row.z&~0x00001f00u)!=0||(row.w&~0x003f0000u)!=0){InterlockedOr(waterCoverage[pixel],(1u<<27)|(1u<<31));return;}
	// Use the same optical lookup as color, using the actual current or
	// borrowed previous field, with wet geometry and depth owning coverage.
	uint foam=WaterDiffuseFoam(input)>0.0f ? (1u<<9) : 0u;
	uint bits=(1u<<(physicalSample+row.y*4u))|row.z|row.w|foam,unused;
	InterlockedOr(waterCoverage[pixel],bits,unused);
}
