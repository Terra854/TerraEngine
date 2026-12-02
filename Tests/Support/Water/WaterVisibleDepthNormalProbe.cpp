#include "Resource/ResourceManager.h"
// File/Runtime owner authority stays in this opt-in test unit, outside native
// production route selection. GPU completion remains the target-use ledger's job.
#include "Water/WaterSystem.h"
#include "WaterVisibleDepthNormalProbe.h"
#include "WaterNativeTrace.h"
#include "Tests/Support/PostProcessing/GraphicsFixtureFileRead.h"
#include "Utilities/AtomicFileWrite.h"
#include <mutex>
#include <set>
#include <unordered_map>
namespace TerraEngine::TestSupport::WaterVisible
{
	namespace
	{
		std::mutex pendingMutex;
		std::unordered_map<std::string,std::weak_ptr<NativeStage>> pending;
		std::set<std::string> completed;
		std::string offerHash,lastUnavailable;
		std::string Env(const char* name){const char* p=std::getenv(name);return p?p:"";}
		bool Requested(){return WaterNativeTrace::Enabled()&&Env("TERRAENGINE_WATER_DEPTH_NORMAL_WITNESS")=="1";}
		std::vector<std::uint32_t> Words(const char* name)
		{
			auto& assets=ResourceManager::Instance();const auto bytes=assets.ReadFileBytes(assets.ResolveEngineAssetPath(name));
			if(bytes.empty()||bytes.size()%4||bytes.size()>8u*1024u*1024u)return {};
			std::vector<std::uint32_t> words(bytes.size()/4);std::memcpy(words.data(),bytes.data(),bytes.size());return words;
		}
		void Unavailable(std::string_view reason)
		{WaterNativeTrace::Observe("visible-depth-normal-unverified",[&]{return nlohmann::json{{"detail",reason},{"grading","Unverified"}};});}
	}
	bool ProbeRequested() noexcept
	{
		const auto* opt=std::getenv("TERRAENGINE_WATER_DEPTH_NORMAL_WITNESS");
		return opt&&std::strcmp(opt,"1")==0&&WaterNativeTrace::Enabled();
	}
	bool SourceProbeRequested() noexcept
	{
		const auto* opt=std::getenv("TERRAENGINE_WATER_SOURCE_OPTICAL_WITNESS");
		return opt&&std::strcmp(opt,"1")==0&&ProbeRequested();
	}

	std::shared_ptr<NativeStage> PrepareProbe(ProbeInput input,std::string& reason) noexcept
	{
		try
		{
			if(!Requested())return {};
			std::lock_guard lock(pendingMutex);
			// None of these refused configurations changes the normal frame tuple.
			if(input.temporal||input.scaled){reason="Requested original-depth route is outside1x AAOff.";return {};}
			if(input.sourceDemand&&(!SourceProbeRequested()||!QualifiesSourceObservation(input.context.native,reason)))return {};
			auto& c=input.context;
			c.runNonce=Env("TERRAENGINE_WATER_VISIBLE_RUN_NONCE");c.bootId=Env("TERRAENGINE_WATER_VISIBLE_BOOT_ID");c.hostType=Env("TERRAENGINE_WATER_VISIBLE_HOST_TYPE");c.levelSha256=Env("TERRAENGINE_WATER_VISIBLE_LEVEL_SHA256");
			c.runtimePublication=Water::WaterSystem::Instance().AcquireRuntimePublication();
			const auto directory=Env("TERRAENGINE_WATER_VISIBLE_QUERY_ROOT");if(directory.empty())return {};
			const std::filesystem::path root(directory);if(!root.is_absolute()||!std::filesystem::is_directory(root))return {};
			for(auto p=root;!p.empty();p=p.parent_path()){const auto a=GetFileAttributesW(p.c_str());if(a==INVALID_FILE_ATTRIBUTES||(a&FILE_ATTRIBUTE_REPARSE_POINT))return {};if(p==p.parent_path())break;}
			auto offer=DescribeFrozenScopeOffer(c,reason);if(!offer){if(reason!=lastUnavailable){Unavailable(reason);lastUnavailable=reason;}return {};}
			const auto offerBytes=offer->dump(2);const auto digest=VisibleSha256(offerBytes);
			// Offers contain no pixels and are never accepted as observation evidence.
			// Only changed exact owner/pose facts trigger bounded file publication.
			if(digest!=offerHash){Utilities::AtomicFileWriteTransaction tx(root/"water-visible-offer.json");if(tx.Commit(offerBytes).committed)offerHash=digest;}
			const auto armBytes=ReadGraphicsFixtureFile(root/"water-visible-arm.json",4096);if(!armBytes)return {};
			const auto arm=nlohmann::json::parse(*armBytes);
			if(arm.at("schemaVersion")!=1||arm.at("fixtureId")!="water-visible-depth-normal-arm-v1"||arm.at("runNonce")!=c.runNonce||arm.at("bootId")!=c.bootId||arm.at("hostType")!=c.hostType)return {};
			auto scope=ReadFrozenScope(root,arm.at("scopeSha256").get<std::string>(),c,reason);if(!scope){if(reason!=lastUnavailable){Unavailable(reason);lastUnavailable=reason;}return {};}
			const auto key=root.string()+"/"+scope->cohortId+"/"+scope->sha256;
			if(completed.contains(key)||!pending[key].expired())return {};
			std::erase_if(pending,[](const auto& row){return row.second.expired();});
			if(pending.size()+completed.size()>=32)return {};
			if(std::filesystem::exists(root/("water-visible-"+scope->cohortId)))return {};
			// File-backed SPIR-V is loaded only for a newly admitted immutable cohort.
			const auto source=Renderer::Vulkan::ReadWaterVisiblePipelineSource(c.native.originalPipeline);
			if(!source){reason="Actual original pipeline owner disappeared.";return {};}
			// Choose from the actual commissioned native optical family, never
			// from a client scene label. PrepareWaterPassPipeline checks SPIR-V.
			const char* wrapper="Shaders/Water/Validation/WaterVisibleDepthNormal1.frag.spv";
			if(source->configuration.oceanFamily==Renderer::Vulkan::OceanShapeMode::Unbounded)wrapper="Shaders/Water/Validation/WaterVisibleDepthNormalOcean1.frag.spv";
			else if(source->configuration.oceanFamily==Renderer::Vulkan::OceanShapeMode::RectangleUnion)wrapper="Shaders/Water/Validation/WaterVisibleDepthNormalOceanRectangles1.frag.spv";
			// Commission the wrapper from the actual accepted pipeline, never a
			// requested spill toggle. The original mesh/normal sidecar stays intact.
			if(source->configuration.spillNormals){
				wrapper="Shaders/Water/Validation/WaterVisibleDepthNormalSpill1.frag.spv";
				if(source->configuration.oceanFamily==Renderer::Vulkan::OceanShapeMode::Unbounded)wrapper="Shaders/Water/Validation/WaterVisibleDepthNormalOceanSpill1.frag.spv";
				else if(source->configuration.oceanFamily==Renderer::Vulkan::OceanShapeMode::RectangleUnion)wrapper="Shaders/Water/Validation/WaterVisibleDepthNormalOceanRectanglesSpill1.frag.spv";
			}
			const auto fragment=Words(wrapper);
			const auto collector=Words("Shaders/Water/Validation/WaterVisibleDepthNormalCollect1.comp.spv");
			if(fragment.empty()||collector.empty()){reason="Installed original-depth witness shaders are missing.";if(reason!=lastUnavailable){Unavailable(reason);lastUnavailable=reason;}return {};}
			c.native.observer.pixels=scope->pixels;c.native.observer.collectorWords=collector;c.native.wrapperWords=fragment;
			auto stage=PrepareNativeStage(c.native,reason);if(!stage){if(reason!=lastUnavailable){Unavailable(reason);lastUnavailable=reason;}return {};}
			const auto hashWords=[](std::span<const std::uint32_t> words){return VisibleSha256(std::string_view(reinterpret_cast<const char*>(words.data()),words.size_bytes()));};
			stage->meshSha256=hashWords(stage->originalPipeline.configuration.meshWords);
			stage->fragmentSha256=hashWords(stage->originalPipeline.configuration.fragmentWords);
			stage->wrapperSha256=hashWords(fragment);stage->collectorSha256=hashWords(collector);
			stage->frozenScope=std::make_shared<const FrozenScope>(std::move(*scope));pending[key]=stage;return stage;
		}
		catch(const std::exception&e){try{reason=e.what();}catch(...){}return {};}
	}
	void CoverProbe(const Renderer::Vulkan::WaterFrameResources& frame,VkCommandBuffer command,VkFence fence,std::uint64_t epoch) noexcept
	{
		try{const auto stage=Renderer::Vulkan::ReadWaterVisibleStage(frame);if(!stage||!stage->frozenScope)return;std::string reason;if(!CoverNative(stage,command,fence,epoch,reason))Unavailable(reason);}catch(...){}
	}
	void CompleteProbe(const Renderer::Vulkan::WaterFrameResources& frame,VkFence fence,std::uint64_t epoch) noexcept
	{
		try
		{
			const auto stage=Renderer::Vulkan::ReadWaterVisibleStage(frame);if(!stage||!stage->frozenScope||stage->frozenReported)return;
			std::string reason;const auto& scope=*stage->frozenScope;
			// The actual ledger observed this exact armed fence epoch before reset.
			if(WriteCompletedFrozenScope(scope,stage,fence,epoch,reason)){std::lock_guard lock(pendingMutex);completed.insert(scope.root.string()+"/"+scope.cohortId+"/"+scope.sha256);stage->frozenReported=true;}
			else {Unavailable(reason);stage->frozenReported=true;}
		}catch(...){}
	}
}
