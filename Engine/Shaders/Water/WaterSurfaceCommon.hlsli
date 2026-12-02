// Private draft ABI: all positions are already localized by the protected owner.
// Native qualification owns camera/body/resource history; a tick is not proof.
#ifndef TERRAENGINE_WATER_SURFACE_COMMON
#define TERRAENGINE_WATER_SURFACE_COMMON
#pragma pack_matrix(column_major)
#ifndef WATER_SPILL_NORMALS
#define WATER_SPILL_NORMALS 0
#endif
#include "MotionVectors.hlsli"

struct WaterViewGpu
{
	MotionViewData motion; // Offset0, stride192: unchanged native motion ABI.
	column_major float4x4 inverseCurrentRasterViewProjection; // Offset192.
};
struct WaterVertexGpu
{
	float4 currentPosition; // Offset0; xyz body-relative metres, w current-valid.
	float4 previousPosition; // Offset16; xyz previous-body metres, w prior-valid.
	float4 currentSurface; // Offset32; gradientXZ, vertical velocity, 1 + diffuse foam when valid.
};
struct WaterBodyGpu
{
	float4 currentOriginLocal; // Offset0, current origin/current reference, w valid.
	float4 previousOriginLocal; // Offset16, prior origin/prior reference, w valid.
	float4 currentOriginInPreviousReference; // Offset32, camera-only motion.
	float4 scatterAndOpacity; // Offset48: linear RGB and [0,1] layer opacity.
	float4 absorptionAndIor; // Offset64: inverse-metres RGB and IOR >=1.
	uint4 nativeIdentity; // Offset80: native typed visibility lanes, x replaced.
};
[[vk::binding(0,0)]] StructuredBuffer<WaterViewGpu> waterViews;
[[vk::binding(1,0)]] StructuredBuffer<WaterVertexGpu> waterVertices;
[[vk::binding(2,0)]] StructuredBuffer<uint4> waterTriangles;
[[vk::binding(3,0)]] StructuredBuffer<WaterBodyGpu> waterBodies;
[[vk::binding(5,0)]] ByteAddressBuffer waterLocalFoam;
#if WATER_SPILL_NORMALS
// Optional mesh-only immutable buffer, absent from all base layouts.
[[vk::binding(4,0)]] StructuredBuffer<float4> waterSpillNormals;
#endif

#ifndef WATER_SAMPLE_ZERO
#define WATER_SAMPLE_ZERO 0
#endif
#if WATER_SAMPLE_ZERO
#define WATER_SAMPLE sample
#else
#define WATER_SAMPLE
#endif
struct WaterSurfaceVertex
{
	float4 position : SV_Position;
	float3 currentLocal : TEXCOORD0;
	WATER_SAMPLE float4 previousRasterClip : TEXCOORD1;
	WATER_SAMPLE float4 cameraPreviousRasterClip : TEXCOORD2;
	WATER_SAMPLE float invalidity : TEXCOORD3;
	WATER_SAMPLE float cameraInvalidity : TEXCOORD4;
	nointerpolation uint bodyRow : TEXCOORD5;
	nointerpolation uint primitiveId : TEXCOORD6;
	float2 surfaceGradient : TEXCOORD7; // Spill vertices use (u,v) and a separate full normal.
	float diffuseFoam : TEXCOORD8;
#if WATER_SPILL_NORMALS
	float4 fullNormal : TEXCOORD9; // w0 original slope, w1 actual spill normal.
#endif
};

float WaterDiffuseFoam(WaterSurfaceVertex input)
{
#if WATER_SPILL_NORMALS
	// Evaluate a soft, connected ribbon inside the curl. A material weight
	// alone would turn isolated, flat facets almost white as the curl moved.
	// The polynomial tapers to zero with zero slope on all four edges.
	if(input.fullNormal.w>0.5f)
	{
		float u=saturate(input.surfaceGradient.x);
		float v=clamp(input.surfaceGradient.y,-1.0f,1.0f);
		float along=4.0f*u*(1.0f-u);
		float across=1.0f-v*v;
		float feather=along*across;
		return 0.45f*saturate(input.diffuseFoam)*feather*feather;
	}
#endif
	// Ordinary surfaces keep the interpolated optical field. A negative
	// sentinel selects the exact source-local optical cells of this body.
	if(input.diffuseFoam>=0) return input.diffuseFoam;
	uint offset=waterLocalFoam.Load(4u*input.bodyRow);
	if(offset==0) return 0;
	float3 grid=asfloat(waterLocalFoam.Load3(offset));
	uint2 extent=waterLocalFoam.Load2(offset+12u);
	float2 relative=input.currentLocal.xz-waterBodies[input.bodyRow].currentOriginLocal.xz;
	float2 cell=(relative-grid.xy)/grid.z;
	if(any(cell<0)||any(cell>=float2(extent))) return 0;
	uint2 index=uint2(cell);
	return asfloat(waterLocalFoam.Load(offset+20u+4u*(index.y*extent.x+index.x)));
}
#endif
