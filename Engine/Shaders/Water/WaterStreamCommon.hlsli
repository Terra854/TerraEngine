// Native per-view metric capsule ABI. No selectable Water identity is emitted.
struct WaterEffectViewGpu
{
	float4x4 currentRasterViewProjection;
	float4 cameraLocal,directionToLightIntensity,lightRadiance,ambientRadiance;
	uint4 extentAndCount,recordingTokens;
};
struct WaterEffectSegmentGpu
{
	float4 tailRadius,headKind,colorOpacity,previousTail,previousHead;
	uint4 sourceFlags;
};
[[vk::binding(0,0)]] StructuredBuffer<WaterEffectViewGpu> effectViews;
[[vk::binding(1,0)]] StructuredBuffer<WaterEffectSegmentGpu> effectSegments;
struct WaterStreamVertex
{
	float4 position:SV_Position;
	float3 localPosition:TEXCOORD0;
	float3 normal:TEXCOORD1;
	nointerpolation uint row:TEXCOORD2;
};
