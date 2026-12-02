// Opt-in Testing bridge. No renderer or simulation state is mutated by scope intake.
#pragma once
#include "Renderer/RHI/Vulkan/VulkanWaterPass.h"
#include "Renderer/Graph/RenderFramePublication.h"
#include <span>
#include <string_view>
struct Mesh;
namespace TerraEngine::TestSupport::WaterFineRate
{
 struct MeshOwner { UUID meshId=EMPTY_UUID; std::shared_ptr<const Mesh> mesh; };
 struct Scope
 {
  // Copied from the original fixture manifest, never from candidate images.
  UUID waterObjectId=EMPTY_UUID;
  std::span<const UUID> expectedOpaqueObjects;
  std::string_view fixtureId,runNonce,bootId,hostType,caseId,hostManifestSha256;
 };
 struct Input
 {
  std::shared_ptr<const Renderer::RenderFramePublication> publication;
  std::uint32_t publicationIndex=0,statsSlot=0;
  std::uint64_t waterTargetGeneration=0,opaqueRateGeneration=0,inputColorFrame=0;
  bool deviceObservationEnabled=false,actualRateAttachment=false,temporalPipelinePrepared=false;
  std::span<const MeshOwner> meshOwners; // Actual native retained cache owners.
  Scope scope;
 };
 enum class BeginResult { NotRequested, Begun, Unavailable };
 // Called outside render passes before the real Water surface draw. Unavailable
 // only removes observation: ordinary Water still renders with its original pipeline.
 BeginResult BeginProbe(VkCommandBuffer,const Renderer::Vulkan::WaterFrameResources&,const Input&) noexcept;
 void EndProbe(const Renderer::Vulkan::WaterFrameResources&) noexcept;
 void CoverProbe(const Renderer::Vulkan::WaterFrameResources&,VkCommandBuffer,VkFence,std::uint64_t useEpoch) noexcept;
 void CompleteProbe(const Renderer::Vulkan::WaterFrameResources&,VkFence,std::uint64_t useEpoch) noexcept;
}
