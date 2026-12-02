// WaterGraphicsSettingsTests.cpp - actual CPU settings ownership and graph plans.
// Controlled completion events exercise owner behavior; none is a GPU success,
// rendered-output observation, managed VM execution or installed native receipt.
#include "Tests/Editor/TestHarness.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsController.h"
#include "Renderer/GraphicsSettings/GameViewGraphicsSettings.h"
#include "Renderer/Graph/RenderGraph.h"
#include "Renderer/Frame/WaterViewPreparation.h"
#include "Water/WaterBoundary.h"
#include <algorithm>
#include <array>

namespace TerraEngine::EditorTests
{
	namespace
	{
		using namespace Renderer::GraphicsSettings;
		const GraphicsValue* Field(const std::shared_ptr<const GraphicsSettingsSnapshot>& snapshot,GraphicsSettingId id)
		{
			if(!snapshot)return nullptr;
			const auto found=std::find_if(snapshot->values.begin(),snapshot->values.end(),[&](const auto& value){return value.id==id;});
			return found==snapshot->values.end()?nullptr:&found->value;
		}
		struct WaterGraphicsFixture
		{
			TestContext& test;
			GraphicsSettingsController canonical;
			GameViewGraphicsSettingsOwner preview;
			std::shared_ptr<std::vector<GraphicsSettingDescriptor>> descriptors=std::make_shared<std::vector<GraphicsSettingDescriptor>>();
			std::array<GraphicsTarget,2> targets{};
			GraphicsPreparationContext native;
			GameViewGraphicsContext context;
			std::shared_ptr<const Water::WaterSurfaceState> water;
			explicit WaterGraphicsFixture(TestContext& assertions):test(assertions)
			{
				GraphicsSettingDescriptor aa;aa.id=GraphicsSettingId::AntiAliasingMode;aa.valueKind=GraphicsValueKind::Unsigned32;
				aa.defaultValue=std::uint32_t{0};aa.options={std::uint32_t{0},std::uint32_t{1},std::uint32_t{3}};
				aa.available=aa.gameScope=aa.cameraScope=true;aa.activation=GraphicsActivation::Rebuild;descriptors->push_back(aa);
				GraphicsSettingDescriptor exposure;exposure.id=GraphicsSettingId::FixedExposureCompensation;exposure.valueKind=GraphicsValueKind::Scalar;
				exposure.defaultValue=0.0f;exposure.minimum=-8.0f;exposure.maximum=8.0f;
				exposure.available=exposure.gameScope=exposure.cameraScope=true;exposure.activation=GraphicsActivation::Rebuild;descriptors->push_back(exposure);
				targets[1].scope=GraphicsScope::Camera;GraphicsCameraTarget camera;camera.cameraId[0]=31u;
				camera.sceneGeneration=camera.objectLifetimeGeneration=camera.componentGeneration=camera.bindingGeneration=1u;
				targets[1].camera=camera;targets[1].view=GraphicsViewIdentity{RenderViewType::Game,2u,1u,RenderOutputKind::GameView};
				native.lifecycle={1u,2u,3u,4u};native.descriptors=*descriptors;native.validTargets=targets;native.frameId=10u;canonical.Invalidate(native);
				context.projectGeneration=1u;context.lifecycle=native.lifecycle;context.target=targets[1];context.descriptors=descriptors;
				context.outputWidth=640u;context.outputHeight=360u;context.frameId=10u;
				RefreshBase();preview.Capture(context);
				if(const auto initial=preview.Prepare())Complete(*initial,true);
				test.Expect(preview.Read()->effective!=nullptr,"A copied camera context must acquire an effective CPU preview root after controlled completion.");
				Water::WaterBoundaryInput input;input.poolSizeMetres={0.5,0.5};const auto boundary=Water::PrepareWaterBoundary(input,{});
				test.Expect(boundary.Succeeded(),"The original visible pool fixture must prepare actual checked geometry.");
				auto body=std::make_shared<Water::WaterPreparedBody>();body->identity.objectId[0]=1u;
				body->identity.sceneGeneration=body->identity.objectGeneration=body->identity.authoredRevision=1u;
				body->componentGeneration=body->transformRevision=1u;body->boundary=boundary.boundary;
				auto state=std::make_shared<Water::WaterSurfaceState>();state->sceneGeneration=state->publicationRevision=1u;
				state->time={9u,30u,0.5};state->bodies={body};water=state;
			}
			void RefreshBase()
			{
				auto base=std::make_shared<GraphicsSettingsSnapshot>(*canonical.Snapshot());base->target=targets[1];
				base->outputWidth=base->internalWidth=640u;base->outputHeight=base->internalHeight=360u;base->sampleCount=1u;
				context.base=std::move(base);
			}
			GameViewGraphicsCandidate Start(std::vector<GraphicsSettingValue> patches)
			{
				GameViewGraphicsRequest request;request.projectGeneration=context.projectGeneration;request.expectedRevision=preview.Read()->revision;
				request.lifecycle=context.lifecycle;request.target=context.target;request.patches=std::move(patches);
				const auto receipt=preview.Enqueue(std::move(request));preview.Capture(context);const auto candidate=preview.Prepare();
				test.Expect(candidate&&candidate->requestId==receipt.requestId,"A valid preview patch must stage its exact real owner candidate.");return *candidate;
			}
			void Complete(const GameViewGraphicsCandidate& candidate,bool success)
			{
				// CPU state-machine event only; the installed native owner must prove
				// actual target preparation separately before calling this in product.
				preview.Complete({candidate.candidateId,success,context.lifecycle.backendResourceGeneration,
					++context.frameId,success?GraphicsRequestReason::None:GraphicsRequestReason::PreparationFailed,{}});
				preview.Capture(context);
			}
			std::vector<Renderer::RenderPassNode> Plan(const std::shared_ptr<const GraphicsSettingsSnapshot>& settings,
				RenderOutputKind kind=RenderOutputKind::GameView,RenderViewType type=RenderViewType::Game)
			{
				Renderer::RenderReferenceFrame frame;frame.frameId=1u;frame.viewId=2u;frame.outputId=2u;
				frame.originGeneration=frame.spatialGeneration=frame.residencyGeneration=1u;
				const auto patches=Renderer::PrepareWaterViewPatches(*water,frame,glm::mat4(1.0f),{640u,360u});
				test.Expect(!patches.empty(),"The actual view selector must independently identify visible Water.");
				Renderer::RenderFrameSnapshot snapshot;snapshot.waterPublication.current=water;
				Renderer::RenderFrameViewRequest view{kind,type,{640u,360u},2u};snapshot.viewRequests.push_back(view);
				auto passes=Renderer::BuildDefaultRenderPasses(snapshot,{});
				Renderer::AppendPostProcessRenderPasses(passes,view,Renderer::BuildPostProcessGraphSettings(*settings),!patches.empty());
				test.Expect(Renderer::ValidateRenderGraph(passes).valid,"The real Water-demand graph plan must retain legal dependency ownership.");return passes;
			}
			std::shared_ptr<const GameViewManagedReconciliation> ManagedAAOff()
			{
				GraphicsSettingsRequest request;request.lifecycle=native.lifecycle;request.baseRevision=canonical.Snapshot()->revision;
				request.patches={{GraphicsSettingId::AntiAliasingMode,std::uint32_t{0}}};
				request.provenance.origin=GraphicsRequestOrigin::ManagedGameplay;request.provenance.source=GraphicsRequestSource::TypedRequest;
				const auto queued=canonical.Enqueue(request);const auto candidate=canonical.Prepare(native);
				test.Expect(candidate&&candidate->requestId==queued.requestId,"The actual canonical controller must prepare the managed-origin command.");
				const auto receipt=canonical.Publish(*candidate,native,true,0u,GraphicsRequestReason::PreparationFailed,{},GraphicsResourceQualification::DeferredWithoutConsumers);
				test.Expect(receipt.state==GraphicsRequestState::Applied&&canonical.Snapshot()->acceptedIntent,
					"Accepted managed precedence must originate in a genuine controller publication, with no forged GPU certificate.");
				RefreshBase();GameViewManagedReconciliationInput input;input.context=context;input.intent=canonical.Snapshot()->acceptedIntent;
				input.affectedInheritedSettings={GraphicsSettingId::AntiAliasingMode};const auto staged=preview.StageManaged(input);
				test.Expect(staged.candidate&&staged.reason==GraphicsRequestReason::None,"The real preview owner must stage accepted managed reconciliation.");return staged.candidate;
			}
		};
		bool HasWater(const std::vector<Renderer::RenderPassNode>& passes)
		{
			return std::any_of(passes.begin(),passes.end(),[](const auto& pass){return pass.postProcessKind==Renderer::PostProcessPassKind::WaterSurface;});
		}
	}
	void RegisterWaterGraphicsSettingsTests(TestRegistry& registry)
	{
		registry.Add("Water.Graphics.PreviewOffDoesNotDisableVisibleWaterDemand",[](TestContext& test){
			WaterGraphicsFixture fixture(test);const auto water=fixture.water;
			const auto candidate=fixture.Start({{GraphicsSettingId::AntiAliasingMode,std::uint32_t{0}}});fixture.Complete(candidate,true);
			const auto effective=fixture.preview.Read()->effective;
			test.Expect(std::get<std::uint32_t>(*Field(effective,GraphicsSettingId::AntiAliasingMode))==0u&&HasWater(fixture.Plan(effective)),
				"Explicit Game preview Off controls AA; independently visible Water must still stage its camera pass.");
			test.Expect(fixture.water==water&&water->time.tick==30u&&water->time.epoch==9u,
				"Preparing graphics plans must not restart the independent Water timeline.");
		});
		registry.Add("Water.Graphics.AcceptedManagedWriteKeepsUntouchedCompatiblePreview",[](TestContext& test){
			WaterGraphicsFixture fixture(test);auto candidate=fixture.Start({{GraphicsSettingId::AntiAliasingMode,std::uint32_t{1}},
				{GraphicsSettingId::FixedExposureCompensation,1.5f}});fixture.Complete(candidate,true);
			const auto prior=fixture.preview.Read();const auto staged=fixture.ManagedAAOff();
			test.Expect(!fixture.preview.CommitManaged(staged)&&fixture.preview.Read()==prior,"Unqualified reconciliation must leave the accepted displayed root untouched.");
			const auto qualified=fixture.preview.QualifyManaged(staged,fixture.context.lifecycle.backendResourceGeneration,++fixture.context.frameId);
			test.Expect(qualified.candidate&&fixture.preview.CanCommitManaged(qualified.candidate)&&fixture.preview.CommitManaged(qualified.candidate),
				"Only the actual qualified protected owner transition may reconcile the accepted C# intent.");
			const auto after=fixture.preview.Read();
			test.Expect(std::get<std::uint32_t>(*Field(after->effective,GraphicsSettingId::AntiAliasingMode))==0u
				&&std::get<float>(*Field(after->effective,GraphicsSettingId::FixedExposureCompensation))==1.5f,
				"Accepted C# AA precedence must preserve a compatible untouched exposure override.");
			const auto source=std::find_if(after->sources.begin(),after->sources.end(),[](const auto& field){return field.id==GraphicsSettingId::AntiAliasingMode;});
			test.Expect(source!=after->sources.end()&&source->source==GameViewGraphicsSource::ManagedGameplay
				&&source->intent==fixture.canonical.Snapshot()->acceptedIntent&&HasWater(fixture.Plan(after->effective)),
				"Accepted source identity and Water-demand planning must follow the same effective root.");
		});
		registry.Add("Water.Graphics.RejectedPreparationPreservesPriorUsablePlan",[](TestContext& test){
			WaterGraphicsFixture fixture(test);const auto prior=fixture.preview.Read()->effective;const auto before=fixture.Plan(prior);
			const auto candidate=fixture.Start({{GraphicsSettingId::AntiAliasingMode,std::uint32_t{1}}});fixture.Complete(candidate,false);
			const auto after=fixture.preview.Read();const auto receipt=fixture.preview.ReadReceipt(candidate.requestId);
			test.Expect(after->effective==prior&&receipt&&receipt->state==GraphicsRequestState::Rejected
				&&receipt->reason==GraphicsRequestReason::PreparationFailed&&HasWater(before)&&HasWater(fixture.Plan(after->effective)),
				"A rejected backend preparation event must preserve the prior effective root and valid Water graph plan.");
		});
		registry.Add("Water.Graphics.GamePreviewCannotMutateSceneViewSnapshot",[](TestContext& test){
			WaterGraphicsFixture fixture(test);auto scene=std::make_shared<GraphicsSettingsSnapshot>(*fixture.context.base);
			scene->values={{GraphicsSettingId::AntiAliasingMode,std::uint32_t{3}},{GraphicsSettingId::FixedExposureCompensation,0.0f}};
			Renderer::RenderFrameSnapshot sealed;sealed.waterPublication.current=fixture.water;sealed.sceneGraphicsSettings=scene;
			Renderer::RenderFrameViewRequest view{RenderOutputKind::SceneView,RenderViewType::Scene,{640u,360u},1u};
			const auto prior=Renderer::SelectGraphicsSettingsForView(sealed,view);
			const auto candidate=fixture.Start({{GraphicsSettingId::AntiAliasingMode,std::uint32_t{1}}});fixture.Complete(candidate,true);
			sealed.gameViewGraphicsSettings=fixture.preview.Read()->effective;
			const auto after=Renderer::SelectGraphicsSettingsForView(sealed,view);
			test.Expect(after==prior&&std::get<std::uint32_t>(*Field(after,GraphicsSettingId::AntiAliasingMode))==3u
				&&HasWater(fixture.Plan(after,RenderOutputKind::SceneView,RenderViewType::Scene)),
				"Game preview publication must leave the exact immutable Scene snapshot and independent Water-demand plan intact.");
		});
	}
}
