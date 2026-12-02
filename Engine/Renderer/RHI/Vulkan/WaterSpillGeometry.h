// Optional spill-only geometry; the ordinary WaterVertexGpu48 ABI stays intact.
#pragma once
#include "Water/WaterCrestFoam.h"
#include "Renderer/RHI/Vulkan/WaterShaderAbi.h"
#include "Renderer/RHI/Vulkan/VulkanWaterPass.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsTypes.h"
namespace TerraEngine::Renderer::Vulkan
{
	struct alignas(16) WaterSpillNormalGpu {WaterDraft::Float4 normalAndValid;};
	static_assert(sizeof(WaterSpillNormalGpu)==16);
	struct WaterSpillViewKey
	{
		WaterFrameToken token;
		GraphicsSettings::GraphicsLifecycleStamp lifecycle;
		GraphicsSettings::GraphicsViewIdentity view;
		std::uint64_t previousAcceptedNativeFrameId=0;
		std::uint32_t width=0,height=0,samples=1;
	};
	struct WaterSpillGeometry
	{
		WaterSpillViewKey key;
		std::shared_ptr<const Water::WaveCrestFoamPacket> source;
		Scene::WorldPosition origin;
		// Retain copied predecessor source/key without recursively retaining a
		// chain of old geometry owners. Previous positions are copied below.
		std::shared_ptr<const Water::WaveCrestFoamPacket> previousSource;
		WaterSpillViewKey previousKey;
		Scene::WorldPosition previousOrigin;
		std::uint32_t alongSegments=0,lateralSegments=0;
		std::vector<std::uint64_t> actorIds;
		std::vector<WaterDraft::WaterVertexGpu> vertices;
		std::vector<WaterSpillNormalGpu> normals;
		std::vector<WaterDraft::WaterTriangleGpu> triangles;
		bool previousQualified=false;
	};
	struct WaterSpillAcceptedPrevious
	{
		// Only the native successful-submit ledger supplies this owner/id. The
		// CPU builder checks the exact tuple; it cannot prove queue acceptance.
		std::shared_ptr<const WaterSpillGeometry> geometry;
		std::uint64_t acceptedNativeFrameId=0;
	};
	enum class WaterSpillGeometryReason : std::uint8_t {None,Invalid,Stale,Capacity,UnsafeRange};
	struct WaterSpillGeometryResult
	{
		WaterSpillGeometryReason reason=WaterSpillGeometryReason::Invalid;
		std::shared_ptr<const WaterSpillGeometry> geometry;
	};
	[[nodiscard]] WaterSpillGeometryResult PrepareWaterSpillGeometry(std::shared_ptr<const Water::WaveCrestFoamPacket>,
		const WaterSpillViewKey&,const WaterSpillAcceptedPrevious& = {},std::uint32_t alongSegments=8,std::uint32_t lateralSegments=2);
}

