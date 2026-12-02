// Completion-only artifact publication. No GPU/device work or scene access
// occurs here.
#include "Utilities/AtomicFileWrite.h"
#include "WaterNativeTrace.h"
#include "WaterVisibleDepthNormalScope.h"
#include "WaterCoastMeasurements.h"
#include "WaterCompletedSpillSources.h"
#include <Windows.h>
#include <algorithm>
#include <stdexcept>
namespace TerraEngine::TestSupport::WaterVisible
{
bool WriteCompletedFrozenScope(const FrozenScope &scope, const std::shared_ptr<NativeStage> &stage, VkFence fence,
							   std::uint64_t serial, std::string &reason)
{
	try
	{
		if (!WaterNativeTrace::Enabled() || scope.root.empty() || !stage || stage->upload != scope.upload)
			throw std::runtime_error("No opted-in matching original stage/root.");
		// This checks the actual submitted owner and signaled covering fence;
		// recording flags, client ACKs and an old signaled fence do not suffice.
		const auto observed = CompleteNative(stage, fence, serial, reason);
		if (!observed)
			return false;
		auto metadata = DescribeFrozenObservation(scope, *observed);
		const auto &token = observed->submission.token;
		const auto &nativeTarget = stage->originalPipeline.configuration.target;
		metadata["nativeToken"] = {{"frameId", std::to_string(token.frameId)},
								   {"rendererGeneration", std::to_string(token.rendererGeneration)},
								   {"backendGeneration", std::to_string(token.backendGeneration)},
								   {"viewId", std::to_string(token.viewId)},
								   {"targetGeneration", std::to_string(token.targetGeneration)},
								   {"waterPublicationRevision", std::to_string(token.publicationRevision)},
								   {"waterEpoch", std::to_string(token.waterEpoch)},
								   {"waterTick", std::to_string(token.waterTick)},
								   {"frameSlot", token.frameSlot}};
		// This extension is generated only after the exact native observer's
		// signaled covering fence was checked above. It never awards a grade.
		if(auto coast=DescribeCoastMeasurements(scope,*observed,metadata["nativeToken"]))
			metadata["coastMeasurements"]=std::move(*coast);
		if(observed->upload->spillBase)
			metadata["completedSpillSources"]=DescribeCompletedSpillSources(*observed->upload,metadata["nativeToken"]);
		metadata["originalTarget"] = {{"depthFormat", std::uint32_t(nativeTarget.depth.format)},
									  {"identityFormat", std::uint32_t(nativeTarget.identity.format)},
									  {"samples", std::uint32_t(observed->samples)}};
		if(stage->sourceFrame)
		{
			// This is draw/owner evidence, not evidence that a splash is visible.
			// Completion is refused unless this exact source was recorded on the
			// same command covered by the observer's actual signaled frame fence.
			const auto source=Renderer::Vulkan::ReadWaterEffectFrameUpload(*stage->sourceFrame);
			if(!source||!stage->sourceRecorded||stage->sourceRecorded->owner!=stage->sourceFrame
				||stage->sourceRecorded->command!=observed->submission.command
				||source->token!=token||stage->sourceRecorded->token!=token)
				throw std::runtime_error("Completed source optical observer lost its exact recorded packet.");
			const std::string sourceBytes(reinterpret_cast<const char*>(source->segments.data()),
				source->segments.size()*sizeof(Renderer::Vulkan::WaterEffectSegmentGpu));
			nlohmann::json impacts=nlohmann::json::array();std::size_t impactCount=0;
			for(std::size_t i=0;i<source->sourceRows.size();++i){const auto& row=source->sourceRows[i];
				if(!row.impactIndex)continue;++impactCount;
				if(impacts.size()==64||!row.emission||!row.emission->recipe)continue;
				impacts.push_back({{"segmentRow",i},{"impactIndex",*row.impactIndex},
					{"sourceId",ToHexString(row.emission->recipe->source.objectId)},
					{"emissionSequence",std::to_string(row.emission->sequence)},
					{"providerTick",std::to_string(row.providerStep.providerTick)},
					{"segmentSequence",std::to_string(row.providerStep.segmentSequence)}});
			}
			metadata["sourceOpticalWitness"]={{"scope","SameCommandOriginalSurfaceThenOriginalSourceLoadPass"},
				{"sourceRecorded",true},{"meshGroups",stage->sourceRecorded->meshGroups},{"triangles",stage->sourceRecorded->triangles},
				{"sourceSegments",source->segments.size()},{"unverifiedImpacts",source->unverifiedImpacts},{"segmentBytes",sourceBytes.size()},
				{"segmentSha256",VisibleSha256(sourceBytes)},{"impactRows",std::move(impacts)},
				{"availableImpactRows",impactCount},{"impactRowsTruncated",impactCount>64},
				{"effectVisibility","UnverifiedUntilFinalColorAndEventMaskJoin"}};
		}
		if constexpr (std::endian::native != std::endian::little)
			throw std::runtime_error("Raw record ABI requires little endian.");
		const std::string raw(reinterpret_cast<const char *>(observed->records.data()),
							  observed->records.size() * sizeof(Record));
		metadata["raw"] = {{"path", "records.bin"},
						   {"sha256", VisibleSha256(raw)},
						   {"recordBytes", sizeof(Record)},
						   {"byteCount", raw.size()}};
		metadata["shaderSha256"]={{"originalMesh",stage->meshSha256},{"originalFragment",stage->fragmentSha256},{"witnessFragment",stage->wrapperSha256},{"collector",stage->collectorSha256}};
		metadata["identityRead"] = observed->identityCopied?"ExactGpuCopyOfOriginalNativeAttachment":"OriginalNativeSampledAttachment";
		metadata["depthRead"]="OriginalNativeD32Attachment";
		metadata["status"] = "Completed";
		metadata["grading"] = "Unverified";
		// A unique directory is a create-once cohort reservation. An interrupted
		// writer leaves an incomplete directory, never overwrites prior evidence.
		if (!scope.root.is_absolute() || scope.cohortId.empty() || scope.cohortId.size() > 96 ||
			!std::all_of(scope.cohortId.begin(), scope.cohortId.end(), [](unsigned char c) {
				return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
			}))
			throw std::runtime_error("Invalid create-once evidence root/name.");
		for (auto p = scope.root; !p.empty(); p = p.parent_path())
		{
			const auto attributes = GetFileAttributesW(p.c_str());
			if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
				throw std::runtime_error("Evidence ancestor changed or is a reparse point.");
			if (p == p.parent_path())
				break;
		}
		const auto target = scope.root / ("water-visible-" + scope.cohortId);
		if (!std::filesystem::create_directory(target))
			throw std::runtime_error("Cohort already exists; choose a fresh pinned cohort.");
		const auto write = [&](const char *name, std::string_view bytes) {
			Utilities::AtomicFileWriteTransaction tx(target / name);
			if (!tx.Commit(bytes).committed)
				throw std::runtime_error("Atomic original-depth artifact write failed.");
		};
		write("scope.json", scope.bytes);
		write("records.bin", raw);
		// Commit manifest last. All raw invalid/dry rows remain in both artifacts;
		// no favorable filtering or automatic parity success is performed.
		write("completed.json", metadata.dump(2));
		WaterNativeTrace::Observe("visible-depth-normal-completed", [&] {
			return nlohmann::json{{"cohortId", scope.cohortId},
								  {"scopeSha256", scope.sha256},
								  {"frameId", std::to_string(observed->submission.token.frameId)},
								  {"recordCount", observed->records.size()},
								  {"rawSha256", metadata["raw"]["sha256"]},
								  {"grading", "Unverified"}};
		});
		return true;
	}
	catch (const std::exception &e)
	{
		reason = e.what();
		return false;
	}
}
} // namespace TerraEngine::TestSupport::WaterVisible
