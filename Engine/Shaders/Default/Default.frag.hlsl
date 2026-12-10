// Surface inputs always preserve the conventional typed visibility target.
// Macro-off builds retain the original descriptor, push and output ABI.
#if defined(TERRAENGINE_SCREEN_SPACE_OMIT_LEGACY_AO) && !defined(TERRAENGINE_SCREEN_SPACE_INPUTS)
#error TERRAENGINE_SCREEN_SPACE_OMIT_LEGACY_AO requires TERRAENGINE_SCREEN_SPACE_INPUTS
#endif
#if defined(TERRAENGINE_SCREEN_SPACE_INPUTS) && !defined(TERRAENGINE_VULKAN_CONVENTIONAL_VISIBILITY_IDENTITY)
#define TERRAENGINE_VULKAN_CONVENTIONAL_VISIBILITY_IDENTITY
#endif
#if defined(TERRAENGINE_SCREEN_SPACE_INPUTS)
#include "DefaultScreenSpaceInputs.hlsli"
#endif
[[vk::binding(0, 0)]] Texture2D globalTextures[];
[[vk::binding(0, 0)]] SamplerState globalSamplers[];

struct MaterialData
{
	float4 BaseColorFactor;
	float4 EmissiveFactor;
	float4 UVTransform;
	float MetallicFactor;
	float RoughnessFactor;
	float NormalScale;
	float OcclusionStrength;
	float AlphaCutoff;
	uint AlphaMode;
	uint ShadingModel;
	uint Flags;
	uint BaseColorTextureIndex;
	uint NormalTextureIndex;
	uint MaskTextureIndex;
	uint OcclusionTextureIndex;
	uint EmissiveTextureIndex;
	uint ShadowBehavior;
	uint4 TerrainControl;
	uint4 TerrainLayerTextureIndices[4];
	uint4 TerrainLayerStableIds[4];
	float4 TerrainLayerBaseColorFactors[16];
	float4 TerrainLayerUVTransforms[16];
};

static const uint kShadingModel_Unlit = 0u;
static const uint kShadingModel_MetallicRoughness = 1u;
static const uint kShadingModel_SpecularGlossiness = 2u;
static const uint kMaterialShadowBehavior_Opaque = 0u;
static const uint kMaterialShadowBehavior_AlphaCutout = 1u;
static const uint kMaterialShadowBehavior_TransparentNoShadow = 2u;
static const uint kMaterialShadowBehavior_TranslucentApproximate = 3u;
static const uint kMaterialShadowBehavior_EmissiveUsesOpacity = 4u;
static const uint kMaterialFlag_TerrainLayerBlend = 1u << 3u;

struct FrameCullingData
{
	float4 frustumPlanes[6];
	float4 cameraPositionAndEpsilon;
	uint4 clusterGridAndLightCount;
	float4 clusterDepthAndViewport;
	column_major float4x4 viewMatrix;
	column_major float4x4 invProjection;
	uint4 renderSettings0; // x: shadowRes, y: shadowFilter, z: retainedLightBudget, w: enableLTC
	uint4 renderSettings1; // x: enableIBL, y: aniso, z: shadowLightBudget, w: uploadedLightBudget
	float4 renderSettings2; // x: indirectStrength, y: aoStrength, z: aoQuality, w: hiZPyramidAvailable
	uint globalTaskCullingEnabled;
	uint taskShaderSupported;
	uint clusteredLightingValid;
	uint clusteredLightingOverflowed;
};

struct GPULight
{
	float4 positionAndType;     // xyz: position, w: type
	float4 directionAndRange;   // xyz: direction, w: range
	float4 colorAndIntensity;   // xyz: color, w: intensity
	float4 coneAnglesAndArea;   // x: innerCos, y: outerCos, z: width, w: height
	float4 shadowAndPadding;    // x: castsShadows, y: shadow texture/point slot, z: ltcAmp, w: ltcInv
	float4 shadowRegion;        // xy: atlas UV offset, zw: atlas UV scale for managed 2D shadow regions
	float4 extraParams;         // x: shadowStrength, y: shadowBias, z: indirectMultiplier, w: authoredPriority
	float4 shadowMatrixC0;      // Column 0 of the CPU light view-projection matrix
	float4 shadowMatrixC1;      // Column 1; keeping columns avoids transposing GLM data
	float4 shadowMatrixC2;      // Column 2; used by directional/spot/area shadow sampling
	float4 shadowMatrixC3;      // Column 3; point shadows still use cubemap face depth
};

struct ClusterData
{
	uint offset;
	uint count;
	uint2 padding;
	float3 minBounds;
	float minBoundsPadding;
	float3 maxBounds;
	float maxBoundsPadding;
};

[[vk::binding(1, 0)]] StructuredBuffer<MaterialData> allMaterials;
[[vk::binding(2, 0)]] StructuredBuffer<FrameCullingData> frameCullingData;
[[vk::binding(4, 0)]] StructuredBuffer<GPULight> globalLights;
[[vk::binding(5, 0)]] StructuredBuffer<ClusterData> clusterGrid;
[[vk::binding(6, 0)]] StructuredBuffer<uint> lightIndices;
[[vk::binding(8, 0)]] SamplerState pointShadowSampler;
[[vk::binding(9, 0)]] StructuredBuffer<uint> globalBuffers[];
#include "RenderInstanceAbi.hlsli"
[[vk::binding(19, 0)]] Texture2D<float> ambientOcclusionTexture;
[[vk::binding(20, 0)]] TextureCube pointShadowCubes[32];

#pragma pack_matrix(column_major)
#include "../Geometry/TerraGeometryContract.hlsli"
#include "../Geometry/TerraWorldReferenceFrame.hlsli"

struct PushConstants
{
	column_major float4x4 viewProj;
	column_major float4x4 model;
	uint materialIndex;
	uint meshDataIndex;
	uint textureIndex;
	uint vrsActive;
	uint taskCullingEnabled;
	uint statsSlotIndex;
	float cullingEpsilon;
	uint lightDataOffset;
	uint clusterDataOffset;
	uint lightIndexOffset;
	uint indirectDrawOffset;
	uint virtualMeshletOffset;
	uint virtualMeshletCount;
	uint selectedVirtualLod;
	uint virtualGeometryFlags;
	uint selectedVirtualClusterOffset;
	uint selectedVirtualClusterCount;
	uint selectedVirtualPageNeedOffset;
	uint selectedVirtualPageNeedCount;
	uint virtualGeometryPacketBufferIndex;
	uint virtualGeometryBatchBufferIndex;
	uint virtualGeometryPagePayloadBufferIndex; // Mirrors C++ PushConstants even though fragment shading currently only needs common material/debug fields.
	uint virtualGeometryPayloadSource;
	uint virtualGeometryEmittedSource;
	uint virtualGeometryPagePayloadByteOffset;
	uint virtualGeometryPagePayloadByteSize;
	uint virtualGeometryPacketDescriptorIndex;
	float4 editorTint;
};

#if !defined(TERRAENGINE_DEFAULT_SURFACE_LIBRARY)
[[vk::push_constant]] ConstantBuffer<PushConstants> SceneUniforms;
#endif

// The mesh stage and every compatible authored surface shader consume one
// installed geometry contract for static and animated page output.
#define PSIn TerraSurfaceInput

static const uint kLightTypeDirectional = 0u;
static const uint kLightTypePoint = 1u;
static const uint kLightTypeSpot = 2u;
static const uint kLightTypeAreaRect = 3u;
static const uint kMaxStatsSlots = 16u;
static const uint kMaxShadowResourceSlots = 32u;
static const float kPi = 3.14159265f;
static const float kDirectionalShadowNear = 0.1f;
static const float kDirectionalShadowFar = 180.0f;
static const float kDirectionalShadowExtent = 40.0f;
static const float kPerspectiveShadowNear = 0.1f;
static const float kDirectionalShadowBias = 0.0015f;
static const float kSpotShadowBias = 0.0020f;
static const float kPointShadowBias = 0.0050f;
static const float kAreaShadowBias = 0.0020f;
// Microfacet BRDFs become undefined at exactly-zero roughness because the
// normal-distribution term can evaluate 0 / 0. Keep a tiny floor so polished
// materials still look sharp without producing optimized-build NaNs.
static const float kMinimumPerceptualRoughness = 0.045f;
static const uint kMaxBindlessTextureCount = 1024u;
// Match the sky system rule: once the sun is roughly ten degrees below the
// horizon, direct sunlight should no longer illuminate scene geometry.
static const float kDirectionalLightNightHeight = -0.17364818f;
static const uint kMeshletCullFlagFrustum = 1u;
static const uint kMeshletCullFlagCone = 2u;
static const uint kMeshletCullFlagUnavailable = 4u;
static const uint kVirtualGeometryDebugModeLOD = 1u;
static const uint kVirtualGeometryDebugModeMeshletId = 2u;
static const uint kVirtualGeometryDebugModeBounds = 3u;
static const uint kVirtualGeometryDebugModeCulling = 4u;
static const uint kVirtualGeometryDebugModeHiZ = 5u;
static const uint kVirtualGeometryDebugModeResidency = 6u;
static const uint kVirtualGeometryDebugModeError = 7u;
static const uint kVirtualGeometryDebugModeCluster = 8u;
// Point lights with zero height relative to a surface have almost no Lambert
// term on grazing faces. This small wrapped term approximates nearby bounce and
// finite light size until full global illumination/area-light sampling exists.
static const float kLocalIndirectWrap = 0.55f;
static const float kLocalIndirectStrength = 0.24f;
static const float kLocalIndirectMaxMultiplier = 16.0f;
// Reuse the squared length when a caller already needs it for attenuation.
float3 SafeNormalizeWithLength(float3 value, float3 fallback, float lenSq)
{
	if (lenSq <= 1e-8f || !all(isfinite(value)))
	{
		return fallback;
	}
	return value * rsqrt(lenSq);
}

float3 SafeNormalize(float3 value, float3 fallback)
{
	return SafeNormalizeWithLength(value, fallback, dot(value, value));
}

static const float kLocalIndirectBounceFloor = 0.12f;

float3 BuildLightingNormal(float3 vertexNormal, float3 worldPosition, float2 uv, float3 sampledNormal, float normalScale, float4 bakedTangent)
{
	const float3 n = SafeNormalize(vertexNormal, float3(0.0f, 1.0f, 0.0f));
	const float3 fallbackTangentSeed = abs(n.y) < 0.999f
		? float3(0.0f, 1.0f, 0.0f)
		: float3(1.0f, 0.0f, 0.0f);
	const float3 fallbackTangent = SafeNormalize(cross(fallbackTangentSeed, n), float3(1.0f, 0.0f, 0.0f));
	const float3 orthogonalTangent = bakedTangent.xyz - n * dot(bakedTangent.xyz, n);
	const float3 t = SafeNormalize(orthogonalTangent, fallbackTangent);
	const float tangentSign = bakedTangent.w < 0.0f ? -1.0f : 1.0f;
	const float3 b = SafeNormalize(cross(n, t) * tangentSign, SafeNormalize(cross(n, fallbackTangent), float3(0.0f, 0.0f, 1.0f)));
	const float3x3 tbn = float3x3(t, b, n);

	// Some generated or imported meshes do not have a valid tangent basis. A
	// release shader that normalizes a zero or parallel tangent can produce NaN
	// lighting, which shows up as optimized/export-only speckled pixels. Fall
	// back to the geometric normal whenever the sampled normal or TBN output is
	// not finite.
	float3 unpackedNormal = sampledNormal * 2.0f - 1.0f;
	if (!all(isfinite(unpackedNormal)) || dot(unpackedNormal, unpackedNormal) <= 1e-8f)
	{
		unpackedNormal = float3(0.0f, 0.0f, 1.0f);
	}
	const float3 scaledNormal = SafeNormalize(lerp(float3(0.0f, 0.0f, 1.0f), unpackedNormal, saturate(normalScale)), float3(0.0f, 0.0f, 1.0f));
	return SafeNormalize(mul(scaledNormal, tbn), n);
}

uint ComputeClusterIndex(PSIn input, FrameCullingData frame)
{
	const uint3 gridDim = max(frame.clusterGridAndLightCount.xyz, uint3(1u, 1u, 1u));
	const float2 viewport = max(frame.clusterDepthAndViewport.zw, float2(1.0, 1.0));
	const uint x = min((uint)((input.position.x / viewport.x) * gridDim.x), gridDim.x - 1u);
	const uint y = min((uint)((input.position.y / viewport.y) * gridDim.y), gridDim.y - 1u);
	const uint z = min((uint)(saturate(input.position.z) * gridDim.z), gridDim.z - 1u);
	return x + y * gridDim.x + z * (gridDim.x * gridDim.y);
}

float ComputePointAttenuation(float distanceSq, float lightRange)
{
	const float range = max(lightRange, 0.001f);
	const float rangeSq = range * range;

	// Inverse square law
	const float attenuation = 1.0f / (distanceSq + 0.0001f);

	// Smooth range windowing (Epic Games approach)
	const float distanceOverRangeSq = distanceSq / rangeSq;
	const float windowFactor = saturate(1.0f - (distanceOverRangeSq * distanceOverRangeSq));

	return attenuation * (windowFactor * windowFactor);
}

float SampleShadowPCF(Texture2D shadowMap, SamplerState shadowSampler, float2 uv, float depthNdc, float bias, uint filterSize, float2 texelSize)
{
	if (!all(isfinite(uv)) || !isfinite(depthNdc))
	{
		return 1.0f;
	}

	if (filterSize <= 1u)
	{
		const float shadowDepth = shadowMap.Sample(shadowSampler, uv).r;
		if (!isfinite(shadowDepth))
		{
			return 1.0f;
		}
		return (depthNdc - bias) <= shadowDepth ? 1.0f : 0.0f;
	}

	float visibility = 0.0f;
	float weight = 0.0f;
	int range = (int)(filterSize / 2u);

	for (int y = -range; y <= range; ++y)
	{
		for (int x = -range; x <= range; ++x)
		{
			const float2 offset = float2((float)x, (float)y) * texelSize;
			const float tapDepth = shadowMap.Sample(shadowSampler, uv + offset).r;
			if (!isfinite(tapDepth))
			{
				weight += 1.0f;
				visibility += 1.0f;
				continue;
			}
			visibility += (depthNdc - bias) <= tapDepth ? 1.0f : 0.0f;
			weight += 1.0f;
		}
	}
	return visibility / weight;
}

float ComputePerspectiveShadowDepth01(float forwardDistance, float farPlane)
{
	const float nearPlane = kPerspectiveShadowNear;
	const float safeFar = max(farPlane, nearPlane + 0.001f);
	const float safeDistance = max(forwardDistance, nearPlane);
	// Spot, point, and area shadow maps are rendered through hardware
	// perspective projections, so receivers must compare against the same
	// non-linear depth that the depth attachment stored.
	return saturate(safeFar / (safeFar - nearPlane) - (safeFar * nearPlane) / ((safeFar - nearPlane) * safeDistance));
}

float4 TransformShadowClip(GPULight light, float3 worldPosition)
{
	const float4 world = float4(worldPosition, 1.0f);
	// C++ uploads the exact GLM matrix columns that rendered the shadow map.
	// Multiplying by columns here keeps the receiver projection bit-for-bit in
	// the same convention as the shadow pass instead of rebuilding it manually.
	return light.shadowMatrixC0 * world.x
		+ light.shadowMatrixC1 * world.y
		+ light.shadowMatrixC2 * world.z
		+ light.shadowMatrixC3 * world.w;
}

float SampleProjectedShadowMap(Texture2D shadowMap, SamplerState shadowSampler, GPULight light, FrameCullingData frame, float3 worldPosition, float fallbackBias, float2 texelSize, float biasScale = 1.0f)
{
	const float4 shadowClip = TransformShadowClip(light, worldPosition);
	if (shadowClip.w <= 1e-5f)
	{
		return 1.0f;
	}

	const float3 shadowNdc = shadowClip.xyz / shadowClip.w;
	if (shadowNdc.z < 0.0f || shadowNdc.z > 1.0f)
	{
		return 1.0f;
	}

	float2 uv = shadowNdc.xy * 0.5f + 0.5f;
	if (any(uv < float2(0.0f, 0.0f)) || any(uv > float2(1.0f, 1.0f)))
	{
		return 1.0f;
	}
	const float2 regionScale = max(light.shadowRegion.zw, float2(0.0001f, 0.0001f));
	uv = light.shadowRegion.xy + uv * regionScale;

	const float authoredBias = max(light.extraParams.y, 0.0f);
	return SampleShadowPCF(shadowMap, shadowSampler, uv, shadowNdc.z, max(fallbackBias, authoredBias) * biasScale, frame.renderSettings0.y, texelSize);
}

float SampleDirectionalShadow(GPULight light, FrameCullingData frame, float3 worldPosition)
{
	if (light.shadowAndPadding.x <= 0.5f || light.shadowAndPadding.y < 0.0f)
	{
		return 1.0f;
	}

	const uint shadowTextureIndex = (uint)(light.shadowAndPadding.y + 0.5f);
	const uint nonUniformIndex = NonUniformResourceIndex(min(shadowTextureIndex, kMaxBindlessTextureCount - 1u));
	// Directional lights use the cone fields for depth-image metadata. The
	// filter stays in texels and the bias stays in world units at every tier.
	const float2 texelSize = 1.0f / max(light.coneAnglesAndArea.x, 1.0f);
	return SampleProjectedShadowMap(globalTextures[nonUniformIndex], globalSamplers[nonUniformIndex], light, frame, worldPosition,
		kDirectionalShadowBias, texelSize, light.coneAnglesAndArea.y);
}

float SampleSpotShadow(GPULight light, FrameCullingData frame, float3 worldPosition)
{
	if (light.shadowAndPadding.x <= 0.5f || light.shadowAndPadding.y < 0.0f)
	{
		return 1.0f;
	}

	const uint shadowTextureIndex = (uint)(light.shadowAndPadding.y + 0.5f);
	const uint nonUniformIndex = NonUniformResourceIndex(min(shadowTextureIndex, kMaxBindlessTextureCount - 1u));
	const float res = (float)frame.renderSettings0.x;
	const float2 texelSize = 1.0f / max(res, 512.0f);
	return SampleProjectedShadowMap(globalTextures[nonUniformIndex], globalSamplers[nonUniformIndex], light, frame, worldPosition, kSpotShadowBias, texelSize);
}

float SamplePointShadow(GPULight light, float3 worldPosition)
{
	if (light.shadowAndPadding.x <= 0.5f || light.shadowAndPadding.y < 0.0f)
	{
		return 1.0f;
	}

	const float3 toPoint = worldPosition - light.positionAndType.xyz;
	const float3 sampleDir = SafeNormalize(toPoint, float3(0.0, 0.0, 1.0));
	const uint shadowSlot = min((uint)(light.shadowAndPadding.y + 0.5f), kMaxShadowResourceSlots - 1u);
	const uint nonUniformSlot = NonUniformResourceIndex(shadowSlot);
	const float sampledDepth = pointShadowCubes[nonUniformSlot].Sample(pointShadowSampler, sampleDir).r;
	if (!isfinite(sampledDepth))
	{
		return 1.0f;
	}
	const float faceForwardDistance = max(max(abs(toPoint.x), abs(toPoint.y)), abs(toPoint.z));
	const float range = max(light.directionAndRange.w, 0.1f);
	const float depthNdc = ComputePerspectiveShadowDepth01(faceForwardDistance, range);
	const float authoredBias = max(light.extraParams.y, 0.0f);
	return (depthNdc - max(kPointShadowBias, authoredBias)) <= sampledDepth ? 1.0f : 0.0f;
}

float SampleAreaShadow(GPULight light, FrameCullingData frame, float3 worldPosition)
{
	if (light.shadowAndPadding.x <= 0.5f || light.shadowAndPadding.y < 0.0f)
	{
		return 1.0f;
	}

	const uint shadowTextureIndex = (uint)(light.shadowAndPadding.y + 0.5f);
	const uint nonUniformIndex = NonUniformResourceIndex(min(shadowTextureIndex, kMaxBindlessTextureCount - 1u));
	const float range = max(light.directionAndRange.w, 0.1f);
	const float width = max(light.coneAnglesAndArea.z, 0.1f);
	const float height = max(light.coneAnglesAndArea.w, 0.1f);
	const float res = (float)frame.renderSettings0.x;
	const float2 texel = 1.0f / max(res, 512.0f);
	const float kernelScale = saturate(max(width, height) / max(range, 0.1f)) * 2.0f;
	return SampleProjectedShadowMap(globalTextures[nonUniformIndex], globalSamplers[nonUniformIndex], light, frame, worldPosition, kAreaShadowBias, texel * kernelScale);
}

float ComputeShadowFactor(GPULight light, FrameCullingData frame, float3 worldPosition, uint lightType)
{
	// Manual debug switch for shadow isolation. It defaults off so runtime
	// builds sample the real shadow maps, while a future release-only issue can
	// still force fully open visibility without changing CPU shadow submission.
	static const bool kForceOpenShadowsForArtifactIsolation = false;
	if (kForceOpenShadowsForArtifactIsolation)
	{
		return 1.0f;
	}

	// The light budget can retain many unshadowed lights. In that case there
	// is no shadow resource to sample, regardless of the light's shape.
	if (light.shadowAndPadding.x <= 0.5f || light.shadowAndPadding.y < 0.0f)
	{
		return 1.0f;
	}
	float rawVisibility = 1.0f;
	if (lightType == kLightTypeDirectional)
	{
		rawVisibility = SampleDirectionalShadow(light, frame, worldPosition);
	}
	else if (lightType == kLightTypePoint)
	{
		rawVisibility = SamplePointShadow(light, worldPosition);
	}
	else if (lightType == kLightTypeSpot)
	{
		rawVisibility = SampleSpotShadow(light, frame, worldPosition);
	}
	else if (lightType == kLightTypeAreaRect)
	{
		rawVisibility = SampleAreaShadow(light, frame, worldPosition);
	}

	// LightComponent::shadowStrength is packed in extraParams.x. A strength of
	// zero intentionally disables darkening while preserving the shadow-map
	// assignment for diagnostics; one applies the sampled visibility directly.
	return lerp(1.0f, rawVisibility, saturate(light.extraParams.x));
}

float D_GGX(float nDotH, float roughness)
{
	roughness = max(roughness, kMinimumPerceptualRoughness);
	float a = roughness * roughness;
	float a2 = a * a;
	float d = (nDotH * a2 - nDotH) * nDotH + 1.0;
	return a2 / max(kPi * d * d, 1e-8f);
}

float V_SmithJointSchlick(float nDotL, float nDotV, float roughness)
{
	roughness = max(roughness, kMinimumPerceptualRoughness);
	float a = roughness * roughness;
	float ggxV = nDotL * (nDotV * (1.0 - a) + a);
	float ggxL = nDotV * (nDotL * (1.0 - a) + a);
	return 0.5 / (ggxV + ggxL + 0.00001); // 0.5 is already combined with the 1/4 factor of Cook-Torrance denominator
}

float3 F_Schlick(float cosTheta, float3 f0)
{
	float f = pow(1.0 - cosTheta, 5.0);
	return f0 + (1.0 - f0) * f;
}

float3 EvaluateLocalIndirectDiffuse(GPULight light, FrameCullingData frame, float rawNDotL, float attenuation, float3 albedo, float metallic, float roughness)
{
	// Artists can deliberately push this above 1 for editor/debug setups with
	// low lights. Clamp only the upper bound so accidental huge values do not
	// flood the scene with distance-attenuated fill.
	const float indirectMultiplier = clamp(light.extraParams.z, 0.0f, kLocalIndirectMaxMultiplier);
	const float globalIndirectStrength = saturate(frame.renderSettings2.x / 8.0f) * 8.0f;
	if (indirectMultiplier <= 0.0f || globalIndirectStrength <= 0.0f || attenuation <= 0.0f)
	{
		return float3(0.0f, 0.0f, 0.0f);
	}

	// The wrapped and broad terms cover grazing faces. The floor represents
	// first-bounce local spill, so faces turned fully away from a nearby low
	// light are not pitch black while they remain inside the light radius.
	const float wrappedNoL = saturate((rawNDotL + kLocalIndirectWrap) / (1.0f + kLocalIndirectWrap));
	const float broadFill = 0.22f * saturate(1.0f + rawNDotL);
	const float bounceVisibility = max(max(wrappedNoL, broadFill), kLocalIndirectBounceFloor);
	const float diffuseMaterialWeight = (1.0f - saturate(metallic)) * lerp(0.55f, 1.0f, saturate(roughness));
	const float3 radiance = light.colorAndIntensity.rgb * light.colorAndIntensity.w;
	const float3 diffuse = albedo / kPi;
	return diffuse * radiance * attenuation * bounceVisibility * diffuseMaterialWeight * indirectMultiplier * globalIndirectStrength * kLocalIndirectStrength;
}

float ComputeDirectionalLightVisibility(float3 lightDir)
{
	// The directional light points from the surface toward the sun. When its Y
	// component falls below the threshold, the sun is far enough under the
	// horizon that direct sunlight should be fully gone.
	return smoothstep(kDirectionalLightNightHeight, 0.0f, lightDir.y);
}

float3 EvaluateDirectionalLight(GPULight light, float3 normal, float3 viewDir, float3 albedo, float metallic, float roughness)
{
	const float3 lightDir = SafeNormalize(-light.directionAndRange.xyz, float3(0.0, -1.0, 0.0));
	const float lightVisibility = ComputeDirectionalLightVisibility(lightDir);
	if (lightVisibility <= 0.0f) return float3(0.0f, 0.0f, 0.0f);

	const float nDotL = saturate(dot(normal, lightDir));
	if (nDotL <= 0.0f) return float3(0.0f, 0.0f, 0.0f);

	const float3 halfVector = SafeNormalize(lightDir + viewDir, lightDir);
	const float nDotV = saturate(dot(normal, viewDir)) + 1e-5f;
	const float nDotH = saturate(dot(normal, halfVector));
	const float vDotH = saturate(dot(viewDir, halfVector));

	const float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, saturate(metallic));
	const float3 F = F_Schlick(vDotH, f0);
	const float D = D_GGX(nDotH, roughness);
	const float V = V_SmithJointSchlick(nDotL, nDotV, roughness);

	const float3 specular = D * V * F;
	const float3 kD = (1.0 - F) * (1.0 - saturate(metallic));
	const float3 diffuse = kD * albedo / kPi;

	const float3 radiance = light.colorAndIntensity.rgb * light.colorAndIntensity.w;
	return (diffuse + specular) * radiance * nDotL * lightVisibility;
}

float3 EvaluateLocalDirect(float3 lightDir, float rawNDotL, float attenuation, float3 radiance,
	float3 normal, float3 viewDir, float3 albedo, float metallic, float roughness)
{
	const float nDotL = saturate(rawNDotL);
	if (nDotL <= 0.0f) return float3(0.0f, 0.0f, 0.0f);

	const float3 halfVector = SafeNormalize(lightDir + viewDir, lightDir);
	const float nDotV = saturate(dot(normal, viewDir)) + 1e-5f;
	const float nDotH = saturate(dot(normal, halfVector));
	const float vDotH = saturate(dot(viewDir, halfVector));

	const float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, saturate(metallic));
	const float3 F = F_Schlick(vDotH, f0);
	const float D = D_GGX(nDotH, roughness);
	const float V = V_SmithJointSchlick(nDotL, nDotV, roughness);

	const float3 specular = D * V * F;
	const float3 kD = (1.0 - F) * (1.0 - saturate(metallic));
	const float3 diffuse = kD * albedo / kPi;

	return (diffuse + specular) * radiance * nDotL * attenuation;
}

float3 EvaluateLocalLight(GPULight light, FrameCullingData frame, float3 worldPosition, float3 normal,
	float3 viewDir, float3 albedo, float metallic, float roughness, float shadowFactor, bool isSpot)
{
	// Direct and bounce lighting use the same direction, distance and range.
	// Compute those once per light and skip both terms outside its influence.
	const float3 toLight = light.positionAndType.xyz - worldPosition;
	const float distanceSq = dot(toLight, toLight);
	const float attenuation = ComputePointAttenuation(distanceSq, light.directionAndRange.w);
	if (attenuation <= 0.0f) return float3(0.0f, 0.0f, 0.0f);

	const float3 lightDir = SafeNormalizeWithLength(toLight, float3(0.0, -1.0, 0.0), distanceSq);
	const float rawNDotL = dot(normal, lightDir);
	float coneAttenuation = 1.0f;
	if (isSpot)
	{
		const float3 spotDir = SafeNormalize(-light.directionAndRange.xyz, float3(0.0, -1.0, 0.0));
		const float cosTheta = dot(lightDir, spotDir);
		const float innerCos = light.coneAnglesAndArea.x;
		const float outerCos = light.coneAnglesAndArea.y;
		coneAttenuation = saturate((cosTheta - outerCos) / max(innerCos - outerCos, 0.0001));
	}

	const float3 radiance = light.colorAndIntensity.rgb * light.colorAndIntensity.w;
	const float3 direct = EvaluateLocalDirect(lightDir, rawNDotL, attenuation, radiance, normal, viewDir,
		albedo, metallic, roughness);
	const float3 indirect = EvaluateLocalIndirectDiffuse(light, frame, rawNDotL, attenuation, albedo, metallic, roughness);
	// The local bounce term respects the same cone and shadow visibility as
	// direct lighting. Apply each factor to both terms before adding them.
	return direct * coneAttenuation * shadowFactor + indirect * coneAttenuation * shadowFactor;
}

float3 EvaluateAreaLightLTC(GPULight light, float3 worldPosition, float3 normal, float3 viewDir, float3 albedo, float metallic, float roughness)
{
	const float3 toLight = light.positionAndType.xyz - worldPosition;
	const float distanceAttenuation = ComputePointAttenuation(dot(toLight, toLight), light.directionAndRange.w);
	const float nDotL = saturate(dot(normal, SafeNormalize(toLight, float3(0.0, -1.0, 0.0))));
	const float areaScale = max(light.coneAnglesAndArea.z * light.coneAnglesAndArea.w, 0.001);
	const uint amplitudeLutIndex = (uint)(light.shadowAndPadding.z + 0.5f);
	const uint inverseLutIndex = (uint)(light.shadowAndPadding.w + 0.5f);
	const uint ampResource = NonUniformResourceIndex(amplitudeLutIndex);
	const uint invResource = NonUniformResourceIndex(inverseLutIndex);
	const float2 lutUv = float2(saturate(roughness), saturate(1.0f - dot(normal, viewDir)));
	const float4 amplitudeLut = globalTextures[ampResource].Sample(globalSamplers[ampResource], lutUv);
	const float4 inverseLut = globalTextures[invResource].Sample(globalSamplers[invResource], lutUv);
	const float ltcDiffuseScale = max(amplitudeLut.x, 0.05f);
	const float ltcSpecularScale = max(amplitudeLut.y, 0.05f);
	const float3 warpedNormal = SafeNormalize(float3(
		normal.x * inverseLut.x + normal.y * inverseLut.y,
		normal.x * inverseLut.z + normal.y * inverseLut.w,
		normal.z), normal);
	const float3 lightDir = SafeNormalize(toLight, float3(0.0, -1.0, 0.0));
	const float3 halfVector = SafeNormalize(lightDir + viewDir, lightDir);
	const float warpedNdotL = saturate(dot(warpedNormal, lightDir));
	const float specPower = lerp(96.0, 6.0, saturate(roughness));
	const float specularTerm = pow(saturate(dot(warpedNormal, halfVector)), specPower);
	const float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, saturate(metallic));
	const float3 diffuse = albedo * (1.0 - saturate(metallic)) / kPi;
	const float3 specular = f0 * specularTerm;
	const float3 radiance = light.colorAndIntensity.rgb * light.colorAndIntensity.w;
	return (diffuse * ltcDiffuseScale + specular * ltcSpecularScale) * radiance * warpedNdotL * distanceAttenuation * areaScale * 0.1;
}

float3 EvaluateSingleLight(uint lightIndex, PSIn input, FrameCullingData frame, float3 normal, float3 viewDir, float3 albedo, float metallic, float roughness, uint lightDataOffset)
{
	const GPULight light = globalLights[lightDataOffset + lightIndex];
	const uint lightType = (uint)(light.positionAndType.w + 0.5);
	const float shadowFactor = ComputeShadowFactor(light, frame, input.worldPosition, lightType);
	if (lightType == kLightTypeDirectional)
	{
		return EvaluateDirectionalLight(light, normal, viewDir, albedo, metallic, roughness) * shadowFactor;
	}
	if (lightType == kLightTypeAreaRect && frame.renderSettings0.w > 0u)
	{
		return EvaluateAreaLightLTC(light, input.worldPosition, normal, viewDir, albedo, metallic, roughness) * shadowFactor;
	}
	if (lightType == kLightTypePoint || lightType == kLightTypeSpot || lightType == kLightTypeAreaRect)
	{
		// Area lights use point evaluation as their existing LTC fallback.
		return EvaluateLocalLight(light, frame, input.worldPosition, normal, viewDir, albedo, metallic, roughness,
			shadowFactor, lightType == kLightTypeSpot);
	}
	return float3(0.0, 0.0, 0.0);
}

float3 EvaluateIBL(FrameCullingData frame, float3 normal, float3 viewDir, float3 albedo, float metallic, float roughness, float ambientOcclusion
#if defined(TERRAENGINE_SCREEN_SPACE_INPUTS)
	, inout DefaultScreenSpaceInputs screenInputs
#endif
)
{
	const float globalIndirectStrength = saturate(frame.renderSettings2.x / 8.0f) * 8.0f;
	if (globalIndirectStrength <= 0.0f)
	{
		return float3(0.0f, 0.0f, 0.0f);
	}

	const float skyVisibility = saturate(normal.y * 0.5f + 0.5f);
	const float3 horizon = float3(0.18f, 0.22f, 0.28f);
	const float3 zenith = float3(0.45f, 0.55f, 0.72f);
	const float3 ground = float3(0.06f, 0.055f, 0.05f);
	const float3 irradiance = lerp(ground, lerp(horizon, zenith, skyVisibility), skyVisibility);
	const float3 diffuse = albedo * (1.0f - saturate(metallic)) * irradiance / kPi;
	const float3 reflectDir = reflect(-viewDir, normal);
	const float reflectionWeight = pow(saturate(reflectDir.y * 0.5f + 0.5f), lerp(1.0f, 0.25f, saturate(roughness)));
	const float3 f0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, saturate(metallic));
	const float3 specular = f0 * irradiance * reflectionWeight * (1.0f - 0.65f * saturate(roughness));
#if defined(TERRAENGINE_SCREEN_SPACE_INPUTS)
	// Factor only this existing environment contribution. Local-light indirect
	// remains in the HDR color and is never silently replaced a second time.
	// Incident terms contain no receiving albedo/F0/AO; copied material weights
	// carry those exactly once for HDR + weight*(replacement - fallback).
	screenInputs.environmentIncident = irradiance * reflectionWeight;
	screenInputs.diffuseIncident = irradiance;
	screenInputs.environmentWeight = f0 * (1.0f - 0.65f * saturate(roughness))
		* globalIndirectStrength * ambientOcclusion;
	screenInputs.diffuseWeight = albedo * (1.0f - saturate(metallic)) / kPi
		* globalIndirectStrength * ambientOcclusion;
#endif
	return (diffuse + specular) * globalIndirectStrength * ambientOcclusion;
}

float SampleScreenAmbientOcclusion(PSIn input, FrameCullingData frame)
{
	const float2 viewport = max(frame.clusterDepthAndViewport.zw, float2(1.0f, 1.0f));
	const int2 maxPixel = int2(max(viewport, float2(1.0f, 1.0f))) - int2(1, 1);
	const int2 pixel = clamp(int2(input.position.xy), int2(0, 0), maxPixel);
	// The AO pass stores visibility, not darkness: 1 means fully open and
	// lower values mean nearby depth created contact occlusion.
	const float visibility = ambientOcclusionTexture.Load(uint3(uint2(pixel), 0));
	return isfinite(visibility) ? saturate(visibility) : 1.0f;
}

float3 BuildHeatmapColor(float normalizedLightCount)
{
	const float t = saturate(normalizedLightCount);
	return lerp(float3(0.0, 0.2, 1.0), float3(1.0, 0.2, 0.0), t);
}

float3 ApplyEditorTint(float3 color, float4 editorTint)
{
	return lerp(color, editorTint.rgb, saturate(editorTint.a));
}

float3 BuildVirtualGeometryHashColor(uint value)
{
	value ^= value >> 16u;
	value *= 0x7feb352du;
	value ^= value >> 15u;
	value *= 0x846ca68bu;
	value ^= value >> 16u;
	return float3(
		(float)(value & 255u) / 255.0f,
		(float)((value >> 8u) & 255u) / 255.0f,
		(float)((value >> 16u) & 255u) / 255.0f);
}

float3 BuildVirtualGeometryDebugColor(uint debugMode, PSIn input, FrameCullingData frame, uint stablePrimitiveId, PushConstants uniforms)
{
	const uint virtualActive = uniforms.virtualGeometryFlags & 1u;
	const uint failOpen = (uniforms.virtualGeometryFlags >> 1u) & 1u;
	const uint selectedLod = input.virtualGeometryDebugData & 0xFFu;
	const uint selectedClusterCount = (input.virtualGeometryDebugData >> 8u) & 0xFFu;
	const uint packedMissingPageCount = (input.virtualGeometryDebugData >> 16u) & 0xFFu;
	const uint clusterHashSeed = (input.virtualGeometryDebugData >> 24u) & 0xFFu;
	const uint missingPageCount = max(uniforms.selectedVirtualPageNeedCount, packedMissingPageCount);
	const bool hiZTrusted = frame.renderSettings2.w > 0.5f;
	if (debugMode == kVirtualGeometryDebugModeLOD)
	{
		// LOD mode: every selected detail level receives a stable hash color.
		return BuildVirtualGeometryHashColor(selectedLod + 17u);
	}
	if (debugMode == kVirtualGeometryDebugModeMeshletId)
	{
		// Meshlet Id mode: dense patches show up as rapid per-meshlet color changes.
		return BuildVirtualGeometryHashColor(input.meshletIndex + 31u);
	}
	if (debugMode == kVirtualGeometryDebugModeBounds)
	{
		if ((input.meshletCullFlags & kMeshletCullFlagUnavailable) != 0u)
		{
			return float3(1.0f, 0.0f, 1.0f);
		}
		// Bounds mode: blue means small projected groups, yellow means large groups.
		const float radiusBand = saturate(log2(max(input.meshletBoundsRadius, 1e-5f) * 64.0f + 1.0f) / 8.0f);
		return lerp(float3(0.05f, 0.25f, 1.0f), float3(1.0f, 0.9f, 0.05f), radiusBand);
	}
	if (debugMode == kVirtualGeometryDebugModeCulling)
	{
		if ((input.meshletCullFlags & kMeshletCullFlagUnavailable) != 0u)
		{
			return float3(1.0f, 0.0f, 1.0f);
		}
		if ((input.meshletCullFlags & kMeshletCullFlagFrustum) != 0u)
		{
			return float3(1.0f, 0.0f, 0.15f);
		}
		if ((input.meshletCullFlags & kMeshletCullFlagCone) != 0u)
		{
			return float3(1.0f, 0.55f, 0.05f);
		}
		// Culling mode: visible meshlets are green, or cyan when Hi-Z is trusted.
		return hiZTrusted ? float3(0.05f, 0.8f, 1.0f) : float3(0.1f, 0.85f, 0.25f);
	}
	if (debugMode == kVirtualGeometryDebugModeHiZ)
	{
		if (failOpen != 0u)
		{
			return float3(1.0f, 0.0f, 0.15f);
		}
		// Hi-Z mode: cyan means the current-view pyramid is available; gray means missing.
		return hiZTrusted ? float3(0.05f, 0.8f, 1.0f) : float3(0.35f, 0.35f, 0.35f);
	}
	if (debugMode == kVirtualGeometryDebugModeResidency)
	{
		if (virtualActive == 0u)
		{
			return float3(0.55f, 0.35f, 0.1f);
		}
		// Residency mode: orange highlights requested or missing high-detail pages.
		return missingPageCount > 0u ? float3(1.0f, 0.55f, 0.05f) : float3(0.0f, 0.75f, 0.45f);
	}
	if (debugMode == kVirtualGeometryDebugModeError)
	{
		if (failOpen != 0u)
		{
			return float3(1.0f, 0.0f, 0.15f);
		}
		// Error mode: clean selections are cyan, while page pressure turns orange.
		return missingPageCount > 0u ? float3(1.0f, 0.55f, 0.05f) : float3(0.2f, 0.9f, 0.9f);
	}
	if (debugMode == kVirtualGeometryDebugModeCluster)
	{
		// Cluster mode: selected cluster identity and the authored primitive order
		// drive a stable hash color without requiring a second live color target.
		const uint clusterSeed = clusterHashSeed + selectedClusterCount * 101u + stablePrimitiveId;
		return BuildVirtualGeometryHashColor(clusterSeed + 73u);
	}
	return float3(0.0f, 0.0f, 0.0f);
}

#if !defined(TERRAENGINE_DEFAULT_SURFACE_LIBRARY)
// Conventional Scene/Game/capture pipelines compile this explicit Vulkan-only
// variant when their render pass owns the matching integer identity target.
// Shadow pipelines deliberately omit the define and retain their one-target
// ABI, so a shadow pass can never bind an unpaired visibility attachment.
#if defined(TERRAENGINE_VULKAN_CONVENTIONAL_VISIBILITY_IDENTITY)
struct ConventionalVisibilityOutput
{
	float4 color : SV_Target0;
	// These lanes identify the exact fragment producer; they are typed integer
	// attachment data, never a debug-color encoding that presentation may alter.
	uint4 identity : SV_Target1;
};

ConventionalVisibilityOutput MakeConventionalVisibilityOutput(float4 color,
	uint stablePrimitiveId, uint4 objectIdentity)
{
	ConventionalVisibilityOutput output;
	output.color = color;
	// Lane y is a one-based immutable RenderFrameSnapshot table key. Grouped
	// mesh work forwards it from its own stream record; ordinary direct and VG
	// draws receive it through the page-need-offset ABI lane. Task/mesh shaders
	// never consume that offset, while indirectDrawOffset remains reserved for
	// the Vulkan indirect-command buffer base. Lane z remains the optional VG
	// descriptor refinement, never direct-object proof.
	const uint identityIndex = objectIdentity.x != 0u
		? objectIdentity.x : SceneUniforms.selectedVirtualPageNeedOffset;
	output.identity = uint4(stablePrimitiveId, identityIndex,
		SceneUniforms.virtualGeometryPacketDescriptorIndex,
		// Zero uint4 is the attachment's clear/no-fragment sentinel. The first
		// primitive/key/packet values can all legitimately be zero, so preserve a
		// one-based diagnostic lane even if a bad producer omitted its table key.
		SceneUniforms.statsSlotIndex + 1u);
	return output;
}

#define TERRAENGINE_CONVENTIONAL_OUTPUT ConventionalVisibilityOutput
#define TERRAENGINE_CONVENTIONAL_SEMANTIC
#define TERRAENGINE_CONVENTIONAL_RETURN(colorValue, primitiveId) return MakeConventionalVisibilityOutput(colorValue, primitiveId, input.objectIdentity)
#else
#define TERRAENGINE_CONVENTIONAL_OUTPUT float4
#define TERRAENGINE_CONVENTIONAL_SEMANTIC : SV_Target0
#define TERRAENGINE_CONVENTIONAL_RETURN(colorValue, primitiveId) return colorValue
#endif
#endif

uint TerrainPackedValue(uint4 values[4], uint index)
{
	return values[min(index / 4u, 3u)][index % 4u];
}

float4 TerrainDiagnosticPattern(float2 terrainUv)
{
	// A high-contrast checker is visually distinct from every ordinary solid
	// material color. Keeping it derived from terrain UV also makes the failure
	// obvious without relying on animation or editor-only uniforms.
	const uint2 cell = uint2(floor(saturate(terrainUv) * 32.0f));
	return ((cell.x + cell.y) & 1u) != 0u
		? float4(1.0f, 0.82f, 0.0f, 1.0f)
		: float4(0.015f, 0.015f, 0.015f, 1.0f);
}

float4 SampleTerrainLayerBlend(MaterialData mat, float2 terrainUv)
{
	const uint weightTextureIndex = min(mat.TerrainControl.x, kMaxBindlessTextureCount - 1u);
	const uint idTextureIndex = min(mat.TerrainControl.y, kMaxBindlessTextureCount - 1u);
	uint width = 0u;
	uint height = 0u;
	globalTextures[NonUniformResourceIndex(weightTextureIndex)].GetDimensions(width, height);
	if(width == 0u || height == 0u || mat.TerrainControl.z == 0u)
		return TerrainDiagnosticPattern(terrainUv);
	const uint2 texel = min(
		uint2(saturate(terrainUv) * float2(width - 1u, height - 1u) + 0.5f),
		uint2(width - 1u, height - 1u));
	const float4 weights = max(
		globalTextures[NonUniformResourceIndex(weightTextureIndex)].Load(int3(texel, 0)), 0.0f);
	const uint4 stableIds = uint4(round(saturate(
		globalTextures[NonUniformResourceIndex(idTextureIndex)].Load(int3(texel, 0))) * 65535.0f));
	float4 blended = 0.0f;
	float accumulatedWeight = 0.0f;
	[unroll]
	for(uint contributor = 0u; contributor < 4u; ++contributor)
	{
		const float weight = weights[contributor];
		if(weight <= 0.0001f || stableIds[contributor] == 0u) continue;
		bool found = false;
		[loop]
		for(uint layerIndex = 0u; layerIndex < min(mat.TerrainControl.z, 16u); ++layerIndex)
		{
			if(TerrainPackedValue(mat.TerrainLayerStableIds, layerIndex) != stableIds[contributor]) continue;
			const uint textureIndex = min(
				TerrainPackedValue(mat.TerrainLayerTextureIndices, layerIndex),
				kMaxBindlessTextureCount - 1u);
			const float4 transform = mat.TerrainLayerUVTransforms[layerIndex];
			const float4 layerFactor = mat.TerrainLayerBaseColorFactors[layerIndex];
			float4 sampleValue = layerFactor.a < 0.0f
				? TerrainDiagnosticPattern(terrainUv)
				: globalTextures[NonUniformResourceIndex(textureIndex)].Sample(
					globalSamplers[NonUniformResourceIndex(textureIndex)],
					terrainUv * transform.xy + transform.zw) * layerFactor;
			if(!all(isfinite(sampleValue))) sampleValue = TerrainDiagnosticPattern(terrainUv);
			blended += sampleValue * weight;
			accumulatedWeight += weight;
			found = true;
			break;
		}
		// Keep an authored but unavailable layer visible as an explicit diagnostic.
		if(!found)
		{
			blended += TerrainDiagnosticPattern(terrainUv) * weight;
			accumulatedWeight += weight;
		}
	}
	return accumulatedWeight > 0.0001f
		? blended / accumulatedWeight : TerrainDiagnosticPattern(terrainUv);
}

// Both fixed-function fragments and the visibility-buffer composite call the
// same material function. Passing immutable draw state explicitly lets a
// fullscreen composite shade different materials without per-triangle draws.
float4 ShadeDefaultSurface(
	PSIn input,
	uint stablePrimitiveId,
	PushConstants uniforms
#if defined(TERRAENGINE_SCREEN_SPACE_INPUTS)
	, out DefaultScreenSpaceInputs screenInputs
#endif
)
{
#if defined(TERRAENGINE_SCREEN_SPACE_INPUTS)
	// Early shadow/debug/fallback paths have no replaceable lighting. Unlit
	// geometry receives a real sampled normal below but no invented IBL terms.
	screenInputs = (DefaultScreenSpaceInputs)0;
#endif
	const MaterialData mat = allMaterials[uniforms.materialIndex];
	const float2 uv = input.uv * mat.UVTransform.xy + mat.UVTransform.zw;

	float4 baseColorSample = (mat.Flags & kMaterialFlag_TerrainLayerBlend) != 0u
		? SampleTerrainLayerBlend(mat, input.uv)
		: globalTextures[NonUniformResourceIndex(min(mat.BaseColorTextureIndex, kMaxBindlessTextureCount - 1u))].Sample(globalSamplers[NonUniformResourceIndex(min(mat.BaseColorTextureIndex, kMaxBindlessTextureCount - 1u))], uv);
	if (!all(isfinite(baseColorSample)))
	{
		baseColorSample = float4(1.0f, 1.0f, 1.0f, 1.0f);
	}
	const float4 finalColor = baseColorSample * mat.BaseColorFactor;
	if (mat.AlphaMode == 1u)
	{
		clip(finalColor.a - mat.AlphaCutoff);
	}
	if (mat.AlphaMode == 2u && uniforms.vrsActive != 2u)
	{
		// Fully transparent texels must leave the picking attachment alone.
		// Nonzero alpha is blended continuously with the scene in the raster pass.
		clip(finalColor.a > 0.0f ? 1.0f : -1.0f);
	}
	if (uniforms.vrsActive == 2u)
	{
		// Shadow-map rendering only needs alpha testing and a depth write. Return
		// before material lighting so the shadow pass does not sample the same
		// shadow maps it is currently updating.
		return float4(0.0f, 0.0f, 0.0f, 1.0f);
	}

	const uint statsIndex = min(uniforms.statsSlotIndex, kMaxStatsSlots - 1u);
	const FrameCullingData frame = frameCullingData[statsIndex];
	const uint virtualGeometryDebugMode = (uniforms.virtualGeometryFlags >> 8u) & 0xFFu;
	if (virtualGeometryDebugMode != 0u)
	{
		// Debug visualization is allowed to render even when virtual geometry
		// has failed open or is disabled. That makes the overlay useful for
		// diagnosing why a mesh is still taking the conservative fallback path,
		// instead of silently looking identical to normal material rendering.
		return float4(ApplyEditorTint(BuildVirtualGeometryDebugColor(virtualGeometryDebugMode, input, frame, stablePrimitiveId, uniforms), uniforms.editorTint), finalColor.a);
	}

	float3 sampledNormal = globalTextures[NonUniformResourceIndex(min(mat.NormalTextureIndex, kMaxBindlessTextureCount - 1u))].Sample(globalSamplers[NonUniformResourceIndex(min(mat.NormalTextureIndex, kMaxBindlessTextureCount - 1u))], uv).rgb;
	if (!all(isfinite(sampledNormal)))
	{
		sampledNormal = float3(0.5f, 0.5f, 1.0f);
	}
	float4 maskSample = globalTextures[NonUniformResourceIndex(min(mat.MaskTextureIndex, kMaxBindlessTextureCount - 1u))].Sample(globalSamplers[NonUniformResourceIndex(min(mat.MaskTextureIndex, kMaxBindlessTextureCount - 1u))], uv);
	if (!all(isfinite(maskSample)))
	{
		maskSample = float4(1.0f, 1.0f, 0.0f, 1.0f);
	}
	const float roughness = max(saturate(maskSample.g * mat.RoughnessFactor), kMinimumPerceptualRoughness);
	const float metallic = saturate(maskSample.b * mat.MetallicFactor);
	const float authoredOcclusion = lerp(1.0f, maskSample.r, saturate(mat.OcclusionStrength));
	float3 emissiveSample = globalTextures[NonUniformResourceIndex(min(mat.EmissiveTextureIndex, kMaxBindlessTextureCount - 1u))].Sample(globalSamplers[NonUniformResourceIndex(min(mat.EmissiveTextureIndex, kMaxBindlessTextureCount - 1u))], uv).rgb;
	if (!all(isfinite(emissiveSample)))
	{
		emissiveSample = float3(0.0f, 0.0f, 0.0f);
	}
	const float3 emissive = emissiveSample * mat.EmissiveFactor.rgb;

#if defined(TERRAENGINE_SCREEN_SPACE_INPUTS)
	const float3 sampledWorldNormal = BuildLightingNormal(input.normal, input.worldPosition, uv, sampledNormal, mat.NormalScale, input.tangent);
	const float3 sampledViewNormal = mul((float3x3)frame.viewMatrix, sampledWorldNormal);
	const float viewNormalLengthSquared = dot(sampledViewNormal, sampledViewNormal);
	if (all(isfinite(sampledViewNormal)) && viewNormalLengthSquared > 1e-8f)
	{
		// The exact existing frame buffer already supplies the view rotation;
		// no approximation from screen derivatives or camera position is needed.
		screenInputs.viewNormalRoughness = float4(sampledViewNormal * rsqrt(viewNormalLengthSquared), roughness);
	}
#endif
	if (mat.ShadingModel == kShadingModel_Unlit)
	{
		return float4(ApplyEditorTint(finalColor.rgb + emissive, uniforms.editorTint), finalColor.a);
	}

	const uint lightCount = frame.clusterGridAndLightCount.w;
	const float3 normal = BuildLightingNormal(input.normal, input.worldPosition, uv, sampledNormal, mat.NormalScale, input.tangent);
	const float3 viewDir = SafeNormalize(frame.cameraPositionAndEpsilon.xyz - input.worldPosition, float3(0.0f, 0.0f, 1.0f));
	const uint clusterIndex = ComputeClusterIndex(input, frame);
	ClusterData cluster;
	cluster.offset = 0u;
	cluster.count = 0u;
	cluster.padding = uint2(0u, 0u);
	cluster.minBounds = float3(0.0f, 0.0f, 0.0f);
	cluster.minBoundsPadding = 0.0f;
	cluster.maxBounds = float3(0.0f, 0.0f, 0.0f);
	cluster.maxBoundsPadding = 0.0f;
	bool clusteredLightingAvailable = frame.clusteredLightingValid > 0u && frame.clusteredLightingOverflowed == 0u;
	// Clustered lighting is an optimization. Validate the computed range before
	// sampling the flat light-index buffer so any stale or partially written
	// cluster metadata falls back to the full light list instead of corrupting
	// isolated pixels.
	if (clusteredLightingAvailable)
	{
		cluster = clusterGrid[uniforms.clusterDataOffset + clusterIndex];
		const uint3 clusterGridDim = max(frame.clusterGridAndLightCount.xyz, uint3(1u, 1u, 1u));
		const uint clusterCount = clusterGridDim.x * clusterGridDim.y * clusterGridDim.z;
		const uint clusterLightRangeLimit = clusterCount * lightCount;
		const uint remainingClusterLights = cluster.offset <= clusterLightRangeLimit
			? (clusterLightRangeLimit - cluster.offset)
			: 0u;
		const bool clusterRangeValid = cluster.count <= lightCount
			&& cluster.offset <= clusterLightRangeLimit
			&& cluster.count <= remainingClusterLights;
		clusteredLightingAvailable = clusterRangeValid;
	}

	float3 lighting = float3(0.0, 0.0, 0.0);
	uint evaluatedLightCount = 0u;

	if (clusteredLightingAvailable)
	{
		[loop]
		for (uint lane = 0u; lane < cluster.count; ++lane)
		{
			const uint lightIndex = lightIndices[uniforms.lightIndexOffset + cluster.offset + lane];
			if (lightIndex == 0xFFFFFFFFu || lightIndex >= lightCount)
			{
				continue;
			}
			lighting += EvaluateSingleLight(lightIndex, input, frame, normal, viewDir, finalColor.rgb, metallic, roughness, uniforms.lightDataOffset);
			evaluatedLightCount += 1u;
		}
	}

	// Cluster culling is an optimization, not a correctness boundary. If a
	// visible fragment ends up with an empty or invalid cluster light list while
	// the frame still has active retained lights, fall back to the shared light
	// list so lighting does not incorrectly snap to black.
	const bool needsGlobalLightFallback = (evaluatedLightCount == 0u) && (lightCount > 0u);
	if (!clusteredLightingAvailable || needsGlobalLightFallback)
	{
		if (needsGlobalLightFallback)
		{
			lighting = float3(0.0, 0.0, 0.0);
			evaluatedLightCount = 0u;
		}

		// Fallback keeps shading stable while the compute culling path warms up
		// or when clustered assignment misses a fragment that should still see a
		// retained light.
		[loop]
		for (uint lightIndex = 0u; lightIndex < lightCount; ++lightIndex)
		{
			lighting += EvaluateSingleLight(lightIndex, input, frame, normal, viewDir, finalColor.rgb, metallic, roughness, uniforms.lightDataOffset);
			evaluatedLightCount += 1u;
		}
	}

	// Debug heatmap mode: set task-culling push constant to 2 from CPU tools.
	if (uniforms.taskCullingEnabled > 1u)
	{
		const float normalizedCount = (float)evaluatedLightCount / max((float)lightCount, 1.0f);
		return float4(BuildHeatmapColor(normalizedCount), 1.0);
	}

	float3 finalLighting = lighting;
	if (frame.renderSettings1.x > 0u)
	{
		const float aoStrength = saturate(frame.renderSettings2.y / 4.0f) * 4.0f;
		const float aoQualityEnabled = frame.renderSettings2.z > 0.5f ? 1.0f : 0.0f;
		// Legacy AO belongs to the opaque receiver depth. Blended surfaces keep
		// their authored AO but cannot read that texture at their own depth, and
		// GTAO views do not refresh the legacy texture at all.
		float screenOcclusion = 1.0f;
		if (aoQualityEnabled > 0.5f && mat.AlphaMode != 2u)
		{
#if !defined(TERRAENGINE_SCREEN_SPACE_OMIT_LEGACY_AO)
			screenOcclusion = SampleScreenAmbientOcclusion(input, frame);
#endif
		}
		// The enhanced-AO MRT producer omits ONLY the old screen texture. Keep
		// authored material occlusion, strength and the existing AO-quality gate
		// unchanged in the original HDR and both factored material weights. The
		// later composite can then apply enhanced screen visibility exactly once.
		const float indirectOcclusion = lerp(1.0f, authoredOcclusion * screenOcclusion, saturate(aoStrength) * aoQualityEnabled);
		finalLighting += EvaluateIBL(frame, normal, viewDir, finalColor.rgb, metallic, roughness, indirectOcclusion
#if defined(TERRAENGINE_SCREEN_SPACE_INPUTS)
			, screenInputs
#endif
		);
	}

	float3 outputColor = finalLighting + emissive;
	if (!all(isfinite(outputColor)))
	{
		outputColor = finalColor.rgb;
#if defined(TERRAENGINE_SCREEN_SPACE_INPUTS)
		// The established safe albedo fallback replaced the complete lighting;
		// its auxiliary targets must not resurrect the discarded IBL afterward.
		screenInputs.environmentIncident = 0;
		screenInputs.diffuseIncident = 0;
		screenInputs.environmentWeight = 0;
		screenInputs.diffuseWeight = 0;
#endif
	}
#if defined(TERRAENGINE_SCREEN_SPACE_INPUTS)
	// Editor tint lerps the complete HDR result, so only its untinted fraction
	// is replaceable. Suppress channels discarded by the existing nonnegative
	// clamp; adding a replacement there would undo the original safety policy.
	float3 replaceable = float3(outputColor.x >= 0 ? 1 : 0,
		outputColor.y >= 0 ? 1 : 0, outputColor.z >= 0 ? 1 : 0);
	float tintRemainder = 1.0f - saturate(uniforms.editorTint.a);
	if (!all(isfinite(uniforms.editorTint)) || !isfinite(tintRemainder)) tintRemainder = 0;
	screenInputs.environmentWeight *= replaceable * tintRemainder;
	screenInputs.diffuseWeight *= replaceable * tintRemainder;
#endif
	return float4(ApplyEditorTint(max(outputColor, float3(0.0f, 0.0f, 0.0f)), uniforms.editorTint), finalColor.a);
}

#if !defined(TERRAENGINE_DEFAULT_SURFACE_LIBRARY)
#if defined(TERRAENGINE_SCREEN_SPACE_INPUTS)
DefaultScreenSpaceOutput main(PSIn input, nointerpolation uint stablePrimitiveId : TEXCOORD6)
{
	DefaultScreenSpaceInputs screenInputs;
	const float4 shaded = ShadeDefaultSurface(input, stablePrimitiveId, SceneUniforms, screenInputs);
	const ConventionalVisibilityOutput visible = MakeConventionalVisibilityOutput(shaded, stablePrimitiveId, input.objectIdentity);
	DefaultScreenSpaceOutput output;
	output.color = visible.color;
	output.identity = visible.identity;
	output.viewNormalRoughness = screenInputs.viewNormalRoughness;
	output.environmentIncident = float4(screenInputs.environmentIncident, 0);
	output.diffuseIncident = float4(screenInputs.diffuseIncident, 0);
	output.environmentWeight = float4(screenInputs.environmentWeight, 0);
	output.diffuseWeight = float4(screenInputs.diffuseWeight, 0);
	return output;
}
#else
TERRAENGINE_CONVENTIONAL_OUTPUT main(
	PSIn input,
	nointerpolation uint stablePrimitiveId : TEXCOORD6)
	TERRAENGINE_CONVENTIONAL_SEMANTIC
{
	const float4 shaded = ShadeDefaultSurface(
		input, stablePrimitiveId, SceneUniforms);
	TERRAENGINE_CONVENTIONAL_RETURN(shaded, stablePrimitiveId);
}
#endif
#endif
