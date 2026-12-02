// WaterTemporalTests.cpp - CPU provenance contracts only. No GPU images,
// submitted commands, vacated-pixel mask or native quality claim are simulated.
#include "TestHarness.h"
#include "Renderer/RHI/Vulkan/VulkanWaterPass.h"
#include "Renderer/RHI/Vulkan/VulkanPostProcessHistory.h"
#include "Renderer/RHI/Vulkan/WaterHistoryCoverage.h"
#include "Renderer/Graph/RenderFramePublication.h"
#include "Water/WaterBoundary.h"
#include "Water/WaterWaveEffectsPublication.h"
#include <algorithm>
#include <bit>
#include <stdexcept>
#include <array>

namespace TerraEngine::Tests
{
	namespace
	{
		using namespace Renderer::Vulkan;
		std::shared_ptr<const Water::WaterPreparedBody> TemporalBody()
		{
			static const auto retained=[] {
				const auto prepared=Water::PrepareWaterBoundary({},{});
				if(!prepared.Succeeded())throw std::runtime_error("Real temporal fixture boundary preparation failed.");
				auto body=std::make_shared<Water::WaterPreparedBody>();body->identity.objectId[0]=1u;
				body->identity.sceneGeneration=body->identity.objectGeneration=body->identity.authoredRevision=1u;
				body->componentGeneration=body->transformRevision=1u;body->boundary=prepared.boundary;return body;
			}();return retained;
		}
		std::shared_ptr<const Water::WaterSurfaceState> TemporalWater(std::uint64_t revision,std::uint64_t tick)
		{
			auto state=std::make_shared<Water::WaterSurfaceState>();state->sceneGeneration=1u;
			state->publicationRevision=revision;state->time={7u,tick,double(tick)/60.0};state->bodies={TemporalBody()};return state;
		}
		WaterUploadRequest WaterRequest(std::uint64_t revision,std::uint64_t tick,std::uint64_t frame,std::uint64_t previousFrame=0u)
		{
			static const Renderer::WaterViewPatch patch{0u,glm::vec3(0.0f)};
			static const WaterAppearance appearance{{0.1f,0.2f,0.3f,0.5f},{0.0f,0.0f,0.0f,1.33f}};
			WaterUploadRequest request;request.publication.current=TemporalWater(revision,tick);
			request.token={frame,2u,3u,4u,5u,revision,7u,tick,0u};request.patches={&patch,1u};request.appearance={&appearance,1u};
			request.identityMode=WaterIdentityMode::ColorOnlyUnselectable;request.view.extents={640u,360u,640u,360u};
			request.view.recordingTokens={std::uint32_t(frame),std::uint32_t(frame>>32u),std::uint32_t(previousFrame),std::uint32_t(previousFrame>>32u)};
			request.view.state[0]=previousFrame?1u:0u;
			for(unsigned i:{0u,5u,10u,15u})request.view.currentRasterViewProjection[i]=request.view.previousRasterViewProjection[i]=request.view.inverseCurrentRasterViewProjection[i]=1.0f;
			return request;
		}
		std::shared_ptr<const WaterSurfaceUpload> RealUpload(const WaterUploadRequest& request)
		{
			std::string reason;const auto upload=PrepareWaterSurfaceUpload(request,reason);
			if(!upload)throw std::runtime_error("Actual detached Water upload failed: "+reason);return upload;
		}
		WaterSurfaceUpload PriorWaterUpload() { return *RealUpload(WaterRequest(10u,100u,10u)); }
		WaterUploadRequest NextWaterUpload()
		{
			auto next=WaterRequest(14u,104u,14u,10u);next.publication.previous=TemporalWater(13u,103u);return next;
		}

		struct WaterHistoryFixture
		{
			PostProcessHistory owner;
			PostProcessHistoryScope scope;
			PostProcessHistorySignature signature;
			WaterHistoryFixture()
			{
				scope.target.view=Renderer::GraphicsSettings::GraphicsViewIdentity{};
				scope.target.view->lifetimeGeneration=1u;scope.lifecycle={1u,1u,1u,1u};
				signature={320,180,640,360,97,126,83,1,2,1,1,1,1,1};
			}
			std::shared_ptr<Renderer::RenderFramePublication> Root(std::uint64_t frame)
			{
				auto root=std::make_shared<Renderer::RenderFramePublication>();root->frameId=frame;
				root->rendererSessionGeneration=scope.lifecycle.rendererSessionGeneration;
				root->backendResourceGeneration=scope.lifecycle.backendResourceGeneration;
				root->waterPublication.current=TemporalWater(frame,100u+frame);
				auto settings=std::make_shared<Renderer::GraphicsSettings::GraphicsSettingsSnapshot>();settings->lifecycle=scope.lifecycle;
				Renderer::RenderViewPresentationInput view;view.graphicsView=scope.target.view;view.graphicsCamera=scope.target.camera;
				view.graphicsSettings=std::move(settings);view.output.kind=scope.target.view->outputKind;
				view.output.diagnosticsView=scope.target.view->viewType;view.output.outputId=scope.target.view->outputId;
				view.output.targetSize={signature.outputWidth,signature.outputHeight};root->presentationInputs.push_back(std::move(view));return root;
			}
			auto Record(std::uint64_t token,std::uint64_t frame)
			{return owner.Record(token,scope,signature,Root(frame),0u,frame,0u);}
		};
	}
	void RegisterWaterTemporalTests(TestRegistry& registry)
	{
		registry.Add("Water.Temporal.CpuLocalFoamKeepsSurfaceAndExactCoverageCells", [](TestContext& context) {
			auto request = WaterRequest(2, 2, 2);
			const auto baseline = RealUpload(request);
			const auto& body = request.publication.current->bodies.front();
			const Water::WaterTime previousTime{7, 1, 1.0 / 60.0};
			Water::FoamWetMask mask;
			mask.body = body->identity;
			mask.revision = 1;
			mask.origin.offsetMetres = {-.2, 0, -.2};
			mask.width = mask.height = 2;
			mask.wet = {1, 0, 1, 1};
			mask.rightOpen = mask.upOpen = {0, 0, 0, 0};
			mask.attenuation = {1, 1, 1, 1};
			mask.presentationAttenuation = {.5, 1, 1, 1};
			const auto previous = Water::CreateWaterFoamField(mask, previousTime);
			context.Expect(previous.Succeeded(), "Foam must retain a validated copy of the actual grid.");
			if (!previous.Succeeded()) return;
			const std::array deposits{
				Water::FoamDeposit{1, 1, 0, Water::FoamDepositKind::Crest, .5},
				Water::FoamDeposit{1, 2, 0, Water::FoamDepositKind::Interaction, .5}};
			const std::array<glm::dvec2, 4> current{};
			Water::FoamSettings settings;
			settings.decayPerSecond = 0;
			const auto advanced = Water::AdvanceWaterFoam(previous.value, body->identity, mask.revision,
				request.publication.current->time, current, deposits, settings);
			context.Expect(advanced.Succeeded(), "Detached foam transport must publish an exact source field.");
			if (!advanced.Succeeded()) return;
			auto domain = std::make_shared<Water::WaterFoamDomain>();
			domain->body = body;
			domain->mask = std::make_shared<const Water::FoamWetMask>(mask);
			domain->sourceLocal = true;
			auto logical = std::make_shared<Water::WaterFoamLogicalState>();
			logical->domain = domain;
			logical->publication = request.publication.current;
			logical->current = advanced.value->current;
			auto effects = std::make_shared<Water::WaveEffectsPublication>();
			effects->currentWater = request.publication.current;
			auto& row = effects->bodies.emplace_back();
			row.body = body;
			row.gate = Water::WaveEffectsBodyGate::Prepared;
			row.foamEnabled = true;
			row.domain = domain;
			row.foam = logical;
			request.publication.effects = effects;
			const auto rendered = RealUpload(request);
			const auto& words = rendered->foamGridWords;
			context.Expect(words.size() == 10 && words[0] == 4 && words[4] == 2 && words[5] == 2
				&& std::bit_cast<float>(words[6]) == .375f && std::bit_cast<float>(words[7]) == 0,
				"Color and history share one copied row-major field with exact optical attenuation and dry-cell zero.");
			context.Expect(rendered->triangles.size() == baseline->triangles.size()
				&& rendered->vertices.size() == baseline->vertices.size(), "Local optical detail does not alter physical topology.");
			for (std::size_t i = 0; i < std::min(rendered->vertices.size(), baseline->vertices.size()); ++i)
				context.Expect(rendered->vertices[i].currentPosition == baseline->vertices[i].currentPosition
					&& rendered->vertices[i].currentSurface[3] == 3.0f,
					"Only the optical source selector changes on the retained surface corners.");
		});
		registry.Add("Water.Temporal.CpuVacatedNonzeroSampleBlocksFourSampleHistory", [](TestContext& context) {
			const auto water = std::uint32_t(WaterTransientClass::Surface);
			// Sample zero still sees the same Water. Sample two was covered
			// in the accepted predecessor and is now foreground/background.
			const auto decision = ResolveWaterHistoryCoverage(water | (5u << 4u) | 1u, 4u);
			context.Expect(decision.valid && decision.blockHistory && decision.persistInvalidDepth
				&& (decision.bits & kWaterCoverageVacated) != 0
				&& (decision.bits & kWaterCoverageMixed) != 0
				&& (decision.bits & 255u) == ((5u << 4u) | 1u),
				"The coverage union rejects history without rewriting physical sample-zero ownership.");
			const auto vanished = ResolveWaterHistoryCoverage(water | (1u << 4u), 1u);
			context.Expect(vanished.valid && vanished.persistInvalidDepth
				&& (vanished.bits & kWaterCoverageVacated) != 0,
				"The previous accepted Water footprint protects vacated single-sample pixels.");
		});
		registry.Add("Water.Temporal.CpuDryAndMalformedCoverageSeparateHistoryOutcomes", [](TestContext& context) {
			const auto dry = ResolveWaterHistoryCoverage(0, 4);
			const auto splash = ResolveWaterHistoryCoverage(std::uint32_t(WaterTransientClass::Splash) | 15u | (15u << 4u), 4);
			const auto impossibleLane = ResolveWaterHistoryCoverage(std::uint32_t(WaterTransientClass::Surface) | 2u, 1u);
			context.Expect(dry.valid && dry.bits == 0 && !dry.blockHistory,
				"Dry pixels leave ordinary camera history eligible.");
			context.Expect(splash.valid && splash.blockHistory && splash.persistInvalidDepth,
				"A transient remains reactive even if its four visibility lanes stay covered.");
			context.Expect(!impossibleLane.valid && impossibleLane.blockHistory
				&& (impossibleLane.bits & kWaterCoverageInvalid) != 0,
				"An impossible physical sample lane fails closed instead of granting history.");
		});
		registry.Add("Water.Temporal.CpuPairUsesRenderedPredecessorNotLogicalTick",[](TestContext& context){
			const auto prior=PriorWaterUpload();auto next=NextWaterUpload();
			context.Expect(PairWaterPreviousAccepted(prior,10u,next),"The CPU pair gate must accept an exact supplied native predecessor tuple.");
			context.Expect(next.previousRenderedWater==prior.publication.current&&next.previousAcceptedNativeFrameId==10u
				&&next.previousRenderedWater!=next.publication.previous&&next.previousRenderedRows.size()==1u
				&&next.previousRenderedRows.front().body==prior.renderedRows.front().body,
				"Skipped rendered frames must retain the actually supplied predecessor, not the latest simulation previous tick.");
			auto wrong=NextWaterUpload();context.Expect(!PairWaterPreviousAccepted(prior,13u,wrong),
				"The logical previous tick cannot impersonate a native accepted frame ID.");
		});
		registry.Add("Water.Temporal.CpuPairRejectsIncompatibleViewLifetime",[](TestContext& context){
			const auto prior=PriorWaterUpload();
			for(unsigned mismatch=0u;mismatch<8u;++mismatch)
			{
				auto next=NextWaterUpload();
				switch(mismatch)
				{
				case 0:++next.token.rendererGeneration;break;
				case 1:++next.token.backendGeneration;break;
				case 2:++next.token.viewId;break;
				case 3:++next.token.targetGeneration;break;
				case 4:++next.token.waterEpoch;break;
				case 5:++next.previousReference.cell.x;break;
				case 6:next.token.frameId=prior.token.frameId;break;
				case 7:next.token.waterTick=prior.token.waterTick-1u;break;
				}
				context.Expect(!PairWaterPreviousAccepted(prior,10u,next)&&!next.previousRenderedWater
					&&next.previousAcceptedNativeFrameId==0u,
					"An incompatible source/target/phase tuple must not publish a previous Water owner.");
			}
		});
		registry.Add("Water.Temporal.CpuLogicalOnlyPreviousCannotGrantObjectMotion",[](TestContext& context){
			const auto prior=PriorWaterUpload();auto logical=NextWaterUpload();
			logical.previousRenderedWater=prior.publication.current;logical.previousAcceptedNativeFrameId=10u;
			const auto unproven=RealUpload(logical);
			context.Expect(!unproven->vertices.empty()&&std::all_of(unproven->vertices.begin(),unproven->vertices.end(),[](const auto& vertex){return vertex.previousPosition[3]==0.0f;}),
				"A logical previous surface without actual rendered-row owners must not grant previous object motion.");
			auto paired=NextWaterUpload();context.Expect(PairWaterPreviousAccepted(prior,10u,paired),"Actual supplied accepted row evidence must pair.");
			const auto proven=RealUpload(paired);
			context.Expect(std::all_of(proven->vertices.begin(),proven->vertices.end(),[](const auto& vertex){return vertex.previousPosition[3]==1.0f;}),
				"The same compatible actual flat rendered row must produce valid previous motion, distinguishing the evidence gate.");
		});
		registry.Add("Water.Temporal.CpuMalformedPositiveRowsRejectAtomically",[](TestContext& context){
			const auto original=PriorWaterUpload();
			for(bool rendered:{false,true})
			{
				auto broken=original;if(rendered)broken.renderedRows.clear();else broken.preparedBodyRows.clear();
				auto next=NextWaterUpload();
				context.Expect(!PairWaterPreviousAccepted(broken,10u,next)&&!next.previousRenderedWater
					&&next.previousRenderedRows.empty()&&next.previousAcceptedNativeFrameId==0u,
					"Mismatched actual positive GPU/prepared/rendered row counts must reject without partial previous ownership.");
			}
			context.Expect(original.renderedRows.size()==1u&&original.preparedBodyRows.size()==1u,
				"Rejected pair copies must not mutate the retained actual upload owners.");
		});
		registry.Add("Water.Temporal.CpuActuallyHiddenBodyHasNoPreviousObjectMotion",[](TestContext& context){
			auto hiddenRequest=WaterRequest(10u,100u,10u);hiddenRequest.patches={};hiddenRequest.appearance={};
			const auto actualEmpty=RealUpload(hiddenRequest);auto next=NextWaterUpload();
			context.Expect(actualEmpty->renderedRows.empty()&&PairWaterPreviousAccepted(*actualEmpty,10u,next),
				"A genuine empty actual view remains a legal accepted predecessor, without fabricated per-body rows.");
			const auto reappeared=RealUpload(next);
			context.Expect(!reappeared->vertices.empty()&&std::all_of(reappeared->vertices.begin(),reappeared->vertices.end(),[](const auto& vertex){return vertex.previousPosition[3]==0.0f;}),
				"A body merely present in the old simulation but absent from its actual draw rows has no previous object motion.");
		});

		registry.Add("Water.Temporal.CpuHistoryRetainsWaterUntilExactCompletion",[](TestContext& context){
			WaterHistoryFixture fixture;auto first=fixture.Record(1u,1u);
			context.Expect(first&&fixture.owner.Accept(1u),"The existing CPU history owner must accept the explicitly controlled success event.");
			std::weak_ptr<const Water::WaterSurfaceState> retained=first->current->publication->waterPublication.current;
			first.reset();fixture.owner.Retire(fixture.scope);
			context.Expect(!retained.expired(),"Retiring lookup must not release an unfenced Water frame borrower.");
			fixture.owner.Complete(0u,4u);
			context.Expect(!fixture.owner.AttachCompletion(1u,0u,4u),"An already completed epoch cannot certify a later unfenced use.");
			context.Expect(fixture.owner.AttachCompletion(1u,0u,5u),"The exact newly armed epoch can bind the retained CPU submission record.");
			fixture.owner.Complete(1u,50u);context.Expect(!retained.expired(),"Another frame slot cannot release the Water predecessor.");
			fixture.owner.Complete(0u,5u);context.Expect(retained.expired(),"Only the exact completed borrower may release the retired Water root.");
		});
		registry.Add("Water.Temporal.CpuOddResizeAndRebaseResetViewHistory",[](TestContext& context){
			for(bool rebase:{false,true})
			{
				WaterHistoryFixture fixture;auto first=fixture.Record(1u,1u);
				context.Expect(first&&fixture.owner.Accept(1u),"The CPU baseline must have a qualified predecessor.");
				if(rebase){++fixture.signature.worldOriginGeneration;++fixture.signature.worldOriginCell.x;}
				else {fixture.signature.outputWidth=641u;fixture.signature.outputHeight=361u;}
				auto next=fixture.Record(2u,2u);
				context.Expect(next&&!next->previous,"An odd output extent or origin-generation discontinuity must reject old view history.");
				context.Expect(first->current->publication->waterPublication.current->time.epoch
					==next->current->publication->waterPublication.current->time.epoch,
					"Resetting camera reconstruction must not reset the independently retained Water timeline.");
				fixture.owner.Discard(2u);
			}
		});
	}
}
