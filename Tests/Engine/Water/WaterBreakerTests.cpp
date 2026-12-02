// Exact prepared phase labels remain stable while coastal depth bends waves.
#include "TestHarness.h"
#include "Water/WaterBreakers.h"
#include "Water/WaterCrestFoam.h"
#include "Renderer/RHI/Vulkan/WaterSpillValidation.h"
#include "Water/WaterFoamLogical.h"
#include <set>
#include <algorithm>
#include <numbers>
#include <cmath>
#include <limits>
namespace TerraEngine::Tests
{
namespace
{
using namespace Water;
std::shared_ptr<const WaterPreparedBody> Coast(TestContext& c,std::optional<glm::dvec2> dry={})
{
	WaterPreparedBody source;source.identity.objectId[0]=1;source.identity.sceneGeneration=source.identity.objectGeneration=source.identity.authoredRevision=1;source.componentGeneration=source.transformRevision=1;
	auto depth=std::make_shared<WaterShoreDepthInput>();depth->identity.assetId[0]=2;depth->identity.generation=3;depth->width=101;depth->height=2;depth->sampleSpacingMetres={1,4};
	for(unsigned z=0;z<2;++z)for(unsigned x=0;x<=100;++x)depth->depthMetres.push_back(25-(25-.8)*double(x)/100);
	source.resources={depth->identity};WaterOutdoorAuthoredInput authored;authored.preset=WaterPreset::Ocean;authored.boundary.bottomDepthMetres=25;authored.shoreDepthAsset=depth->identity.assetId;
	authored.waves.still=false;authored.waves.swellEnabled=true;authored.waves.meanCurrentEnabled=false;authored.waves.referenceDepthMetres=25;authored.waves.swell={{WaveBand::Swell,1.6,.3,{std::cos(std::numbers::pi/6),.5},0}};
	if(dry)authored.oceanExclusions={{{{dry->x,-1},{dry->y,-1},{dry->y,1},{dry->x,1}}}};
	const auto result=PrepareWaterOutdoorBody(source,authored,{},depth);c.Expect(result.Succeeded(),"Use the real prepared depth, dispersion and Ocean exclusion kernels.");return result.body;
}
std::shared_ptr<const WaterSurfaceState> At(std::shared_ptr<const WaterPreparedBody> body,double seconds)
{
	auto root=std::make_shared<WaterSurfaceState>();root->sceneGeneration=1;root->publicationRevision=std::uint64_t(seconds*60)+1;root->time={1,std::uint64_t(seconds*60)+1,seconds};root->bodies={body};return root;
}
double TimeAt(const WaterPreparedBody& body,unsigned x,unsigned crest)
{
	const auto& wave=body.outdoor->waveField->swell[0];return (wave.rows[x].spatialPhase+wave.phaseRadians+2*std::numbers::pi*crest)/wave.angularFrequency;
}
std::pair<std::shared_ptr<const WaterSurfaceState>,std::shared_ptr<const WaterFoamDomain>> ProbeDomain(TestContext& c,unsigned width,unsigned height,bool cutout,bool sloped=false)
{
	// The uniform control uses a one-metre carrier to put a steep crest at
	// each cell centre at t=1. The sloped control uses longer swell so the
	// physical steepness limit leaves enough amplitude for depth breaking.
	WaterPreparedBody source;source.identity.objectId[0]=5;source.identity.sceneGeneration=source.identity.objectGeneration=source.identity.authoredRevision=1;
	source.componentGeneration=source.transformRevision=1;
	auto depth=std::make_shared<WaterShoreDepthInput>();depth->identity.assetId[0]=6;depth->identity.generation=1;
	depth->width=width+1;depth->height=height+1;depth->sampleSpacingMetres={1,1};depth->depthMetres.assign(std::size_t(width+1)*(height+1),2);
	if (sloped)
	{
		// The deep part can support steep crests, but only the narrow ramp
		// near X=200 is shallow enough for depth-limited breaking.
		for (unsigned z = 0; z <= height; ++z)
			for (unsigned x = 180; x <= width; ++x)
				depth->depthMetres[std::size_t(z) * depth->width + x] = std::max(.45, 2 - (x - 180) * .0775);
	}
	source.resources={depth->identity};WaterOutdoorAuthoredInput a;a.preset=WaterPreset::Ocean;a.boundary.bottomDepthMetres=2;a.shoreDepthAsset=depth->identity.assetId;
	const double k=2*std::numbers::pi/(sloped ? 8 : 1),omega=std::sqrt(9.80665*k*std::tanh(k*2));
	a.waves.still=false;a.waves.swellEnabled=true;a.waves.meanCurrentEnabled=false;a.waves.referenceDepthMetres=2;
	a.waves.swell={{WaveBand::Swell,omega,sloped ? .2 : .05,{1,0},std::numbers::pi+omega}};
	if(width==240)a.oceanExclusions.push_back({{{200,-1},{241,-1},{241,double(height)+1},{200,double(height)+1}}});
	if(cutout)a.oceanExclusions.push_back({{{double(width)*.35,double(height)*.2},{double(width)*.65,double(height)*.2},{double(width)*.65,double(height)*.8},{double(width)*.35,double(height)*.8}}});
	const auto prepared=PrepareWaterOutdoorBody(source,a,{},depth);c.Expect(prepared.Succeeded(),"Actual authored depth and uniform dispersion must prepare.");
	const auto root=At(prepared.body,1);const auto grid=WaterFoamShoreGrid(*prepared.body,1);c.Expect(bool(grid),"The actual ShoreDepth grid must own the domain.");
	const auto domain=PrepareWaterFoamDomain(root,prepared.body,*grid);c.Expect(domain.reason==FoamOwnerReason::None&&domain.value,"Exact wet/cutout domain must prepare without approximating its mask.");
	return {root,domain.value};
}

}
void RegisterWaterBreakerTests(TestRegistry& registry)
{
	registry.Add("Water.Breakers.SpatialProbesBreakRowMajorAliasWithinBudget",[](TestContext& c){
		const auto [root,domain]=ProbeDomain(c,240,160,false);const auto& mask=*domain->mask;
		c.Expect(std::count(mask.wet.begin(),mask.wet.end(),std::uint8_t(1))==199*160,"This exact source has the archived199x160wetstructure.");
		for(unsigned budget:{128u,256u})
		{
			WaterTime previous=root->time;--previous.tick;previous.seconds-=1.0/60;
			std::shared_ptr<const WaveCrestFoamPacket> packet,again;
			c.Expect(PrepareWaterFoamCrestSources(*domain,root,previous,budget,{},packet)==CrestFoamReason::None&&packet,"Real crest generation must succeed from spatially selected wet cells.");
			std::set<unsigned> columns,rows;std::set<std::uint64_t> ids;
			for(const auto& actor:packet->spills){const auto cell=unsigned(actor.probeId-1);c.Expect(cell<mask.wet.size()&&mask.wet[cell],"Every emitted identity belongs to a real wet cell.");columns.insert(cell%mask.width);rows.insert(cell/mask.width);ids.insert(actor.probeId);}
			c.Expect(packet->spills.size()<=budget&&ids.size()==packet->spills.size()&&columns.size()>8&&rows.size()>4&&*columns.rbegin()>=193,
				"The same bounded budget must reach both spatial axes and the actual shallow shore instead of repeating4or8columns.");
			c.Expect(PrepareWaterFoamCrestSources(*domain,root,previous,budget,{},again)==CrestFoamReason::None&&again&&again->spills==packet->spills,
				"Repeated preparation on the same immutable domain/time preserves every stable cell/actor identity.");
		}
	});
	registry.Add("Water.Breakers.SpatialProbesRespectSkewAndCutouts",[](TestContext& c){
		for(const auto dimensions:{glm::uvec2{128,16},glm::uvec2{16,128}})
		{
			const auto [root,domain]=ProbeDomain(c,dimensions.x,dimensions.y,true);WaterTime previous=root->time;--previous.tick;previous.seconds-=1.0/60;
			std::shared_ptr<const WaveCrestFoamPacket> packet;
			c.Expect(PrepareWaterFoamCrestSources(*domain,root,previous,128,{},packet)==CrestFoamReason::None&&packet&&!packet->spills.empty(),"Skewed physical domains still produce real qualified crests.");
			std::set<unsigned> coordinates;
			for(const auto& actor:packet->spills){const auto cell=unsigned(actor.probeId-1);c.Expect(domain->mask->wet[cell]!=0,"No source may be moved into a dry tile or cutout.");coordinates.insert(dimensions.x>dimensions.y?cell%dimensions.x:cell/dimensions.x);}
			c.Expect(packet->spills.size()<=128&&coordinates.size()>16,"The long spatial axis remains stratified with no budget increase.");
		}
	});
	registry.Add("Water.Breakers.NarrowShoreKeepsStableCoverageWithinSharedBudget",[](TestContext& c){
		const auto [root,domain] = ProbeDomain(c,240,160,true,true);
		if (!domain || !domain->defaultCrestProbes)
		{
			c.Expect(false, "The prepared wet domain should retain the default sampler.");
			return;
		}
		const auto& mask = *domain->mask;
		const auto& probes = *domain->defaultCrestProbes;
		std::set<std::uint64_t> ids;
		std::set<unsigned> shallowRows;
		unsigned offshore = 0;
		for (const auto& probe : probes)
		{
			const auto cell = std::uint32_t(probe.stableId - 1);
			c.Expect(cell < mask.wet.size() && mask.wet[cell], "Every retained probe belongs to an actual wet cell, including around cutouts.");
			ids.insert(probe.stableId);
			if (cell % mask.width >= 194) shallowRows.insert(cell / mask.width);
			if (cell % mask.width < 180) ++offshore;
		}
		c.Expect(probes.size() <= WaterFoamOwnerSettings{}.maximumCrestProbes && ids.size() == probes.size(),
			"Covering a shallow strip must keep the old global budget and stable unique cell IDs.");
		c.Expect(shallowRows.size() >= 16 && offshore >= 32,
			"The narrow depth-limited strip needs alongshore coverage while the open water keeps broad coverage.");

		// A separately prepared domain from a later water tick must choose
		// exactly the same source cells and positions from the immutable input.
		const auto later = At(domain->body,2);
		const auto grid = WaterFoamShoreGrid(*domain->body,1);
		const auto repeated = PrepareWaterFoamDomain(later,domain->body,*grid);
		const auto sameProbe = [](const auto& a, const auto& b) { return a.stableId == b.stableId && a.position == b.position; };
		c.Expect(repeated.value && repeated.value->defaultCrestProbes &&
			std::equal(probes.begin(), probes.end(), repeated.value->defaultCrestProbes->begin(), repeated.value->defaultCrestProbes->end(), sameProbe),
			"Advancing the clock must not reseed the static sampling plan.");
	});
	registry.Add("Water.Breakers.CachedSpillGateRetainsClosedShoreAndRebase",[](TestContext& c){
		const auto body=Coast(c,glm::dvec2{99.12,99.5});const auto root=At(body,1);
		const auto point=[](double x,double z){Scene::WorldPosition p;p.offsetMetres={double(float(x)),0,double(float(z))};return p;};
		for(const glm::dvec3 offset:{glm::dvec3{},glm::dvec3{128.125,0,-128.125}})
		{
			Scene::WorldPosition origin;origin.offsetMetres=offset;
			Renderer::Vulkan::SpillValidation::TriangleGate gate(*body,root->time,origin);
			const auto a=gate.Qualify(point(99.0,0)),b=gate.Qualify(point(99.1,-.02)),d=gate.Qualify(point(99.1,.02));
			c.Expect(a.wet&&b.wet&&d.wet&&gate.Accept({a,b,d}),"Cached actual quantized wet vertices retain a safe triangle under either canonical reference.");
			const auto right0=gate.Qualify(point(99.6,-.02)),right1=gate.Qualify(point(99.6,.02));
			c.Expect(right0.wet&&right1.wet&&!gate.Accept({a,right0,right1}),"Three wet corners cannot bridge the exact closed dry strip between them.");
			const auto near=gate.Qualify(point(99.11995,0));
			c.Expect(near.wet&&!gate.Accept({a,b,near}),"The unchanged 0.1 mm shoreline guard rejects near-edge geometry even after vertex checks are reused.");
			const auto dry=gate.Qualify(point(99.2,0));c.Expect(!dry.wet&&!gate.Accept({a,b,dry}),"A cached dry vertex remains an unconditional rejection.");
		}
	});
	registry.Add("Water.Breakers.FiveConservedCrestLabelsTransformWithRealDepth",[](TestContext& c){
		const auto body=Coast(c);
		for(unsigned crest=0;crest<5;++crest){WaterCrestPhaseKey key;key.ordinal=-std::int64_t(crest);
			const auto deep=At(body,TimeAt(*body,10,crest)),shallow=At(body,TimeAt(*body,90,crest));
			const auto a=ObserveWaterCrestPhase(deep,body,deep->time,key),b=ObserveWaterCrestPhase(shallow,body,shallow->time,key);
			c.Expect(a.observation&&b.observation,"Each label must resolve on both real profile cross-sections.");
			const auto& x=*a.observation;const auto& y=*b.observation;
			c.Expect(std::abs(x.phasePosition.offsetMetres.x-10)<1e-9&&std::abs(y.phasePosition.offsetMetres.x-90)<1e-9,"The conserved integral phase must locate the requested fixed cross-sections.");
			c.Expect(y.normalPhaseSpeedMetresPerSecond<x.normalPhaseSpeedMetresPerSecond&&y.wavelengthMetres<x.wavelengthMetres,"Shallow phase crests slow and shorten without changing source frequency.");
			c.Expect(y.componentSteepness>x.componentSteepness&&y.angleToCrossShoreNormalRadians<x.angleToCrossShoreNormalRadians,"Prepared shoaling steepens and turns oblique crests toward the contour normal.");
			c.Expect(std::abs(x.phaseResidualRadians)<1e-9&&std::abs(y.phaseResidualRadians)<1e-9,"A different crest ordinal must never be inferred from image peaks.");
			c.Expect(x.publication==deep&&y.publication==shallow&&x.field==y.field,"Observations retain the actual immutable source and time owners.");
		}
	});
	registry.Add("Water.Breakers.PhaseObservationRejectsDryStaleAndUnmeasuredProfile",[](TestContext& c){
		const auto body=Coast(c,glm::dvec2{45,55});auto root=At(body,TimeAt(*body,50,0));WaterCrestPhaseKey key;
		c.Expect(ObserveWaterCrestPhase(root,body,root->time,key).reason==WaterCrestReason::Dry,"A mathematically valid phase cannot create water in the real dry exclusion.");
		key.ordinal=1000;c.Expect(ObserveWaterCrestPhase(root,body,root->time,key).reason==WaterCrestReason::OutsideProfile,"Tracking cannot invent an endpoint continuation outside measured coast data.");
		key={};auto wrong=root->time;++wrong.tick;c.Expect(ObserveWaterCrestPhase(root,body,wrong,key).reason==WaterCrestReason::Stale,"A different actual publication time must reject.");
		key.alongshoreMetres=std::numeric_limits<double>::quiet_NaN();c.Expect(ObserveWaterCrestPhase(root,body,root->time,key).reason==WaterCrestReason::InvalidInput,"Nonfinite tracking coordinates never publish an observation.");
	});
	registry.Add("Water.Breakers.CrossWindWhitecapsUseActualPrincipalCurvature",[](TestContext& c){
		const auto make=[&](bool windy){WaterPreparedBody source;source.identity.objectId[0]=1;source.identity.sceneGeneration=source.identity.objectGeneration=source.identity.authoredRevision=1;source.componentGeneration=source.transformRevision=1;
			WaterOutdoorAuthoredInput a;a.preset=WaterPreset::Ocean;a.boundary.bottomDepthMetres=25;a.waves.still=false;a.waves.swellEnabled=true;a.waves.windEnabled=windy;a.waves.meanCurrentEnabled=false;a.waves.referenceDepthMetres=25;
			a.waves.swell={{WaveBand::Swell,1.6,.3,{std::cos(std::numbers::pi/6),.5},0}};a.waves.wind={{WaveBand::Wind,2.4,.08,{1,0},.3},{WaveBand::Wind,3.7,.2,{.5,-std::cos(std::numbers::pi/6)},1.1}};
			const auto body=PrepareWaterOutdoorBody(source,a,{});c.Expect(body.Succeeded(),"Both actual spectra use the same prepared deep body and conserved swell.");return body.body;};
		std::array<std::uint64_t,2> events{};
		for(unsigned wind=0;wind<2;++wind){const auto body=make(wind!=0);std::vector<WaveCrestProbe> probes;
			for(unsigned z=0;z<8;++z)for(unsigned x=0;x<16;++x){Scene::WorldPosition p;p.offsetMetres={double(x)*2,0,double(z)};probes.push_back({probes.size()+1,p});}
			for(unsigned step=1;step<=1800;++step){auto root=std::make_shared<WaterSurfaceState>();root->sceneGeneration=1;root->publicationRevision=step;root->time={1,step,double(step)/60};root->bodies={body};const WaterTime previous{1,step-1,double(step-1)/60};
				const auto sources=PrepareWaveCrestFoam(root,body,root->time,previous,probes);c.Expect(sources.reason==CrestFoamReason::None&&sources.packet,"Every fixed-clock kernel step must produce an exact current owner.");
				c.Expect(sources.packet->shallowBreakCount==0,"Deep whitecaps must not be mislabeled as shallow-depth spilling.");c.Expect(sources.packet->steepnessBreakCount==sources.packet->spills.size(),"The independent deep control must attribute every real emitted actor to actual steepness.");events[wind]+=sources.packet->spills.size();
			}
		}
		std::cout<<"Water CPU source control over30s: calm="<<events[0]<<", cross-wind="<<events[1]<<" (not native visibility)\n";
		c.Expect(events[0]==0&&events[1]>events[0],"A real stronger cross-wind spectrum produces steepness sources over the same30seconds while the incoming swell is unchanged. Calm="+std::to_string(events[0])+", storm="+std::to_string(events[1]));
	});
	registry.Add("Water.Breakers.FusedSurfaceWaveRetainsExactInputsAndFailures",[](TestContext& c){
		const auto body=Coast(c,glm::dvec2{99.12,99.5});const auto root=At(body,TimeAt(*body,99,0));
		for(double x:{-1.,0.,1.,35.,99.,99.2,100.,101.})for(double y:{0.,-30.})
		{
			Scene::WorldPosition point;point.offsetMetres={x,y,0};std::optional<WaveSample> evaluated;
			const auto prior=SampleWaterSurfaceBody(*root,body->identity,point);
			const auto fused=SampleWaterSurfaceBody(*root,body->identity,point,WaterSampleDomain::Surface,&evaluated);
			c.Expect(prior.reason==fused.reason&&prior.worldError==fused.worldError&&bool(prior.sample)==bool(fused.sample),"Fused queries preserve original wet/dry and error gates.");
			if(prior.sample)
			{
				const auto depth=SampleWaterShoreDepth(body->outdoor->shoreDepth.get(),point,body->outdoor->uniformBottomDepthMetres);
				const auto scalar=SampleWaterWaveField(*body->outdoor->waveField,point,root->time,prior.sample->bottomDepthMetres,depth.gradient);
				c.Expect(evaluated&&scalar.Succeeded()&&evaluated->heightMetres==scalar.value->heightMetres&&evaluated->heightGradient==scalar.value->heightGradient
					&&evaluated->verticalVelocityMetresPerSecond==scalar.value->verticalVelocityMetresPerSecond&&evaluated->phaseGradient==scalar.value->phaseGradient,
					"Return the identical already evaluated field at the exact original point/time/depth, without reconstructing it from rounded world height.");
				c.Expect(prior.sample->surfacePosition==fused.sample->surfacePosition&&prior.sample->normal==fused.sample->normal,"The physical surface result remains unchanged.");
			}
			else c.Expect(!evaluated,"Dry points must not export an evaluated wave.");
		}
		std::optional<WaveSample> evaluated=WaveSample{};auto invalid=*root;invalid.sceneGeneration=0;
		c.Expect(!SampleWaterSurfaceBody(invalid,body->identity,{},WaterSampleDomain::Surface,&evaluated).Succeeded()&&!evaluated,"Invalid roots clear prior sidecar output before returning an error.");
	});
	registry.Add("Water.Breakers.SpillGridRetainsScalarWetOpticalAndInvalidGates",[](TestContext& c){
		// Reuse a real prepared crest beside a dry exclusion. Lateral batching
		// may share field work, but must retain every arc point's original gates.
		const auto body=Coast(c,glm::dvec2{99.12,99.5});const auto root=At(body,TimeAt(*body,99,0));
		const auto phase=ObserveWaterCrestPhase(root,body,root->time,{});c.Expect(bool(phase.observation),"The real crest must be available.");
		const WaveCrestProbe probe{1,phase.observation->phasePosition};auto previous=root->time;--previous.tick;previous.seconds-=1.0/60;
		const auto prepared=PrepareWaveCrestFoam(root,body,root->time,previous,std::span<const WaveCrestProbe>(&probe,1));
		c.Expect(prepared.packet&&prepared.packet->spills.size()==1,"Use an actual retained breaking actor.");
		for(bool foam:{false,true})for(unsigned along:{1u,8u,32u})for(unsigned lateral:{1u,2u,16u})
		{
			auto packet=*prepared.packet;packet.diffuseFoamEnabled=foam;const auto& actor=packet.spills[0];
			std::vector<std::optional<WaveSpillVertex>> grid(std::size_t(along+1)*(lateral+1));
			c.Expect(SampleWaveSpillGrid(packet,actor,along,lateral,grid),"All supported exact grid dimensions must batch.");
			for(unsigned u=0;u<=along;++u)for(unsigned v=0;v<=lateral;++v)
			{
				const auto scalar=SampleWaveSpill(packet,actor,double(u)/along,2*double(v)/lateral-1);
				const auto& actual=grid[std::size_t(u)*(lateral+1)+v];
				c.Expect(bool(actual)==bool(scalar),"The same exact footprint must reject dry arc points.");
				if(actual)c.Expect(actual->position==scalar->position&&actual->normal==scalar->normal&&actual->diffuseCoverage==scalar->diffuseCoverage,
					"Canonical position, full normal and optical weight must exactly match scalar sampling.");
			}
			const auto retained=grid.front();c.Expect(!SampleWaveSpillGrid(packet,actor,0,lateral,grid)&&bool(grid.front())==bool(retained),"Invalid shape must not partially replace output.");
			auto foreign=actor;++foreign.probeId;c.Expect(SampleWaveSpillGrid(packet,foreign,along,lateral,grid)
				&&std::none_of(grid.begin(),grid.end(),[](const auto& value){return bool(value);}),"A foreign actor cannot bypass retained source admission.");
		}
	});
	registry.Add("Water.Breakers.FoamDisablePreservesActualSpillGeometry",[](TestContext& c){
		const auto body=Coast(c);const auto root=At(body,TimeAt(*body,99,0));WaterCrestPhaseKey key;const auto observed=ObserveWaterCrestPhase(root,body,root->time,key);c.Expect(bool(observed.observation),"Use an actual shallow crest.");
		const WaveCrestProbe probe{1,observed.observation->phasePosition};auto previous=root->time;--previous.tick;previous.seconds-=1.0/60;
		const auto on=PrepareWaveCrestFoam(root,body,root->time,previous,std::span<const WaveCrestProbe>(&probe,1));WaveCrestFoamSettings settings;settings.maximumCoverageRatePerSecond=0;
		const auto off=PrepareWaveCrestFoam(root,body,root->time,previous,std::span<const WaveCrestProbe>(&probe,1),settings);
		c.Expect(on.packet&&off.packet&&on.packet->spills.size()==1&&on.packet->spills==off.packet->spills,"Optical disable cannot change the authoritative crest or geometric spill controls.");
		const auto a=SampleWaveSpill(*on.packet,on.packet->spills[0],.5,0),b=SampleWaveSpill(*off.packet,off.packet->spills[0],.5,0);
		c.Expect(a&&b&&a->position==b->position&&a->normal==b->normal&&a->diffuseCoverage>0&&b->diffuseCoverage==0&&off.packet->foam.empty(),"Disabling foam suppresses optical ribbon weight and deposits while preserving geometry and normals.");
	});
	registry.Add("Water.Breakers.SpillLipRisesAboveThePrimarySurface",[](TestContext& c){
		const auto body = Coast(c);
		const auto root = At(body,TimeAt(*body,99,0));
		const auto crest = ObserveWaterCrestPhase(root,body,root->time,{});
		c.Expect(bool(crest.observation),"Use a real breaking crest to test attachment.");
		const WaveCrestProbe probe{1,crest.observation->phasePosition};
		auto previous = root->time;
		--previous.tick;
		previous.seconds -= 1.0/60;
		const auto prepared = PrepareWaveCrestFoam(root,body,root->time,previous,std::span<const WaveCrestProbe>(&probe,1));
		c.Expect(prepared.packet&&prepared.packet->spills.size()==1,"A valid coastal crest must emit a curl.");
		const auto& actor = prepared.packet->spills.front();

		// Measure the relative height at each vertex's exact XZ against the
		// normal gameplay surface. A foam-bearing curl fully under that
		// surface is occluded, even if its vertex and triangle counts pass.
		const auto offsetFromSurface = [&](const WaveSpillVertex& vertex) {
			const auto surface = SampleWaterSurfaceBody(*root,body->identity,vertex.position,WaterSampleDomain::Surface);
			c.Expect(surface.Succeeded()&&surface.sample,"Every sample here is on the same wet body.");
			const auto relative = Scene::LocalizeWorldPosition(vertex.position,surface.sample->surfacePosition,1);
			c.Expect(relative.Succeeded()&&std::abs(glm::length(vertex.normal)-1)<1e-8,"The curl retains finite, unit shading normals.");
			return relative.offsetMetres.y;
		};
		const auto start = SampleWaveSpill(*prepared.packet,actor,0,0);
		const auto lip = SampleWaveSpill(*prepared.packet,actor,.5,0);
		const auto left = SampleWaveSpill(*prepared.packet,actor,.5,-1);
		const auto right = SampleWaveSpill(*prepared.packet,actor,.5,1);
		const auto end = SampleWaveSpill(*prepared.packet,actor,1,0);
		c.Expect(start&&lip&&left&&right&&end,"The wet curl retains its start, lip, edges, and return.");
		c.Expect(start->position==actor.position&&offsetFromSurface(*lip)>.5*actor.radiusMetres&&lip->diffuseCoverage>0,
			"The foam-bearing lip starts on the wave and rises far enough to clear it.");
		c.Expect(std::abs(offsetFromSurface(*left))<1e-10&&std::abs(offsetFromSurface(*right))<1e-10&&offsetFromSurface(*end)<0,
			"The curl joins the wave along both sides and rolls back below it.");
	});
	registry.Add("Water.Breakers.SpillStartsOnActualSurfaceAndCannotCrossDryLand",[](TestContext& c){
		const auto body=Coast(c,glm::dvec2{99.12,99.5});const auto root=At(body,TimeAt(*body,99,0));WaterCrestPhaseKey key;
		const auto observed=ObserveWaterCrestPhase(root,body,root->time,key);c.Expect(bool(observed.observation),"The exact incoming crest remains wet before the land exclusion.");
		const WaveCrestProbe probe{1,observed.observation->phasePosition};auto previous=root->time;--previous.tick;previous.seconds-=1.0/60;
		const auto prepared=PrepareWaveCrestFoam(root,body,root->time,previous,std::span<const WaveCrestProbe>(&probe,1));
		c.Expect(prepared.packet&&prepared.packet->spills.size()==1&&!prepared.packet->foam.empty(),"A genuine capped shallow crest produces attached spill and optical deposition.");
		const auto& actor=prepared.packet->spills[0];const auto start=SampleWaveSpill(*prepared.packet,actor,0,0);
		c.Expect(start&&start->position==actor.position,"The visible spill must begin at the exact authoritative displaced surface.");
		c.Expect(!SampleWaveSpill(*prepared.packet,actor,.5,0),"Optional curling geometry must not bridge the actual dry exclusion.");
		const auto physical=SampleWaterOutdoorBody(*body,root->time,actor.position,WaterSampleDomain::Surface);
		c.Expect(physical.sample&&physical.sample->surfacePosition==actor.position,"Visual spilling does not replace gameplay phase or height.");
	});
}
}
