// Actual PhysicsWorld plans and bundled Jolt work packets drive this CPU test.
// Both completions originate from the same bundled provider used in the engine.
#include "WaterPhysicsStepTestProvider.h"
#include "Water/WaterPhysicsStep.h"
#include "Water/WaterBoundary.h"
#include "Water/WaterSurfaceSampling.h"
#include "Water/WaterDisturbance.h"
#include <iomanip>
using namespace TerraEngine::Water;
namespace
{
	using D=WaterPhysicsDecision;
	WaterPhysicsGuard Guard(){return {1,2,1,1};}
	std::shared_ptr<const WaterSurfaceState> Base(std::uint64_t tick=100)
	{
		const auto boundary=PrepareWaterBoundary({},{});Need(boundary.Succeeded(),"actual Water boundary");
		auto body=std::make_shared<WaterPreparedBody>();body->identity.objectId[0]=1;
		body->identity.sceneGeneration=body->identity.objectGeneration=body->identity.authoredRevision=1;
		body->componentGeneration=body->transformRevision=1;body->boundary=boundary.boundary;
		auto state=std::make_shared<WaterSurfaceState>();state->sceneGeneration=1;state->publicationRevision=7;state->time={2,tick,1.0};state->bodies={body};return state;
	}
	WaterPhysicsFrameBinding Binding(Fixture& fixture,std::uint64_t waterOrigin=100)
	{WaterPhysicsFrameBinding b;b.frame=fixture.frame;b.world=fixture.world;b.waterTickOrigin=waterOrigin;b.fixedDeltaSeconds=1.f/60;b.waterDeltaSeconds=1.0/60.0;return b;}
	PhysicsFrameDescriptor Descriptor(const WaterPhysicsStepToken& t)
	{return {t.frame,t.request.world,t.canonicalOrigin,t.maximumLocalMagnitudeMetres};}
	std::shared_ptr<const WaterSurfaceState> StillNext(const WaterSurfaceState& previous,WaterTime target)
	{
		// Undisturbed geometry is time-invariant. Any existing ripple field is
		// advanced by the actual solver, never copied under a rewritten tick.
		auto root=std::make_shared<WaterSurfaceState>(previous);root->time=target;++root->publicationRevision;
		for(auto& row:root->disturbances)if(row.frame)
		{
			const auto advanced=AdvanceWaterRipples(row.frame,target,2,{});Need(advanced.Succeeded(),"actual detached next ripple slot");row.frame=advanced.current;
		}
		const auto sample=SampleWaterSurface(*root,{{},{0,0,0}});Need(sample.Succeeded()&&sample.sample&&sample.sample->time.tick==target.tick,"actual still sampler time parity");return root;
	}
	PhysicsSettings Settings(){auto s=PhysicsSettings::Defaults();s.fixedTimeStep=1.f/60;return s;}
	void DynamicProviderSweep()
	{
		Fixture cast(7,1,PhysicsMotionType::Dynamic,PhysicsMotionQuality::LinearCast,{0,-500,0},{0,0,3});
		cast.AddThinFloor();
		Work work(cast);
		const std::array<std::uint8_t,1> requested{1};
		std::array<PhysicsDynamicTranslation,1> observed;
		work.packet.dynamicRequests=requested;work.packet.dynamicResults=observed;
		const PhysicsBackendStepRequest request{cast.world,1,.05f,1};
		Need(cast.backend.StepWithExternalForces(request,work.packet).Succeeded(),"actual rotating CCD update completed");
		const auto& sweep=observed.front();
		Need(work.packet.completed&&sweep.completed&&sweep.status==PhysicsDynamicTrajectoryStatus::Completed
			&&sweep.participant.body==cast.body&&sweep.frame==cast.frame&&sweep.request.tick==1&&sweep.nativeAuthoritySerial,
			"real native job phases admit one exact dynamic receipt");
		Need(sweep.discontinuityBefore&&sweep.sweepStart.rotation==sweep.sweepEnd.rotation
			&&sweep.pre.pose.rotation!=sweep.sweepStart.rotation,"linear cast uses actual completed split rotation");
		Need(sweep.sweepEndFraction>0&&sweep.sweepEndFraction<1&&sweep.sweepEnd.position.y>-.05f
			&&sweep.sweepEnd.position.y<2&&sweep.sweepLinearVelocity.y<-50,
			"thin floor stopped the authoritative travel before the remainder of the step");
		Need(sweep.pre.pose==work.pre.front().pose&&sweep.post.pose==work.post.front().pose,
			"the observed sweep retains both exact completed state owners");
		std::cout<<"DYNAMIC CCD fraction="<<sweep.sweepEndFraction<<" endY="<<sweep.sweepEnd.position.y
			<<" correction="<<sweep.discontinuityAfter<<'\n';
	}
}
int main()
{
	ThreadPool::instance().initialize(2);
	try
	{
		DynamicProviderSweep();
		{Fixture primary(7,1),secondary(8,2);PhysicsWorld a{{7}},b{{8}};Need(a.Create(Settings())&&b.Create(Settings()),"actual planner worlds");
			const auto pa=a.PlanFixedSteps(3.01f/60),pb=b.PlanFixedSteps(3.01f/60);Need(pa.requests.size()==3&&pb.requests.size()==3,"actual three-step plans");
			auto ba=Binding(primary),bb=Binding(secondary);bb.canonicalOrigin.cell.x=1000000000;
			const std::array plans{WaterPhysicsFramePlan{ba,&pa},WaterPhysicsFramePlan{bb,&pb}};
			WaterPhysicsStepCoordinator c({8,16,4,4});const auto base=Base();Need(c.Prepare(base,Guard(),plans)==D::Accepted,"merged actual plans");
			const auto schedule=c.Schedule();
			Need(schedule->waterDeltaSeconds==1.0/60.0&&static_cast<float>(schedule->waterDeltaSeconds)==pa.requests[0].deltaTime,"canonical double clock vs actual admitted float");
			const auto grid=CreateWaterRippleField(base->bodies[0]->identity,base->bodies[0]->boundary,{},base->time);
			Need(grid.Succeeded(),"actual ripple grid initialization");
			WaterRippleImpulse pulse;pulse.body=base->bodies[0]->identity;pulse.sourceId[0]=9;pulse.sequence=1;pulse.epoch=base->time.epoch;pulse.targetTick=101;
			pulse.position=base->bodies[0]->boundary->waterlineOrigin;pulse.radiusMetres=.3;pulse.velocityImpulseMetresPerSecond=.2;
			const auto exactRipple=AdvanceWaterRipples(grid.current,schedule->slots[0].time,2,{&pulse,1});
			Need(exactRipple.Succeeded()&&exactRipple.current->time.seconds==schedule->slots[0].time.seconds,"actual two-substep ripple accepts canonical slot clock without relaxed tolerance");
			auto wrongClock=schedule->slots[0].time;wrongClock.seconds=base->time.seconds+double(pa.requests[0].deltaTime);
			Need(AdvanceWaterRipples(grid.current,wrongClock,2,{&pulse,1}).reason==WaterRippleReason::InvalidTime,"actual solver rejects float-promoted wrong logical clock");
			const auto measured=SampleWaterRipple(*exactRipple.current,pulse.position);const auto frozen=SampleWaterRipple(*exactRipple.current,pulse.position);
			Need(measured.reason==WaterRippleReason::None&&frozen.reason==WaterRippleReason::None&&measured.sample.displacementMetres==frozen.sample.displacementMetres,"same retained exact ripple tick remains frozen");
			std::cout<<std::setprecision(17)<<"CLOCK providerFloat="<<pa.requests[0].deltaTime<<" canonicalDouble="<<schedule->waterDeltaSeconds<<" displacement="<<measured.sample.displacementMetres<<"\n";
			Need(schedule->slots.size()==3&&schedule->slots[0].consumers.size()==2,"two exact consumers per tick");
			Need(!c.Acquire(schedule->slots[0].consumers[0],Descriptor(schedule->slots[0].consumers[0]),Guard()),"no unprepared slot acquisition");
			Observer oa,ob;Work wa(primary,&oa),wb(secondary,&ob);auto previous=base;
			for(std::size_t logical=0;logical<3;++logical)
			{
				const auto& slot=schedule->slots[logical];std::shared_ptr<const WaterSurfaceState> root=StillNext(*previous,slot.time);
				if(logical==0)
				{
					const auto mesh=PrepareWaterRippleMesh(exactRipple.current->grid);Need(mesh.reason==WaterRippleReason::None&&mesh.mesh,"actual ripple mesh owner");
					auto displaced=std::make_shared<WaterSurfaceState>(*root);WaterBodyDisturbanceState row;
					row.identity=base->bodies[0]->identity;row.componentGeneration=row.transformRevision=1;row.frame=exactRipple.current;row.mesh=mesh.mesh;
					displaced->disturbances={row};root=displaced;
				}
				auto wrong=std::make_shared<WaterSurfaceState>(*root);wrong->time.seconds+=.1;
				Need(c.StageNext(wrong,Guard())==D::Stale&&c.Publication().current==previous,"wrong detached time no publication");
				if(logical==0)
				{
					auto oldField=std::make_shared<WaterSurfaceState>(*root);oldField->disturbances[0].frame=grid.current;
					Need(c.StageNext(oldField,Guard())==D::Stale,"new root clock cannot certify an old dynamic frame");
				}
				Need(c.StageNext(root,Guard())==D::Accepted,"actual detached solver slot");
				if(logical<2)Need(!c.Acquire(schedule->slots[logical+1].consumers[0],Descriptor(schedule->slots[logical+1].consumers[0]),Guard()),"future tick blocked until whole current group");
				for(std::size_t consumer=0;consumer<2;++consumer)
				{
					const auto token=slot.consumers[consumer];const auto frame=Descriptor(token);
					auto rebased=frame;++rebased.canonicalOrigin.cell.x;
					Need(!c.Acquire(token,rebased,Guard()),"old local poses cannot be relabeled after canonical rebase");
					const auto acquired=c.Acquire(token,frame,Guard());Need(acquired&&acquired->water==root,"same actual Water root for both provider frames");
					auto& backend=consumer?secondary.backend:primary.backend;auto& work=consumer?wb:wa;
					const PhysicsBackendStepRequest request{token.request.world,token.request.tick,token.request.deltaTime,1};
					const auto result=backend.StepWithExternalForces(request,work.packet);Need(result.Succeeded(),"actual Jolt merged step");
					Need(c.Complete(token,request,result,work.packet,rebased,Guard())==D::Stale,"reject completion after descriptor rebase");
					auto staleGuard=Guard();++staleGuard.authoredRevision;
					Need(c.Complete(token,request,result,work.packet,frame,staleGuard)==D::Stale,"late authored guard rejects whole completion");
					Need(c.Complete(token,request,result,work.packet,frame,Guard())==D::Accepted,"copy actual accepted native completion");
					Need((consumer?b:a).MarkStepCompleted(token.request),"actual PhysicsWorld completed receipt");
					std::cout<<"LOCKSTEP water="<<slot.time.tick<<" frame="<<token.frame.frameId.value<<" provider="<<token.request.tick<<" vx="<<work.post[0].linearVelocity.x<<"\n";
					if(!consumer){Need(c.Complete(token,request,result,work.packet,frame,Guard())==D::Duplicate,"duplicate whole-step completion rejected");}
					if(!consumer)Need(c.PublishCompleted(Guard())==D::NotReady&&c.Publication().current==previous,"first consumer never publishes whole tick");
				}
				const auto completed=c.Completed(slot.time.tick);Need(completed.size()==2,"whole group immutable observations");
				const auto retained=completed[0];const auto saved=retained->post[0].linearVelocity.x;wa.post[0].linearVelocity.x=900;
				Need(retained->post[0].linearVelocity.x==saved,"provider scratch reuse cannot mutate copied owner");
				Need(c.PublishCompleted(Guard())==D::Accepted&&c.Publication().current==root&&c.Publication().previous==previous,"only complete contiguous logical root publishes");previous=root;
			}
			Need(oa.calls==3&&ob.calls==3&&c.Publication().current->time.tick==103,"one actual step per frame per logical tick");
			Need(a.Timing().completedTick==3&&b.Timing().completedTick==3,"both real planner completion clocks match");
			Need(c.Prepare(base,Guard(),plans)==D::Stale,"completed same-epoch timeline cannot rewind to earlier base owner");
			Need(SampleWaterRipple(*exactRipple.current,pulse.position).sample.displacementMetres==measured.sample.displacementMetres,"later actual ripple steps never mutate frozen measured tick");
		}
		{Fixture f(9,3);PhysicsWorld world{{9}};Need(world.Create(Settings())&&world.SetPaused(true),"actual paused world");
			const auto none=world.PlanFixedSteps(1);Need(none.requests.empty(),"pause no invented consumer");
			const auto binding=Binding(f,0);WaterPhysicsStepCoordinator c({4,4,2,2});auto base=Base(0);const WaterPhysicsFramePlan empty{binding,&none};
			Need(c.Prepare(base,Guard(),{&empty,1})==D::Accepted&&c.NextConsumers().empty()&&c.PublishCompleted(Guard())==D::NotReady,"zero-step Water stays exact base");
			Need(world.RequestExplicitPausedStep(),"actual Next request");const auto next=world.PlanFixedSteps(0);Need(next.requests.size()==1&&next.requests[0].explicitPausedStep,"actual Next plan");
			const WaterPhysicsFramePlan one{binding,&next};Need(c.Prepare(base,Guard(),{&one,1})==D::Accepted,"Next consumer schedule");
			const auto token=c.NextConsumers()[0];Need(c.StageNext(StillNext(*base,token.waterTime),Guard())==D::Accepted,"Next detached root");
			Work work(f);const PhysicsBackendStepRequest request{f.world,token.request.tick,token.request.deltaTime,1};
			const auto result=f.backend.StepWithExternalForces(request,work.packet);Need(result.Succeeded()&&work.packet.forceCount==0,"real dry zero-force step");
			Need(world.MarkStepCompleted(token.request)&&world.Timing().completedTick==1,"Next actual planner completion");
			Need(c.Complete(token,request,result,work.packet,Descriptor(token),Guard())==D::Accepted&&c.PublishCompleted(Guard())==D::Accepted,"Next advances one real zero-force logical slot");
			Need(f.Read().linearVelocity.x==0,"dry packet applies no invented force");
		}
		{Fixture f;PhysicsWorld world{{7}};Need(world.Create(Settings()),"failure planner");const auto plan=world.PlanFixedSteps(1.01f/60);
			const WaterPhysicsFramePlan input{Binding(f),&plan};WaterPhysicsStepCoordinator c({4,4,2,2});const auto base=Base();Need(c.Prepare(base,Guard(),{&input,1})==D::Accepted,"failure schedule");
			const auto token=c.NextConsumers()[0];Need(c.StageNext(StillNext(*base,token.waterTime),Guard())==D::Accepted,"failure slot ready");
			Work work(f);++work.participants[0].componentGeneration;const PhysicsBackendStepRequest request{f.world,1,1.f/60,1};const auto rejected=f.backend.StepWithExternalForces(request,work.packet);
			Need(!rejected.Succeeded()&&c.Complete(token,request,rejected,work.packet,Descriptor(token),Guard())==D::ProviderFailed,"actual stale Jolt participant does not complete Water");
			Need(c.Fail(token,Guard())==D::ProviderFailed&&c.PublishCompleted(Guard())==D::NotReady&&c.Publication().current==base,"failed tick cannot publish");
			Need(c.Prepare(base,Guard(),{&input,1})==D::Stale,"no silent same-epoch recovery after failed physical group");
			auto reset=std::make_shared<WaterSurfaceState>(*Base(0));reset->time.epoch=3;auto resetGuard=Guard();resetGuard.waterEpoch=3;
			PhysicsFixedStepPlan empty;const WaterPhysicsFramePlan resetInput{Binding(f,0),&empty};
			Need(c.Prepare(reset,resetGuard,{&resetInput,1})==D::Accepted&&c.Publication().current==reset&&!c.Publication().previous,
				"explicit protected epoch replacement clears pending old-group history atomically");
			Need(!c.Acquire(token,Descriptor(token),resetGuard)&&base->time.epoch==2,"late old token cannot bind new epoch or mutate retained old root");
		}
		{PhysicsWorld world{{10}};Need(world.Create(Settings()),"negative-plan real planner");const auto plan=world.PlanFixedSteps(1.01f/60);
			WaterPhysicsFrameBinding binding;binding.frame={{4},1};binding.world=world.Handle();binding.waterTickOrigin=100;binding.fixedDeltaSeconds=1.f/60;binding.waterDeltaSeconds=1.0/60;
			WaterPhysicsStepCoordinator c({4,4,2,2});const auto base=Base();PhysicsFixedStepPlan empty;
			const WaterPhysicsFramePlan zero{binding,&empty};Need(c.Prepare(base,Guard(),{&zero,1})==D::Accepted,"baseline zero-plan owner");const auto retained=c.Schedule();
			auto wrong=binding;wrong.waterDeltaSeconds=1.0/30;const WaterPhysicsFramePlan mismatch{wrong,&plan};
			Need(c.Prepare(base,Guard(),{&mismatch,1})==D::Invalid&&c.Schedule()==retained&&c.Publication().current==base,"dt mismatch atomic schedule rollback");
			wrong=binding;wrong.waterTickOrigin=std::numeric_limits<std::uint64_t>::max();const WaterPhysicsFramePlan overflow{wrong,&plan};
			Need(c.Prepare(base,Guard(),{&overflow,1})==D::Invalid&&c.Schedule()==retained,"tick overflow cannot replace schedule");
			const std::array duplicates{WaterPhysicsFramePlan{binding,&plan},WaterPhysicsFramePlan{binding,&plan}};
			Need(c.Prepare(base,Guard(),duplicates)==D::Duplicate&&c.Schedule()==retained,"duplicate actual frame plans reject atomically");
		}
		std::cout<<"PASS actual two-frame lockstep, pause/Next/dry, stale/rebase/failure coordinator groups\n";
	}
	catch(const std::exception& e){std::cerr<<e.what()<<'\n';ThreadPool::instance().shutdown();return 1;}
	ThreadPool::instance().shutdown();
}
