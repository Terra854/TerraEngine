// Pure Testing-only preparation: retain actual source bytes and validate copied
// native provenance. Successful return never means a queue submit or GPU fence.
#include "WaterTemporalEventAnchor.h"
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Renderer/Graph/RenderFramePublication.h"
#include <algorithm>
#include <cmath>
#include <new>
namespace TerraEngine::TestSupport::WaterTemporal
{
	struct AnchorBuilder
	{
		static std::shared_ptr<const EventAnchor> Make(EventAnchorData value)
		{ return std::shared_ptr<const EventAnchor>(new EventAnchor(std::move(value))); }
	};
	namespace
	{
		template<class Values> bool Finite(const Values& values) noexcept
		{ for (const auto value : values) if (!std::isfinite(value)) return false; return true; }
		bool Canonical(const Scene::WorldPosition& point) noexcept
		{ const auto normalized=Scene::NormalizeWorldPosition(point);return normalized.Succeeded()&&normalized.position==point; }
		bool SourceValid(const auto& source) noexcept
		{ return source.objectId!=EMPTY_UUID&&source.scene&&source.objectGeneration&&source.componentGeneration; }
		bool BodyValid(const Water::WaterBodyIdentity& body) noexcept
		{ return body.objectId!=EMPTY_UUID&&body.sceneGeneration&&body.objectGeneration&&body.authoredRevision; }
		const Renderer::RenderViewPresentationInput* Presentation(const PostProcessHistoryState& state) noexcept
		{
			if(!state.frameId||!state.recordingId||!state.scope.lifecycle.projectGeneration||!state.scope.lifecycle.rendererSessionGeneration
				||!state.scope.lifecycle.backendResourceGeneration||!state.publication||!state.publication->sceneGeneration||state.publication->frameId!=state.frameId
				||state.presentationIndex>=state.publication->presentationInputs.size()
				||state.scope.lifecycle.rendererSessionGeneration!=state.publication->rendererSessionGeneration
				||state.scope.lifecycle.backendResourceGeneration!=state.publication->backendResourceGeneration)return nullptr;
			const auto& view=state.publication->presentationInputs[state.presentationIndex];
			if(!view.referenceFrame.IsValid()||view.referenceFrame.frameId!=state.frameId
				||!state.publication->waterPublication.current
				||state.publication->waterPublication.current->sceneGeneration!=state.publication->sceneGeneration
				||!state.publication->waterPublication.current->publicationRevision||!state.publication->waterPublication.current->time.epoch
				||!std::isfinite(state.publication->waterPublication.current->time.seconds)||state.publication->waterPublication.current->time.seconds<0)return nullptr;
			if(state.scope.target.view&&view.graphicsView!=state.scope.target.view)return nullptr;
			return &view;
		}
		// A moving camera may change pose/reference while the exact physical view
		// lifetime and reconstruction signature remain compatible. Cuts do not.
		AnchorReason PlanValid(const WaterHistoryPlan& plan) noexcept
		{
			const auto& id=plan.identity;
			if(!id.temporalEnabled)return AnchorReason::Invalid;
			if(!id.currentHistory||!id.previousHistory)return AnchorReason::MissingHistory;
			const auto* view=Presentation(*id.currentHistory);const auto* prior=Presentation(*id.previousHistory);
			if(!view||!prior)return AnchorReason::MissingHistory;
			if(id.previousHistory->frameId>=id.currentHistory->frameId)return AnchorReason::NotAcceptedPredecessor;
			if(id.currentHistory->scope!=id.previousHistory->scope)return AnchorReason::ScopeChanged;
			if(id.currentHistory->signature!=id.previousHistory->signature)return AnchorReason::SignatureChanged;
			if(!id.nativeViewId||!id.nativeTargetGeneration||view->referenceFrame.viewId!=id.nativeViewId
				||prior->referenceFrame.viewId!=id.nativeViewId||view->referenceFrame.canonicalOrigin!=id.currentReference
				||(id.samples!=1&&id.samples!=4)||!Finite(id.currentView.currentRasterViewProjection)
				||!Finite(id.currentView.jitterUV))return AnchorReason::Invalid;
			const auto& signature=id.currentHistory->signature;
			if(id.currentView.extents!=WaterDraft::UInt4{signature.internalWidth,signature.internalHeight,signature.outputWidth,signature.outputHeight}
				||!signature.internalWidth||!signature.internalHeight||!signature.outputWidth||!signature.outputHeight)return AnchorReason::Invalid;
			const auto frame=std::uint64_t(id.currentView.recordingTokens[0])|(std::uint64_t(id.currentView.recordingTokens[1])<<32u);
			if(frame!=id.currentHistory->frameId)return AnchorReason::Invalid;
			return AnchorReason::Ready;
		}
		const WaterFrameToken& Token(const AnchorSource& source)
		{ return source.contact?source.contact->token:source.stream->token; }
		const Scene::WorldPosition& Reference(const AnchorSource& source)
		{ return source.contact?source.contact->reference:source.stream->reference; }
		const WaterEffectViewGpu& View(const AnchorSource& source)
		{ return source.contact?source.contact->view:source.stream->view; }
		const std::vector<WaterEffectSegmentGpu>& Segments(const AnchorSource& source)
		{ return source.contact?source.contact->segments:source.stream->segments; }
		std::optional<EventKey> Key(const AnchorSource& source,std::size_t index) noexcept
		{ return source.contact?ReadEventKey(*source.contact,index):ReadEventKey(*source.stream,index); }
		bool SegmentValid(const WaterEffectSegmentGpu& segment) noexcept
		{
			return Finite(segment.headKind)&&Finite(segment.tailRadius)&&Finite(segment.colorOpacity)
				&&Finite(segment.previousHead)&&Finite(segment.previousTail)&&segment.tailRadius[3]>0
				&&segment.colorOpacity[3]>0;
		}
		// Match the immutable source publication itself, not the newest event list
		// or a matching-looking frame number from another target.
		AnchorReason QualifySource(const WaterHistoryPlan& plan,const AnchorSource& source) noexcept
		{
			if(bool(source.contact)==bool(source.stream))return AnchorReason::Invalid;
			const auto& history=*plan.identity.previousHistory;const auto* view=Presentation(history);
			const auto& token=Token(source);const auto& water=history.publication->waterPublication.current;
			if(!view||!water||!Canonical(Reference(source)))return AnchorReason::Invalid;
			if(token.frameId!=history.frameId||token.rendererGeneration!=history.scope.lifecycle.rendererSessionGeneration
				||token.backendGeneration!=history.scope.lifecycle.backendResourceGeneration||token.viewId!=plan.identity.nativeViewId
				||token.targetGeneration!=plan.identity.nativeTargetGeneration||Reference(source)!=view->referenceFrame.canonicalOrigin
				||token.publicationRevision!=water->publicationRevision||token.waterEpoch!=water->time.epoch||token.waterTick!=water->time.tick)
				return AnchorReason::NotAcceptedPredecessor;
			if(source.contact){if(!source.contact->observations||source.contact->observations!=history.publication->waterContactVisual
				||source.contact->observations->water!=water)return AnchorReason::NotAcceptedPredecessor;}
			else if(!source.stream->sources||source.stream->sources!=history.publication->waterPublication.sources
				||source.stream->sources->water!=water)return AnchorReason::NotAcceptedPredecessor;
			const auto& gpu=View(source);const auto& segments=Segments(source);
			if(segments.empty()||segments.size()>kMaximumAnchorSegments)return segments.empty()?AnchorReason::EventMissing:AnchorReason::Capacity;
			if(gpu.extentAndCount!=WaterDraft::UInt4{history.signature.internalWidth,history.signature.internalHeight,std::uint32_t(segments.size()),0}
				||!Finite(gpu.currentRasterViewProjection)||!Finite(gpu.cameraLocal)
				||(std::uint64_t(gpu.recordingTokens[0])|(std::uint64_t(gpu.recordingTokens[1])<<32u))!=token.frameId)return AnchorReason::Invalid;
			return AnchorReason::Ready;
		}
		void RetainReceiver(EventAnchorData& data,const std::shared_ptr<const Water::WaterPreparedBody>& body)
		{
			if(body&&std::find(data.receiverBodies.begin(),data.receiverBodies.end(),body)==data.receiverBodies.end())data.receiverBodies.push_back(body);
		}
	}

	std::optional<EventKey> ReadEventKey(const WaterContactEffectUpload& upload,std::size_t index) noexcept
	{
		if(upload.rows.size()!=upload.segments.size()||index>=upload.rows.size()||!upload.rows[index])return {};
		const auto& row=*upload.rows[index];const auto& key=row.key;
		if(!SourceValid(key.source)||!BodyValid(key.body)||!key.world.IsValid()||!key.frame.IsValid()
			||!key.epoch||!key.providerTick||!key.sequence||!row.body||row.body->identity!=key.body
			||!row.mark.componentGeneration||!row.mark.transformRevision
			||row.body->componentGeneration!=row.mark.componentGeneration||row.body->transformRevision!=row.mark.transformRevision
			||std::uint32_t(row.kind)>std::uint32_t(WaterContactVisualKind::SplashUnclassified))return {};
		return ContactEventKey{key,row.kind,row.mark.componentGeneration,row.mark.transformRevision};
	}
	std::optional<EventKey> ReadEventKey(const WaterEffectUpload& upload,std::size_t index) noexcept
	{
		if(upload.sourceRows.size()!=upload.segments.size()||index>=upload.sourceRows.size())return {};
		const auto& row=upload.sourceRows[index];
		if(!row.emission||!row.emission->recipe||!SourceValid(row.emission->recipe->source)||!row.emission->recipe->authoredRevision
			||!row.emission->sequence||!row.providerStep.waterEpoch||row.providerStep.source!=row.emission->recipe->source)return {};
		StreamEventKey key{row.emission->recipe->source,row.emission->recipe->authoredRevision,row.emission->sequence,row.providerStep.waterEpoch};
		if(row.impactIndex)
		{
			if(!upload.sources||row.sourceRow>=upload.sources->rows.size()||*row.impactIndex>=upload.sources->rows[row.sourceRow].impacts.size())return {};
			const auto& impact=upload.sources->rows[row.sourceRow].impacts[*row.impactIndex];
			if(impact.emission!=row.emission||impact.key!=row.providerStep||!BodyValid(impact.surface.identity)||!impact.bodyComponentGeneration
				||!impact.key.world.IsValid()||!impact.key.frame.IsValid()||!impact.key.providerTick||!impact.key.segmentSequence)return {};
			key.impactStep=row.providerStep;key.receiver=impact.surface.identity;key.receiverComponentGeneration=impact.bodyComponentGeneration;
		}
		return key;
	}
	AnchorResult PrepareEventAnchorFromCopiedSource(const WaterHistoryPlan& plan,const AnchorSource& source,const EventKey& key) noexcept
	{
		try
		{
			if(const auto reason=PlanValid(plan);reason!=AnchorReason::Ready)return {reason,{}};
			if(const auto reason=QualifySource(plan,source);reason!=AnchorReason::Ready)return {reason,{}};
			EventAnchorData data;data.event=key;data.source=source;data.sourceHistory=plan.identity.previousHistory;
			data.sourceToken=Token(source);data.sourceReference=Reference(source);
			// Wet clipping can create multiple segments for one Wake key. Retain
			// every exact matching segment in original order, not just its first hit.
			for(std::size_t index=0;index<Segments(source).size();++index)
			{
				const auto read=Key(source,index);if(!read)return {AnchorReason::Invalid,{}};
				if(*read!=key)continue;
				const bool sameEpoch=std::visit([&](const auto& event){
					if constexpr(std::is_same_v<std::decay_t<decltype(event)>,ContactEventKey>)return event.native.epoch==data.sourceToken.waterEpoch&&event.native.source.scene==data.sourceHistory->publication->sceneGeneration;
					else return event.waterEpoch==data.sourceToken.waterEpoch&&event.source.scene==data.sourceHistory->publication->sceneGeneration;
				},key);
				if(!sameEpoch)return {AnchorReason::WaterChanged,{}};
				const auto& segment=Segments(source)[index];if(!SegmentValid(segment))return {AnchorReason::Invalid,{}};
				data.originalSegmentIndices.push_back(std::uint32_t(index));data.sourceSegments.push_back(segment);
				if(source.contact)RetainReceiver(data,source.contact->rows[index]->body);
				else if(const auto& stream=std::get<StreamEventKey>(key);stream.receiver)
					for(const auto& body:data.sourceHistory->publication->waterPublication.current->bodies)
						if(body&&body->identity==*stream.receiver&&body->componentGeneration==stream.receiverComponentGeneration)RetainReceiver(data,body);
			}
			if(data.sourceSegments.empty())return {AnchorReason::EventMissing,{}};
			for(const auto& receiver:data.receiverBodies)
				if(std::find(data.sourceHistory->publication->waterPublication.current->bodies.begin(),data.sourceHistory->publication->waterPublication.current->bodies.end(),receiver)==data.sourceHistory->publication->waterPublication.current->bodies.end())return {AnchorReason::BodyChanged,{}};
			if(std::holds_alternative<ContactEventKey>(key)&&data.receiverBodies.empty())return {AnchorReason::BodyChanged,{}};
			if(const auto* stream=std::get_if<StreamEventKey>(&key);stream&&stream->receiver&&data.receiverBodies.empty())return {AnchorReason::BodyChanged,{}};
			return {AnchorReason::Ready,AnchorBuilder::Make(std::move(data))};
		}catch(const std::bad_alloc&){return {AnchorReason::AllocationFailure,{}};}catch(...){return {AnchorReason::Invalid,{}};}
	}
	AnchorResult PrepareEventAnchor(const WaterHistoryPlan& plan,const EventKey& key) noexcept
	{
		AnchorResult result{AnchorReason::EventMissing,{}};
		if(const auto reason=PlanValid(plan);reason!=AnchorReason::Ready)return {reason,{}};
		for(const auto& draw:plan.effects)
		{
			if(!draw.previous||!draw.source)continue;
			AnchorSource source{ReadWaterContactFrameUpload(*draw.source),ReadWaterEffectFrameUpload(*draw.source),draw.source};
			const auto candidate=PrepareEventAnchorFromCopiedSource(plan,source,key);
			if(candidate.reason==AnchorReason::EventMissing)continue;
			if(candidate.reason!=AnchorReason::Ready)return candidate;
			if(result.anchor)return {AnchorReason::AmbiguousSource,{}};
			result=candidate;
		}
		return result;
	}
	AnchorReason ValidateAnchorForCurrentView(const EventAnchor& anchor,const WaterHistoryPlan& plan,const CurrentSourceLease& lease) noexcept
	{
		if(const auto reason=PlanValid(plan);reason!=AnchorReason::Ready)return reason;
		const auto& data=anchor.Data();const auto& current=*plan.identity.currentHistory;
		if(!data.sourceHistory||data.sourceSegments.empty()||data.sourceHistory->frameId>=current.frameId)return AnchorReason::Invalid;
		if(data.sourceHistory->scope!=current.scope)return AnchorReason::ScopeChanged;
		if(data.sourceHistory->signature!=current.signature)return AnchorReason::SignatureChanged;
		const auto& water=current.publication->waterPublication.current;const auto& old=data.sourceHistory->publication->waterPublication.current;
		if(!water||!old||water->sceneGeneration!=old->sceneGeneration||water->time.epoch!=old->time.epoch
			||data.sourceToken.targetGeneration!=plan.identity.nativeTargetGeneration)return AnchorReason::WaterChanged;
		// A stopped source can have no current geometry but still have a valid
		// current lease. Missing authority is a different unsupported witness scope.
		if(lease.objectId==EMPTY_UUID||!lease.sceneGeneration||!lease.objectGeneration||!lease.componentGeneration)return AnchorReason::SourceUnavailable;
		const bool same=std::visit([&](const auto& event){const auto& source=[&]() -> const auto& {
			if constexpr(std::is_same_v<std::decay_t<decltype(event)>,ContactEventKey>)return event.native.source;
			else return event.source;}();
			return source.objectId==lease.objectId&&source.scene==lease.sceneGeneration&&source.objectGeneration==lease.objectGeneration&&source.componentGeneration==lease.componentGeneration;
		},data.event);
		if(!same)return AnchorReason::SourceChanged;
		for(const auto& receiver:data.receiverBodies)
		{
			const auto found=std::find_if(water->bodies.begin(),water->bodies.end(),[&](const auto& body){return body&&body->enabled&&body->identity==receiver->identity
				&&body->componentGeneration==receiver->componentGeneration&&body->transformRevision==receiver->transformRevision
				&&body->resources==receiver->resources&&body->appearance==receiver->appearance&&body->outdoor==receiver->outdoor;});
			if(found==water->bodies.end())return AnchorReason::BodyChanged;
		}
		return Scene::LocalizeWorldPosition(data.sourceReference,plan.identity.currentReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres).Succeeded()
			?AnchorReason::Ready:AnchorReason::UnsafeReference;
	}
	GeometryResult PrepareCarriedAnchorGeometry(std::shared_ptr<const EventAnchor> anchor,const WaterHistoryPlan& plan,const CurrentSourceLease& lease) noexcept
	{
		if(!anchor)return {AnchorReason::Invalid,{}};
		if(const auto reason=ValidateAnchorForCurrentView(*anchor,plan,lease);reason!=AnchorReason::Ready)return {reason,{}};
		try
		{
			const auto& data=anchor->Data();auto carried=std::make_shared<CarriedAnchorGeometry>();
			// Keep the historical source separate from the next view's actual
			// predecessor. Never advance the anchor just because a new frame exists.
			carried->anchor=std::move(anchor);carried->currentHistory=plan.identity.currentHistory;carried->immediatePredecessor=plan.identity.previousHistory;
			carried->currentView=View(data.source);carried->currentView.currentRasterViewProjection=plan.identity.currentView.currentRasterViewProjection;
			const auto* present=Presentation(*plan.identity.currentHistory);carried->currentView.cameraLocal={present->cameraLocalPosition.x,present->cameraLocalPosition.y,present->cameraLocalPosition.z,1};
			carried->currentView.extentAndCount={plan.identity.currentView.extents[0],plan.identity.currentView.extents[1],std::uint32_t(data.sourceSegments.size()),0};
			carried->currentView.recordingTokens=plan.identity.currentView.recordingTokens;carried->segments=data.sourceSegments;
			const auto delta=Scene::LocalizeWorldPosition(data.sourceReference,plan.identity.currentReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
			// Only the copied diagnostic coordinates change. The frozen original
			// segment bytes and their source reference remain untouched.
			for(auto& segment:carried->segments)
			{
				if(data.sourceReference!=plan.identity.currentReference)for(unsigned axis=0;axis<3;++axis)
				{segment.headKind[axis]=float(delta.offsetMetres[axis]+segment.headKind[axis]);segment.tailRadius[axis]=float(delta.offsetMetres[axis]+segment.tailRadius[axis]);}
				if(!SegmentValid(segment))return {AnchorReason::UnsafeReference,{}};
			}
			return {AnchorReason::Ready,std::move(carried)};
		}catch(const std::bad_alloc&){return {AnchorReason::AllocationFailure,{}};}catch(...){return {AnchorReason::Invalid,{}};}
	}
}
#endif
