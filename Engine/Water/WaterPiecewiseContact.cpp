#include "WaterPiecewiseContact.h"
#include "Water/WaterFrozenPoolContact.h"
#include "Water/WaterOutdoorPreparation.h"
#include <limits>
#include <algorithm>
#include <cmath>
namespace TerraEngine::Water
{
	bool IsCalmFiniteWaterContactBody(const WaterPreparedBody& body) noexcept
	{
		if(!body.enabled||!MatchesWaterOutdoorBody(body)||!body.boundary||!body.resources.empty())return false;
		const auto& outdoor=*body.outdoor;const auto& field=outdoor.waveField;
		return (outdoor.preset==WaterPreset::Lake||outdoor.preset==WaterPreset::River)
			&&outdoor.hasFiniteBounds&&!outdoor.shoreDepth&&field
			&&field->identity==body.identity&&field->componentGeneration==body.componentGeneration&&field->transformRevision==body.transformRevision
			&&field->swell.empty()&&field->wind.empty()&&field->maximumDisplacementMetres==0
			&&field->maximumSpatialWaveNumber==0&&field->maximumAttenuationEdgeMetres==0&&!field->waveAttenuation&&!outdoor.waveMesh;
	}
	namespace
	{
		WaterKinematicContactReason SweepReason(WaterPoolSweepReason reason)
		{
			return reason==WaterPoolSweepReason::Capacity?WaterKinematicContactReason::Capacity:
				reason==WaterPoolSweepReason::UnsupportedSkimming?WaterKinematicContactReason::Skimming:WaterKinematicContactReason::Unsupported;
		}
		// This is an exact partition of copied finite geometry, not authority that
		// a provider followed the supplied line. Native adapters retain that proof.
		WaterKinematicContactReason OutdoorCuts(const WaterPreparedBody& body,const WaterContactLinearPiece& piece,
			const glm::dvec3& delta,double half,std::vector<double>& cuts)
		{
			const auto& boundary=*body.boundary;
			const auto from=Scene::LocalizeWorldPosition(piece.from,boundary.waterlineOrigin,1e6);
			if(!from.Succeeded())return WaterKinematicContactReason::Unsupported;
			// Project only the proof path into an interior slab so the existing
			// certified ring kernel supplies all shoreline/cutout cuts independent
			// of the River's varying height. No body or sampled top is rewritten.
			const double slabHalf=boundary.bottomDepthMetres*.25;
			const auto a=Scene::ApplyWorldDelta(boundary.waterlineOrigin,{{},{from.offsetMetres.x,-2*slabHalf,from.offsetMetres.z}});
			const auto b=Scene::ApplyWorldDelta(boundary.waterlineOrigin,{{},{from.offsetMetres.x+delta.x,-2*slabHalf,from.offsetMetres.z+delta.z}});
			if(!a.Succeeded()||!b.Succeeded())return WaterKinematicContactReason::Unsupported;
			const auto footprint=SweepWaterStillPoolLinearPath(boundary,{a.position,b.position,slabHalf,128});
			if(footprint.reason!=WaterPoolSweepReason::Complete)return SweepReason(footprint.reason);
			for(const auto& interval:footprint.intervals){cuts.push_back(interval.begin);cuts.push_back(interval.end);}
			const auto add=[&](double t){if(std::isfinite(t)&&t>0&&t<1)cuts.push_back(t);};
			if(body.outdoor->preset==WaterPreset::Lake){
				if(delta.y!=0){for(double threshold:{half-.01,half+.01,-body.outdoor->uniformBottomDepthMetres})add((threshold-from.offsetMetres.y)/delta.y);}
				return WaterKinematicContactReason::Ready;
			}
			const auto& river=*body.outdoor->river;
			if(river.triangles.empty()||river.triangles.size()>2*(kMaximumWaterRiverKnots-1))return WaterKinematicContactReason::Unsupported;
			const auto origin=Scene::LocalizeWorldPosition(piece.from,river.anchor,1e6);
			if(!origin.Succeeded())return WaterKinematicContactReason::Unsupported;
			const glm::dvec2 start{origin.offsetMetres.x,origin.offsetMetres.z},direction{delta.x,delta.z};
			const auto cross=[](glm::dvec2 x,glm::dvec2 y){return x.x*y.y-x.y*y.x;};
			// Shared strip edges are needed even when both sides remain wet: their
			// real surface/depth slopes and signed derivatives can differ.
			std::vector<std::pair<std::uint32_t,std::uint32_t>> edges;edges.reserve(river.triangles.size()*3);
			for(const auto& triangle:river.triangles)for(unsigned edge=0;edge<3;++edge){
				const auto ia=triangle.vertices[edge],ib=triangle.vertices[(edge+1)%3];
				if(ia>=river.vertices.size()||ib>=river.vertices.size())return WaterKinematicContactReason::Unsupported;
				edges.emplace_back(std::min(ia,ib),std::max(ia,ib));
			}
			// One bounded contiguous scratch allocation, rather than one allocation
			// per edge. Evaluate a shared indexed edge only once: reversed arithmetic
			// can manufacture adjacent floating-point cuts at one physical seam.
			std::sort(edges.begin(),edges.end());edges.erase(std::unique(edges.begin(),edges.end()),edges.end());
			for(const auto [ia,ib]:edges){
				const auto& va=river.vertices[ia].positionMetres;const auto& vb=river.vertices[ib].positionMetres;
				const glm::dvec2 x{va.x,va.z},y{vb.x,vb.z},line=y-x,relative=x-start;
				const double denominator=cross(direction,line),side=cross(relative,line);
				const double tolerance=64*std::numeric_limits<double>::epsilon()*(1+std::abs(direction.x*line.y)+std::abs(direction.y*line.x));
				if(!std::isfinite(denominator)||!std::isfinite(side))return WaterKinematicContactReason::Unsupported;
				if(std::abs(denominator)<=tolerance){
					if(denominator!=0)return WaterKinematicContactReason::Unsupported;
					const double sideTolerance=64*std::numeric_limits<double>::epsilon()*(1+std::abs(relative.x*line.y)+std::abs(relative.y*line.x));
					if(side!=0&&std::abs(side)<=sideTolerance)return WaterKinematicContactReason::Unsupported;
					// An exact internal shared-edge path has one continuous top.
					// Endpoint cuts preserve the deterministic first-triangle sampler.
					if(side==0&&glm::dot(direction,direction)>0){const double q=glm::dot(direction,direction);add(glm::dot(x-start,direction)/q);add(glm::dot(y-start,direction)/q);}
					continue;
				}
				const double t=cross(relative,line)/denominator,u=cross(relative,direction)/denominator;
				if(!std::isfinite(t)||!std::isfinite(u))return WaterKinematicContactReason::Unsupported;
				const double parameterError=128*std::numeric_limits<double>::epsilon()*(1+std::abs(t)+std::abs(u));
				if(t>=-parameterError&&t<=1+parameterError&&u>=-parameterError&&u<=1+parameterError
					&&(t<0||t>1||u<0||u>1))return WaterKinematicContactReason::Unsupported;
				if(t>=0&&t<=1&&u>=0&&u<=1)add(t);
			}
			std::sort(cuts.begin(),cuts.end());cuts.erase(std::unique(cuts.begin(),cuts.end()),cuts.end());
			if(cuts.size()>128)return WaterKinematicContactReason::Capacity;
			const auto partitions=cuts;
			for(std::size_t i=1;i<partitions.size();++i){
				const double lo=partitions[i-1],hi=partitions[i],middle=lo+(hi-lo)*.5;
				if(!(middle>lo&&middle<hi))return WaterKinematicContactReason::Unsupported;
				const auto point=Scene::ApplyWorldDelta(piece.from,{{},delta*middle});if(!point.Succeeded())return WaterKinematicContactReason::Unsupported;
				const auto wet=ClassifyWaterFootprint(boundary,point.position);if(!wet.Succeeded())return WaterKinematicContactReason::Unsupported;if(!wet.wet)continue;
				const WaterRiverTriangle* selected=nullptr;
				for(const auto& triangle:river.triangles){const auto membership=ClassifyWaterFootprint(triangle.projectedFootprint,point.position);if(!membership.Succeeded())return WaterKinematicContactReason::Unsupported;if(membership.wet){selected=&triangle;break;}}
				if(!selected)return WaterKinematicContactReason::Unsupported;
				const auto& x=river.vertices[selected->vertices[0]];const auto& y=river.vertices[selected->vertices[1]];const auto& z=river.vertices[selected->vertices[2]];
				const glm::dvec2 u{y.positionMetres.x-x.positionMetres.x,y.positionMetres.z-x.positionMetres.z},v{z.positionMetres.x-x.positionMetres.x,z.positionMetres.z-x.positionMetres.z};
				const double determinant=cross(u,v);if(!std::isfinite(determinant)||determinant==0)return WaterKinematicContactReason::Unsupported;
				const auto affine=[&](double value,double dy,double dz){const double sx=(dy*v.y-dz*u.y)/determinant,sz=(u.x*dz-v.x*dy)/determinant;return glm::dvec2{value+sx*(origin.offsetMetres.x-x.positionMetres.x)+sz*(origin.offsetMetres.z-x.positionMetres.z),sx*delta.x+sz*delta.z};};
				const auto top=affine(x.positionMetres.y,y.positionMetres.y-x.positionMetres.y,z.positionMetres.y-x.positionMetres.y);
				const auto depth=affine(x.bottomDepthMetres,y.bottomDepthMetres-x.bottomDepthMetres,z.bottomDepthMetres-x.bottomDepthMetres);
				const double signedStart=origin.offsetMetres.y-top.x,signedDelta=delta.y-top.y;
				const auto root=[&](double begin,double change,double threshold){if(!std::isfinite(begin)||!std::isfinite(change))return false;if(change!=0){const double t=(threshold-begin)/change;if(!std::isfinite(t))return false;if(t>lo&&t<hi)cuts.push_back(t);}return true;};
				// Surface queries remain wet down to the actual interpolated bottom.
				if(!root(signedStart,signedDelta,half-.01)||!root(signedStart,signedDelta,half+.01)||!root(signedStart+depth.x,signedDelta+depth.y,0))return WaterKinematicContactReason::Unsupported;
			}
			return WaterKinematicContactReason::Ready;
		}
	}
	WaterPiecewiseContactResult PrepareWaterPiecewiseContact(std::shared_ptr<const WaterSurfaceState> water,
		const ContactDraft::SourceKey& source,const ContactDraft::SourceKey& current,const ContactDraft::StepKey& step,
		const ContactDraft::History& prior,std::span<const WaterContactLinearPiece> pieces,double elapsed,double half)
	{
		WaterPiecewiseContactResult out;
		if(!water||pieces.empty()||pieces.size()>kMaximumWaterContactPieces||!std::isfinite(elapsed)||elapsed<=0
			||!std::isfinite(half)||half<=0||pieces.front().beginFraction!=0||pieces.back().endFraction!=1)return out;
		if(source!=current||water->sceneGeneration!=source.scene){out.reason=WaterKinematicContactReason::Stale;return out;}
		std::shared_ptr<const WaterPreparedBody> pool;
		for(const auto& body:water->bodies)if(body&&body->enabled){
			if(pool||!body->boundary||(body->outdoor?!IsCalmFiniteWaterContactBody(*body):!body->resources.empty())){out.reason=WaterKinematicContactReason::Unsupported;return out;}pool=body;
		}
		if(!pool)return out;
		if(pool->outdoor&&!water->disturbances.empty()){out.reason=WaterKinematicContactReason::Unsupported;return out;}
		std::vector<ContactDraft::Probe> probes;
		for(std::size_t p=0;p<pieces.size();++p){
			const auto& piece=pieces[p];
			if(!std::isfinite(piece.beginFraction)||!std::isfinite(piece.endFraction)||piece.beginFraction<0||piece.endFraction>1
				||piece.beginFraction>=piece.endFraction||(p&&(pieces[p-1].endFraction!=piece.beginFraction||pieces[p-1].to!=piece.from)))return out;
			const auto relative=Scene::LocalizeWorldPosition(piece.to,piece.from,16384);
			if(!relative.Succeeded())return out;
			const auto delta=relative.offsetMetres;const double span=piece.endFraction-piece.beginFraction;
			const auto velocity=delta/(elapsed*span);
			for(int axis=0;axis<3;++axis)if(!std::isfinite(velocity[axis]))return out;
			std::vector<double> cuts{0,1};
			if(pool->outdoor){
				const auto reason=OutdoorCuts(*pool,piece,delta,half,cuts);
				if(reason!=WaterKinematicContactReason::Ready){out.reason=reason;return out;}
			}else{
				const auto sweep=SweepWaterStillPoolLinearPath(*pool->boundary,{piece.from,piece.to,half,128});
				if(sweep.reason!=WaterPoolSweepReason::Complete){out.reason=sweep.reason==WaterPoolSweepReason::Capacity?WaterKinematicContactReason::Capacity:
					sweep.reason==WaterPoolSweepReason::UnsupportedSkimming?WaterKinematicContactReason::Skimming:WaterKinematicContactReason::Unsupported;return out;}
				if(!water->disturbances.empty()){
					const auto frozen=PrepareFrozenPoolContactPartition(water,*pool,piece.from,piece.to,half,.01,sweep);
					if(frozen.reason!=WaterPoolSweepReason::Complete){out.reason=frozen.reason==WaterPoolSweepReason::Capacity?WaterKinematicContactReason::Capacity:WaterKinematicContactReason::Unsupported;return out;}cuts=frozen.cuts;
				}else{
					for(const auto& interval:sweep.intervals){cuts.push_back(interval.begin);cuts.push_back(interval.end);}
					const auto from=Scene::LocalizeWorldPosition(piece.from,pool->boundary->waterlineOrigin,1000000);
					if(!from.Succeeded())return out;
					if(delta.y!=0)for(double threshold:{half-.01,half+.01}){const double t=(threshold-from.offsetMetres.y)/delta.y;if(t>0&&t<1)cuts.push_back(t);}
				}
			}
			std::sort(cuts.begin(),cuts.end());cuts.erase(std::unique(cuts.begin(),cuts.end()),cuts.end());
			// The ordinary reducer owns a fixed256-probe budget. Fail the whole
			// detached packet before publication rather than discard late pieces.
			if(probes.size()+cuts.size()+1>256){out.reason=WaterKinematicContactReason::Capacity;return out;}
			const auto append=[&](double t,std::optional<double> cut){
				const auto point=Scene::ApplyWorldDelta(piece.from,{{},delta*t});if(!point.Succeeded())return false;
				const auto fraction=[&](double f){return f==0?piece.beginFraction:f==1?piece.endFraction:piece.beginFraction+span*f;};
				ContactDraft::Probe probe{point.position,velocity,fraction(t),half};
				if(cut){const auto exact=Scene::ApplyWorldDelta(piece.from,{{},delta*(*cut)});if(!exact.Succeeded())return false;
					probe.transitionBoundary=ContactDraft::TransitionBoundary{fraction(*cut),exact.position};}
				probes.push_back(std::move(probe));return true;
			};
			if(!p&&!append(0,{}))return out;
			for(std::size_t i=1;i<cuts.size();++i){const double middle=(cuts[i-1]+cuts[i])*.5;
				if(middle<=cuts[i-1]||middle>=cuts[i]||!append(middle,cuts[i-1]))return out;}
			if(!append(1,1))return out;
		}
		auto initial=prior;
		if(initial.source.objectId==EMPTY_UUID){
			// An already-submerged genuine start is history, not an Entry event.
			ContactDraft::Observation start;if(ContactDraft::Observe(*water,probes.front(),start)!=ContactDraft::Reason::Complete)return out;
			initial.source=source;if(start.wet&&start.signedBottomDistance<-.01){initial.contacting=true;initial.body=start.surface.identity;initial.bodyComponentGeneration=pool->componentGeneration;}
		}
		out.contact=PrepareWaterInteractionContact(water,source,current,step,initial,probes,true);
		if(out.contact)out.reason=WaterKinematicContactReason::Ready;
		return out;
	}
}
