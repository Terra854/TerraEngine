#include "WaterEventCoverage.h"
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Renderer/Graph/RenderFramePublication.h"
#include "Renderer/RHI/Vulkan/WaterContactRenderPreparation.h"
#include "Tests/Support/Water/WaterNativeTrace.h"
#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <map>
#include <stdexcept>
#ifdef _WIN32
#include <Windows.h>
#include <bcrypt.h>
#endif
namespace TerraEngine::TestSupport::WaterEventCoverage
{
	using namespace Renderer::Vulkan;using J=nlohmann::json;
	namespace
	{
		// Exhaustive captures can span the live parcel inventory at a first impact.
		// The existing independent 64 MiB pixel budget applies to every capture.
		constexpr std::size_t kMaximumEvents=8,kMaximumCompleteEvents=64,kMaximumPixels=4096u*4096u;
		bool CapsuleEnabled() noexcept{static const bool value=[] {const auto* p=std::getenv("TERRAENGINE_WATER_EVENT_COVERAGE");return p&&std::string_view(p)=="1";}();return value;}
		bool NormalEnabled() noexcept{static const bool value=[] {const auto* p=std::getenv("TERRAENGINE_WATER_NORMAL_HISTORY_COVERAGE");return p&&std::string_view(p)=="1";}();return value;}
		bool CompleteCapsulesRequested() noexcept
		{
			static const bool requested = []
			{
				const auto* value = std::getenv("TERRAENGINE_WATER_EVENT_COVERAGE_EXHAUSTIVE");
				return value && std::string_view(value) == "1";
			}();
			return CapsuleEnabled() && requested;
		}
		void Need(bool condition,const char* reason){if(!condition)throw std::runtime_error(reason);}
		std::string U(std::uint64_t value){return std::to_string(value);}
		template<class Source> J SourceKey(const Source& source){return {{"objectId",ToHexString(source.objectId)},
			{"sceneGeneration",U(source.scene)},{"objectGeneration",U(source.objectGeneration)},{"componentGeneration",U(source.componentGeneration)}};}
		J ContactKey(const WaterContactVisualEvent& event)
		{
			const auto& key=event.key;
			return {{"domain","Contact"},{"kind",std::uint32_t(event.kind)},{"source",SourceKey(key.source)},
				{"body",{{"objectId",ToHexString(key.body.objectId)},{"sceneGeneration",U(key.body.sceneGeneration)},
				{"objectGeneration",U(key.body.objectGeneration)},{"authoredRevision",U(key.body.authoredRevision)}}},
				{"worldId",U(key.world.worldId.value)},{"worldGeneration",U(key.world.worldGeneration)},
				{"physicsFrame",U(key.frame.frameId.value)},{"physicsFrameGeneration",U(key.frame.frameGeneration)},
				{"waterEpoch",U(key.epoch)},{"providerTick",U(key.providerTick)},{"sequence",U(key.sequence)},
				{"bodyComponentGeneration",U(event.mark.componentGeneration)},{"bodyTransformRevision",U(event.mark.transformRevision)}};
		}
		J StreamKey(const WaterEffectSourceRow& row)
		{
			Need(row.emission&&row.emission->recipe,"Stream coverage has no retained emission.");
			J key{{"domain","Stream"},{"source",SourceKey(row.emission->recipe->source)},
				{"emissionSequence",U(row.emission->sequence)},{"waterEpoch",U(row.providerStep.waterEpoch)},
				{"impact",row.impactIndex.has_value()}};
			// Parcel identity persists while its capsule moves. Impacts use their
			// actual source-step sequence, not an unstable vector index alone.
			if(row.impactIndex){key["providerTick"]=U(row.providerStep.providerTick);key["segmentSequence"]=U(row.providerStep.segmentSequence);
				key["worldId"]=U(row.providerStep.world.worldId.value);key["worldGeneration"]=U(row.providerStep.world.worldGeneration);
				key["physicsFrame"]=U(row.providerStep.frame.frameId.value);key["physicsFrameGeneration"]=U(row.providerStep.frame.frameGeneration);key["impactIndex"]=*row.impactIndex;}
			return key;
		}
		J EventKey(const WaterHistoryEffectDraw& draw,std::size_t index)
		{
			if(const auto contact=ReadWaterContactFrameUpload(*draw.source)){
				Need(contact->rows.size()==draw.segments.size()&&index<contact->rows.size()&&contact->rows[index],"Contact coverage has no exact event row.");return ContactKey(*contact->rows[index]);}
			const auto stream=ReadWaterEffectFrameUpload(*draw.source);
			Need(stream&&stream->sourceRows.size()==draw.segments.size()&&index<stream->sourceRows.size(),"Stream coverage has no exact source row.");const auto& row=stream->sourceRows[index];auto key=StreamKey(row);
			if(row.impactIndex){Need(stream->sources&&row.sourceRow<stream->sources->rows.size()&&*row.impactIndex<stream->sources->rows[row.sourceRow].impacts.size(),"Impact coverage lost actual receiver row.");
				const auto& impact=stream->sources->rows[row.sourceRow].impacts[*row.impactIndex];Need(impact.emission==row.emission&&impact.key==row.providerStep,"Impact coverage receiver is from another event.");
				key["body"]={{"objectId",ToHexString(impact.surface.identity.objectId)},{"sceneGeneration",U(impact.surface.identity.sceneGeneration)},
					{"objectGeneration",U(impact.surface.identity.objectGeneration)},{"authoredRevision",U(impact.surface.identity.authoredRevision)},
					{"componentGeneration",U(impact.bodyComponentGeneration)}};}
			return key;
		}

		WaterHistoryCrestSelector BindCrestTarget(const WaterHistoryPlan& plan, const CrestTarget& target)
		{
			const auto& history = plan.identity.currentHistory;
			Need(history && history->publication && history->publication->waterPublication.current,
				"Crest replay lost its current Water owner.");
			const auto& water = *history->publication->waterPublication.current;
			const auto body = std::find_if(water.bodies.begin(), water.bodies.end(), [&](const auto& row) {
				return row && row->identity.objectId == target.body;
			});
			Need(body != water.bodies.end() && (*body)->outdoor && (*body)->outdoor->waveField,
				"Declared crest body has no retained prepared field.");
			const auto& owner = **body;
			return {owner.identity, owner.componentGeneration, owner.transformRevision, owner.outdoor->waveField,
				{Water::WaveBand::Swell, 0, target.ordinal, target.alongshore}, target.minimum, target.maximum};
		}

		J CrestKey(const WaterHistoryCrestAnchorData& source)
		{
			const auto& identity = source.selector;
			const auto& body = identity.body;
			J key{{"domain", "Crest"}, {"body", {{"objectId", ToHexString(body.objectId)},
				{"sceneGeneration", U(body.sceneGeneration)}, {"objectGeneration", U(body.objectGeneration)},
				{"authoredRevision", U(body.authoredRevision)}}}, {"bodyComponentGeneration", U(identity.componentGeneration)},
				{"bodyTransformRevision", U(identity.transformRevision)}, {"waterEpoch", U(source.sourceBuffers.upload->token.waterEpoch)},
				{"band", "Swell"}, {"componentIndex", 0}, {"ordinal", std::to_string(identity.phase.ordinal)},
				{"alongshoreMetres", identity.phase.alongshoreMetres},
				{"alongshoreIntervalMetres", {identity.minimumAlongshoreMetres, identity.maximumAlongshoreMetres}},
				{"sourceTriangleCount", U(source.triangleCount)}, {"sourceActorIds", J::array()}};
			for (const auto actor : source.sourceActorIds) key["sourceActorIds"].push_back(U(actor));
			return key;
		}
		std::string Hash(std::span<const std::uint8_t> bytes)
		{
#ifdef _WIN32
			struct Algorithm{BCRYPT_ALG_HANDLE handle{};~Algorithm(){if(handle)BCryptCloseAlgorithmProvider(handle,0);}} algorithm;
			Need(BCryptOpenAlgorithmProvider(&algorithm.handle,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0,"Coverage SHA256 provider failed.");
			DWORD size=0,written=0;Need(BCryptGetProperty(algorithm.handle,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&size),sizeof(size),&written,0)>=0,"Coverage SHA256 storage failed.");
			std::vector<std::uint8_t> storage(size);struct Digest{BCRYPT_HASH_HANDLE handle{};~Digest(){if(handle)BCryptDestroyHash(handle);}} digest;
			Need(BCryptCreateHash(algorithm.handle,&digest.handle,storage.data(),size,nullptr,0,0)>=0,"Coverage SHA256 initialization failed.");
			for(std::size_t offset=0;offset<bytes.size();){const auto count=ULONG((std::min)(bytes.size()-offset,std::size_t(1u<<20)));
				Need(BCryptHashData(digest.handle,const_cast<PUCHAR>(bytes.data()+offset),count,0)>=0,"Coverage SHA256 update failed.");offset+=count;}
			std::array<std::uint8_t,32> result{};Need(BCryptFinishHash(digest.handle,result.data(),32,0)>=0,"Coverage SHA256 finish failed.");
			constexpr char hex[]="0123456789abcdef";std::string text;for(auto byte:result){text+=hex[byte>>4];text+=hex[byte&15];}return text;
#else
			(void)bytes;throw std::runtime_error("Coverage SHA256 unavailable on this platform.");
#endif
		}

		// One private coverage bitmap and its host-readable staging. The caller
		// retains this owner wherever the exact HDR command waits for its fence.
		struct AnchorMask
		{
			VmaAllocator allocator = VK_NULL_HANDLE;
			std::shared_ptr<const WaterHistoryFrame> frame;
			VkBuffer buffer = VK_NULL_HANDLE;
			VmaAllocation allocation = VK_NULL_HANDLE;
			const void* mapped = nullptr;
			std::size_t bytes = 0;
			~AnchorMask() { if (buffer) vmaDestroyBuffer(allocator, buffer, allocation); }
		};

		void PrepareAnchorMask(AnchorMask& mask, VmaAllocator allocator,
			std::shared_ptr<const WaterHistoryFrame> frame)
		{
			if (!frame) return;
			mask.frame = std::move(frame);
			mask.allocator = allocator;
			const auto image = ReadWaterHistoryImage(*mask.frame);
			const auto pixels = std::uint64_t(image.extent.width) * image.extent.height;
			Need(image.format == VK_FORMAT_R32_UINT && (image.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
				pixels && pixels <= kMaximumPixels / 2, "Anchored coverage exceeds its two-mask extent budget.");
			mask.bytes = static_cast<std::size_t>(pixels) * sizeof(std::uint32_t);
			VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
			buffer.size = mask.bytes;
			buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
			VmaAllocationCreateInfo request{};
			request.usage = VMA_MEMORY_USAGE_AUTO;
			request.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
			request.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
			VmaAllocationInfo mapped{};
			Need(vmaCreateBuffer(allocator, &buffer, &request, &mask.buffer, &mask.allocation, &mapped) == VK_SUCCESS &&
				mapped.pMappedData, "Anchored coverage staging allocation failed.");
			mask.mapped = mapped.pMappedData;
		}

		void RecordAnchorMask(VkCommandBuffer command, const AnchorMask& mask, WaterImageState depth)
		{
			if (!mask.frame) return;
			WaterHistoryRecordedUse use;
			Need(RecordWaterHistoryFrame(command, mask.frame, depth, use), "Anchored coverage did not rasterize against the original depth.");
			const auto image = ReadWaterHistoryImage(*mask.frame);
			VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
			barrier.image = image.image;
			barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
			barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
			VkBufferImageCopy copy{};
			copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
			copy.imageExtent = {image.extent.width, image.extent.height, 1};
			vkCmdCopyImageToBuffer(command, image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, mask.buffer, 1, &copy);
			// This texture is private and already finished. No normal camera
			// descriptor will consume its transfer layout after the copy.
			VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
			host.buffer = mask.buffer;
			host.size = mask.bytes;
			host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
			vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
				0, 0, nullptr, 1, &host, 0, nullptr);
		}

		J ReadAnchorMask(const AnchorMask& mask, const std::filesystem::path& root, const std::string& name)
		{
			if (!mask.frame) return nullptr;
			Need(vmaInvalidateAllocation(mask.allocator, mask.allocation, 0, mask.bytes) == VK_SUCCESS,
				"Anchored coverage staging invalidation failed.");
			const std::span bytes(static_cast<const std::uint8_t*>(mask.mapped), mask.bytes);
			const auto path = root / name;
			Need(!std::filesystem::exists(path), "Anchored coverage output already exists.");
			std::ofstream file(path, std::ios::binary);
			file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			file.close();
			Need(bool(file), "Anchored coverage file write failed.");
			const auto extent = ReadWaterHistoryImage(*mask.frame).extent;
			return {{"path", name}, {"sha256", Hash(bytes)}, {"bytes", bytes.size()},
				{"width", extent.width}, {"height", extent.height}, {"format", "R32_UINT_LE"}};
		}
	}

	struct AnchoredRecording
	{
		AnchorSelection selection;
		std::shared_ptr<const WaterHistoryFrame> normal;
		VkDevice device = VK_NULL_HANDLE;
		VkCommandBuffer command = VK_NULL_HANDLE;
		AnchorMask anchorMask, currentMask;
		std::optional<FrameColorSubmission> submitted;
		std::size_t currentSegments = 0;
		std::uint64_t currentSpillTriangles = 0;
		bool settled = false, started = false, recorded = false;
	};

	AnchorSelection SelectPriorAnchor(const WaterHistoryPlan& plan, const UUID& sourceId, std::string& reason) noexcept
	{
		try
		{
			// The transition must come from the real currently recorded plan,
			// with no live capsules and a positive exact accepted predecessor.
			Need(plan.identity.previousHistory && std::none_of(plan.effects.begin(), plan.effects.end(),
				[](const auto& draw) { return !draw.previous; }), "Anchored transition has no exclusively historical effect plan.");
			for (const auto& draw : plan.effects)
			{
				Need(bool(draw.source), "Anchored transition lost its effect owner.");
				const auto contact = ReadWaterContactFrameUpload(*draw.source);
				const auto stream = ReadWaterEffectFrameUpload(*draw.source);
				Need(contact || stream, "Anchored transition has an unknown effect domain.");
				for (std::size_t i = 0; i < draw.segments.size(); ++i)
				{
					const auto key = contact ? WaterTemporal::ReadEventKey(*contact, i) : WaterTemporal::ReadEventKey(*stream, i);
					Need(bool(key), "Anchored transition lost its typed event key.");
					const auto matches = std::visit([&]<class T>(const T& item) {
						if constexpr (std::is_same_v<T, WaterTemporal::ContactEventKey>) return item.native.source.objectId == sourceId;
						else return item.source.objectId == sourceId;
					}, *key);
					if (!matches) continue;
					auto result = WaterTemporal::PrepareEventAnchor(plan, *key);
					Need(result.reason == WaterTemporal::AnchorReason::Ready && result.anchor,
						"The declared event cannot retain its exact accepted predecessor.");
					reason.clear();
					return {std::move(result.anchor), EventKey(draw, i)};
				}
			}
			throw std::runtime_error("Declared moving-replay source is absent from the accepted predecessor.");
		}
		catch (const std::exception& error) { reason = error.what(); return {}; }
	}

	AnchorSelection SelectPriorCrest(VkCommandBuffer command, const std::shared_ptr<const WaterHistoryFrame>& normal,
		const CrestTarget& target, std::string& reason) noexcept
	{
		try
		{
			const auto plan = normal ? ReadWaterHistoryPlan(*normal) : nullptr;
			Need(plan && plan->identity.previousHistory,
				"Crest replay requires exact current and accepted prior history.");
			const auto selector = BindCrestTarget(*plan, target);
			const auto current = ClassifyWaterHistoryCurrentCrestForValidation(command, normal, selector, reason);
			Need(current.complete, reason.c_str());
			Need(!current.triangleCount, "The declared crest is still present in the current native spill source.");
			auto crest = FreezeWaterHistoryCrestAnchorForValidation(command, normal, selector, reason);
			Need(bool(crest), reason.c_str());
			auto key = CrestKey(crest->Data());
			reason.clear();
			return {{}, std::move(key), std::move(crest)};
		}
		catch (const std::exception& error) { reason = error.what(); return {}; }
	}

	std::shared_ptr<AnchoredRecording> RecordAnchored(VkDevice device, VmaAllocator allocator,
		VkCommandBuffer command, std::shared_ptr<const WaterHistoryFrame> normal, WaterImageState depth,
		const AnchorSelection& selection, const WaterTemporal::CurrentSourceLease* lease, bool settled,
		std::string& reason)
	{
		std::shared_ptr<AnchoredRecording> out;
		try
		{
			Need(device && allocator && normal && selection && depth.stages &&
				IsWaterHistoryRecordedForValidation(*normal, command), "Anchored replay has no exact normal temporal command.");
			const auto plan = ReadWaterHistoryPlan(*normal);
			Need(bool(plan), "Anchored replay lost the current native draw plan.");
			if (selection.anchor)
				Need(lease && WaterTemporal::ValidateAnchorForCurrentView(*selection.anchor, *plan, *lease) ==
					WaterTemporal::AnchorReason::Ready, "Anchored replay lost the exact source, view, or Water owner.");
			// A settled image needs a genuinely empty current/previous capsule
			// plan. Missing serialized rows cannot certify independent rest.
			Need(!settled || plan->effects.empty(), "Settled reference still carries native capsule effects.");
			out = std::make_shared<AnchoredRecording>();
			out->selection = selection;
			out->normal = std::move(normal);
			out->device = device;
			out->command = command;
			out->settled = settled;
			std::shared_ptr<WaterHistoryFrame> anchor, occupants;
			if (selection.crest)
			{
				// The coast test contains no capsules. The private current union
				// covers all other native spill triangles and leaves main surface
				// geometry in the normal/current-only HDR pair as the revealed color.
				Need(plan->effects.empty(), "Crest-only replay unexpectedly contains native capsules.");
				const auto current = ClassifyWaterHistoryCurrentCrestForValidation(command, out->normal,
					selection.crest->Data().selector, reason);
				Need(current.complete, reason.c_str());
				Need(!current.triangleCount, "The declared native spill returned during crest recovery.");
				auto spillUnion = PrepareWaterHistoryCurrentSpillUnionForValidation(command, out->normal, reason);
				Need(spillUnion.complete && spillUnion.sourceNormal == out->normal, reason.c_str());
				out->currentSpillTriangles = spillUnion.triangleCount;
				occupants = std::move(spillUnion.frame);
				if (!settled) anchor = PrepareWaterHistoryCrestAnchorForValidation(command, out->normal, selection.crest, reason);
			}
			else if (!settled)
			{
				anchor = PrepareWaterHistoryAnchorForValidation(command, out->normal, selection.anchor, *lease, reason);
				Need(bool(anchor), reason.c_str());
				auto capsuleUnion = PrepareWaterHistoryCurrentCompetitorUnionForValidation(command, out->normal, {}, reason);
				Need(capsuleUnion.complete, reason.c_str());
				out->currentSegments = capsuleUnion.currentSegmentCount;
				occupants = std::move(capsuleUnion.frame);
			}
			if (!settled)
			{
				Need(bool(anchor), reason.c_str());
				PrepareAnchorMask(out->anchorMask, allocator, std::move(anchor));
			}
			// A later coast image can contain unrelated spills away from the
			// scored footprint. Keep its complete mask for offline exclusion.
			PrepareAnchorMask(out->currentMask, allocator, std::move(occupants));
			if (!settled || out->currentMask.frame)
			{
				out->started = true;
				RecordAnchorMask(command, out->anchorMask, depth);
				RecordAnchorMask(command, out->currentMask, depth);
			}
			out->recorded = true;
			reason.clear();
			return out;
		}
		catch (const std::exception& error)
		{
			reason = error.what();
			// A recorded prefix may already borrow the private attachments. Let
			// the original HDR slot retain its resources even on failure.
			return out && out->started ? out : nullptr;
		}
	}

	bool AnchorRecorded(const std::shared_ptr<AnchoredRecording>& owner) noexcept
	{
		return owner && owner->recorded;
	}

	bool SubmitAnchored(const std::shared_ptr<AnchoredRecording>& owner, const FrameColorSubmission& submission) noexcept
	{
		if (!AnchorRecorded(owner) || owner->command != submission.command || !submission.fence ||
			!submission.fenceEpoch || !submission.submitSerial || owner->submitted) return false;
		owner->submitted = submission;
		return true;
	}

	J CompleteAnchored(const std::shared_ptr<AnchoredRecording>& owner, const FrameColorSubmission& submission,
		const std::filesystem::path& root, std::string& reason) noexcept
	{
		try
		{
			Need(owner && owner->submitted && *owner->submitted == submission &&
				vkGetFenceStatus(owner->device, submission.fence) == VK_SUCCESS,
				"Anchored coverage has no exact completed HDR submission.");
			Need(std::endian::native == std::endian::little && root.is_absolute() && std::filesystem::is_directory(root),
				"Anchored coverage needs an absolute owned root and little-endian host.");
			const auto& sourceHistory = owner->selection.crest ? owner->selection.crest->Data().sourceHistory :
				owner->selection.anchor->Data().sourceHistory;
			const auto plan = ReadWaterHistoryPlan(*owner->normal);
			const auto stem = "water-anchor-" + U(plan->identity.currentHistory->frameId) + "-" + U(submission.submitSerial);
			reason.clear();
			J result{{"phase", owner->settled ? "Settled" : "Recovery"},
				{"anchorSourceFrame", U(sourceHistory->frameId)}, {"anchorSourceRecordingId", U(sourceHistory->recordingId)},
				{"anchorKey", owner->selection.key}, {"currentUnionComplete", true}, {"currentSegments", owner->currentSegments},
				{"currentSpillTriangles", U(owner->currentSpillTriangles)},
				{"anchorMask", ReadAnchorMask(owner->anchorMask, root, stem + "-history.r32ui")},
				{"currentMask", ReadAnchorMask(owner->currentMask, root, stem + "-current.r32ui")}};
			if (owner->selection.crest)
				result["anchorSourceWaterTick"] = U(owner->selection.crest->Data().sourceBuffers.upload->token.waterTick);
			return result;
		}
		catch (const std::exception& error) { reason = error.what(); return nullptr; }
	}
	struct Recording
	{
		struct Item{J key;std::vector<WaterHistoryEffectSelection> selections;std::shared_ptr<const WaterHistoryFrame> frame;bool combinedNormal=false;
			VkBuffer buffer{};VmaAllocation allocation{};void* mapped{};std::size_t bytes=0;std::uint32_t classes=0;};
		VkDevice device{};VmaAllocator allocator{};VkCommandBuffer command{};
		std::shared_ptr<const WaterHistoryFrame> normal;std::shared_ptr<const WaterHistoryPlan> plan;
		// The live crest mask has its own role and receipt, independent of the
		// capsule event inventory used by the earlier validation lanes.
		AnchorMask liveCrest;
		std::vector<Item> items;std::size_t availableEvents=0,capturedEvents=0;bool capsuleEnabled=false,completeCapsules=false;std::optional<FrameColorSubmission> submitted;
		bool recorded=false,failed=false,completed=false;
		~Recording(){for(auto& item:items)if(item.buffer)vmaDestroyBuffer(allocator,item.buffer,item.allocation);}
	};
	bool LiveCrestRequested() noexcept
	{
		static const bool requested = [] {
			const auto* value = std::getenv("TERRAENGINE_WATER_CREST_LIVE_COVERAGE");
			return value && std::string_view(value) == "1";
		}();
		return requested;
	}
	bool Enabled() noexcept{return (CapsuleEnabled()||NormalEnabled()||LiveCrestRequested())&&WaterNativeTrace::Enabled();}
	std::shared_ptr<Recording> Record(VkDevice device,VmaAllocator allocator,VkCommandBuffer command,
		std::shared_ptr<const WaterHistoryFrame> normal,WaterImageState depth,const CrestTarget* target,std::string& reason)
	{
		reason.clear();if(!Enabled())return {};std::shared_ptr<Recording> out;
		try{
			Need(device&&allocator&&command&&normal&&depth.stages&&IsWaterHistoryRecordedForValidation(*normal,command),"Event coverage needs actual normal history/depth.");
			const auto plan=ReadWaterHistoryPlan(*normal);Need(plan&&plan->identity.currentHistory,"Event coverage has no exact normal plan.");
			std::map<std::string,Recording::Item> events;
			for(std::uint32_t draw=0;CapsuleEnabled()&&draw<plan->effects.size();++draw){const auto& packet=plan->effects[draw];Need(packet.source&&packet.rows.size()==packet.segments.size(),"Event coverage packet rows differ.");
				for(std::uint32_t segment=0;segment<packet.segments.size();++segment){auto key=EventKey(packet,segment);const auto encoded=key.dump();auto& item=events[encoded];item.key=std::move(key);item.selections.push_back({draw,segment});item.classes|=packet.rows[segment][2];}}
			Need(events.size()<=32768,"Event coverage exceeds bounded input.");
			// Some live Wake fixtures have more than eight events. A caller
			// that needs every competitor must fail if complete capture is
			// too large, so truncated pixels cannot qualify an isolated ROI.
			const bool completeCapsules = CompleteCapsulesRequested();
			const auto eventLimit = completeCapsules ? kMaximumCompleteEvents : kMaximumEvents;
			Need(!completeCapsules || events.size() <= eventLimit, "Complete event coverage exceeds its bounded event count.");
			const auto pixels=std::uint64_t(plan->identity.currentView.extents[0])*plan->identity.currentView.extents[1];
			Need(pixels&&pixels<=kMaximumPixels&&((std::min)(events.size(),eventLimit)+(NormalEnabled()?1u:0u))<=((64u*1024u*1024u)/(pixels*4)),"Event coverage exceeds 128 MiB paired pixel-storage budget (excluding driver metadata).");
			out=std::make_shared<Recording>();out->device=device;out->allocator=allocator;out->command=command;out->normal=std::move(normal);out->plan=plan;out->availableEvents=events.size();out->capsuleEnabled=CapsuleEnabled();out->completeCapsules=completeCapsules;
			if (LiveCrestRequested())
			{
				Need(target && !CapsuleEnabled() && !NormalEnabled() && plan->effects.empty(),
					"Live crest requires an isolated native coast camera and valid target selector.");
				const auto selector = BindCrestTarget(*plan, *target);
				auto current = PrepareWaterHistoryCurrentCrestForValidation(command, out->normal, selector, reason);
				Need(bool(current), reason.c_str());
				PrepareAnchorMask(out->liveCrest, allocator, std::move(current));
				out->recorded = true;
				RecordAnchorMask(command, out->liveCrest, depth);
				return out;
			}
			// Prepare every allocation before issuing any test command. A later
			// recording miss retains the entire owner until the color fence retires.
			for(auto& [key,item]:events){if(out->items.size()==eventLimit)break;
				item.frame=PrepareWaterHistoryEffectSubsetForValidation(command,out->normal,item.selections,reason);Need(bool(item.frame),reason.c_str());
				out->items.push_back(std::move(item));
			}
			out->capturedEvents=out->items.size();
			// Copy the already-normalized original mask; never rerasterize or
			// label this whole-surface image as an isolated crest/event mask.
			if(NormalEnabled()){Recording::Item combined;combined.frame=out->normal;combined.combinedNormal=true;out->items.push_back(std::move(combined));}
			for(auto& owned:out->items){
				const auto image=ReadWaterHistoryImage(*owned.frame);const auto pixels=std::uint64_t(image.extent.width)*image.extent.height;
				Need(image.format==VK_FORMAT_R32_UINT&&(image.usage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT)&&pixels&&pixels<=kMaximumPixels,"Event coverage format or extent unavailable.");owned.bytes=std::size_t(pixels)*4;
				VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};buffer.size=owned.bytes;buffer.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
				VmaAllocationCreateInfo allocation{};allocation.usage=VMA_MEMORY_USAGE_AUTO;allocation.requiredFlags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
				allocation.flags=VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT|VMA_ALLOCATION_CREATE_MAPPED_BIT;VmaAllocationInfo mapped{};
				Need(vmaCreateBuffer(allocator,&buffer,&allocation,&owned.buffer,&owned.allocation,&mapped)==VK_SUCCESS&&mapped.pMappedData,"Event coverage staging allocation failed.");owned.mapped=mapped.pMappedData;
			}
			if(out->items.empty())out->recorded=true; // Exact normal plan genuinely enumerated zero current/prior effects.
			for(auto& item:out->items){WaterHistoryRecordedUse use;out->recorded=true;
				if(!item.combinedNormal&&!RecordWaterHistoryFrame(command,item.frame,depth,use)){out->failed=true;reason="Event subset could not record on the exact original depth.";return out;}
				const auto image=ReadWaterHistoryImage(*item.frame);VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};barrier.image=image.image;
				barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
				barrier.oldLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
				barrier.srcAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
				vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
				VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={image.extent.width,image.extent.height,1};
				vkCmdCopyImageToBuffer(command,image.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,item.buffer,1,&copy);
				VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};host.buffer=item.buffer;host.size=item.bytes;
				host.srcQueueFamilyIndex=host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
				vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,nullptr,1,&host,0,nullptr);
				std::swap(barrier.oldLayout,barrier.newLayout);barrier.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
				vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
			}
			return out;
		}catch(const std::exception& error){reason=error.what();if(out&&out->recorded){out->failed=true;return out;}return {};}
	}
	bool Submitted(const std::shared_ptr<Recording>& owner,const FrameColorSubmission& submission) noexcept
	{
		if(!owner||!owner->recorded||submission.command!=owner->command||!submission.fence||!submission.fenceEpoch||!submission.submitSerial)return false;
		if(owner->submitted)return *owner->submitted==submission;owner->submitted=submission;return true;
	}
	J Complete(const std::shared_ptr<Recording>& owner,const FrameColorSubmission& submission,const std::filesystem::path& root,const J& join,std::string& reason) noexcept
	{
		reason.clear();J receipts=J::array();if(!owner)return receipts;
		try{
			Need(owner->submitted&&*owner->submitted==submission&&!owner->completed&&!owner->failed&&submission.command==owner->command,"Event coverage has no exact accepted same-color submission.");
			Need(vkGetFenceStatus(owner->device,submission.fence)==VK_SUCCESS,"Event coverage covering fence has not actually completed.");
			Need(std::endian::native==std::endian::little&&root.is_absolute()&&std::filesystem::is_directory(root),"Event coverage needs an existing absolute root and little-endian host.");
			const auto& id=owner->plan->identity;const auto& current=*id.currentHistory;
			if (owner->liveCrest.frame)
			{
				const auto crest = ReadWaterHistoryValidationCrestAnchor(*owner->liveCrest.frame);
				Need(crest && crest->Data().sourceHistory == id.currentHistory &&
					crest->Data().sourceRole == WaterHistoryCrestSourceRole::CurrentNativeControl,
					"Live crest lost its own normal current recording.");
				const auto& source = crest->Data();
				const auto& token = source.sourceBuffers.upload->token;
				const auto name = "water-live-crest-" + U(current.frameId) + "-" + U(submission.submitSerial) + ".r32ui";
				J row = join;
				row["frame"] = U(current.frameId);
				row["temporalRecordingId"] = U(current.recordingId);
				row["coveringFenceEpoch"] = U(submission.fenceEpoch);
				row["frameSlot"] = submission.frameSlot;
				row["waterTick"] = U(token.waterTick);
				row["waterRevision"] = U(token.publicationRevision);
				row["crestKey"] = CrestKey(source);
				row["exhaustedNativeSpillInventory"] = true;
				row["mask"] = ReadAnchorMask(owner->liveCrest, root, name);
				WaterNativeTrace::Observe("water-live-crest-coverage-completed", [&] { return row; });
				receipts.push_back(std::move(row));
			}
			for(std::size_t index=0;index<owner->items.size();++index){auto& item=owner->items[index];Need(vmaInvalidateAllocation(owner->allocator,item.allocation,0,item.bytes)==VK_SUCCESS,"Event coverage staging invalidation failed.");
				std::vector<std::uint8_t> bytes(item.bytes);std::memcpy(bytes.data(),item.mapped,item.bytes);std::uint64_t currentPixels=0,priorPixels=0,vacatedPixels=0;
				for(std::size_t offset=0;offset<bytes.size();offset+=4){std::uint32_t bits;std::memcpy(&bits,bytes.data()+offset,4);currentPixels+=(bits&15u)!=0;priorPixels+=(bits&240u)!=0;vacatedPixels+=(((bits>>4)&15u)&~(bits&15u))!=0;}
				const auto name=std::string(item.combinedNormal?"water-normal-history-":"water-event-")+U(current.frameId)+"-"+U(id.nativeViewId)+"-"+U(submission.submitSerial)+"-"+U(index)+".r32ui";const auto path=root/name;
				Need(!std::filesystem::exists(path),"Event coverage output already exists.");std::ofstream file(path,std::ios::binary);file.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));file.close();Need(bool(file),"Event coverage file write failed.");
				J row=join;if(item.combinedNormal){row["coverageDomain"]="NativeCombinedWaterHistoryPlan";row["surfaceIncluded"]=true;row["eventScoped"]=false;row["surfaceDrawCount"]=owner->plan->draws.size();row["effectDrawCount"]=owner->plan->effects.size();}
				else{row["eventKey"]=item.key;row["sourceId"]=item.key.at("source").at("objectId");row["eventKind"]=item.key.at("domain")=="Contact"?J(item.key.at("kind")==0?"Wake":item.key.at("kind")==1?"SplashEntry":item.key.at("kind")==2?"SplashExit":"SplashUnclassified"):J(item.key.at("impact").get<bool>()?"PourSplash":"Pour");row["coverageDomain"]="NativeCapsuleEffectPlan";row["surfaceIncluded"]=false;row["eventScoped"]=true;}
				row["frame"]=U(current.frameId);row["renderer"]=U(current.scope.lifecycle.rendererSessionGeneration);row["backend"]=U(current.scope.lifecycle.backendResourceGeneration);
				row["view"]=U(id.nativeViewId);row["sourceTarget"]=U(id.nativeTargetGeneration);row["temporalRecordingId"]=U(current.recordingId);row["temporalPreviousFrameId"]=id.previousHistory?J(U(id.previousHistory->frameId)):J(nullptr);
				row["colorReadbackSerial"]=U(submission.submitSerial);row["readbackSerial"]=U(submission.submitSerial);row["coveringFenceEpoch"]=U(submission.fenceEpoch);row["frameSlot"]=submission.frameSlot;
				row["path"]=name;row["sha256"]=Hash(bytes);row["bytes"]=bytes.size();row["format"]="R32_UINT_LE";row["width"]=id.currentView.extents[0];row["height"]=id.currentView.extents[1];row["samples"]=id.samples;
				row["normalized"]=true;row["internalExtent"]={id.currentView.extents[0],id.currentView.extents[1]};row["outputExtent"]={id.currentView.extents[2],id.currentView.extents[3]};
				row["currentJitterUV"]={id.currentView.jitterUV[0],id.currentView.jitterUV[1]};row["previousJitterUV"]={id.currentView.jitterUV[2],id.currentView.jitterUV[3]};
				row["sourceLanes"]=J::array();
				for(const auto& selected:item.selections){const auto& packet=owner->plan->effects[selected.drawIndex];
					const auto contact=ReadWaterContactFrameUpload(*packet.source);const auto stream=ReadWaterEffectFrameUpload(*packet.source);
					const auto& token=contact?contact->token:stream->token;
					row["sourceLanes"].push_back({{"role",packet.previous?"AcceptedPrevious":"CurrentSameCommand"},{"sourceFrame",U(token.frameId)},
						{"renderer",U(token.rendererGeneration)},{"backend",U(token.backendGeneration)},{"sourceTarget",U(token.targetGeneration)},
						{"waterRevision",U(token.publicationRevision)},{"waterEpoch",U(token.waterEpoch)},{"waterTick",U(token.waterTick)},
						{"originalDrawIndex",selected.drawIndex},{"originalSegmentIndex",selected.segmentIndex}});
				}
				if(item.combinedNormal)for(const auto& draw:owner->plan->draws){const auto& t=draw.source->token;J bodies=J::array();
					for(const auto& body:draw.source->preparedBodyRows){Need(bool(body),"Normal coverage source lost body owner.");bodies.push_back({{"objectId",ToHexString(body->identity.objectId)},{"sceneGeneration",U(body->identity.sceneGeneration)},{"objectGeneration",U(body->identity.objectGeneration)},{"authoredRevision",U(body->identity.authoredRevision)},{"componentGeneration",U(body->componentGeneration)},{"transformRevision",U(body->transformRevision)}});}
					row["sourceLanes"].push_back({{"role",draw.acceptedPrevious?"AcceptedPrevious":"CurrentSameCommand"},{"sourceFrame",U(t.frameId)},{"renderer",U(t.rendererGeneration)},{"backend",U(t.backendGeneration)},{"sourceTarget",U(t.targetGeneration)},{"waterRevision",U(t.publicationRevision)},{"waterEpoch",U(t.waterEpoch)},{"waterTick",U(t.waterTick)},{"bodyIdentities",std::move(bodies)},{"triangleCount",draw.source->triangles.size()}});}
				if(!item.combinedNormal)row["classBits"]=item.classes;row["currentLaneMask"]=15;row["priorLaneMask"]=240;row["currentPixels"]=U(currentPixels);row["priorPixels"]=U(priorPixels);row["vacatedPixels"]=U(vacatedPixels);
				if(item.combinedNormal){row["selection"]="ExactAlreadyRecordedCombinedNormalMask";row["crestIsolation"]="Unverified";}
				else{row["availableEvents"]=owner->availableEvents;row["capturedEvents"]=owner->capturedEvents;row["truncated"]=owner->availableEvents>owner->capturedEvents;row["selection"]=owner->completeCapsules ? "AllNativeEventKeys" : "First8LexicographicActualEventKeys";}
				WaterNativeTrace::Observe(item.combinedNormal?"water-normal-history-coverage-completed":"water-event-coverage-completed",[&]{return row;});receipts.push_back(std::move(row));
			}
			if(owner->capsuleEnabled){J enumeration=join;enumeration["frame"]=U(current.frameId);enumeration["renderer"]=U(current.scope.lifecycle.rendererSessionGeneration);enumeration["backend"]=U(current.scope.lifecycle.backendResourceGeneration);
			enumeration["view"]=U(id.nativeViewId);enumeration["sourceTarget"]=U(id.nativeTargetGeneration);enumeration["temporalRecordingId"]=U(current.recordingId);enumeration["temporalPreviousFrameId"]=id.previousHistory?J(U(id.previousHistory->frameId)):J(nullptr);
			enumeration["internalExtent"]={id.currentView.extents[0],id.currentView.extents[1]};enumeration["outputExtent"]={id.currentView.extents[2],id.currentView.extents[3]};
			enumeration["currentJitterUV"]={id.currentView.jitterUV[0],id.currentView.jitterUV[1]};enumeration["samples"]=id.samples;
			enumeration["colorReadbackSerial"]=U(submission.submitSerial);enumeration["coveringFenceEpoch"]=U(submission.fenceEpoch);enumeration["frameSlot"]=submission.frameSlot;
			enumeration["enumerationDomain"]="NativeCapsuleEffectPlan";enumeration["eventDomains"]={"Contact","Stream"};enumeration["unsupportedDomains"]={"SurfaceFoam","SpillCrest"};
			enumeration["availableEvents"]=owner->availableEvents;enumeration["capturedEvents"]=owner->capturedEvents;enumeration["completeNativeEnumeration"]=owner->availableEvents==owner->capturedEvents;enumeration["truncated"]=owner->availableEvents>owner->capturedEvents;enumeration["eventKeys"]=J::array();
			for(const auto& item:owner->items)if(!item.combinedNormal)enumeration["eventKeys"].push_back(item.key);
			WaterNativeTrace::Observe("water-event-coverage-frame-completed",[&]{return enumeration;});}
			owner->completed=true;return receipts;
		}catch(const std::exception& error){reason=error.what();return receipts;}
	}
}
#endif
