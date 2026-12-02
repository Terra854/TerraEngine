// Pure numeric acceptance of scratch wave primitives, with no rendering claim.
#include "TestHarness.h"
#include "Water/WaterWaveKernels.h"
#include "Water/WaterWaveField.h"
#include "Water/WaterWaveMesh.h"
#include "Water/WaterShoreDepth.h"
#include <bit>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace TerraEngine::Tests
{
	namespace
	{
		using namespace Water;
		void Near(TestContext& c,double actual,double expected,double tolerance,const char* message)
		{ c.Expect(std::isfinite(actual)&&std::abs(actual-expected)<=tolerance,message); }
		PreparedWave Uniform(TestContext& c,WaveSource source,double depth=100.0)
		{
			const auto prepared=PrepareUniformWave(source,depth,depth);
			c.Expect(prepared.Succeeded(),"The finite uniform source must prepare.");return *prepared.value;
		}
		WaveSample Sample(TestContext& c,const PreparedWave& wave,glm::dvec2 p,double time)
		{
			const auto sampled=SamplePreparedWave(wave,p,time);
			c.Expect(sampled.Succeeded(),"A point inside the prepared wave domain must sample."); return *sampled.value;
		}
	}
	namespace
	{
		WaterShoreDepthInput AttenuationInput(double spacing=1)
		{
			WaterShoreDepthInput input;input.identity.assetId[0]=9;input.identity.generation=7;
			input.origin.offsetMetres={-2*spacing,0,-2*spacing};input.sampleSpacingMetres={spacing,spacing};input.width=input.height=5;
			input.depthMetres.assign(25,1);input.waveAttenuation.assign(25,1);
			for(unsigned z=1;z<4;++z)for(unsigned x=1;x<4;++x)input.waveAttenuation[z*5+x]=.125+.125*x+.0625*z;
			return input;
		}
		std::shared_ptr<const WaterPreparedWaveField> AttenuatedField(TestContext& context,
			std::shared_ptr<const WaterShoreDepth> attenuation={})
		{
			WaterPreparedBody body;body.identity.objectId[0]=1;body.identity.sceneGeneration=2;body.identity.objectGeneration=3;
			body.identity.authoredRevision=4;body.componentGeneration=5;body.transformRevision=6;if(attenuation)body.resources.push_back(attenuation->identity);
			const std::array sources{WaveSource{WaveBand::Swell,.7,.05,{.8,.6},.3}};
			WaterWaveFieldInput input;input.swell=sources;input.still=false;input.waveAttenuation=attenuation;
			const auto result=PrepareWaterWaveField(body,{},input);context.Expect(result.Succeeded(),"Actual shared wave preparation must succeed.");return *result.value;
		}
		WaveSample FieldSample(TestContext& context,const WaterPreparedWaveField& field,glm::dvec3 position,double seconds=.37)
		{
			const auto result=SampleWaterWaveField(field,{{},position},{1,1,seconds},1);
			context.Expect(result.Succeeded(),"Actual physical wave field must sample.");return *result.value;
		}
		bool SameBits(const WaveSample& a,const WaveSample& b)
		{
			const auto same=[](double a,double b){return std::bit_cast<std::uint64_t>(a)==std::bit_cast<std::uint64_t>(b);};
			return same(a.heightMetres,b.heightMetres)&&same(a.heightGradient.x,b.heightGradient.x)&&same(a.heightGradient.y,b.heightGradient.y)
				&&same(a.verticalVelocityMetresPerSecond,b.verticalVelocityMetresPerSecond)&&same(a.phaseGradient.x,b.phaseGradient.x)&&same(a.phaseGradient.y,b.phaseGradient.y);
		}
	}
	void RegisterWaterWaveTests(TestRegistry& registry)
	{
		registry.Add("Water.Wave.SpatialBasisMatchesCanonicalQueries", [](TestContext& context) {
			auto depthInput = AttenuationInput();
			for (std::size_t i = 0; i < depthInput.depthMetres.size(); ++i)
				depthInput.depthMetres[i] = 0.025 * double(i % 5);
			const auto shore = PrepareWaterShoreDepth(depthInput);
			context.Expect(shore.Succeeded(), "The actual shallow depth and attenuation field prepares.");
			if (!shore.Succeeded()) return;
			WaterPreparedBody body;
			body.identity.objectId[0] = 1;
			body.identity.sceneGeneration = body.identity.objectGeneration = body.identity.authoredRevision = 1;
			body.componentGeneration = 1;
			body.resources.push_back(shore.field->identity);
			const std::array swell{WaveSource{WaveBand::Swell, .7, .05, {.8, .6}, .3}};
			const std::array wind{WaveSource{WaveBand::Wind, 1.3, .018, {1, 0}, -.6}};
			const std::array strip{WaveDepthRow{-2, 8}, WaveDepthRow{0, 3}, WaveDepthRow{2, 1}};
			WaterWaveFieldInput input;
			input.still = false;
			input.swell = swell;
			input.wind = wind;
			input.crossShoreDepth = strip;
			input.waveAttenuation = shore.field;
			const auto fixture = PrepareWaterWaveField(body, {}, input);
			context.Expect(fixture.Succeeded(), "The strip and its canonical endpoint planes prepare.");
			if (!fixture.Succeeded()) return;
			const auto& field = **fixture.value;
			const std::array points{
				Scene::WorldPosition{{}, {-3, 0, -.4}}, Scene::WorldPosition{{}, {-2, 0, 1}},
				Scene::WorldPosition{{}, {-.7, 0, -.3}}, Scene::WorldPosition{{}, {.8, 0, .6}},
				Scene::WorldPosition{{}, {2, 0, 1}}, Scene::WorldPosition{{}, {3, 0, -.4}},
				Scene::WorldPosition{{1'000'000, 0, -1'000'000}, {1.4, 0, -.1}}};
			const auto basis = PrepareWaterWaveSpatialBasis(field, points, shore.field.get(), 8.0);
			context.Expect(bool(basis), "The renderer can cache the exact canonical points.");
			if (!basis) return;
			for (const auto seconds : {0.0, 1.0 / 60.0, 11.45, 60.0})
			{
				const WaterTime time{2, 1, seconds};
				const auto factors = PrepareWaterWaveTimeFactors(*basis, time);
				context.Expect(bool(factors), "Each frame evaluates its independently sealed time.");
				if (!factors) return;
				for (std::size_t i = 0; i < points.size(); ++i)
				{
					const auto depth = SampleWaterShoreDepth(shore.field.get(), points[i], 8.0);
					const auto query = SampleWaterWaveField(field, points[i], time, depth.depthMetres, depth.gradient);
					context.Expect(query.Succeeded(), "The gameplay source remains valid at the same coordinate.");
					if (!query.Succeeded()) return;
					const auto rendered = ReadWaterWaveSpatialBasis(*basis, *factors, i);
					constexpr double tolerance = 1e-12;
					Near(context, rendered.heightMetres, query.value->heightMetres, tolerance, "Cached height preserves the authored field.");
					Near(context, rendered.heightGradient.x, query.value->heightGradient.x, tolerance, "Cached X slope includes depth and attenuation.");
					Near(context, rendered.heightGradient.y, query.value->heightGradient.y, tolerance, "Cached Z slope includes depth and attenuation.");
					Near(context, rendered.verticalVelocityMetresPerSecond, query.value->verticalVelocityMetresPerSecond,
						tolerance, "Cached velocity preserves the authored field.");
				}
			}
		});
		registry.Add("Water.Wave.Attenuation.ProductRuleAndFiniteDifference",[](TestContext& context){
			const auto input=AttenuationInput();const auto mask=PrepareWaterShoreDepth(input);context.Expect(mask.Succeeded(),"Actual copied attenuation must prepare.");
			const auto baseline=AttenuatedField(context),field=AttenuatedField(context,mask.field);const glm::dvec3 point{.25,0,-.25};
			const auto plain=FieldSample(context,*baseline,point),sample=FieldSample(context,*field,point);const auto weight=SampleWaterShoreDepth(mask.field.get(),{{},point},1);
			Near(context,sample.heightMetres,plain.heightMetres*weight.waveAttenuation,1e-15,"Attenuation scales physical height.");
			Near(context,sample.heightGradient.x,plain.heightGradient.x*weight.waveAttenuation+plain.heightMetres*weight.waveAttenuationGradient.x,1e-15,"Physical X slope includes the exact mask product derivative.");
			Near(context,sample.heightGradient.y,plain.heightGradient.y*weight.waveAttenuation+plain.heightMetres*weight.waveAttenuationGradient.y,1e-15,"Physical Z slope includes the exact mask product derivative.");
			Near(context,sample.verticalVelocityMetresPerSecond,plain.verticalVelocityMetresPerSecond*weight.waveAttenuation,1e-15,"Static mask scales vertical rate without altering source frequency.");
			const auto tapered=SampleWaterWaveField(*baseline,{{},point},{1,1,.37},.125,{.2,-.1});
			const auto attenuatedTaper=SampleWaterWaveField(*field,{{},point},{1,1,.37},.125,{.2,-.1});
			context.Expect(tapered.Succeeded()&&attenuatedTaper.Succeeded(),"Depth taper and physical mask prepare together.");
			Near(context,attenuatedTaper.value->heightMetres,tapered.value->heightMetres*weight.waveAttenuation,1e-15,"Mask sampling cannot replace the caller's actual shallow depth with asset depth.");
			Near(context,attenuatedTaper.value->heightGradient.x,tapered.value->heightGradient.x*weight.waveAttenuation+tapered.value->heightMetres*weight.waveAttenuationGradient.x,1e-15,"Product rule uses already depth-tapered height and slope.");
			const double step=1e-6;
			Near(context,sample.heightGradient.x,(FieldSample(context,*field,point+glm::dvec3(step,0,0)).heightMetres-FieldSample(context,*field,point-glm::dvec3(step,0,0)).heightMetres)/(2*step),1e-9,"X derivative matches actual attenuated height.");
			Near(context,sample.heightGradient.y,(FieldSample(context,*field,point+glm::dvec3(0,0,step)).heightMetres-FieldSample(context,*field,point-glm::dvec3(0,0,step)).heightMetres)/(2*step),1e-9,"Z derivative matches actual attenuated height.");
			Near(context,sample.verticalVelocityMetresPerSecond,(FieldSample(context,*field,point,.37+step).heightMetres-FieldSample(context,*field,point,.37-step).heightMetres)/(2*step),1e-9,"Vertical rate matches the actual time derivative.");
			context.Expect(field->maximumSpatialWaveNumber==baseline->maximumSpatialWaveNumber&&field->swell[0].phaseRadians==baseline->swell[0].phaseRadians&&field->meanCurrentEnabled==baseline->meanCurrentEnabled,
				"Masking cannot rewrite wave phase/number or mean-current policy.");
			context.Expect(input.depthMetres==mask.field->depthMetres&&weight.depthMetres==1,"Physical attenuation cannot paint authored bed depth.");
		});
		registry.Add("Water.Wave.Attenuation.UnityFallbackBitParity",[](TestContext& context){
			const auto plain=AttenuatedField(context);auto input=AttenuationInput();input.waveAttenuation.clear();const auto empty=PrepareWaterShoreDepth(input);context.Expect(empty.Succeeded(),"Legacy depth with no wave channel prepares.");
			const auto omitted=AttenuatedField(context,empty.field);input.waveAttenuation.assign(25,1);const auto unity=PrepareWaterShoreDepth(input);context.Expect(unity.Succeeded(),"Explicit unity channel prepares.");const auto one=AttenuatedField(context,unity.field);
			const auto mask=PrepareWaterShoreDepth(AttenuationInput());const auto masked=AttenuatedField(context,mask.field);
			for(const auto point:{glm::dvec3{.25,0,-.25},glm::dvec3{3,0,.25},glm::dvec3{2,0,.25}}){const auto before=FieldSample(context,*plain,point);
				context.Expect(SameBits(before,FieldSample(context,*omitted,point))&&SameBits(before,FieldSample(context,*one,point)),"Omitted/unity channels preserve all legacy sample bits.");
				if(point.x>=2)context.Expect(SameBits(before,FieldSample(context,*masked,point)),"Unity border/outside coverage preserves baseline bits, not a new wet rule.");}
			context.Expect(omitted->maximumAttenuationEdgeMetres==0&&one->maximumAttenuationEdgeMetres==0,"Unity metadata adds no mesh work.");
		});
		registry.Add("Water.Wave.Attenuation.ExactZeroAndFiniteMeshFeatureFence",[](TestContext& context){
			auto input=AttenuationInput(.125);for(unsigned z=1;z<4;++z)for(unsigned x=1;x<4;++x)input.waveAttenuation[z*5+x]=0;
			const auto mask=PrepareWaterShoreDepth(input);context.Expect(mask.Succeeded(),"Zero interior mask prepares with a true unity border.");const auto field=AttenuatedField(context,mask.field);const auto zero=FieldSample(context,*field,{0,0,0});
			context.Expect(zero.heightMetres==0&&zero.heightGradient==glm::dvec2(0)&&zero.verticalVelocityMetresPerSecond==0,"Zero mask interior produces exact physical zero, not altered phase.");
			Near(context,field->maximumAttenuationEdgeMetres,.0625,0,"Mask has a separate conservative half-cell feature bound.");
			WaterBoundaryInput boundaryInput;boundaryInput.poolSizeMetres={2,2};const auto boundary=PrepareWaterBoundary(boundaryInput,{});context.Expect(boundary.Succeeded(),"Actual finite body prepares.");const auto mesh=PrepareWaterWaveMesh(*boundary.boundary,nullptr,*field);context.Expect(mesh.reason==WaterWaveMeshReason::None&&mesh.mesh,"Finite mesh must qualify the small authored feature.");
			for(const auto& triangle:mesh.mesh->triangles)for(unsigned i=0;i<3;++i){const auto delta=mesh.mesh->vertices[triangle[i]].positionMetres-mesh.mesh->vertices[triangle[(i+1)%3]].positionMetres;context.Expect(std::hypot(delta.x,delta.z)<=.0625,"Finite mesh cannot skip mask features based only on wave wavelength.");}
			context.Expect(PrepareWaterWaveMesh(*boundary.boundary,nullptr,*field,2).reason==WaterWaveMeshReason::BudgetExceeded,"Insufficient geometry budget rejects instead of undersampling.");
		});
		registry.Add("Water.Wave.Attenuation.ForeignResourceRejects",[](TestContext& context){
			const auto mask=PrepareWaterShoreDepth(AttenuationInput());context.Expect(mask.Succeeded(),"Valid attenuation owner prepares.");WaterPreparedBody body;body.identity.objectId[0]=1;body.identity.sceneGeneration=body.identity.objectGeneration=body.identity.authoredRevision=body.componentGeneration=1;
			WaterWaveFieldInput input;input.waveAttenuation=mask.field;const auto result=PrepareWaterWaveField(body,{},input);
			context.Expect(!result.Succeeded()&&!result.value,"An unregistered foreign resource cannot become physical wave attenuation.");
		});
		registry.Add("Water.Wave.DispersionResidualAcrossDeepAndShallow",[](TestContext& c){
			for(double omega:{0.001,0.1,1.0,10.0,100.0})for(double depth:{0.001,0.1,1.0,100.0,1000000.0})
			{
				const auto result=SolveWaveDispersion(omega,depth);c.Expect(result.Succeeded(),"Positive physical inputs must solve.");
				const auto& d=*result.value;
				Near(c,9.80665*d.waveNumber*std::tanh(d.waveNumber*depth)/(omega*omega),1.0,2e-13,
					"Solved dispersion must satisfy omega squared equals g k tanh(kh).");
				c.Expect(d.groupSpeed>0&&d.groupSpeed<=d.phaseSpeed,"Group speed must remain positive and no faster than phase.");
			}
			const auto shallow=*SolveWaveDispersion(1.0,0.0001).value;
			Near(c,shallow.phaseSpeed/std::sqrt(9.80665*0.0001),1.0,2e-6,"Shallow phase speed tends to sqrt(gh).");
			Near(c,shallow.groupSpeed/shallow.phaseSpeed,1.0,1e-5,"Shallow group and phase speeds coincide.");
			const auto deep=*SolveWaveDispersion(1.0,10000.0).value;
			Near(c,deep.waveNumber,1.0/9.80665,1e-15,"Deep water tends to k=omega squared/g.");
			Near(c,deep.groupSpeed/deep.phaseSpeed,0.5,1e-14,"Deep group speed is half phase speed.");
		});
		registry.Add("Water.Wave.GroupSpeedMatchesDispersionDerivative",[](TestContext& c){
			for(double depth:{0.1,1.0,100.0})
			{
				const auto d=*SolveWaveDispersion(1.3,depth).value;const double step=d.waveNumber*1e-5;
				const auto omega=[&](double k){return std::sqrt(9.80665*k*std::tanh(k*depth));};
				Near(c,d.groupSpeed,(omega(d.waveNumber+step)-omega(d.waveNumber-step))/(2*step),1e-8,
					"Prepared group speed must be the derivative of the independent dispersion function.");
			}
		});
		registry.Add("Water.Wave.LongDeepWavesTravelFaster",[](TestContext& c){
			const auto longer=SolveWaveDispersion(0.5,10000.0),shorter=SolveWaveDispersion(2.0,10000.0);
			c.Expect(longer.Succeeded()&&shorter.Succeeded()&&longer.value->phaseSpeed>shorter.value->phaseSpeed
				&&longer.value->groupSpeed>shorter.value->groupSpeed,"Longer deep waves must carry crests and groups faster.");
		});
		registry.Add("Water.Wave.UnlimitedShoalingConservesNormalEnergyFlux",[](TestContext& c){
			WaveSource source;source.amplitudeMetres=0.001;source.angularFrequency=0.7;
			const auto prepared=PrepareUniformWave(source,100.0,0.5);
			c.Expect(prepared.Succeeded(),"The bounded shoaling wave must prepare.");
			const auto offshore=*SolveWaveDispersion(0.7,100.0).value,onshore=*SolveWaveDispersion(0.7,0.5).value;
			const auto amplitude=prepared.value->rows.front().amplitudeMetres;
			Near(c,amplitude*amplitude*onshore.groupSpeed/(source.amplitudeMetres*source.amplitudeMetres*offshore.groupSpeed),
				1.0,1e-13,"Without clipping, A squared times group speed conserves wave energy flux.");
		});
		registry.Add("Water.Wave.ShoalingAndBreakerLimitAreBounded",[](TestContext& c){
			WaveSource source;source.amplitudeMetres=1000.0;
			WaveLimits limits;limits.maximumSteepness=0.2;limits.maximumHeightDepthRatio=0.6;
			const auto prepared=PrepareUniformWave(source,100.0,0.25,limits);
			const auto k=SolveWaveDispersion(source.angularFrequency,0.25).value->waveNumber;
			c.Expect(prepared.Succeeded(),"Large authored amplitude must be physically limited at preparation.");
			const auto amplitude=prepared.value->rows.front().amplitudeMetres;
			c.Expect(amplitude*k<=limits.maximumSteepness+1e-14&&2*amplitude/0.25<=limits.maximumHeightDepthRatio+1e-14,
				"Limited amplitude must obey ka and H/h independently.");
		});
		registry.Add("Water.Wave.UniformAnalyticDerivativeMatchesFiniteDifference",[](TestContext& c){
			WaveSource source;source.direction={0.6,0.8};source.phaseRadians=0.4;
			const auto wave=Uniform(c,source);const glm::dvec2 p{2.1,3.2};const double time=1.3,step=1e-5;
			const auto s=Sample(c,wave,p,time);
			Near(c,s.heightGradient.x,(Sample(c,wave,p+glm::dvec2(step,0),time).heightMetres-Sample(c,wave,p-glm::dvec2(step,0),time).heightMetres)/(2*step),1e-9,"X derivative must match the actual height function.");
			Near(c,s.heightGradient.y,(Sample(c,wave,p+glm::dvec2(0,step),time).heightMetres-Sample(c,wave,p-glm::dvec2(0,step),time).heightMetres)/(2*step),1e-9,"Y derivative must match the actual height function.");
			Near(c,s.verticalVelocityMetresPerSecond,(Sample(c,wave,p,time+step).heightMetres-Sample(c,wave,p,time-step).heightMetres)/(2*step),1e-9,"Local vertical velocity is d height/dt, not authored mean flow.");
			Near(c,Sample(c,wave,p,time+2*std::numbers::pi/source.angularFrequency).heightMetres,s.heightMetres,1e-14,"The source angular frequency remains unchanged by preparation.");
		});
		registry.Add("Water.Wave.ProfileRefractionAndIntegratedPhaseAreContinuous",[](TestContext& c){
			WaveSource source;source.angularFrequency=0.7;source.direction={0.8,0.6};source.amplitudeMetres=0.01;
			const std::array rows{WaveDepthRow{0,100},WaveDepthRow{10,10},WaveDepthRow{20,1},WaveDepthRow{30,0.5}};
			const auto prepared=PrepareWaveDepthProfile(source,rows);c.Expect(prepared.Succeeded(),"The mild-depth strip must prepare.");
			const auto& wave=*prepared.value;
			c.Expect(wave.rows.back().crossWaveNumber>wave.rows.front().crossWaveNumber,"A fixed-frequency shoreward crest must shorten as depth decreases.");
			const double offshoreAngle=std::atan2(wave.alongWaveNumber,wave.rows.front().crossWaveNumber);
			const double onshoreAngle=std::atan2(wave.alongWaveNumber,wave.rows.back().crossWaveNumber);
			c.Expect(onshoreAngle<offshoreAngle,"Conserved alongshore wavenumber bends incoming crests toward shore normal.");
			const double step=1e-5;
			for(double x:{5.0,10.0,15.0,20.0,25.0})
			{
				const auto s=Sample(c,wave,{x,2.0},1.3);
				const auto left=Sample(c,wave,{x-step,2.0},1.3),right=Sample(c,wave,{x+step,2.0},1.3);
				Near(c,s.heightGradient.x,(right.heightMetres-left.heightMetres)/(2*step),2e-8,"Profile gradient includes both amplitude and integrated-phase derivatives.");
				if(x==10.0||x==20.0)
				{
					Near(c,left.heightMetres,right.heightMetres,1e-6,"Height must remain continuous across depth row boundaries.");
					Near(c,left.heightGradient.x,right.heightGradient.x,1e-6,"Slope must remain continuous across depth row boundaries.");
				}
			}
			const auto period=2*std::numbers::pi/source.angularFrequency;
			Near(c,Sample(c,wave,{13,2},period+1.0).heightMetres,Sample(c,wave,{13,2},1.0).heightMetres,1e-14,"Refraction/shoaling must preserve source time frequency.");
		});
		registry.Add("Water.Wave.WindIndependenceAndExactStillControl",[](TestContext& c){
			WaveSource source;source.band=WaveBand::Swell;const auto swell=Uniform(c,source);
			source.band=WaveBand::Wind;source.angularFrequency=3.0;source.direction={0,1};const auto wind=Uniform(c,source);
			const std::array swellRows{swell},windRows{wind};const glm::dvec2 p{1,2};
			const auto before=Sample(c,swell,p,2.0);
			const auto total=SampleAmbientWaves(swellRows,windRows,p,2.0,false);
			c.Expect(total.Succeeded(),"Independent finite bands must add through the actual sampler.");
			Near(c,total.value->heightMetres,before.heightMetres+Sample(c,wind,p,2.0).heightMetres,1e-15,"Band addition may not rewrite the swell phase or frequency.");
			const auto still=SampleAmbientWaves(swellRows,windRows,p,2.0,true);
			c.Expect(still.Succeeded()&&still.value->heightMetres==0&&still.value->heightGradient==glm::dvec2(0)
				&&still.value->verticalVelocityMetresPerSecond==0,"Still mode produces exact ambient zero without resetting source state.");
			Near(c,Sample(c,swell,p,2.0).heightMetres,before.heightMetres,0.0,"Still toggling must not mutate prepared phase.");
		});
		registry.Add("Water.Wave.InvalidAndUnqualifiedProfilesAreExplicit",[](TestContext& c){
			for(double bad:{0.0,-1.0,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()})
				c.Expect(!SolveWaveDispersion(1.0,bad).Succeeded()&&!SolveWaveDispersion(bad,1.0).Succeeded(),"Nonphysical dispersion inputs reject explicitly.");
			WaveSource source;const std::array unsorted{WaveDepthRow{1,1},WaveDepthRow{0,2}};
			c.Expect(!PrepareWaveDepthProfile(source,unsorted).Succeeded(),"Unsorted authored profile must not produce a partial wave.");
			source.direction={0.1,1.0};const std::array turning{WaveDepthRow{0,0.1},WaveDepthRow{10,100}};
			const auto rejected=PrepareWaveDepthProfile(source,turning);
			c.Expect(!rejected.Succeeded()&&rejected.reason==WaveReason::TurningRay&&!rejected.value,"Turning/evanescent strip is unsupported, not a fabricated transmitted ray.");
			const auto bounded=PrepareWaveDepthProfile(WaveSource{},std::array{WaveDepthRow{0,10},WaveDepthRow{1,5}});
			c.Expect(bounded.Succeeded()&&!SamplePreparedWave(*bounded.value,{2,0},0).Succeeded(),"A missing depth-profile domain must not extrapolate invented depth.");
		});
	}
}
