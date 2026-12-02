#include "Water/WaterInteraction.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
namespace TerraEngine::Water
{
	namespace
	{
		bool ValidTime(WaterTime t){return t.epoch&&std::isfinite(t.seconds)&&t.seconds>=0;}
		bool Finite(glm::dvec3 p){return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);}
		bool Valid(const WaterInteractionSettings& s)
		{
			const double values[]={s.lengthMetres,s.widthMetres,s.thicknessMetres,s.minimumWakeSpeed,s.maximumSpeed,s.maximumElapsedSeconds,s.wakeGain,s.splashGain,s.maximumImpulseVelocity,s.maximumMarkRadius};
			for(double v:values)if(!std::isfinite(v)||v<0)return false;
			return s.lengthMetres>0&&s.widthMetres>0&&s.thicknessMetres>0&&s.maximumImpulseVelocity>0&&s.maximumMarkRadius>0&&s.maximumElapsedSeconds>0&&s.lengthMetres<=1000&&s.widthMetres<=1000&&s.thicknessMetres<=1000&&s.maximumElapsedSeconds<=.25&&s.minimumWakeSpeed<s.maximumSpeed&&s.maximumMarkRadius<=100;
		}
		bool SameScope(const WaterInteractionContactFrame& a,const WaterInteractionContactFrame& b)
		{
			return a.source==b.source&&a.step.world==b.step.world&&a.step.waterEpoch==b.step.waterEpoch;
		}
		bool SameObservation(const ContactDraft::Observation& a,const ContactDraft::Observation& b)
		{
			return a.wet==b.wet&&(!a.wet||(a.surface.identity==b.surface.identity&&a.surface.time.epoch==b.surface.time.epoch
				&&a.surface.time.tick==b.surface.time.tick&&a.surface.time.seconds==b.surface.time.seconds
				&&a.surface.surfacePosition==b.surface.surfacePosition&&a.surface.normal==b.surface.normal
				&&a.relativeToFluid==b.relativeToFluid&&a.relativeToSurface==b.relativeToSurface
				&&a.signedBottomDistance==b.signedBottomDistance&&a.submergedFraction==b.submergedFraction));
		}
	}
	std::shared_ptr<const WaterInteractionContactFrame> PrepareWaterInteractionContact(std::shared_ptr<const WaterSurfaceState> water,
		const ContactDraft::SourceKey& source,const ContactDraft::SourceKey& current,const ContactDraft::StepKey& step,
		const ContactDraft::History& prior,std::span<const ContactDraft::Probe> probes,bool complete)
	{
		const auto contact=ContactDraft::Evaluate(water,source,current,step,prior,probes,complete);
		if(contact.reason!=ContactDraft::Reason::Complete)return {};
		auto frame=std::make_shared<WaterInteractionContactFrame>();frame->water=std::move(water);frame->source=source;frame->step=step;
		frame->prior=prior;frame->probes.assign(probes.begin(),probes.end());frame->contact=contact;return frame;
	}
	WaterObjectSplashSelection SelectWaterObjectSplashes(std::span<const std::shared_ptr<const WaterInteractionContactFrame>> points,const WaterInteractionSettings& settings)
	{
		WaterObjectSplashSelection out;if(points.empty()||points.size()>256||!Valid(settings))return out;
		struct Cut {double fraction;std::size_t point,event;};std::vector<Cut> cuts;
		std::vector<bool> occupied(points.size());std::size_t count=0;std::optional<WaterBodyIdentity> body;
		const auto selectBody=[&](const WaterBodyIdentity& candidate){if(body&&*body!=candidate)return false;body=candidate;return true;};
		for(std::size_t p=0;p<points.size();++p){const auto& frame=points[p];
			if(!frame||!frame->water||frame->contact.reason!=ContactDraft::Reason::Complete)return out;
			const auto& first=*points.front();
			if(frame->water!=first.water||frame->source!=first.source||frame->step.world!=first.step.world||frame->step.frame!=first.step.frame
				||frame->step.providerTick!=first.step.providerTick||frame->step.waterEpoch!=first.step.waterEpoch||frame->step.waterTick!=first.step.waterTick){out.reason=InteractionReason::Stale;return out;}
			occupied[p]=frame->prior.contacting;if(occupied[p]){++count;if(!selectBody(frame->prior.body)){out.reason=InteractionReason::Stale;return out;}}
			if(frame->contact.events.size()>256||cuts.size()>4096-frame->contact.events.size()){out.reason=InteractionReason::Limit;return out;}
			for(std::size_t e=0;e<frame->contact.events.size();++e){const auto& event=frame->contact.events[e];
				if(!std::isfinite(event.fraction)||event.fraction<0||event.fraction>1||(e&&event.fraction<frame->contact.events[e-1].fraction))return out;
				if(event.observation.wet&&!selectBody(event.observation.surface.identity)){out.reason=InteractionReason::Stale;return out;}
				cuts.push_back({event.fraction,p,e});}
		}
		std::sort(cuts.begin(),cuts.end(),[](const Cut& a,const Cut& b){if(a.fraction!=b.fraction)return a.fraction<b.fraction;if(a.point!=b.point)return a.point<b.point;return a.event<b.event;});
		out.eventIndicesByPoint.resize(points.size());
		for(std::size_t begin=0;begin<cuts.size();){std::size_t end=begin+1;while(end<cuts.size()&&cuts[end].fraction==cuts[begin].fraction)++end;
			const auto before=count;
			for(std::size_t i=begin;i<end;++i){const auto& cut=cuts[i];const bool entering=points[cut.point]->contact.events[cut.event].transition==ContactDraft::Transition::Entry;
				if(occupied[cut.point]==entering){out.eventIndicesByPoint.clear();return out;}occupied[cut.point]=entering;if(entering)++count;else --count;}
			if((before==0&&count>0)||(before>0&&count==0)){
				const auto transition=count?ContactDraft::Transition::Entry:ContactDraft::Transition::Exit;
				// Prefer an actual wet, signed surface crossing that can emit. A dry
				// footprint exit remains occupancy evidence but cannot create splash.
				for(std::size_t i=begin;i<end;++i){const auto& cut=cuts[i];const auto& event=points[cut.point]->contact.events[cut.event];
					const double speed=glm::dot(event.observation.relativeToSurface,event.observation.surface.normal);
					if(event.transition==transition&&event.observation.wet&&std::isfinite(speed)&&std::abs(speed)<=settings.maximumSpeed
						&&(transition==ContactDraft::Transition::Entry?speed<-.05:speed>.05)){out.eventIndicesByPoint[cut.point].push_back(cut.event);break;}}
			}
			begin=end;
		}
		for(std::size_t p=0;p<points.size();++p)if(occupied[p]!=points[p]->contact.next.contacting){out.eventIndicesByPoint.clear();return out;}
		out.reason=InteractionReason::None;return out;
	}
	WaterInteractionReduction ReduceWaterInteraction(std::shared_ptr<const WaterInteractionState> prior,
		std::shared_ptr<const WaterInteractionContactFrame> frame,const ContactDraft::SourceKey& current,
		double elapsed,WaterTime dispatch,const WaterInteractionSettings& settings,const WaterInteractionSplashSelection* splashSelection)
	{
		WaterInteractionReduction out;out.state=prior;
		if(!frame||!Valid(settings)||!std::isfinite(elapsed)||elapsed<=0||elapsed>settings.maximumElapsedSeconds
			||!ValidTime(dispatch)||!frame->water||dispatch.epoch!=frame->water->time.epoch||frame->water->time.tick==std::numeric_limits<std::uint64_t>::max()||dispatch.tick!=frame->water->time.tick+1
			||dispatch.seconds<=frame->water->time.seconds||dispatch.seconds-frame->water->time.seconds>settings.maximumElapsedSeconds||frame->source!=current)return out;
		// Re-evaluate the exact real classifier to reject inconsistent copied
		// result fields. This does not prove the provider sweep itself complete.
		const auto verified=ContactDraft::Evaluate(frame->water,frame->source,current,frame->step,frame->prior,frame->probes,true);
		if(verified.reason!=ContactDraft::Reason::Complete||verified.observations.size()!=frame->contact.observations.size()
			||verified.events.size()!=frame->contact.events.size()||frame->contact.reason!=ContactDraft::Reason::Complete){out.reason=InteractionReason::ContactFailure;return out;}
		for(std::size_t i=0;i<verified.observations.size();++i)if(!SameObservation(verified.observations[i],frame->contact.observations[i])){out.reason=InteractionReason::ContactFailure;return out;}
		for(std::size_t i=0;i<verified.events.size();++i)if(verified.events[i].transition!=frame->contact.events[i].transition||verified.events[i].fraction!=frame->contact.events[i].fraction||!SameObservation(verified.events[i].observation,frame->contact.events[i].observation)){out.reason=InteractionReason::ContactFailure;return out;}
		const auto& a=verified.next;const auto& b=frame->contact.next;
		if(a.source!=b.source||a.body!=b.body||a.bodyComponentGeneration!=b.bodyComponentGeneration||a.contacting!=b.contacting){out.reason=InteractionReason::ContactFailure;return out;}
		if(prior&&prior->current)
		{
			if(!SameScope(*prior->current,*frame))
			{
				// Explicit source/world/Water epoch retirement seeds a new owner
				// without connecting old/new positions or emitting a fake crossing.
				auto reset=std::make_shared<WaterInteractionState>();reset->current=frame;reset->nextSequence=prior->nextSequence;out.state=reset;out.reason=InteractionReason::Reset;return out;
			}
			if(prior->current->contact.next.contacting)
			{
				const auto identity=prior->current->contact.next.body;
				const auto find=[&](const auto& owner){return std::find_if(owner->bodies.begin(),owner->bodies.end(),[&](const auto& b){return b&&b->identity.objectId==identity.objectId;});};
				const auto oldBody=find(prior->current->water),newBody=find(frame->water);
				if(oldBody==prior->current->water->bodies.end()||newBody==frame->water->bodies.end()
					||(*oldBody)->identity!=(*newBody)->identity||(*oldBody)->componentGeneration!=(*newBody)->componentGeneration||(*oldBody)->transformRevision!=(*newBody)->transformRevision)
				{
					auto reset=std::make_shared<WaterInteractionState>();reset->current=frame;reset->nextSequence=prior->nextSequence;out.state=reset;out.reason=InteractionReason::Reset;return out;
				}
			}
			if(frame->step.providerTick<=prior->current->step.providerTick||frame->step.providerTick-prior->current->step.providerTick!=1||frame->step.waterTick<prior->current->step.waterTick
				||frame->water->time.seconds<prior->current->water->time.seconds){out.reason=InteractionReason::Stale;return out;}
			// Prior contact history is an accepted predecessor, not a logical tick
			// guessed from a latest snapshot. A different body must requalify.
			const auto& p=prior->current->contact.next;
			if(frame->prior.source!=p.source||frame->prior.body!=p.body||frame->prior.bodyComponentGeneration!=p.bodyComponentGeneration||frame->prior.contacting!=p.contacting){out.reason=InteractionReason::Stale;return out;}
		}
		auto next=std::make_shared<WaterInteractionState>();next->current=frame;next->previous=prior?prior->current:nullptr;next->nextSequence=prior?prior->nextSequence:1;
		if(!next->nextSequence||next->nextSequence>std::numeric_limits<std::uint64_t>::max()-1024){out.reason=InteractionReason::Limit;return out;}
		// All output is staged privately. The publication boundary later decides
		// if this owner and its target tick are still eligible for dispatch.
		auto emit=[&](const ContactDraft::Observation& observation,glm::dvec3 offset,InteractionMarkKind kind,double radius,double intensity,double velocity)
		{
			if(!observation.wet||!Finite(offset)||!std::isfinite(intensity)||intensity<=0)return;
			const auto position=Scene::ApplyWorldDelta(observation.surface.surfacePosition,{{},offset});if(!position.Succeeded())return;
			const auto sample=SampleWaterSurface(*frame->water,position.position);if(!sample.Succeeded()||!sample.sample||sample.sample->identity!=observation.surface.identity)return;
			const auto body=std::find_if(frame->water->bodies.begin(),frame->water->bodies.end(),[&](const auto& b){return b&&b->identity==sample.sample->identity;});
			if(body==frame->water->bodies.end()||!(*body)->componentGeneration||!(*body)->transformRevision)return;
			const auto sequence=next->nextSequence++;
			out.marks.push_back({sample.sample->identity,(*body)->componentGeneration,(*body)->transformRevision,sequence,frame->step.providerTick,
				sample.sample->surfacePosition,frame->water->time,kind,std::min(radius,settings.maximumMarkRadius),std::clamp(intensity,0.0,1.0),frame->source});
			WaterRippleImpulse impulse;impulse.body=sample.sample->identity;impulse.sourceId=frame->source.objectId;impulse.sequence=sequence;
			impulse.epoch=dispatch.epoch;impulse.targetTick=dispatch.tick;impulse.position=sample.sample->surfacePosition;
			impulse.radiusMetres=std::min(radius,settings.maximumMarkRadius);impulse.velocityImpulseMetresPerSecond=std::clamp(velocity,-settings.maximumImpulseVelocity,settings.maximumImpulseVelocity);
			out.impulses.push_back(impulse);
		};
		// At most one deterministic lateral pair per actual provider substep.
		// Relative fluid motion, not absolute world velocity, drives a wake.
		const auto& last=verified.observations.back();
		// Hysteresis can retain the logical contact while its lower extent is
		// just above the surface. It must not create a wake without real overlap.
		if(verified.next.contacting&&last.wet&&last.submergedFraction>0.0)
		{
			const glm::dvec3 horizontal{last.relativeToFluid.x,0,last.relativeToFluid.z};const double speed=glm::length(horizontal);
			if(std::isfinite(speed)&&speed>settings.minimumWakeSpeed&&speed<=settings.maximumSpeed)
			{
				const auto direction=horizontal/speed;const glm::dvec3 lateral{-direction.z,0,direction.x};
				const auto trail=-direction*std::min(settings.lengthMetres*.5,speed*elapsed);
				const double radius=std::max(.01,std::min(settings.widthMetres*.3,settings.maximumMarkRadius));
				const double amount=std::clamp(settings.wakeGain*speed*elapsed*settings.widthMetres,0.0,1.0);
				for(double sign:{-1.0,1.0})emit(last,trail+lateral*(sign*settings.widthMetres*.5),InteractionMarkKind::Wake,radius,amount,amount);
			}
		}
		// A native multi-point actor supplies the object occupancy selection.
		// Generic point callers retain every independently certified crossing.
		if(splashSelection){std::size_t previous=0;bool first=true;for(const auto index:splashSelection->eventIndices){
			if(index>=verified.events.size()||(!first&&index<=previous)){out.marks.clear();out.impulses.clear();out.reason=InteractionReason::Invalid;return out;}previous=index;first=false;}}
		for(std::size_t eventIndex=0;eventIndex<verified.events.size();++eventIndex)
		{
			if(splashSelection&&std::find(splashSelection->eventIndices.begin(),splashSelection->eventIndices.end(),eventIndex)==splashSelection->eventIndices.end())continue;
			const auto& event=verified.events[eventIndex];if(!event.observation.wet)continue;
			const double normalSpeed=glm::dot(event.observation.relativeToSurface,event.observation.surface.normal);
			const bool entering=event.transition==ContactDraft::Transition::Entry;
			if(std::isfinite(normalSpeed)&&std::abs(normalSpeed)<=settings.maximumSpeed&&(entering?normalSpeed<-.05:normalSpeed>.05))
			{
				const double amount=std::clamp(settings.splashGain*std::abs(normalSpeed)*settings.widthMetres*settings.thicknessMetres,0.0,1.0);
				emit(event.observation,{},InteractionMarkKind::Splash,std::max(.01,settings.widthMetres*.5),amount,entering?-amount:amount);
			}
		}
		if(out.impulses.size()>kMaximumWaterRippleImpulses){out.marks.clear();out.impulses.clear();out.reason=InteractionReason::Limit;return out;}
		out.reason=InteractionReason::None;out.state=std::move(next);return out;
	}
	WaterInteractionReduction ReduceWaterInteraction(std::shared_ptr<const WaterInteractionState> prior,
		std::shared_ptr<const WaterInteractionContactFrame> frame,const ContactDraft::SourceKey& current,
		double elapsed,WaterTime dispatch,const WaterInteractionSettings& settings)
	{return ReduceWaterInteraction(std::move(prior),std::move(frame),current,elapsed,dispatch,settings,nullptr);}
	WaterInteractionReduction RetireWaterInteraction(std::shared_ptr<const WaterInteractionState> prior)
	{
		auto state=std::make_shared<WaterInteractionState>();state->previous=prior?prior->current:nullptr;state->nextSequence=prior?prior->nextSequence:1;
		return {InteractionReason::Retired,std::move(state),{}, {}};
	}
	InteractionReason PrepareWaterInteractionFoam(std::span<const WaterInteractionMark> marks,const FoamWetMask& domain,WaterTime target,std::uint64_t firstSequence,std::vector<FoamDeposit>& output)
	{
		if(marks.empty()){output.clear();return InteractionReason::None;}
		if(!firstSequence||firstSequence>std::numeric_limits<std::uint64_t>::max()-marks.size())return InteractionReason::Limit;
		// Use the actual foam validator. This is detached preparation, not a
		// per-sample live path, and deliberately copies/validates the exact mask.
		if(!CreateWaterFoamField(domain,target).Succeeded())return InteractionReason::Invalid;
		if(!ValidTime(target)||!domain.revision||!domain.width||!domain.height||domain.width>512||domain.height>512
			||!std::isfinite(domain.spacingMetres)||domain.spacingMetres<=0||domain.wet.size()!=std::size_t(domain.width)*domain.height||marks.size()>kMaximumFoamDeposits)return InteractionReason::Invalid;
		std::vector<FoamDeposit> staged;staged.reserve(marks.size());
		for(const auto& mark:marks)
		{
			if(mark.body!=domain.body||mark.time.epoch!=target.epoch||mark.time.tick!=target.tick||mark.time.seconds!=target.seconds||!mark.sequence||!std::isfinite(mark.intensity)||mark.intensity<0||mark.intensity>1)return InteractionReason::Stale;
			const auto local=Scene::LocalizeWorldPosition(mark.position,domain.origin,1000000);if(!local.Succeeded())return InteractionReason::Invalid;
			const double x=std::floor(local.offsetMetres.x/domain.spacingMetres),z=std::floor(local.offsetMetres.z/domain.spacingMetres);
			if(x<0||z<0||x>=domain.width||z>=domain.height)continue;
			const auto cell=static_cast<std::uint32_t>(z)*domain.width+static_cast<std::uint32_t>(x);if(!domain.wet[cell])continue;
			staged.push_back({target.tick,firstSequence+staged.size(),cell,FoamDepositKind::Interaction,mark.intensity});
		}
		output=std::move(staged);return InteractionReason::None;
	}
}
