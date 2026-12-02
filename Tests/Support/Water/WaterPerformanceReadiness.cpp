// Testing-only benchmark evidence. No live ECS/provider read, Vulkan API call,
// queue submission, GPU allocation or wait occurs in this collector.
#include "Tests/Support/Water/WaterPerformanceReadiness.h"
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Tests/Support/Water/WaterNativeTrace.h"
#include "Tests/Support/Water/WaterPerformanceGpu.h"
#include "Renderer/Graph/RenderFramePublication.h"
#include "Renderer/RHI/Vulkan/VulkanWaterAuxActivity.h"
#include "Renderer/RHI/Vulkan/VulkanWaterPass.h"
#include "Scene/SceneManager.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#if defined(_WIN32)
#include <Windows.h>
#endif
namespace TerraEngine::TestSupport::WaterPerformance
{
namespace
{
	constexpr std::size_t kMaximumRows=128,kMaximumDevices=4,kMaximumSceneObjects=4096;
	std::uint64_t Now() noexcept {return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
	struct Labels {std::string run,boot,nonce;bool valid=false;};
	const Labels& Identity()
	{
		static const Labels value=[] {Labels v;const auto* a=std::getenv("TERRAENGINE_WATER_PERFORMANCE_RUN_NONCE");const auto* b=std::getenv("TERRAENGINE_WATER_PERFORMANCE_RUN_ID");const auto* c=std::getenv("TERRAENGINE_WATER_PERFORMANCE_BOOT_ID");
			if(a&&b&&c){v.nonce=a;v.run=b;v.boot=c;v.valid=v.nonce.size()==32&&v.boot.size()==32&&!v.run.empty()&&v.run.size()<=96;}return v;}();return value;
	}
	struct Inputs {std::shared_ptr<const Renderer::RenderFramePublication> publication;std::shared_ptr<const SceneFacts> scene;ProviderFacts provider;};
	thread_local Inputs protectedInputs;
	struct Row {Candidate candidate;VkCommandBuffer command=VK_NULL_HANDLE;VkFence fence=VK_NULL_HANDLE;std::uint32_t slot=0;std::uint64_t submitted=0,presentNs=0,presentBeginQpc=0,presentEndQpc=0;
		std::uint64_t queueSubmitBeginQpc=0,queueSubmitEndQpc=0,postSubmitAdoptionEndQpc=0;VkResult presentResult=VK_NOT_READY;};
	struct State {std::vector<Row> rows;std::uint64_t nextSubmit=1,scope=0,readySince=0,lastPresent=0;};
	std::mutex mutex;
	std::unordered_map<VkDevice,State> states;
	std::atomic<bool> lostProof=false;
	void Mix(std::uint64_t& hash,std::uint64_t value) noexcept {for(unsigned i=0;i<8;++i){hash^=(value>>(i*8))&255;hash*=1099511628211ull;}}
	std::uint64_t Scope(const Candidate& c)
	{
		std::uint64_t h=1469598103934665603ull;const auto& p=*c.publication;
		for(auto value:{p.rendererSessionGeneration,p.backendResourceGeneration,p.sceneGeneration,c.view,c.settingsRevision,c.sourceTarget,c.presentationTarget,c.provider.requestEpoch,c.nativeDependencyGeneration,c.nativePipelineGeneration})Mix(h,value);
		Mix(h,reinterpret_cast<std::uintptr_t>(c.scene?c.scene->documentIdentity.get():nullptr));
		for(const auto& row:p.resourcePreparation.records){for(auto byte:row.resourceId){h^=byte;h*=1099511628211ull;}Mix(h,row.resourceGeneration);}
		return h;
	}
	bool DirectAssetsReady(const Candidate& c)
	{
		if(!c.scene||!c.scene->available||!c.scene->declarationsComplete||c.scene->geometryAssets.empty()||!c.publication->resourcePreparation.generation)return false;
		const auto& records=c.publication->resourcePreparation.records;
		const auto ready=[](const auto& row){return row.IsComplete()&&row.resident&&!row.fallbackAllowed;};
		if(!std::all_of(records.begin(),records.end(),ready))return false;
		for(const auto id:c.scene->geometryAssets){const auto found=std::find_if(records.begin(),records.end(),[&](const auto& row){return row.resourceId==id;});if(found==records.end()||!ready(*found))return false;}
		return true;
	}
	struct Output {Row row;std::uint64_t completionNs=0,completionQpc=0,readySince=0;bool ready=false,direct=false;std::string reason;};
	std::uint64_t QpcFrequency() noexcept
	{
#if defined(_WIN32)
		static const auto frequency=[] {
			LARGE_INTEGER value{};
			return QueryPerformanceFrequency(&value)&&value.QuadPart>0 ? std::uint64_t(value.QuadPart) : 0;
		}();
		return frequency;
#else
		return 0;
#endif
	}
	void Emit(const Output& out) noexcept
	{
		WaterNativeTrace::Observe("water-performance-frame-completed",[&]{
			using J=nlohmann::json;const auto& r=out.row;const auto& c=r.candidate;const auto& p=*c.publication;const auto& labels=Identity();
			// These cumulative counters concern the WaterPass module and the
			// separate booleans describe this command's retained camera targets.
			const auto activity=Renderer::Vulkan::ReadWaterPassActivity();
			const auto auxiliary=Renderer::Vulkan::WaterAuxActivity::Read();
			const auto n=[](std::uint64_t value){return std::to_string(value);};
			const auto clock=[&](std::uint64_t value){return value?J(n(value)):J(nullptr);};
			const auto optional=[&](std::uint64_t value){return c.provider.available?J(n(value)):J(nullptr);};
			const auto native=[&](std::uint64_t value){return c.nativePreparationAvailable?J(n(value)):J(nullptr);};
			return J{{"runNonce",labels.nonce},{"runId",labels.run},{"bootId",labels.boot},{"frame",n(p.frameId)},
				{"renderer",n(p.rendererSessionGeneration)},{"backend",n(p.backendResourceGeneration)},{"sceneGeneration",n(p.sceneGeneration)},
				{"startupScenePath",c.scene?c.scene->actualSourcePath:std::string{}},{"sceneDocumentAvailable",c.scene&&c.scene->available},
				{"view",n(c.view)},{"settingsRevision",n(c.settingsRevision)},{"sourceTarget",n(c.sourceTarget)},{"presentationTarget",n(c.presentationTarget)},
				{"rasterTarget",n(c.rasterTarget)},{"directToPresentation",c.directToPresentation},
				{"forcedHdrDiagnostic",c.forcedHdrDiagnostic},
				{"postProcessAggregateTiming",J{{"recorded",c.postProcessAggregateRecorded},{"stage",0},
					{"target",clock(c.postProcessTimingTarget)},{"view",n(c.postProcessTimingView)},
					{"viewLifetime",n(c.postProcessTimingViewLifetime)},{"command",clock(c.postProcessTimingCommand)},
					{"queryPool",clock(c.postProcessTimingQueryPool)}}},
				{"submitSerial",n(r.submitted)},{"completionSerial",n(r.submitted)},{"queuePresentResult",int(r.presentResult)},
				{"frameSlot",r.slot},
				{"monotonicPresentNs",r.presentNs?J(n(r.presentNs)):J(nullptr)},{"monotonicCompletionNs",n(out.completionNs)},{"residencyReadySinceNs",n(out.readySince)},
				{"qpcFrequency",clock(QpcFrequency())},{"presentBeginQpc",clock(r.presentBeginQpc)},
				{"presentEndQpc",clock(r.presentEndQpc)},{"completionQpc",clock(out.completionQpc)},
				{"surfaceRecordCpuBeginQpc",clock(c.surfaceRecordCpuBeginQpc)},{"surfaceRecordCpuEndQpc",clock(c.surfaceRecordCpuEndQpc)},
				{"primaryCommandRecordingMilliseconds",c.primaryCommandRecordingMilliseconds},
				{"endCommandBufferBeginQpc",clock(c.endCommandBufferBeginQpc)},{"endCommandBufferEndQpc",clock(c.endCommandBufferEndQpc)},
				{"queueSubmitBeginQpc",clock(r.queueSubmitBeginQpc)},{"queueSubmitEndQpc",clock(r.queueSubmitEndQpc)},
				{"postSubmitAdoptionEndQpc",clock(r.postSubmitAdoptionEndQpc)},
				{"surfaceRecordCpuStagesQpc",J{{"opaqueSnapshotEnd",clock(c.surfaceRecordCpuStagesQpc[0])},
					{"surfaceUploadBegin",clock(c.surfaceRecordCpuStagesQpc[1])},{"surfaceUploadEnd",clock(c.surfaceRecordCpuStagesQpc[2])},
					{"opticsPrepareEnd",clock(c.surfaceRecordCpuStagesQpc[3])},{"frameResourcesEnd",clock(c.surfaceRecordCpuStagesQpc[4])}}},
				{"waterTimingTargetGeneration",clock(c.waterTimingTargetGeneration)},{"waterTimingView",n(c.waterTimingView)},
				{"waterTimingViewLifetime",n(c.waterTimingViewLifetime)},{"waterTimingCommand",clock(c.waterTimingCommand)},
				{"waterTimingQueryPool",clock(c.waterTimingQueryPool)},
				{"waterPassActivity",J{{"prepareCalls",activity.prepareCalls},{"liveOwners",activity.liveOwners},
					{"meshCommandsIssued",n(activity.meshCommandsIssued)},{"computeCommandsIssued",n(activity.computeCommandsIssued)},
					{"receiverNormalAllocations",n(activity.receiverNormalAllocations)},{"receiverNormalReuses",n(activity.receiverNormalReuses)},
					{"receiverNormalFallbacks",n(activity.receiverNormalFallbacks)},{"receiverNormalLiveImages",activity.receiverNormalLiveImages}}},
				{"waterAuxActivity",J{{"prepareCalls",auxiliary.prepareCalls},{"liveOwners",auxiliary.liveOwners},
					{"recordCalls",auxiliary.recordCalls},{"meshCommandsIssued",n(auxiliary.meshCommandsIssued)},
					{"computeCommandsIssued",n(auxiliary.computeCommandsIssued)},{"imageCopiesIssued",n(auxiliary.imageCopiesIssued)}}},
				{"waterTargetOwners",J{{"staging",c.waterTargetStaging},{"effects",c.waterTargetEffects},{"history",c.waterTargetHistory}}},
				{"providerSnapshotAvailable",c.provider.available},{"providerAdmitting",c.provider.admitting},{"resourceRequestEpoch",optional(c.provider.requestEpoch)},{"pendingAssetRequests",optional(c.provider.pendingAssetRequests)},{"physicalAssetTasks",optional(c.provider.physicalAssetTasks)},
				{"pendingGpuUploads",native(c.pendingGpuUploads)},{"pendingPipelines",native(c.pendingPipelines)},{"resourceTableGeneration",n(p.resourcePreparation.generation)},
				{"nativeDependencyGeneration",n(c.nativeDependencyGeneration)},{"nativePipelineGeneration",n(c.nativePipelineGeneration)},
				{"directSceneAssetsQualified",out.direct},{"additionalDependenciesQualified",c.additionalDependenciesQualified},{"topologyQualified",c.topologyQualified},{"expectedAssetSetQualified",out.direct&&c.nativePreparationAvailable&&c.additionalDependenciesQualified&&c.nativeDependencyGeneration!=0},
				{"pipelinesQualified",c.pipelinesQualified&&c.nativePipelineGeneration!=0},{"resourcesQualified",out.ready},{"reason",out.reason},
				{"nativePreparationAvailable",c.nativePreparationAvailable},{"expectedDrawCount",native(c.expectedDrawCount)},{"actualPreparedDrawCount",native(c.actualPreparedDrawCount)},
				{"preparedPacketCount",native(c.preparedPacketCount)},{"recordedMeshPacketCount",native(c.recordedMeshPacketCount)},
				{"allPreparedPacketsUseMesh",c.allPreparedPacketsUseMesh},
				{"width",c.width},{"height",c.height},{"aaMode",c.aaMode},{"upscalingMode",c.upscalingMode},{"opaqueRateAttachment",c.opaqueRateAttachment},{"outputKind",2},
				{"waterEnabled",c.waterEnabled},{"waterRecorded",c.waterRecorded},{"waterTriangles",n(c.waterTriangles)}};
		});
	}
}
bool Enabled() noexcept {return WaterPerformanceGpu::ReferenceUncappedRequested()&&Identity().valid;}
std::uint64_t ReadQpc() noexcept
{
#if defined(_WIN32)
	LARGE_INTEGER value{};
	return QueryPerformanceCounter(&value)&&value.QuadPart>0 ? std::uint64_t(value.QuadPart) : 0;
#else
	return 0;
#endif
}
std::shared_ptr<const SceneFacts> CaptureScene(const SceneDocument& document,const std::filesystem::path& sceneRoot,
	std::uint64_t generation)
{
	auto out=std::make_shared<SceneFacts>();
	out->sceneGeneration=generation;
	out->documentIdentity=document.saveIdentity;
	out->sceneRoot=sceneRoot;
	// Archive export mounts scenes beneath the package directory. Use the
	// exact copied bootstrap root for both editor and player ownership.
	const auto relative=document.sourcePath.lexically_normal().lexically_relative(sceneRoot.lexically_normal());
	if(relative.empty()||relative.is_absolute()||
		std::any_of(relative.begin(),relative.end(),[](const auto& component){return component=="..";}))return out;
	out->actualSourcePath=relative.generic_string();
	const auto& root=document.parsedJson;
	if(!generation||!out->documentIdentity||!root.is_object()||!root.contains("objects")||!root["objects"].is_array()||root["objects"].size()>kMaximumSceneObjects)return out;
	out->available=true;out->declarationsComplete=true;
	const auto append=[&](const auto& value,std::vector<UUID>& destination){if(!value.is_string()){out->declarationsComplete=false;return;}const auto id=ParseUUID(value.template get<std::string>());if(!id||*id==EMPTY_UUID){out->declarationsComplete=false;return;}destination.push_back(*id);};
	for(const auto& object:root["objects"]){
		if(!object.is_object()||!object.contains("components")||!object["components"].is_object()){out->declarationsComplete=false;continue;}
		const auto& components=object["components"];
		if(components.contains("MeshRenderComponent")){const auto& mesh=components["MeshRenderComponent"];if(!mesh.is_object()||!mesh.contains("meshId")||!mesh.contains("materialId")){out->declarationsComplete=false;continue;}append(mesh["meshId"],out->geometryAssets);append(mesh["materialId"],out->geometryAssets);}
		if(components.contains("WaterBodyComponent")){const auto& water=components["WaterBodyComponent"];if(water.is_object()&&water.value("active",true)&&water.contains("shoreDepthAsset")&&!water["shoreDepthAsset"].is_null())append(water["shoreDepthAsset"],out->waterDepthAssets);}
	}
	for(auto* values:{&out->geometryAssets,&out->waterDepthAssets}){std::sort(values->begin(),values->end());values->erase(std::unique(values->begin(),values->end()),values->end());}
	return out;
}
void SetProtectedInputs(const std::shared_ptr<const Renderer::RenderFramePublication>& publication,const SceneDocument* document,
	const std::filesystem::path& sceneRoot,ProviderFacts provider) noexcept
{
	if(!Enabled())return;
	try{
		if(!publication){protectedInputs={};return;}
		if(!document)protectedInputs.scene.reset();
		else if(!protectedInputs.scene||protectedInputs.scene->documentIdentity!=document->saveIdentity||
			protectedInputs.scene->sceneGeneration!=publication->sceneGeneration||protectedInputs.scene->sceneRoot!=sceneRoot)
			protectedInputs.scene=CaptureScene(*document,sceneRoot,publication->sceneGeneration);
		protectedInputs.publication=publication;protectedInputs.provider=provider;
	}catch(...){protectedInputs={};lostProof=true;}
}
void ApplyProtectedInputs(Candidate& c) noexcept
{
	if(Enabled()&&c.publication&&c.publication==protectedInputs.publication){c.scene=protectedInputs.scene;c.provider=protectedInputs.provider;}
}
void Record(VkDevice device,VkCommandBuffer command,Candidate c) noexcept
{
	if(!Enabled()||!device||!command||!c.publication)return;
	try{
		if(c.presentationIndex>=c.publication->presentationInputs.size()||c.publication->presentationInputs[c.presentationIndex].output.kind!=::RenderOutputKind::MainRuntimeView)return;
		ApplyProtectedInputs(c);std::lock_guard lock(mutex);
		if(states.size()>=kMaximumDevices&&!states.contains(device)){lostProof=true;return;}
		auto& state=states[device];std::erase_if(state.rows,[&](const Row& row){return row.command==command&&!row.submitted;});
		if(state.rows.size()>=kMaximumRows||std::any_of(state.rows.begin(),state.rows.end(),[&](const Row& row){return row.command==command&&row.submitted;})){lostProof=true;return;}
		state.rows.push_back({std::move(c),command});
	}catch(...){lostProof=true;}
}
void Discard(VkDevice device,std::span<const VkCommandBuffer> commands) noexcept
{
	if(!Enabled())return;try{std::lock_guard lock(mutex);const auto found=states.find(device);if(found==states.end())return;const auto removed=std::erase_if(found->second.rows,[&](const Row& row){return !row.submitted&&std::find(commands.begin(),commands.end(),row.command)!=commands.end();});if(removed)found->second.readySince=0;}catch(...){lostProof=true;}
}
void Submitted(VkDevice device,std::span<const VkCommandBuffer> commands,std::uint32_t slot,VkFence fence,
	std::uint64_t queueSubmitBeginQpc,std::uint64_t queueSubmitEndQpc) noexcept
{
	if(!Enabled()||!fence)return;
	try{
		std::lock_guard lock(mutex);
		const auto found=states.find(device);
		if(found==states.end())return;
		auto& state=found->second;
		if(!state.nextSubmit){lostProof=true;return;}
		const auto serial=state.nextSubmit++;
		unsigned accepted=0;
		for(auto& row:state.rows)if(!row.submitted&&std::find(commands.begin(),commands.end(),row.command)!=commands.end()){
			row.submitted=serial;
			row.slot=slot;
			row.fence=fence;
			row.queueSubmitBeginQpc=queueSubmitBeginQpc;row.queueSubmitEndQpc=queueSubmitEndQpc;
			++accepted;
		}
		// A small cold prefix makes actual submit admission diagnosable
		// without printing extra timing-thread IO throughout the measurement.
		if(serial<=12)WaterNativeTrace::Observe("water-performance-submit-boundary",[&] {
			return nlohmann::json{{"submitSerial",serial},{"frameSlot",slot},{"acceptedWriters",accepted}};
		});
	}catch(...){lostProof=true;}
}
void SubmissionAdopted(VkDevice device,std::span<const VkCommandBuffer> commands,std::uint32_t slot,VkFence fence,
	std::uint64_t stamp) noexcept
{
	if(!Enabled()||!stamp||!fence)return;
	try{
		std::lock_guard lock(mutex);const auto found=states.find(device);if(found==states.end())return;
		for(auto& row:found->second.rows)
			if(row.submitted&&row.slot==slot&&row.fence==fence&&!row.postSubmitAdoptionEndQpc
				&&std::find(commands.begin(),commands.end(),row.command)!=commands.end())
				row.postSubmitAdoptionEndQpc=stamp;
	}catch(...){lostProof=true;}
}
void Presented(VkDevice device,std::uint64_t frame,std::uint64_t target,VkResult result,
	std::uint64_t presentBeginQpc,std::uint64_t presentEndQpc) noexcept
{
	if(!Enabled())return;
	const auto presentNs=Now();
	try {
		std::lock_guard lock(mutex);
		const auto found=states.find(device);
		if(found==states.end())return;
		auto& rows=found->second.rows;
		const auto matches=[&](const Row& row){return row.submitted&&row.candidate.publication->frameId==frame&&row.candidate.presentationTarget==target;};
		const auto count=std::count_if(rows.begin(),rows.end(),matches);
		for(auto& row:rows)if(matches(row)){
			row.presentResult=count==1?result:VK_ERROR_UNKNOWN;
			row.presentNs=presentNs;
			row.presentBeginQpc=presentBeginQpc;
			row.presentEndQpc=presentEndQpc;
		}
	}catch(...){lostProof=true;}
}
void Completed(VkDevice device,std::span<const VkFence> fences,std::uint64_t renderer,std::uint64_t backend) noexcept
{
	if(!Enabled()||fences.empty())return;
	// Called directly after the successful wait, before any ownership scans.
	const auto completionQpc=ReadQpc();
	const auto completionNs=Now();
	try{
		std::vector<Output> outputs;
		{
			std::lock_guard lock(mutex);const auto found=states.find(device);if(found==states.end())return;auto& state=found->second;
			// The runtime waited on the entire set before reusing any slot.
			// Resolve each admitted command by the exact accepted fence handle.
			std::sort(state.rows.begin(),state.rows.end(),[](const auto& a,const auto& b){return a.submitted<b.submitted;});
			std::erase_if(state.rows,[&](const Row& row){
				if(!row.submitted||!row.fence||std::find(fences.begin(),fences.end(),row.fence)==fences.end())return false;
				const auto& c=row.candidate;const auto& p=*c.publication;if(p.rendererSessionGeneration!=renderer||p.backendResourceGeneration!=backend){state.readySince=0;return true;}
				Output out{row,completionNs,completionQpc};out.direct=DirectAssetsReady(c);
				const bool water=c.waterEnabled?(c.waterRecorded&&c.waterTriangles>0):(!c.waterRecorded&&c.waterTriangles==0);
				// A dry direct view owns the actual swapchain raster instead of
				// commissioning an otherwise unused offscreen source.
				const bool cameraTarget=c.sourceTarget||(!c.waterEnabled&&!c.waterRecorded&&
					c.directToPresentation&&c.rasterTarget&&c.rasterTarget==c.presentationTarget);
				out.ready=!lostProof&&out.direct&&c.scene&&c.scene->sceneGeneration==p.sceneGeneration&&c.provider.available&&c.provider.admitting&&c.provider.requestEpoch&& !c.provider.pendingAssetRequests&&!c.provider.physicalAssetTasks
					&&c.nativePreparationAvailable&&c.additionalDependenciesQualified&&c.nativeDependencyGeneration&&c.pipelinesQualified&&c.nativePipelineGeneration&&c.topologyQualified&&!c.pendingGpuUploads&&!c.pendingPipelines&&c.expectedDrawCount&&c.expectedDrawCount==c.actualPreparedDrawCount
					&&c.view&&c.settingsRevision&&cameraTarget&&c.presentationTarget&&c.width==1920&&c.height==1080&&!c.aaMode&&!c.upscalingMode&&!c.opaqueRateAttachment&&water&&row.presentNs&&row.presentResult==VK_SUCCESS;
				const auto scope=Scope(c);if(scope!=state.scope||!out.ready||row.presentNs<=state.lastPresent){state.scope=scope;state.readySince=0;}if(out.ready&&!state.readySince)state.readySince=out.completionNs;
				state.lastPresent=row.presentNs;out.readySince=out.ready?state.readySince:0;out.reason=out.ready?"Ready":"MissingOrUnqualifiedSceneDependencyPipelineOrNativeOwner";outputs.push_back(std::move(out));return true;});
		}
		for(const auto& out:outputs)Emit(out);
	}catch(...){lostProof=true;}
}
void Forget(VkDevice device) noexcept {try{std::lock_guard lock(mutex);states.erase(device);}catch(...){}protectedInputs={};}
}
#endif
