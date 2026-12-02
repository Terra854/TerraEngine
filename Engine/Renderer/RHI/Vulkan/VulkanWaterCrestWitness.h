// Testing-only conserved crest metadata. A phase/probe is not a GPU visibility ACK.
#pragma once
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "VulkanWaterPass.h"
#include "VulkanPostProcessHistory.h"
#include "Water/WaterBreakers.h"
namespace TerraEngine::Renderer::Vulkan
{
	struct WaterHistoryFrame;
	struct WaterHistoryTriangleRange
	{
		std::uint32_t firstTriangle=0,triangleCount=0;
		bool operator==(const WaterHistoryTriangleRange&) const = default;
	};
	struct WaterHistoryCrestSelector
	{
		Water::WaterBodyIdentity body;
		std::uint64_t componentGeneration=0,transformRevision=0;
		std::shared_ptr<const Water::WaterPreparedWaveField> field;
		Water::WaterCrestPhaseKey phase;
		// A predeclared closed physical interval, relative to field.anchor.
		// Full source triangles must fit; this adapter never approximates a clip.
		double minimumAlongshoreMetres=0,maximumAlongshoreMetres=0;
		double maximumActorPhaseResidualRadians=.2;
	};
	struct WaterHistoryCrestPresence
	{
		bool complete=false;
		std::uint64_t actorCount=0,triangleCount=0;
		WaterFrameToken sourceToken;
		Water::WaterCrestReason phaseObservationReason=Water::WaterCrestReason::InvalidInput;
		// Complete zero means absent from actual CURRENT native spill geometry,
		// never absent from all physics or from a synthetic mean-plane image.
	};
	// Distinguish a live same-command control from a conserved accepted source.
	enum class WaterHistoryCrestSourceRole : std::uint8_t {AcceptedHistoricalAnchor,CurrentNativeControl};
	struct WaterHistoryCrestAnchorData
	{
		WaterHistoryCrestSelector selector;
		std::shared_ptr<const WaterHistoryFrame> sourceNormal;
		std::shared_ptr<const PostProcessHistoryState> sourceHistory;
		WaterHistorySourceBuffers sourceBuffers;
		std::vector<WaterHistoryTriangleRange> triangles;
		std::vector<std::uint64_t> sourceActorIds;
		std::uint64_t triangleCount=0;
		WaterHistoryCrestSourceRole sourceRole=WaterHistoryCrestSourceRole::AcceptedHistoricalAnchor;
	};
	class WaterHistoryCrestAnchor
	{
	public:
		const WaterHistoryCrestAnchorData& Data() const noexcept {return data;}
	private:
		explicit WaterHistoryCrestAnchor(WaterHistoryCrestAnchorData value):data(std::move(value)){}
		WaterHistoryCrestAnchorData data;
		friend struct WaterHistoryCrestAnchorBuilder;
	};
	struct WaterHistorySpillUnion
	{
		bool complete=false;
		std::uint64_t actorCount=0,triangleCount=0;
		std::shared_ptr<const WaterHistoryFrame> sourceNormal;
		std::shared_ptr<WaterHistoryFrame> frame;
	};
}
#endif
