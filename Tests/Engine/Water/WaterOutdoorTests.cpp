// Verify canonical shoreline addressing, River strip geometry, and depth sampling.
#include "TestHarness.h"
#include "Water/WaterActorForceFactory.h"
#include "Physics/Backend/JoltPhysicsBackend.h"
#include "Components/WaterInteractionComponent.h"
#include "ThreadPool/ThreadPool.h"
#include <algorithm>
#include <memory>
#include <vector>
#include "Water/WaterSurfaceSampling.h"
#include "Water/WaterOutdoorBoundary.h"
#include "Water/WaterOutdoorPreparation.h"
#include "Water/WaterShoreDepth.h"
#include "Water/WaterShoreDepthAsset.h"
#include <glm/geometric.hpp>
#include <cmath>
#include <array>
#include <limits>

namespace TerraEngine::Tests
{
	namespace
	{
		Scene::WorldPosition OutdoorPoint(TestContext& context,const Scene::WorldPosition& anchor,glm::dvec3 local)
		{
			const auto point=Scene::ApplyWorldDelta(anchor,{{},local});
			context.Expect(point.Succeeded(),"The original outdoor witness must have a valid canonical location.");return point.position;
		}
		double OutdoorHeight(TestContext& context,const Scene::WorldPosition& point,const Scene::WorldPosition& anchor)
		{
			const auto local=Scene::LocalizeWorldPosition(point,anchor,100.0);
			context.Expect(local.Succeeded(),"The sampled outdoor surface must localize in its exact retained frame.");return local.offsetMetres.y;
		}
	}

	namespace
	{
		using namespace Water;
		using namespace Physics;
		using namespace Physics::Backend;

		void RiverRequire(bool value,const char* message)
		{
			if(!value)throw TestFailure(message);
		}
		struct NativeRiverScope
		{
			bool ownsPool=ThreadPool::instance().getThreadCount()==0;
			NativeRiverScope(){if(ownsPool)ThreadPool::instance().initialize(2);}
			~NativeRiverScope(){if(ownsPool)ThreadPool::instance().shutdown();}
		};
		struct NativeRiverProvider
		{
			JoltPhysicsBackend backend{ThreadPool::instance()};
			PhysicsWorldHandle world{{7},1};
			PhysicsFrameHandle frame{{1},1};
			std::vector<PhysicsStepParticipant> participants;
			NativeRiverProvider()
			{
				RiverRequire(backend.Initialize().Succeeded(),"Bundled Jolt must initialize.");
				PhysicsBackendWorldConfiguration configuration;configuration.world=world;configuration.frame=frame;
				RiverRequire(backend.CreateWorld(configuration).Succeeded(),"The actual provider world must exist.");
			}
			~NativeRiverProvider(){(void)backend.DestroyWorld(world);(void)backend.Shutdown();}
			void Add(PhysicsVector3 position, float mass = 8)
			{
				const auto index=static_cast<std::uint32_t>(participants.size());
				PhysicsShapeHandle shape{world.worldId,1,index,1};
				PhysicsShapeRecipe recipe;recipe.kind=PhysicsShapeKind::Box;recipe.dimensions={.2f,.2f,.2f};
				PhysicsBackendStagingToken staged;
				RiverRequire(backend.CreateShape(world,shape,recipe,staged).Succeeded()&&backend.CommitStaging(staged).Succeeded(),"Actual box shape preparation must commit.");
				PhysicsBodyCreateRequest body;body.handle={world.worldId,1,index,1};body.objectId[0]=std::uint8_t(index+1);
				body.objectGeneration=body.componentGeneration=1;body.shape=shape;body.pose.position=position;
				// A .2m cube displaces .008m3: 8kg balances the fully submerged
				// gravity/buoyancy baseline without removing real native gravity.
				body.motionType=PhysicsMotionType::Dynamic;body.mass=mass;body.useGravity=true;
				body.allowSleeping=false;body.linearDamping=body.angularDamping=0;staged={};
				RiverRequire(backend.CreateBody(body,staged).Succeeded()&&backend.CommitStaging(staged).Succeeded(),"Actual Dynamic body preparation must commit.");
				participants.push_back({body.handle,body.objectId,1,1});
			}
		};
		void NativeRiverDriftAndDry(TestContext& context)
		{
			NativeRiverScope jobs;
			WaterPreparedBody source;source.identity.objectId[0]=99;
			source.identity.sceneGeneration=source.identity.objectGeneration=source.identity.authoredRevision=1;
			source.componentGeneration=source.transformRevision=1;
			WaterOutdoorAuthoredInput input;input.preset=WaterPreset::River;
			input.river.knots={{{-4,0},0,4,1.5,1.5},{{0,0},-.25,4,1.5,1.5},{{4,2},-.5,4,1.5,1.5}};
			const auto prepared=PrepareWaterOutdoorBody(source,input,{});
			context.Expect(prepared.Succeeded(),"The real curved/sloping River must prepare.");
			auto base=std::make_shared<WaterSurfaceState>();base->sceneGeneration=1;base->publicationRevision=1;
			base->time={2,0,0};base->bodies={prepared.body};
			NativeRiverProvider provider;
			for(const auto at:std::array<glm::dvec2,3>{{{-1,0},{1,.5},{0,5}}})
			{
				Scene::WorldPosition query;query.offsetMetres={at.x,10,at.y};
				const auto sample=SampleWaterSurface(*base,query);
				context.Expect(sample.Succeeded(),"Initial River sampling must succeed for both wet and dry positions.");
				provider.Add({float(at.x),float(sample.sample?sample.sample->surfacePosition.offsetMetres.y-.3:-.3),float(at.y)});
			}
			std::vector<PhysicsBackendBodyState> initial(3);
			context.Expect(provider.backend.ReadWaterBodyStates(provider.participants,initial).Succeeded(),"Actual provider COM/volume states must be readable.");
			// Admission uses immutable authoring and genuine native body captures;
			// neither a Ready row nor a copied pose is a completed step receipt.
			PhysicsAuthoringData authored;authored.world=provider.world;authored.settings=PhysicsSettings::Defaults();
			authored.sceneGeneration=authored.snapshotGeneration=1;
			for(const auto& body:initial)
			{
				PhysicsBodyDescriptor descriptor;descriptor.objectId=body.objectId;descriptor.objectGeneration=descriptor.componentGeneration=1;
				descriptor.frameMembership={provider.frame,provider.world,1};descriptor.worldPose=body.pose;descriptor.motionType=body.motionType;descriptor.mass=body.mass;
				descriptor.canonicalWorldPose.position.offsetMetres={body.pose.position.x,body.pose.position.y,body.pose.position.z};authored.bodies.push_back(descriptor);
			}
			const auto snapshot=PhysicsAuthoringSnapshot::Create(std::move(authored));
			context.Expect(snapshot.has_value(),"The actual body descriptors must form an immutable authoring snapshot.");
			const auto owner=std::make_shared<const PhysicsAuthoringSnapshot>(*snapshot);
			WaterActorAuthoringCapture capture;capture.sceneGeneration=1;
			std::vector<WaterActorProviderRow> providers;
			for(const auto& body:initial)
			{
				auto settings=std::make_shared<WaterInteractionComponent>();settings->physicsForcesEnabled=true;
				CapturedWaterActor actor;actor.identity={body.objectId,1,1,1,1,true};actor.reason=WaterActorRowReason::Ready;actor.authored=settings;actor.transformRevision=1;
				capture.rows.push_back(actor);
				WaterActorProviderRow row;row.identity=actor.identity;row.body=body;row.membership={provider.frame,provider.world,1};
				row.descriptor={provider.frame,provider.world,{},8192};row.gravity={0,-9.81f,0};row.reason=WaterActorRowReason::Ready;
				row.authoringOwner=owner;row.authoringSnapshotGeneration=row.authoringSceneGeneration=1;providers.push_back(row);
			}
			WaterActorFluidPolicy policy;policy.linearDragNewtonsPerMetrePerSecond=8;
			const auto actors=PrepareWaterActorInputs(capture,providers,*base,{8,16,16,256},policy);
			context.Expect(actors.bodies.size()==3&&std::all_of(actors.rows.begin(),actors.rows.end(),[](const auto& row){return row.reason==WaterActorRowReason::Ready;}),
				"River admission must support both opted-in wet actors and independently dry actors.");
			const PhysicsFrameDescriptor frame{provider.frame,provider.world,{},8192};
			auto observer=actors.factory->Create(frame,provider.participants);
			context.Expect(bool(observer),"The real aggregate force observer must prepare.");
			std::vector<PhysicsBackendBodyState> pre(3),post(3);
			std::vector<PhysicsStepForceAtPoint> forces(3);
			PhysicsStepExternalForces packet;packet.frame=provider.frame;packet.participants=provider.participants;
			packet.pre=pre;packet.post=post;packet.forces=forces;packet.observer=observer.get();
			PhysicsWorld clock{{7}};context.Expect(clock.Create(PhysicsSettings::Defaults()),"The actual fixed-step clock must initialize.");
			std::uint64_t updates=0,terms=0;
			for(unsigned iteration=0;iteration<120;++iteration)
			{
				const auto plan=clock.PlanFixedSteps(clock.Settings().fixedTimeStep);
				context.Expect(plan.requests.size()==1,"Each iteration must request one actual fixed step.");
				const auto& request=plan.requests.front();
				auto water=std::make_shared<WaterSurfaceState>(*base);water->time={2,request.tick,double(request.tick)/60};water->publicationRevision=request.tick+1;
				const WaterPhysicsStepToken token{1,request.tick,provider.frame,request,water->time,{},8192};
				context.Expect(observer->Bind({token,water}),"Each force calculation must bind the exact current Water/provider token.");
				const auto result=provider.backend.StepWithExternalForces({provider.world,request.tick,request.deltaTime,1},packet);
				context.Expect(result.Succeeded()&&packet.completed&&packet.forceCount==2&&clock.MarkStepCompleted(request),
					"One genuine Jolt Update must apply exactly the two wet actor terms.");
				++updates;terms+=packet.forceCount;
				for(const auto& term:std::span(forces).first(packet.forceCount))
					context.Expect(term.participantIndex<2,"The geometrically dry actor must never receive a Water force term.");
				context.Expect(post[2].linearVelocity.x==0&&post[2].linearVelocity.z==0
					&&post[2].pose.position.x==initial[2].pose.position.x&&post[2].pose.position.z==initial[2].pose.position.z,
					"Dry lateral velocity and position must remain exactly unchanged, with no downstream fallback.");
			}
			context.Expect(updates==120&&terms==240,"The regression must execute all120 native updates and240 wet terms.");
			for(std::size_t i=0;i<2;++i)
			{
				const double drift=post[i].pose.position.x-initial[i].pose.position.x;
				// A broad physical envelope checks downstream motion without
				// pinning Jolt's harmless last-bit integrator variation.
				context.Expect(std::isfinite(drift)&&drift>.5&&drift<3.1,"Both wet actors must genuinely drift downstream within the two-second current envelope.");
			}
		}

		void NativeLakeWaveFlotation(TestContext &context)
		{
			NativeRiverScope jobs;
			WaterPreparedBody source;
			source.identity.objectId[0] = 99;
			source.identity.sceneGeneration = source.identity.objectGeneration = source.identity.authoredRevision = 1;
			source.componentGeneration = source.transformRevision = 1;
			WaterOutdoorAuthoredInput input;
			input.boundary.outer.vertices = {{-8, -8}, {8, -8}, {8, 8}, {-8, 8}};
			input.boundary.bottomDepthMetres = 4;
			input.waves = MakeDefaultWaterAuthoredWaves(WaterPreset::Lake);
			input.waves.still = false;
			input.waves.swellEnabled = true;
			input.waves.windEnabled = false;
			// Begin on an oblique wave face: a level float must first receive a
			// restoring moment, then align as the real sampled slope changes.
			input.waves.swell.front().phaseRadians = .7;
			const auto prepared = PrepareWaterOutdoorBody(source, input, {});
			context.Expect(prepared.Succeeded(), "The authored Lake and its wave field must prepare.");
			auto initialWater = std::make_shared<WaterSurfaceState>();
			initialWater->sceneGeneration = 1;
			initialWater->publicationRevision = 1;
			initialWater->time = {2, 0, 0};
			initialWater->bodies = {prepared.body};
			const auto initial = SampleWaterSurface(*initialWater, {});
			context.Expect(initial.Succeeded() && initial.sample, "The float starts at the actual sampled Lake surface.");
			NativeRiverProvider provider;
			// A 4 kg body floats approximately half submerged in the .2m box.
			provider.Add({0, float(initial.sample->surfacePosition.offsetMetres.y), 0}, 4);
			provider.Add({20, 0, 0}, 4);
			WaterRigidActorBinding binding;
			binding.frame = provider.frame;
			binding.sceneGeneration = binding.interactionGeneration = 1;
			binding.forcesEnabled = true;
			binding.localSamplePoints = {{-.06, 0, 0}, {.06, 0, 0}};
			WaterRigidForceSettings options;
			options.linearDragNewtonsPerMetrePerSecond = 8;
			const PhysicsFrameDescriptor frame{provider.frame, provider.world, {}, 8192};
			std::vector<WaterActorForceFactory::Actor> actors;
			for (const auto &participant : provider.participants)
			{
				binding.participant = participant;
				actors.push_back({binding, options, frame, false});
			}
			const WaterActorForceFactory factory(std::move(actors));
			auto observer = factory.Create(frame, provider.participants);
			context.Expect(bool(observer), "Wet and dry controls use the production aggregate force adapter.");
			PhysicsWorld clock{{7}};
			context.Expect(clock.Create(PhysicsSettings::Defaults()), "The native Lake witness uses the real fixed clock.");
			std::array<PhysicsBackendBodyState, 2> pre, post;
			std::array<PhysicsStepForceAtPoint, 4> forces;
			double highest = -1, lowest = 1;
			double lowestRoll = 0, highestRoll = 0;
			double slopeSquareSum = 0, trackingErrorSquareSum = 0;
			std::uint64_t trackingSamples = 0;
			for (std::uint64_t tick = 1; tick <= 1800; ++tick)
			{
				const auto plan = clock.PlanFixedSteps(clock.Settings().fixedTimeStep);
				context.Expect(plan.requests.size() == 1, "Advance one real 60 Hz provider step.");
				const auto &request = plan.requests.front();
				auto water = std::make_shared<WaterSurfaceState>(*initialWater);
				water->time = {2, request.tick, double(request.tick) / 60.0};
				water->publicationRevision = request.tick + 1;
				const WaterPhysicsStepToken token{1, request.tick, provider.frame, request, water->time, {}, 8192};
				PhysicsStepExternalForces packet;
				packet.frame = provider.frame;
				packet.participants = provider.participants;
				packet.pre = pre;
				packet.post = post;
				packet.forces = forces;
				context.Expect(observer->Bind({token, water}), "Bind to the exact Lake publication and native step.");
				packet.observer = observer.get();
				const auto completed = provider.backend.StepWithExternalForces({provider.world, request.tick, request.deltaTime, 1}, packet);
				context.Expect(completed.Succeeded() && packet.completed && clock.MarkStepCompleted(request),
					"Jolt must complete the physical step with the actual Water force terms.");
				for (const auto &term : std::span(forces).first(packet.forceCount))
					context.Expect(term.participantIndex == 0, "The dry control receives exactly zero Water force terms.");
				// Measure actual admitted forces about the provider COM. A healthy
				// aligned float need not retain unequal loads after it has turned.
				double torqueZ = 0;
				for (const auto &term : std::span(forces).first(packet.forceCount))
					torqueZ += (double(term.localFramePoint.x) - pre[0].waterCenterOfMassPosition.x) * term.newtons.y
						- (double(term.localFramePoint.y) - pre[0].waterCenterOfMassPosition.y) * term.newtons.x;
				const auto &rotation = post[0].pose.rotation;
				const double roll = std::atan2(2.0 * (double(rotation.w) * rotation.z + double(rotation.x) * rotation.y),
					1.0 - 2.0 * (double(rotation.y) * rotation.y + double(rotation.z) * rotation.z));
				Scene::WorldPosition probe;
				probe.offsetMetres = {post[0].pose.position.x, 0, post[0].pose.position.z};
				const auto surface = SampleWaterSurface(*water, probe);
				context.Expect(surface.Succeeded() && surface.sample && surface.sample->normal.y > 0,
					"Orientation must be compared with the real same-tick sampled Lake normal.");
				const double slopeAngle = std::atan2(-surface.sample->normal.x, surface.sample->normal.y);
				if (tick == 1)
				{
					context.Expect(packet.forceCount == 2 && std::abs(slopeAngle) > .01 && std::abs(torqueZ) > .01,
						"The known oblique face must generate a meaningful native moment, in Nm, from both sample points.");
					context.Expect(torqueZ * slopeAngle > 0 && torqueZ * post[0].angularVelocity.z > 0 && torqueZ * roll > 0,
						"Real Jolt angular velocity and orientation must initially turn in the restoring moment's direction.");
				}
				lowestRoll = std::min(lowestRoll, roll);
				highestRoll = std::max(highestRoll, roll);
				// Allow two seconds for physical settling. Normalize later error by
				// the measured slope, so a frozen body cannot pass on small angles.
				if (tick > 120)
				{
					slopeSquareSum += slopeAngle * slopeAngle;
					trackingErrorSquareSum += (roll - slopeAngle) * (roll - slopeAngle);
					++trackingSamples;
				}
				highest = std::max(highest, double(post[0].pose.position.y));
				lowest = std::min(lowest, double(post[0].pose.position.y));
			}
			context.Expect(clock.Timing().completedTick == 1800 && lowest > -.8 && highest < .8 && highest - lowest > .04,
				"The float remains near the moving surface for 30 simulated seconds and follows its elevation.");
			context.Expect(lowestRoll < -.01 && highestRoll > .01,
				"The native float must follow both signs of the wave slope with meaningful orientation changes.");
			context.Expect(trackingSamples == 1680 && slopeSquareSum / double(trackingSamples) > .0001
				&& trackingErrorSquareSum < .25 * .25 * slopeSquareSum,
				"After settling, native roll must track the certified sampled slope with less than25% relative RMS error.");
		}
	}

	void RegisterWaterOutdoorTests(TestRegistry& registry)
	{
		registry.Add("Water.Outdoor.NativeRiverDriftAndDry",NativeRiverDriftAndDry);
		registry.Add("Water.Outdoor.NativeLakeWaveFlotation", NativeLakeWaveFlotation);
		registry.Add("Water.Outdoor.FiniteWaveBudgetReportsAuthoredLimit", [](TestContext &context) {
			Water::WaterPreparedBody source;
			source.identity.objectId[0] = 1;
			source.identity.sceneGeneration = source.identity.objectGeneration = source.identity.authoredRevision = 1;
			source.componentGeneration = source.transformRevision = 1;
			Water::WaterOutdoorAuthoredInput input;
			input.boundary.outer.vertices = {{-3, -3}, {3, -3}, {3, 3}, {-3, 3}};
			input.waves = Water::MakeDefaultWaterAuthoredWaves(Water::WaterPreset::Lake);
			input.waves.still = false;
			input.waves.swellEnabled = true;
			const auto accepted = Water::PrepareWaterOutdoorBody(source, input, {});
			context.Expect(accepted.Succeeded() && accepted.body->outdoor->waveMesh,
				"The normal authored budget accepts finite moving water.");
			source.quality.waveTriangleBudget = 1;
			const auto rejected = Water::PrepareWaterOutdoorBody(source, input, {});
			context.Expect(!rejected.body && rejected.reason == Water::WaterOutdoorReason::WaveBudgetExceeded &&
				accepted.body->outdoor->waveMesh->triangles.size() > 1,
				"A too-small budget reports the real preparation limit without touching an accepted owner.");
		});
		registry.Add("Water.Outdoor.FractionalEdgesAcrossCanonicalCellLimits", [](TestContext& context) {
			for(bool negative : {false,true})
			{
				const double sign = negative ? -1.0 : 1.0;
				const Scene::WorldPosition anchor{{negative ? std::numeric_limits<std::int64_t>::min()+1
					: std::numeric_limits<std::int64_t>::max()-1,0,0},{sign*32767.875,0,-128.123}};
				Water::WaterBoundaryInput input;
				input.outer.vertices = {{0,0},{sign*3.3,0},{sign*3.3,2},{0,2}};
				input.cutouts = {{{{sign*1.0,0.5},{sign*2.3,0.5},{sign*2.3,1.5},{sign*1.0,1.5}}}};
				const auto prepared = Water::PrepareWaterBoundary(input,anchor);
				context.Expect(prepared.Succeeded(), "A valid boundary crossing a representable cell seam must prepare.");
				for(const auto [x,wet] : std::array<std::pair<double,bool>,4>{{{0.75,true},{1.5,false},{3.3,true},{2.3,false}}})
				{
					const auto point = Scene::ApplyWorldDelta(anchor,{{},{sign*x,0,1.0}});
					context.Expect(point.Succeeded(), "The exact canonical test point must be representable.");
					const auto actual = Water::ClassifyWaterFootprint(*prepared.boundary,point.position);
					context.Expect(actual.Succeeded() && actual.wet == wet,
						"Canonical rounding must preserve wet outer edges and dry fractional hole edges.");
				}
			}
		});
		registry.Add("Water.Outdoor.EquivalentCanonicalRebasePreservesSurface", [](TestContext& context) {
			// Binary-exact offsets keep the two input addresses equivalent before
			// Water sees them; decimal 128.123 loses bits when adding a whole cell.
			const Scene::WorldPosition anchor{{1024000,-2048000,4096000},{128.125,10.0,-128.125}};
			auto alias = anchor; --alias.cell.x; alias.offsetMetres.x += Scene::kWorldCellEdgeMetres;
			const auto normalizedAnchor = Scene::NormalizeWorldPosition(anchor);
			const auto normalizedAlias = Scene::NormalizeWorldPosition(alias);
			context.Expect(normalizedAnchor.Succeeded() && normalizedAlias.Succeeded()
				&& normalizedAnchor.position == normalizedAlias.position,
				"The rebase fixture must supply exactly equivalent canonical input addresses.");
			Water::WaterBoundaryInput input; input.poolSizeMetres = {25.0,10.0}; input.waterlineMetres = 0.5;
			const auto a = Water::PrepareWaterBoundary(input,anchor), b = Water::PrepareWaterBoundary(input,alias);
			context.Expect(a.Succeeded() && b.Succeeded() && a.boundary->waterlineOrigin == b.boundary->waterlineOrigin,
				"Equivalent cells/offsets must produce the same canonical waterline.");
			for(const glm::dvec3 delta : {glm::dvec3{0,0,0},glm::dvec3{12.5,0,0},glm::dvec3{12.625,0,0}})
			{
				const auto point = Scene::ApplyWorldDelta(anchor,{{},delta});
				context.Expect(point.Succeeded(), "Equivalent-rebase test point must normalize.");
				auto pointAlias = point.position; ++pointAlias.cell.z; pointAlias.offsetMetres.z -= Scene::kWorldCellEdgeMetres;
				const auto normalizedPointAlias = Scene::NormalizeWorldPosition(pointAlias);
				context.Expect(normalizedPointAlias.Succeeded() && normalizedPointAlias.position == point.position,
					"The sampled alias must normalize to the exact same point before Water classification.");
				const auto first = Water::ClassifyWaterFootprint(*a.boundary,point.position);
				const auto second = Water::ClassifyWaterFootprint(*b.boundary,pointAlias);
				context.Expect(first.Succeeded() && second.Succeeded() && first.wet == second.wet,
					"Changing canonical representation must not shift wet coverage.");
			}
		});
		registry.Add("Water.Outdoor.UnrepresentableBoundsAndCollapsedEdgesRejectAtomically", [](TestContext& context) {
			Water::WaterBoundaryInput input; input.outer.vertices = {{0,0},{3.3,0},{3.3,2},{0,2}};
			const auto overflow = Water::PrepareWaterBoundary(input,
				{{std::numeric_limits<std::int64_t>::max(),0,0},{32767.875,0,0}});
			context.Expect(!overflow.Succeeded() && !overflow.boundary
				&& overflow.reason == Water::WaterGeometryReason::WorldCoordinateFailure
				&& overflow.worldError == Scene::WorldCoordinateError::CellOverflow,
				"Unrepresentable bounds must fail explicitly without a partially prepared owner.");
			input.outer.vertices = {{0,0},{1e-300,0},{1e-300,2},{0,2}};
			const auto collapsed = Water::PrepareWaterBoundary(input,{{},{128.123,0,-128.123}});
			context.Expect(!collapsed.Succeeded() && !collapsed.boundary
				&& collapsed.reason == Water::WaterGeometryReason::DegenerateEdge,
				"An edge collapsing at its authoritative world representation must reject atomically.");
		});
		registry.Add("Water.Outdoor.RiverUsesTrueStripHeightNormalAndDownstreamCurrent",[](TestContext& context){
			const Scene::WorldPosition anchor{{1024000,0,-1024000},{128.125,20,-128.125}};
			Water::WaterRiverInput input;input.knots={{{0,0},3,2,1,1},{{10,0},5,4,3,2}};
			const auto prepared=Water::PrepareWaterRiver(input,anchor);
			context.Expect(prepared.Succeeded(),"The ordinary variable-width/elevation river must prepare through its real checked strip builder.");
			context.Expect(prepared.river->footprint->waterlineOrigin == prepared.river->anchor,
				"An elevated first knot must keep the same origin for renderer culling, upload, and River sampling.");
			const auto sampled=Water::SampleWaterRiver(*prepared.river,OutdoorPoint(context,anchor,{5,10,0}));
			context.Expect(sampled.reason==Water::WaterRiverReason::None&&sampled.sample.wet,
				"The authoritative river surface query must find the ordinary strip.");
			const auto normal=glm::normalize(glm::dvec3{-0.2,1,0}),tangent=glm::normalize(glm::dvec3{1,0.2,0});
			context.Expect(std::abs(OutdoorHeight(context,sampled.sample.surfacePosition,anchor)-4.0)<1e-10
				&&glm::length(sampled.sample.normal-normal)<1e-10
				&&glm::length(sampled.sample.downstreamTangent-tangent)<1e-10
				&&glm::length(sampled.sample.meanCurrentMetresPerSecond-2.0*tangent)<1e-10
				&&std::abs(sampled.sample.bottomDepthMetres-1.5)<1e-10,
				"Height, normal, current and depth must describe the exact same inclined strip.");
			for(const auto [point,wet]:std::array<std::pair<glm::dvec3,bool>,4>{{{{5,3.5,0},true},{{5,4.1,0},false},{{5,2.4,0},false},{{5,3.5,2},false}}})
			{
				const auto volume=Water::SampleWaterRiver(*prepared.river,OutdoorPoint(context,anchor,point),Water::WaterSampleDomain::Volume);
				context.Expect(volume.reason==Water::WaterRiverReason::None&&volume.sample.wet==wet,
					"The sloped river volume must enforce top, bottom and lateral exits.");
			}
		});
		registry.Add("Water.Outdoor.CurvedRiverSamplesItsActualTrianglePlane",[](TestContext& context){
			Water::WaterRiverInput input;input.knots={{{0,0},0,2,1,1},{{5,0},0.5,3,2,1.25},{{5,5},1,2,3,1.5}};
			const auto prepared=Water::PrepareWaterRiver(input,{});
			context.Expect(prepared.Succeeded()&&prepared.river->triangles.size()==4u,"The checked bent strip must contain its actual four surface triangles.");
			for(const auto& triangle:prepared.river->triangles)
			{
				const auto& a=prepared.river->vertices[triangle.vertices[0]];
				const auto& b=prepared.river->vertices[triangle.vertices[1]];
				const auto& c=prepared.river->vertices[triangle.vertices[2]];
				const auto witness=0.2*a.positionMetres+0.3*b.positionMetres+0.5*c.positionMetres;
				const auto sampled=Water::SampleWaterRiver(*prepared.river,OutdoorPoint(context,{},witness+glm::dvec3{0,10,0}));
				context.Expect(sampled.reason==Water::WaterRiverReason::None&&sampled.sample.wet,"Every declared triangle witness must sample wet.");
				auto expectedNormal=glm::normalize(glm::cross(b.positionMetres-a.positionMetres,c.positionMetres-a.positionMetres));
				if(expectedNormal.y<0)expectedNormal=-expectedNormal;
				context.Expect(std::abs(OutdoorHeight(context,sampled.sample.surfacePosition,{})-witness.y)<1e-10
					&&glm::length(sampled.sample.normal-expectedNormal)<1e-10,
					"A curved river query must match the actual triangle's barycentric height and independently derived plane normal.");
			}
		});
		registry.Add("Water.Outdoor.ShoreDepthPreservesAuthoredLinearFieldAndGradient",[](TestContext& context){
			Water::WaterShoreDepthInput input;input.identity.assetId[0]=9u;input.identity.generation=1u;
			input.origin={{1024000,0,-1024000},{128.125,20,-128.125}};
			input.width=input.height=3u;input.sampleSpacingMetres={2.0,3.0};
			for(unsigned z=0;z<3;++z)for(unsigned x=0;x<3;++x)input.depthMetres.push_back(10.0+0.5*(2.0*x)-0.25*(3.0*z));
			const auto prepared=Water::PrepareWaterShoreDepth(input);
			context.Expect(prepared.Succeeded(),"Finite positive canonical shoreline depth must prepare.");
			const auto sample=Water::SampleWaterShoreDepth(prepared.field.get(),OutdoorPoint(context,input.origin,{1.25,10,2.25}),2.0);
			context.Expect(sample.reason==Water::WaterDepthReason::None&&sample.source==Water::WaterDepthSource::Authored
				&&sample.diagnostic==Water::WaterDepthDiagnostic::None&&sample.resource==input.identity
				&&std::abs(sample.depthMetres-10.0625)<1e-12&&glm::length(sample.gradient-glm::dvec2{0.5,-0.25})<1e-12,
				"Depth and its world-XZ derivative must come from the same actual retained authored field, not fallback.");
		});
		registry.Add("Water.Outdoor.MissingDepthIsExplicitAndZeroDepthRemainsZero",[](TestContext& context){
			Water::WaterShoreDepthInput input;input.identity.assetId[0]=9u;input.identity.generation=1u;
			input.width=input.height=2u;input.depthMetres={0,0,0,0};
			const auto zero=Water::PrepareWaterShoreDepth(input);context.Expect(zero.Succeeded(),"Authored shoreline zero depth must remain a valid physical input.");
			const auto actual=Water::SampleWaterShoreDepth(zero.field.get(),{},3.0);
			context.Expect(actual.source==Water::WaterDepthSource::Authored&&actual.depthMetres==0.0,
				"The depth sampler must not clamp shoreline zero to fabricated positive wave depth.");
			const auto missing=Water::SampleWaterShoreDepth(nullptr,{},3.0);
			context.Expect(missing.reason==Water::WaterDepthReason::None&&missing.source==Water::WaterDepthSource::UniformFallback
				&&missing.diagnostic==Water::WaterDepthDiagnostic::MissingInput&&missing.depthMetres==3.0&&missing.gradient==glm::dvec2(0),
				"Missing depth must explicitly identify the supplied uniform fallback.");
			input.valid={1,0,1,1};const auto partial=Water::PrepareWaterShoreDepth(input);
			context.Expect(partial.Succeeded(),"A partial field must retain explicit no-data validity.");
			const auto noData=Water::SampleWaterShoreDepth(partial.field.get(),{},3.0);
			context.Expect(noData.source==Water::WaterDepthSource::UniformFallback&&noData.diagnostic==Water::WaterDepthDiagnostic::MissingSamples,
				"Incomplete derivative stencils must not claim authored depth or an invented slope.");
			const auto outside=Water::SampleWaterShoreDepth(zero.field.get(),{{},{10,0,0}},3.0);
			context.Expect(outside.diagnostic==Water::WaterDepthDiagnostic::OutsideCoverage,"Outside coverage fallback requires its actual diagnostic.");
			input.valid.clear();input.depthMetres[0]=-1.0;
			const auto invalid=Water::PrepareWaterShoreDepth(input);
			context.Expect(!invalid.Succeeded()&&!invalid.field,"Malformed negative depth must fail rather than be mislabeled missing data.");
		});
		registry.Add("Water.Outdoor.OceanDryRingAndLakePriorityShareCanonicalAuthority", [](TestContext& context) {
			const Scene::WorldPosition origin{{1000000,0,-1000000},{32767.125,4.0,-128.125}};
			Water::WaterPreparedBody oceanSource;
			oceanSource.identity.objectId[0] = 1;
			oceanSource.identity.sceneGeneration = oceanSource.identity.objectGeneration = oceanSource.identity.authoredRevision = 1;
			oceanSource.componentGeneration = oceanSource.transformRevision = 1;
			oceanSource.priority = 10;
			Water::WaterOutdoorAuthoredInput oceanInput;
			oceanInput.preset = Water::WaterPreset::Ocean;
			oceanInput.boundary.bottomDepthMetres = 80.0;
			oceanInput.oceanExclusions = {{{{-4,-4},{4,-4},{4,4},{-4,4}}}};
			const auto ocean = Water::PrepareWaterOutdoorBody(oceanSource, oceanInput, origin);
			context.Expect(ocean.Succeeded() && !ocean.body->boundary && !ocean.body->outdoor->hasFiniteBounds,
				"An Ocean retains a real dry ring without creating a finite sea rectangle.");

			auto lakeSource = oceanSource;
			lakeSource.identity.objectId[0] = 2;
			lakeSource.priority = 1;
			Water::WaterOutdoorAuthoredInput lakeInput;
			// A Lake requires an authored shoreline ring. A Pool alone can derive its footprint from dimensions.
			lakeInput.boundary.outer.vertices = {{-10,-10},{10,-10},{10,10},{-10,10}};
			lakeInput.boundary.bottomDepthMetres = 2.0;
			const auto lake = Water::PrepareWaterOutdoorBody(lakeSource, lakeInput, origin);
			context.Expect(lake.Succeeded(), "The lower-priority Lake shares the Ocean's exact canonical origin.");
			Water::WaterSurfaceState state;
			state.sceneGeneration = state.publicationRevision = 1;
			state.time = {3,4,4.0/60.0};
			state.bodies = {ocean.body,lake.body};
			for (const auto [x, bodyId] : std::array<std::pair<double, std::uint8_t>, 3>{{{0,2},{8,1},{1000000,1}}})
			{
				const auto point = OutdoorPoint(context, origin, {x,0,0});
				auto alias = point;
				--alias.cell.z;
				alias.offsetMetres.z += Scene::kWorldCellEdgeMetres;
				const auto first = Water::SampleWaterSurface(state, point);
				const auto second = Water::SampleWaterSurface(state, alias);
				context.Expect(first.Succeeded() && second.Succeeded() && first.sample && second.sample
					&& first.sample->identity.objectId[0] == bodyId && second.sample->identity == first.sample->identity
					&& second.sample->surfacePosition == first.sample->surfacePosition,
					"Cutout, priority, and unbounded open sea must survive an equivalent world-coordinate rebase.");
			}
		});
		registry.Add("Water.Outdoor.ShoreDepthAssetRequiresTheRegisteredOwner", [](TestContext& context) {
			const auto assetId = ParseUUID("e5100000000000000000000000000001");
			context.Expect(assetId.has_value(), "The test depth asset needs a valid authored UUID.");
			constexpr std::string_view bytes = R"({
				"schemaVersion": 1,
				"assetId": "e5100000000000000000000000000001",
				"width": 2, "height": 2,
				"origin": { "cell": {"x":"0","y":"0","z":"0"}, "offsetMetres":[0,0,0] },
				"sampleSpacingMetres":[1,1],
				"depthMetres":[1.0,2.0,3.5,null]
			})";
			const Water::WaterResourceIdentity owner{*assetId, 17};
			const auto decoded = Water::DecodeWaterShoreDepthAsset(bytes, owner);
			context.Expect(decoded.input && decoded.input->identity == owner
				&& decoded.status == Water::WaterShoreDepthAssetStatus::Decoded,
				"The typed resource must retain the actual UUID and registry generation.");
			const auto prepared = Water::PrepareWaterShoreDepth(*decoded.input);
			context.Expect(prepared.Succeeded() && prepared.field->maximumCoveredDepthMetres == 3.5,
				"The prepared optical depth bound comes from actual covered samples.");
			auto foreign = owner;
			foreign.assetId[0] ^= 1;
			const auto rejected = Water::DecodeWaterShoreDepthAsset(bytes, foreign);
			context.Expect(!rejected.input && rejected.status == Water::WaterShoreDepthAssetStatus::InvalidOwner,
				"An unrelated registry entry cannot decode or publish this field.");
		});

	}
}
