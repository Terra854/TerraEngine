#include "WaterVisibleDepthNormalNativeStage.h"
#include "Tests/Support/Water/WaterNativeTrace.h"
#include <cstdlib>
#include <cstring>
namespace TerraEngine::TestSupport::WaterVisible
{
	bool QualifiesSourceObservation(const NativeRequest&r,std::string&reason) noexcept
	{
		try {
			const auto* opt=std::getenv("TERRAENGINE_WATER_SOURCE_OPTICAL_WITNESS");
			const auto& u=r.observer.upload;
			const auto source=r.sourceFrame?Renderer::Vulkan::ReadWaterEffectFrameUpload(*r.sourceFrame):nullptr;
			if(!opt||std::strcmp(opt,"1")||!WaterNativeTrace::Enabled()||!u||!source
				||!source->sources||source->sources->rows.empty()||source->sources!=u->publication.sources
				||source->sources->water!=u->publication.current||source->token!=u->token
				||source->reference!=u->currentReference||source->segments.empty()
				||source->sourceRows.size()!=source->segments.size()
				||source->view.currentRasterViewProjection!=u->view.currentRasterViewProjection
				||source->view.extentAndCount[0]!=u->view.extents[0]
				||source->view.extentAndCount[1]!=u->view.extents[1]
				||source->view.extentAndCount[2]!=source->segments.size()
				||r.observer.target.color.samples!=VK_SAMPLE_COUNT_1_BIT
				||Renderer::Vulkan::ReadWaterContactFrameUpload(*r.sourceFrame)) {
				reason="Source optical witness lacks its exact opted-in current packet/publication/view.";return false;
			}
			reason.clear();return true;
		}catch(...){try{reason="Source optical witness qualification failed.";}catch(...){}return false;}
	}
	bool RecordSourceNative(const std::shared_ptr<NativeStage>&s,
		const Renderer::Vulkan::WaterEffectRecordedUse&use,std::string&reason) noexcept
	{
		try {
			if(!s||!s->sourceFrame||s->sourceRecorded||!use.command||!use.meshGroups||!use.triangles
				||use.owner!=s->sourceFrame||use.token!=s->upload->token) {
				reason="Source optical witness has no exact recorded original-pass source draw.";return false;
			}
			s->sourceRecorded=use;reason.clear();return true;
		}catch(...){return false;}
	}
	std::shared_ptr<NativeStage> PrepareNativeStage(const NativeRequest&r,std::string&reason)
	{
		try {
			const auto* opt=std::getenv("TERRAENGINE_WATER_DEPTH_NORMAL_WITNESS");
			if(!opt||std::strcmp(opt,"1")||!WaterNativeTrace::Enabled()) {reason="NotRequested";return {};}
			if((!r.ordinarySceneView&&!r.ordinaryGameView)||r.dedicatedCapture) {reason="Unverified: only an actual original Scene/Game view is commissioned.";return {};}
			const auto&u=r.observer.upload;
			if(!u||u->identityMode!=Renderer::Vulkan::WaterIdentityMode::RequireTypedWater||u->triangles.empty()
				||u->renderedRows.empty()||u->renderedRows.size()!=u->bodies.size()
				||u->preparedBodyRows.size()!=u->bodies.size()) {reason="NoSurface: typed current rendered Water rows are missing.";return {};}
			if(r.observer.target.color.samples==VK_SAMPLE_COUNT_4_BIT&&!r.allowFourSamples) {reason="Unverified: four-sample observation was not explicitly commissioned.";return {};}
			if(r.sourceFrame&&!QualifiesSourceObservation(r,reason))return {};
			auto source=Renderer::Vulkan::ReadWaterVisiblePipelineSource(r.originalPipeline);
			if(!source||!source->configuration.opticsEnabled||!r.originalStaging
				||r.observer.sampleRateShadingEnabled!=source->configuration.sampleRateShadingEnabled) {reason="Unverified: actual optical pipeline was not pinned at explicit opt-in creation.";return {};}
			const auto target=Renderer::Vulkan::ReadWaterRasterTarget(r.originalStaging);
			const auto&a=source->configuration.target;const auto&b=r.observer.target;
			if(a.renderPass!=target.renderPass||a.owner!=target.owner||a.color.image!=target.color.image
				||b.owner!=target.owner||b.renderPass!=target.renderPass||b.color.image!=target.color.image
				||b.identity.image!=target.identity.image||b.depth.image!=target.depth.image
				||u->token.targetGeneration!=target.targetGeneration||u->token.viewId!=target.viewId
				||u->token.rendererGeneration!=target.rendererGeneration||u->token.backendGeneration!=target.backendGeneration)
				{reason="Unverified: copied original pipeline, image owner, or native token differs.";return {};}
			auto result=std::make_shared<NativeStage>();result->originalPipeline=std::move(*source);result->upload=u;result->sourceFrame=r.sourceFrame;
			result->observer=Prepare(r.observer,reason);if(!result->observer)return {};
			result->staging=Renderer::Vulkan::PrepareWaterVisibleStaging(r.observer.physical,r.observer.device,
				r.observer.allocator,r.originalStaging,ReadAttachments(*result->observer),result->observer,reason);
			if(!result->staging)return {};
			auto config=result->originalPipeline.configuration;config.target=Renderer::Vulkan::ReadWaterRasterTarget(result->staging);
			config.fragmentWords=r.wrapperWords;config.visibleDepthNormalRequested=true;
			result->pipeline=Renderer::Vulkan::PrepareWaterPassPipeline(config,reason);if(!result->pipeline)return {};
			reason.clear();return result;
		}catch(const std::exception&e){reason=e.what();return {};}
	}
	bool BeginNative(VkCommandBuffer c,const std::shared_ptr<NativeStage>&s,std::string&r)
	{if(!s){r="Missing original native stage.";return false;}return RecordBegin(c,s->observer,s->upload->token,r);}
	bool EndNative(VkCommandBuffer c,const std::shared_ptr<NativeStage>&s,
		const Renderer::Vulkan::WaterRecordedUse&u,ImageState d,ImageState i,std::string&r)
	{if(!s||!u.owner||Renderer::Vulkan::ReadWaterFrameUpload(*u.owner)!=s->upload){r="Original draw upload owner differs.";return false;}return RecordEnd(c,s->observer,u,d,i,r);}
	bool CoverNative(const std::shared_ptr<NativeStage>&s,VkCommandBuffer c,VkFence f,std::uint64_t epoch,std::string&r)
	{if(!s){r="Missing original native stage.";return false;}
		if(s->sourceFrame&&(!s->sourceRecorded||s->sourceRecorded->command!=c||s->sourceRecorded->owner!=s->sourceFrame||s->sourceRecorded->token!=s->upload->token)){r="Source optical completion cannot omit or replace the same-command source draw.";return false;}
		Submission proof{c,s->upload->token,f,epoch};
		if(!MarkSubmitted(s->observer,proof,r))return false;s->submission=proof;return true;}
	std::shared_ptr<const Observation> CompleteNative(const std::shared_ptr<NativeStage>&s,VkFence f,std::uint64_t epoch,std::string&r)
	{if(!s||!s->submission||s->submission->fence!=f||s->submission->serial!=epoch){r="Exact covering submission is missing.";return {};}
		return Read(s->observer,*s->submission,r);}
}
