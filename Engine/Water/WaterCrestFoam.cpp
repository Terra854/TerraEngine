#include "Water/WaterCrestFoam.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
namespace TerraEngine::Water
{
	namespace
	{
		bool SameTime(WaterTime a,WaterTime b){return a.epoch==b.epoch&&a.tick==b.tick&&a.seconds==b.seconds;}
		struct Point {WaterStillSample surface;WaveSample wave;};
		std::optional<Point> Sample(const WaterSurfaceState& publication,const WaterPreparedBody& body,const WaterPreparedWaveField& field,WaterTime time,const Scene::WorldPosition& point,bool& failed)
		{
			std::optional<WaveSample> evaluated;
			const auto physical=SampleWaterSurfaceBody(publication,body.identity,point,WaterSampleDomain::Surface,&evaluated);if(!physical.Succeeded()){failed=true;return {};}if(!physical.sample)return {};
			// The checked outdoor query already evaluated this exact field/time/depth.
			// Retain the scalar path when no displacement evaluation was produced.
			if(evaluated)return Point{*physical.sample,*evaluated};
			glm::dvec2 depthGradient{0};if(!body.outdoor->river){const auto depth=SampleWaterShoreDepth(body.outdoor->shoreDepth.get(),point,body.outdoor->uniformBottomDepthMetres);if(depth.reason!=WaterDepthReason::None){failed=true;return {};}depthGradient=depth.gradient;}
			const auto wave=SampleWaterWaveField(field,point,time,physical.sample->bottomDepthMetres,depthGradient);if(!wave.Succeeded()){failed=true;return {};}
			return Point{*physical.sample,*wave.value};
		}
		// Only direction/wavelength scale comes from the prepared spectrum. The
		// actual event gate below uses the accepted combined field's derivatives.
		std::optional<glm::dvec2> Direction(const WaterPreparedWaveField& field,const Scene::WorldPosition& point,double& kMax)
		{
			glm::dvec2 momentum{0};kMax=0;
			for(const auto* band:{&field.swell,&field.wind})for(const auto& wave:*band)
			{
				if(wave.rows.empty())return {};const auto* row=&wave.rows.front();
				double cross=row->crossWaveNumber,amplitude=row->amplitudeMetres;
				if(wave.rows.size()>1){
					const auto local=Scene::LocalizeWorldPosition(point,field.anchor,1e6);if(!local.Succeeded())return {};const double x=local.offsetMetres.x;
					if(x>=wave.rows.back().distanceMetres){cross=wave.rows.back().crossWaveNumber;amplitude=wave.rows.back().amplitudeMetres;}
					else if(x>wave.rows.front().distanceMetres){
						const auto upper=std::upper_bound(wave.rows.begin(),wave.rows.end(),x,[](double value,const auto& candidate){return value<candidate.distanceMetres;});
						const auto i=std::size_t(upper-wave.rows.begin())-1;const auto& a=wave.rows[i];const auto& b=wave.rows[i+1];const double h=b.distanceMetres-a.distanceMetres,u=(x-a.distanceMetres)/h,u2=u*u,u3=u2*u;
						// Match the authoritative wave sampler: continuous k and the
						// same Hermite amplitude, rather than a preceding-row step.
						cross=a.crossWaveNumber+(b.crossWaveNumber-a.crossWaveNumber)*u;
						amplitude=(2*u3-3*u2+1)*a.amplitudeMetres+(u3-2*u2+u)*h*a.amplitudeSlope+(-2*u3+3*u2)*b.amplitudeMetres+(u3-u2)*h*b.amplitudeSlope;
					}
				}
				const glm::dvec2 k{cross,wave.alongWaveNumber};const double length=glm::length(k);if(!std::isfinite(length)||length<=0||!std::isfinite(amplitude)||amplitude<0)return {};
				kMax=std::max(kMax,length);momentum+=k*(amplitude*amplitude*wave.angularFrequency/(length*length));
			}
			const double length=glm::length(momentum);if(!std::isfinite(length)||length<1e-15)return {};return momentum/length;
		}
	}
	WaveCrestFoamResult PrepareWaveCrestFoam(std::shared_ptr<const WaterSurfaceState> publication,std::shared_ptr<const WaterPreparedBody> body,
		const WaterTime& expected,const WaterTime& previous,std::span<const WaveCrestProbe> probes,const WaveCrestFoamSettings& s)
	{
		WaveCrestFoamResult out;const double elapsed=expected.seconds-previous.seconds;
		if(!publication||!body||!body->outdoor||!body->outdoor->waveField||!publication->sceneGeneration||!publication->publicationRevision
			||!expected.epoch||previous.epoch!=expected.epoch||previous.tick>=expected.tick||!std::isfinite(previous.seconds)||previous.seconds<0||!std::isfinite(expected.seconds)||expected.seconds<0||!std::isfinite(elapsed)||elapsed<=0
			||!std::isfinite(s.maximumElapsedSeconds)||s.maximumElapsedSeconds<=0||s.maximumElapsedSeconds>.25||elapsed>s.maximumElapsedSeconds
			||!std::isfinite(s.minimumSpillSteepness)||s.minimumSpillSteepness<=0||s.minimumSpillSteepness>=.44
			||!std::isfinite(s.minimumHeightDepthRatio)||s.minimumHeightDepthRatio<=0||s.minimumHeightDepthRatio>=.78
			||!std::isfinite(s.minimumDepthMetres)||s.minimumDepthMetres<=0||!std::isfinite(s.maximumRadiusMetres)||s.maximumRadiusMetres<=0||s.maximumRadiusMetres>1
			||!std::isfinite(s.maximumCoverageRatePerSecond)||s.maximumCoverageRatePerSecond<0||s.maximumCoverageRatePerSecond>10
			||!s.maximumActors||s.maximumActors>1024||probes.size()>4096)return out;
		const auto field=body->outdoor->waveField;
		if(!SameTime(publication->time,expected)||body->identity.sceneGeneration!=publication->sceneGeneration||field->identity!=body->identity
			||field->componentGeneration!=body->componentGeneration||field->transformRevision!=body->transformRevision
			||std::find(publication->bodies.begin(),publication->bodies.end(),body)==publication->bodies.end()){out.reason=CrestFoamReason::Stale;return out;}
		auto packet=std::make_shared<WaveCrestFoamPacket>();packet->publication=publication;packet->body=body;packet->field=field;packet->time=expected;packet->previousTime=previous;packet->elapsedSeconds=elapsed;packet->diffuseFoamEnabled=body->quality.foamEnabled&&s.maximumCoverageRatePerSecond>0;
		std::vector<WaveCrestProbe> ordered(probes.begin(),probes.end());std::sort(ordered.begin(),ordered.end(),[](const auto& a,const auto& b){return a.stableId<b.stableId;});
		for(std::size_t i=0;i<ordered.size();++i)if(!ordered[i].stableId||(i&&ordered[i].stableId==ordered[i-1].stableId)||!Scene::NormalizeWorldPosition(ordered[i].position).Succeeded())return out;
		if(!body->enabled||!field->HasDisplacement()){out.reason=CrestFoamReason::None;out.packet=packet;return out;}
		for(const auto& probe:ordered)
		{
			bool failed=false;const auto center=Sample(*publication,*body,*field,expected,probe.position,failed);if(failed){out.reason=CrestFoamReason::SampleFailure;return out;}if(!center)continue; // Actual dry/hole probes produce no source.
			if(center->surface.bottomDepthMetres<s.minimumDepthMetres||center->wave.heightMetres<=0)continue;
			double kMax=0;const auto direction=Direction(*field,probe.position,kMax);if(!direction||kMax<=0)continue;
			const double wavelength=2*std::numbers::pi/kMax;const double stencil=std::clamp(wavelength/128,.001,.1);
			// A short cross-wind ridge can be almost perpendicular to the long
			// swell's energy direction. Sample the actual combined height Hessian
			// so its strongest crest curvature is not silently projected away.
			const std::array<glm::dvec2,8> offsets{{{-1,0},{1,0},{0,-1},{0,1},{-1,-1},{-1,1},{1,-1},{1,1}}};
			std::array<double,8> heights{};bool dryStencil=false;
			for(std::size_t i=0;i<offsets.size();++i){const auto point=Scene::ApplyWorldDelta(probe.position,{{},{offsets[i].x*stencil,0,offsets[i].y*stencil}});
				if(!point.Succeeded()){out.reason=CrestFoamReason::SampleFailure;return out;}
				const auto value=Sample(*publication,*body,*field,expected,point.position,failed);if(failed){out.reason=CrestFoamReason::SampleFailure;return out;}if(!value){dryStencil=true;break;}heights[i]=value->wave.heightMetres;
			}
			if(dryStencil)continue;
			const double hxx=(heights[1]-2*center->wave.heightMetres+heights[0])/(stencil*stencil),hzz=(heights[3]-2*center->wave.heightMetres+heights[2])/(stencil*stencil);
			const double hxz=(heights[7]-heights[6]-heights[5]+heights[4])/(4*stencil*stencil);
			const double curvature=.5*(hxx+hzz-std::hypot(hxx-hzz,2*hxz));
			if(!std::isfinite(curvature)||curvature>=-1e-10)continue;
			glm::dvec2 crestDirection{hxz,curvature-hxx};
			if(glm::length(crestDirection)<1e-12)crestDirection={curvature-hzz,hxz};
			if(glm::length(crestDirection)<1e-12)crestDirection=*direction;else crestDirection=glm::normalize(crestDirection);
			if(glm::dot(crestDirection,*direction)<0)crestDirection=-crestDirection;
			const double derivative=glm::dot(center->wave.heightGradient,crestDirection);
			if(std::abs(derivative)>.15*center->wave.heightMetres*kMax)continue;
			// One bounded Newton correction follows the actual accepted crest. It
			// cannot jump to another shoreline, phase row or unseen camera patch.
			const double correction=std::clamp(-derivative/curvature,-stencil*.5,stencil*.5);
			const auto adjusted=Scene::ApplyWorldDelta(probe.position,{{},glm::dvec3{crestDirection.x*correction,0,crestDirection.y*correction}});if(!adjusted.Succeeded()){out.reason=CrestFoamReason::SampleFailure;return out;}
			const auto crest=Sample(*publication,*body,*field,expected,adjusted.position,failed);if(failed){out.reason=CrestFoamReason::SampleFailure;return out;}if(!crest||crest->wave.heightMetres<=0)continue;
			const double height=crest->wave.heightMetres,depth=crest->surface.bottomDepthMetres;
			const double effectiveK=std::min(kMax,std::sqrt(std::max(0.0,-curvature/height))),steepness=height*effectiveK,ratio=2*height/depth;
			const double severity=std::clamp(std::max((steepness-s.minimumSpillSteepness)/(.44-s.minimumSpillSteepness),(ratio-s.minimumHeightDepthRatio)/(.78-s.minimumHeightDepthRatio)),0.0,1.0);
			if(!std::isfinite(severity)||severity<=0||depth<s.minimumDepthMetres)continue;
			const double radius=std::min({s.maximumRadiusMetres,.05*wavelength,.5*height,.195*depth});if(radius<=1e-6)continue;
			if(packet->spills.size()>=s.maximumActors){out.reason=CrestFoamReason::Capacity;return out;}
			const auto reasons=static_cast<WaveBreakingReason>((steepness>s.minimumSpillSteepness?1u:0u)|(ratio>s.minimumHeightDepthRatio?2u:0u));
			packet->steepnessBreakCount+=HasWaveBreakingReason(reasons,WaveBreakingReason::Steepness);
			packet->shallowBreakCount+=HasWaveBreakingReason(reasons,WaveBreakingReason::ShallowDepth);
			packet->spills.push_back({probe.stableId,crest->surface.surfacePosition,crest->surface.normal,crestDirection,radius,std::min(.1*wavelength,2*radius),severity,height,wavelength,depth,reasons});
			const double rate=packet->diffuseFoamEnabled?s.maximumCoverageRatePerSecond*severity:0;
			if(rate>0)packet->foam.push_back({probe.stableId,crest->surface.surfacePosition,rate,-std::expm1(-rate*elapsed),reasons});
		}
		out.reason=CrestFoamReason::None;out.packet=std::move(packet);return out;
	}
	namespace
	{
		bool SpillSource(const WaveCrestFoamPacket& packet,const WaveSpillActor& actor)
		{
			if(!packet.body||!packet.field||!packet.publication||!SameTime(packet.time,packet.publication->time)
			||!std::isfinite(actor.radiusMetres)||actor.radiusMetres<=0
			||!std::isfinite(actor.halfWidthMetres)||actor.halfWidthMetres<=0)return false;
			if(!packet.body->outdoor||packet.body->outdoor->waveField!=packet.field
			||std::find(packet.publication->bodies.begin(),packet.publication->bodies.end(),packet.body)==packet.publication->bodies.end()
			||std::find(packet.spills.begin(),packet.spills.end(),actor)==packet.spills.end())return false;
			return true;
		}
		std::optional<Scene::WorldPosition> PrepareSpillLateral(const WaveCrestFoamPacket& packet,const WaveSpillActor& actor,double v)
		{
			const glm::dvec3 side{-actor.travelDirection.y,0,actor.travelDirection.x};
			const auto lateral=Scene::ApplyWorldDelta(actor.position,{{},side*(v*actor.halfWidthMetres)});if(!lateral.Succeeded())return {};
			const auto surface=SampleWaterSurfaceBody(*packet.publication,packet.body->identity,lateral.position,WaterSampleDomain::Surface);
			if(!surface.Succeeded()||!surface.sample)return {};
			return surface.sample->surfacePosition;
		}
		std::optional<WaveSpillVertex> FinishSpill(const WaveCrestFoamPacket& packet,const WaveSpillActor& actor,double u,double v,
			const Scene::WorldPosition& lateral)
		{
			const glm::dvec3 forward{actor.travelDirection.x,0,actor.travelDirection.y};
			const glm::dvec3 side{-forward.z,0,forward.x};
			constexpr glm::dvec3 up{0,1,0};
			constexpr double returnFraction = .2;
			const double angle = std::numbers::pi * u;
			const double sine = std::sin(angle);
			const double cosine = std::cos(angle);
			const double advance = actor.radiusMetres * (sine + returnFraction * u);
			const auto point = Scene::ApplyWorldDelta(lateral, {{}, advance * forward});
			if (!point.Succeeded()) return {};

			// Measure each point over the actual displaced wave. The ribbon
			// rises from it, rolls forward, and tucks back under the surface.
			// The side edges meet the wave, and dry points remain clipped.
			const auto wet = SampleWaterSurfaceBody(*packet.publication,packet.body->identity,point.position,WaterSampleDomain::Surface);
			if (!wet.Succeeded() || !wet.sample || wet.sample->normal.y <= 1e-6) return {};
			const double across = 1 - v * v;
			const double profile = sine * sine - returnFraction * u * u;
			const double lift = actor.radiusMetres * across * profile;
			const auto position = Scene::ApplyWorldDelta(wet.sample->surfacePosition, {{}, lift * up});
			if (!position.Succeeded()) return {};

			// Differentiate the lip and the underlying wave together. This
			// follows the roll even when its forward tangent curls back.
			const auto& n = wet.sample->normal;
			const double riseAlong = -glm::dot(n,forward) / n.y;
			const double riseAcross = -glm::dot(n,side) / n.y;
			const double advanceDu = actor.radiusMetres * (std::numbers::pi * cosine + returnFraction);
			const double liftDu = 2 * actor.radiusMetres * across * (std::numbers::pi * sine * cosine - returnFraction * u);
			const double liftDv = -2 * v * actor.radiusMetres * profile;
			const auto alongTangent = advanceDu * (forward + riseAlong * up) + liftDu * up;
			const auto sideTangent = actor.halfWidthMetres * (side + riseAcross * up) + liftDv * up;
			const auto normal = glm::cross(sideTangent,alongTangent);
			const auto normalLength = glm::length(normal);
			// A geometric curl remains when foam is disabled. Its optical weight
			// uses the same retained authored carrier at this actual ribbon point.
			double optical=0;
			if(packet.diffuseFoamEnabled){const auto mask=SampleWaterShoreDepth(packet.body->outdoor->shoreDepth.get(),point.position,packet.body->outdoor->uniformBottomDepthMetres);if(mask.reason!=WaterDepthReason::None)return {};optical=mask.foamAttenuation;}
			// Carry material strength to the rasterizer. The foam's shape is
			// evaluated per pixel there, so bright lobes do not inherit the
			// flat edges of the low-resolution curling triangles.
			return WaveSpillVertex{position.position,normalLength>1e-12 ? normal/normalLength : n,
				optical*actor.strength};
		}
	}
	std::optional<WaveSpillVertex> SampleWaveSpill(const WaveCrestFoamPacket& packet,const WaveSpillActor& actor,double u,double v)
	{
		if(!std::isfinite(u)||u<0||u>1||!std::isfinite(v)||v< -1||v>1||!SpillSource(packet,actor))return {};
		const auto lateral=PrepareSpillLateral(packet,actor,v);
		return lateral?FinishSpill(packet,actor,u,v,*lateral):std::nullopt;
	}
	bool SampleWaveSpillGrid(const WaveCrestFoamPacket& packet,const WaveSpillActor& actor,std::uint32_t along,std::uint32_t lateral,
		std::span<std::optional<WaveSpillVertex>> output)
	{
		if(!along||along>32||!lateral||lateral>16||output.size()!=std::size_t(along+1)*(lateral+1))return false;
		std::fill(output.begin(),output.end(),std::nullopt);
		if(!SpillSource(packet,actor))return true;
		// The same retained lateral field sample feeds every arc point. Keep each
		// point's original footprint and optical queries: a curl may cross dry land.
		for(std::uint32_t v=0;v<=lateral;++v)
		{
			const double side=2*double(v)/lateral-1;
			const auto prepared=PrepareSpillLateral(packet,actor,side);
			if(!prepared)continue;
			for(std::uint32_t u=0;u<=along;++u)
				output[std::size_t(u)*(lateral+1)+v]=FinishSpill(packet,actor,double(u)/along,side,*prepared);
		}
		return true;
	}
	CrestFoamReason PrepareWaveCrestFoamDeposits(const WaveCrestFoamPacket& packet,const FoamWetMask& mask,std::uint64_t first,std::vector<FoamDeposit>& output)
	{
		if(packet.foam.empty()){output.clear();return CrestFoamReason::None;}
		if(!packet.body||!packet.publication||!packet.field||!SameTime(packet.publication->time,packet.time)||mask.body!=packet.body->identity)return CrestFoamReason::Stale;
		if(!first||first>std::numeric_limits<std::uint64_t>::max()-packet.foam.size()||packet.foam.size()>kMaximumFoamDeposits)return CrestFoamReason::Capacity;
		if(!CreateWaterFoamField(mask,packet.previousTime).Succeeded())return CrestFoamReason::Invalid;
		std::vector<FoamDeposit> staged;for(const auto& source:packet.foam)
		{
			const auto p=Scene::LocalizeWorldPosition(source.position,mask.origin,1e6);if(!p.Succeeded())return CrestFoamReason::Invalid;
			if(!std::isfinite(source.amount)||source.amount<0||source.amount>1)return CrestFoamReason::Invalid;
			const auto x=std::floor(p.offsetMetres.x/mask.spacingMetres),z=std::floor(p.offsetMetres.z/mask.spacingMetres);if(x<0||z<0||x>=mask.width||z>=mask.height)continue;
			const auto cell=std::uint32_t(z)*mask.width+std::uint32_t(x);if(mask.wet[cell])staged.push_back({packet.previousTime.tick,first+staged.size(),cell,FoamDepositKind::Crest,source.amount});
		}
		output=std::move(staged);return CrestFoamReason::None;
	}
}
