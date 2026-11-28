// The native motion pass reuses current opaque depth with an EQUAL test.
// This stage evaluates history from the interpolated positions emitted by
// the mesh shader, including any deformation in its authored source.
#include "MotionVectors.hlsli"

#ifndef TERRAENGINE_MOTION_MSAA4
#define TERRAENGINE_MOTION_MSAA4 0
#endif
struct MeshTemporalVertex
{
	float4 position : SV_Position;
#if TERRAENGINE_MOTION_MSAA4
	// Match FragCoord's actual coverage sample for both reprojected position
	// and validity; center-interpolated history would disagree on sloped edges.
	sample float4 previousRasterClip : TEXCOORD0;
	sample float invalidity : TEXCOORD2;
	uint sampleIndex : SV_SampleIndex;
#else
	float4 previousRasterClip : TEXCOORD0;
	float invalidity : TEXCOORD2;
#endif
};

[[vk::binding(0, 2)]] StructuredBuffer<MotionViewData> meshTemporalViews;

float4 main(MeshTemporalVertex input) : SV_Target0
{
#if TERRAENGINE_MOTION_MSAA4
	// The native pipeline also masks to sample zero. Keep SampleId statically
	// used so this binary requires true sample-frequency interpolation.
	if(input.sampleIndex != 0u) discard;
#endif
	uint count, stride;
	meshTemporalViews.GetDimensions(count, stride);
	if(count != 1u || stride != 192u) return float4(0, 0, 0, 0);
	return MotionEvaluateRaster(meshTemporalViews[0], input.position.xy,
		input.previousRasterClip, input.invalidity);
}
