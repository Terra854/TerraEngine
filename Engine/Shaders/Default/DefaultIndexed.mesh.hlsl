// Compatibility raster for qualified Default owner meshes. Keep one mesh
// workgroup per baked meshlet and preserve its authored triangle identities.
#pragma pack_matrix(column_major)

#define TERRAENGINE_DEFAULT_SURFACE_LIBRARY
#include "Default.frag.hlsl"
#include "DefaultDeformation.hlsli"
#include "../VirtualGeometry/VirtualGeometryPackedVertex.hlsli"

static const uint kThreadCount = 32u;
static const uint kMaxVertices = 64u;
static const uint kMaxTriangles = 124u;

struct IndexedMeshletRecord
{
	uint vertexOffset;
	uint vertexCount;
	uint primitiveIndexOffset;
	uint primitiveIndexCount;
};

struct MeshDecodeInfo
{
	float4 positionOffset;
	float4 positionScale;
	float4 uvOffsetScale;
	uint4 counts; // Owner vertices, remaps, primitive bytes, meshlets + remap format.
};

[[vk::binding(0,1)]] ByteAddressBuffer indexedVertexBytes;
[[vk::binding(1,1)]] ByteAddressBuffer indexedPrimitiveBytes;
[[vk::binding(2,1)]] StructuredBuffer<IndexedMeshletRecord> indexedMeshlets;
[[vk::binding(3,1)]] ByteAddressBuffer indexedVertexRemap;
[[vk::binding(4,1)]] StructuredBuffer<MeshDecodeInfo> indexedDecode;
[[vk::binding(6,1)]] ByteAddressBuffer meshSkinningBytes;
[[vk::binding(7,1)]] ByteAddressBuffer meshMorphDeltaBytes;
[[vk::push_constant]] ConstantBuffer<PushConstants> SceneUniforms;
#include "DefaultOwnerDeformation.hlsli"

// Each triangle checks all three vertices after remap, strict deformation and
// finite-position validation. A bad owner vertex cannot leave a clipped wedge.
groupshared uint validVertices[kMaxVertices];

bool ReadPrimitiveIndex(uint address, uint bytes, out uint value)
{
	value = 0u;
	const uint aligned = address & ~3u;
	if(aligned > bytes || 4u > bytes - aligned) return false;
	value = (indexedPrimitiveBytes.Load(aligned) >> ((address & 3u) * 8u)) & 255u;
	return true;
}

bool ReadOwnerVertex(uint remapIndex, bool isU16, uint bytes, out uint ownerVertex)
{
	ownerVertex = 0u;
	const uint stride = isU16 ? 2u : 4u;
	if(remapIndex > 0xffffffffu / stride) return false;
	const uint address = remapIndex * stride;
	const uint aligned = address & ~3u;
	if(aligned > bytes || 4u > bytes - aligned) return false;
	const uint word = indexedVertexRemap.Load(aligned);
	ownerVertex = isU16 ? (word >> ((address & 2u) * 8u)) & 65535u : word;
	return true;
}

float3 TransformNormal(float3 value)
{
	const float3 x = mul((float3x3)SceneUniforms.model, float3(1,0,0));
	const float3 y = mul((float3x3)SceneUniforms.model, float3(0,1,0));
	const float3 z = mul((float3x3)SceneUniforms.model, float3(0,0,1));
	const float3 normalAxisX = x / max(dot(x,x), 1e-8f);
	const float3 normalAxisY = y / max(dot(y,y), 1e-8f);
	const float3 normalAxisZ = z / max(dot(z,z), 1e-8f);
	return normalize(value.x * normalAxisX + value.y * normalAxisY + value.z * normalAxisZ);
}

bool PullOwnerVertex(uint owner, uint meshlet, MeshDecodeInfo decode, bool deformed,
	DefaultGpuAnimationGraphicsRecord animationRecord, out TerraSurfaceInput output)
{
	output = (TerraSurfaceInput)0;
	const TeDecodedPackedVertex vertex = TeDecodePackedVertex(indexedVertexBytes.Load4(owner * 16u));
	float3 position = decode.positionOffset.xyz + vertex.normalizedPosition * decode.positionScale.xyz;
	float3 localNormal = vertex.normal;
	float3 localTangent = vertex.tangent;
	if(deformed && !TryApplyOwnerMeshDeformationStrict(animationRecord, decode, owner, position, localNormal, localTangent))
		return false;
	const float2 uv = decode.uvOffsetScale.xy + vertex.normalizedTextureCoordinate * decode.uvOffsetScale.zw;
	const TerraTranslatedWorldPosition world = TerraLocalizeModelPosition(SceneUniforms.model, position);
	const float3 normal = TransformNormal(localNormal);
	const float3 tangent = normalize(mul((float3x3)SceneUniforms.model, localTangent));
	const float4 clip = mul(SceneUniforms.viewProj, float4(world.value,1));
	if(!all(isfinite(clip)) || !all(isfinite(world.value)) || !all(isfinite(normal)) || !all(isfinite(tangent)) || !all(isfinite(uv)))
		return false;
	output.position = clip;
	output.uv = uv;
	output.worldPosition = world.value;
	output.normal = normal;
	output.tangent = float4(tangent, vertex.tangentSign);
	output.meshletIndex = meshlet;
	output.meshletCullFlags = 4u;
	output.virtualGeometryDebugData = SceneUniforms.selectedVirtualLod & 255u;
	// The ordinary fragment resolves the ungrouped object identity from the
	// protected per-draw table index carried by the push constants.
	return true;
}

struct IndexedMeshPrimitive
{
	nointerpolation uint stablePrimitiveId : TEXCOORD6;
};

[outputtopology("triangle")]
[numthreads(kThreadCount, 1, 1)]
void main(uint lane : SV_GroupIndex, uint3 group : SV_GroupID,
	out vertices TerraSurfaceInput vertices[kMaxVertices], out indices uint3 triangles[kMaxTriangles],
	out primitives IndexedMeshPrimitive primitives[kMaxTriangles])
{
	uint physicalCount, meshletStride, decodeCount, decodeStride;
	indexedMeshlets.GetDimensions(physicalCount, meshletStride);
	indexedDecode.GetDimensions(decodeCount, decodeStride);
	const uint meshlet = SceneUniforms.virtualMeshletOffset + group.x;
	const bool ownerPalette = (SceneUniforms.virtualGeometryFlags & 0x80u) != 0u;
	const bool hasBuffer = SceneUniforms.meshDataIndex != kInvalidAnimationGraphicsBufferIndex;
	const bool hasRecord = SceneUniforms.textureIndex != kInvalidAnimationGraphicsBufferIndex;
	// This route only accepts the genuine, native-qualified owner mesh and CPU
	// deformation bridge. Missing or incompatible payloads emit no geometry.
	if(meshlet < SceneUniforms.virtualMeshletOffset || group.x >= SceneUniforms.virtualMeshletCount
		|| meshlet >= physicalCount || meshletStride != 16u || decodeCount == 0u || decodeStride != 64u
		|| (SceneUniforms.virtualGeometryFlags & 0x8000ff00u) != 0u
		|| (SceneUniforms.virtualGeometryPayloadSource != 0u && !ownerPalette)
		|| hasBuffer != hasRecord || (ownerPalette && !hasBuffer))
	{
		SetMeshOutputCounts(0u, 0u);
		return;
	}

	const MeshDecodeInfo decode = indexedDecode[0];
	const IndexedMeshletRecord record = indexedMeshlets[meshlet];
	uint vertexBytes, remapBytes, primitiveBytes;
	indexedVertexBytes.GetDimensions(vertexBytes);
	indexedVertexRemap.GetDimensions(remapBytes);
	indexedPrimitiveBytes.GetDimensions(primitiveBytes);
	if(meshlet >= (decode.counts.w & 0x7fffffffu) || decode.counts.x == 0u || decode.counts.x > vertexBytes / 16u
		|| record.vertexCount == 0u || record.vertexCount > kMaxVertices
		|| record.primitiveIndexCount % 3u != 0u || record.primitiveIndexCount > kMaxTriangles * 3u
		|| record.vertexOffset > decode.counts.y || record.vertexCount > decode.counts.y - record.vertexOffset
		|| record.primitiveIndexOffset > decode.counts.z || record.primitiveIndexCount > decode.counts.z - record.primitiveIndexOffset)
	{
		SetMeshOutputCounts(0u, 0u);
		return;
	}

	DefaultGpuAnimationGraphicsRecord animation = (DefaultGpuAnimationGraphicsRecord)0;
	if(hasBuffer && (!TryLoadGpuAnimationGraphicsRecordAt(SceneUniforms.meshDataIndex, SceneUniforms.textureIndex, animation)
		|| animation.workFlags != 0u || animation.generationRecordIndex != 0u
		|| animation.stageMask != (128u | (animation.morphCount != 0u ? 32u : 0u))))
	{
		SetMeshOutputCounts(0u, 0u);
		return;
	}

	const uint triangleCount = record.primitiveIndexCount / 3u;
	const bool isU16 = (decode.counts.w & 0x80000000u) != 0u;
	SetMeshOutputCounts(record.vertexCount, triangleCount);
	// The meshlet stream already indexes shared vertices. Decode and deform
	// each one once, then use its existing local index for every incident face.
	for(uint vertexIndex = lane; vertexIndex < record.vertexCount; vertexIndex += kThreadCount)
	{
		uint owner;
		TerraSurfaceInput surface = (TerraSurfaceInput)0;
		bool valid = ReadOwnerVertex(record.vertexOffset + vertexIndex, isU16, remapBytes, owner) && owner < decode.counts.x;
		if(valid) valid = PullOwnerVertex(owner, meshlet, decode, hasBuffer, animation, surface);
		vertices[vertexIndex] = surface;
		validVertices[vertexIndex] = valid ? 1u : 0u;
	}
	GroupMemoryBarrierWithGroupSync();
	for(uint primitiveIndex = lane; primitiveIndex < triangleCount; primitiveIndex += kThreadCount)
	{
		const uint first = record.primitiveIndexOffset + primitiveIndex * 3u;
		uint3 indices = 0u;
		bool valid = ReadPrimitiveIndex(first, primitiveBytes, indices.x)
			&& ReadPrimitiveIndex(first + 1u, primitiveBytes, indices.y)
			&& ReadPrimitiveIndex(first + 2u, primitiveBytes, indices.z)
			&& all(indices < record.vertexCount);
		if(valid) valid = validVertices[indices.x] != 0u && validVertices[indices.y] != 0u && validVertices[indices.z] != 0u;
		triangles[primitiveIndex] = valid ? indices : uint3(0,0,0);
		primitives[primitiveIndex].stablePrimitiveId = meshlet * kMaxTriangles + primitiveIndex;
	}
}
