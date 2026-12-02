#pragma once
// Real bundled Jolt provider fixture. No rendering or native GPU work is involved.
#include "Physics/Backend/JoltPhysicsBackend.h"
#include "ThreadPool/ThreadPool.h"
#include "Physics/PhysicsCommands.h"
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace TerraEngine;using namespace TerraEngine::Physics;using namespace TerraEngine::Physics::Backend;
void Need(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
struct Fixture
{
	JoltPhysicsBackend backend{ThreadPool::instance()};PhysicsWorldHandle world;PhysicsFrameHandle frame;
	PhysicsBodyHandle body;PhysicsStepParticipant participant;
	Fixture(unsigned worldId=7,unsigned frameId=1,PhysicsMotionType type=PhysicsMotionType::Dynamic,
		PhysicsMotionQuality quality=PhysicsMotionQuality::Discrete,PhysicsVector3 velocity={},PhysicsVector3 angular={})
	{
		world={{worldId},1};frame={{frameId},1};body={{worldId},1,0,1};
		Need(backend.Initialize().Succeeded(),"Jolt initialize");PhysicsBackendWorldConfiguration config;config.world=world;config.frame=frame;
		Need(backend.CreateWorld(config).Succeeded(),"Jolt world");
		PhysicsShapeHandle shape{{worldId},1,0,1};PhysicsShapeRecipe recipe;recipe.kind=PhysicsShapeKind::Box;recipe.dimensions={1,1,1};
		PhysicsBackendStagingToken staging;Need(backend.CreateShape(world,shape,recipe,staging).Succeeded(),"shape stage");
		Need(backend.CommitStaging(staging).Succeeded(),"shape commit");PhysicsBodyCreateRequest request;
		request.handle=body;request.objectId[0]=std::uint8_t(worldId);request.objectGeneration=request.componentGeneration=1;request.shape=shape;
		request.motionType=type;request.pose.position={0,10,0};request.mass=2;request.useGravity=false;request.linearDamping=request.angularDamping=0;request.allowSleeping=false;
		request.motionQuality=quality;request.linearVelocity=velocity;request.angularVelocity=angular;
		staging={};const auto bodyResult=backend.CreateBody(request,staging);if(!bodyResult.Succeeded()) std::cerr<<bodyResult.message<<"\n";Need(bodyResult.Succeeded(),"body stage");Need(backend.CommitStaging(staging).Succeeded(),"body commit");
		participant={body,request.objectId,1,1};
	}
	~Fixture(){(void)backend.DestroyWorld(world);(void)backend.Shutdown();}
	void AddThinFloor()
	{
		// Real thin collision body stops the fast linear cast before its planned endpoint.
		const PhysicsShapeHandle shape{world.worldId,world.worldGeneration,1,1};
		PhysicsShapeRecipe recipe;recipe.kind=PhysicsShapeKind::Box;recipe.dimensions={30,.05f,30};
		PhysicsBackendStagingToken stage;
		Need(backend.CreateShape(world,shape,recipe,stage).Succeeded()&&backend.CommitStaging(stage).Succeeded(),"thin floor shape committed");
		PhysicsBodyCreateRequest request;request.handle={world.worldId,world.worldGeneration,1,1};
		request.shape=shape;request.objectId[1]=1;request.objectGeneration=request.componentGeneration=1;
		request.motionType=PhysicsMotionType::Static;request.pose.position={0,-.025f,0};stage={};
		Need(backend.CreateBody(request,stage).Succeeded()&&backend.CommitStaging(stage).Succeeded(),"thin floor body committed");
	}
	PhysicsBackendBodyState Read()
	{
		PhysicsBackendExtractionRequest request;request.world=world;request.tick=1;request.selection=PhysicsBackendExtractionSelection::ExplicitHandles;
		request.explicitHandles={body};request.drainEvents=false;request.allowParallelReads=false;
		PhysicsBackendExtraction result;Need(backend.Extract(request,result).Succeeded()&&result.bodies.size()==1,"real explicit read");return result.bodies[0];
	}
};
struct Observer:PhysicsStepForceObserver
{
	unsigned calls=0;float offset=0;bool reject=false;
	PhysicsStepForcePreparation Prepare(const PhysicsBackendStepRequest&,std::span<const PhysicsBackendBodyState> pre,std::span<PhysicsStepForceAtPoint> out,std::size_t& count) noexcept override
	{
		++calls;if(reject)return PhysicsStepForcePreparation::Rejected;if(out.empty())return PhysicsStepForcePreparation::Capacity;
		auto point=pre[0].pose.position;point.z+=offset;out[0]={0,{6,0,0},point,true};count=1;return PhysicsStepForcePreparation::Ready;
	}
};
struct Work
{
	std::array<PhysicsStepParticipant,1> participants;
	std::array<PhysicsBackendBodyState,1> pre,post;
	std::array<PhysicsStepForceAtPoint,2> forces;
	PhysicsStepExternalForces packet;
	Work(Fixture& f,Observer* observer=nullptr):participants{f.participant}
	{packet.frame=f.frame;packet.participants=participants;packet.pre=pre;packet.post=post;packet.forces=forces;packet.observer=observer;}
};
