#include "WaterRetirementReview.h"
#if !defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION) || !defined(TERRAENGINE_RENDERER_EFFICIENCY_VALIDATION)
#error The fixture must use the exact Engine Testing Impl ABI.
#endif
#include "Renderer/RHI/Vulkan/VulkanContextImpl.h"
#include "Renderer/RHI/Vulkan/VulkanPostProcessPasses.h"
#include "Renderer/RHI/Vulkan/VulkanWaterPass.h"
#include <algorithm>
#include <mutex>
#include <stdexcept>

namespace TerraEngine::Tests::Review
{
	// Existing narrow friend. This standalone fixture must not also link the
	// EngineTests TextureUploadFailureOwnershipTests.cpp definition of this type.
	struct VulkanTextureReviewAccess
	{
		static TestSupport::WaterRetirement::Snapshot Read(VulkanContext& context)
		{
			using namespace TestSupport::WaterRetirement;
			Snapshot result;
			if (!context.impl) return result;
			auto& owner = *context.impl;
			std::lock_guard lock(owner.deviceStateMutex);
			result.sceneImage = owner.sceneView.image;
			result.sceneGeneration = owner.sceneView.generation;
			result.rendererGeneration = owner.renderSessionGeneration;
			result.backendGeneration = owner.backendResourceGeneration;
			const auto completed = owner.editorCompletionTracker.Snapshot().completedSerial;
			const auto borrows = [&](VkImage image)
			{
				for (const auto& [key, target] : owner.postProcessTargets)
					if (target && target->borrowedOffscreenImage == image) return true;
				return std::any_of(owner.retiredPostProcessTargets.begin(), owner.retiredPostProcessTargets.end(),
					[&](const auto& target) { return target && target->borrowedOffscreenImage == image; });
			};
			for (const auto& entry : owner.retiredOffscreenResources)
			{
				result.offscreen.push_back({entry.resources.image, entry.resources.view, entry.resources.generation,
					entry.replacementGeneration, entry.retireAfterSerial, completed, !entry.editorDescriptorAcknowledged,
					entry.retireAfterSerial > completed, owner.HasInFlightReadbackForImage(entry.resources.image),
					owner.HasInFlightReadbackForImage(entry.resources.visibilityIdentity.image), borrows(entry.resources.image)});
			}
			const auto water = [&](const auto& target, bool retired)
			{
				if (!target || !target->passes || !target->passes->waterStaging) return;
				WaterTargetRow row;
				row.borrowedOffscreenImage = target->borrowedOffscreenImage;
				row.waterTargetGeneration = target->generation;
				row.retired = retired;
				if (target->acceptedWaterFrame)
					if (const auto upload = Renderer::Vulkan::ReadWaterFrameUpload(*target->acceptedWaterFrame))
					{
						row.acceptedSourceGeneration = upload->token.targetGeneration;
						row.acceptedFrameId = upload->token.frameId;
						row.acceptedRenderer = upload->token.rendererGeneration;
						row.acceptedBackend = upload->token.backendGeneration;
						row.acceptedView = upload->token.viewId;
						row.publicationRevision = upload->token.publicationRevision;
						row.waterEpoch = upload->token.waterEpoch;
						row.waterTick = upload->token.waterTick;
					}
				result.waterTargets.push_back(row);
			};
			for (const auto& [key, target] : owner.postProcessTargets) water(target, false);
			for (const auto& target : owner.retiredPostProcessTargets) water(target, true);
			// This EXE links its own uninitialized static volk globals; the engine
			// DLL's initialized dispatch does not initialize those separate variables.
			// Resolve against this actual device instead of calling an EXE global.
			PFN_vkGetFenceStatus getFenceStatus = nullptr;
			if (owner.inFlightReadbacks.size() != 0)
			{
				VulkanContext::EditorHandles handles;
				context.GetEditorHandles(handles);
				const auto getInstanceProc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(handles.vkGetInstanceProcAddr);
				const auto getDeviceProc = getInstanceProc ? reinterpret_cast<PFN_vkGetDeviceProcAddr>(
					getInstanceProc(reinterpret_cast<VkInstance>(handles.instance), "vkGetDeviceProcAddr")) : nullptr;
				if (getDeviceProc && owner.device)
					getFenceStatus = reinterpret_cast<PFN_vkGetFenceStatus>(getDeviceProc(owner.device, "vkGetFenceStatus"));
				if (!getFenceStatus) throw std::runtime_error("Actual native device fence query dispatch is unavailable.");
			}
			for (const auto& request : owner.inFlightReadbacks)
			{
				ReadbackRow row;
				row.operationId = request.admissionId;
				row.sourceImage = request.sourceImage;
				row.fence = request.fence;
				row.sourceHeld = request.lifecycle.BlocksSourceImage();
				row.nativeState = request.lifecycle.NativeState();
				if (owner.device && request.fence)
					row.observedFenceResult = getFenceStatus(owner.device, request.fence);
				result.readbacks.push_back(std::move(row));
			}
			return result;
		}
	};
}
namespace TerraEngine::TestSupport::WaterRetirement
{
	Snapshot Read(VulkanContext& context)
	{
		return Tests::Review::VulkanTextureReviewAccess::Read(context);
	}
}
