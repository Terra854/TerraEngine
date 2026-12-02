#include "Water/WaterSourceFrozenPool.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
namespace TerraEngine::Water
{
	namespace
	{
		bool Finite(glm::dvec3 v){return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);}
		double Cross(glm::dvec2 a,glm::dvec2 b){return std::fma(a.x,b.y,-a.y*b.x);}
		bool Convex(const WaterPreparedBoundary& b,double& orientation)
		{
			if(b.outer.vertices.size()<3||b.outer.vertices.size()>64)return false;
			double area=0;for(std::size_t i=0;i<b.outer.vertices.size();++i)area+=Cross(b.outer.vertices[i],b.outer.vertices[(i+1)%b.outer.vertices.size()]);
			if(!std::isfinite(area)||std::abs(area)<1e-12)return false;orientation=area>0?1:-1;
			for(std::size_t i=0;i<b.outer.vertices.size();++i){const auto a=b.outer.vertices[i],c=b.outer.vertices[(i+1)%b.outer.vertices.size()],d=b.outer.vertices[(i+2)%b.outer.vertices.size()];if(Cross(c-a,d-c)*orientation<=1e-12)return false;}return true;
		}
		// Certify the complete current polynomial interval. A rectangle with
		// four wet nodes can still contain a tiny dry hole; edge tests alone do
		// not find it, so contained boundary vertices are rejected as well.
		bool WetInterval(const FrozenPoolSourceBody& body,glm::dvec3 outlet,glm::dvec3 velocity,double low,double high,std::uint64_t& work)
		{
			const auto& boundary=*body.body->boundary;
			std::uint64_t edges=boundary.outer.vertices.size();for(const auto& hole:boundary.cutouts)edges+=hole.vertices.size();
			if(edges>kMaximumWaterBoundaryVertices||work>kMaximumWaterRippleBoundaryTests||edges>(kMaximumWaterRippleBoundaryTests-work)/20)return false;
			work+=20*edges;
			const glm::dvec2 first{outlet.x+velocity.x*low,outlet.z+velocity.z*low},last{outlet.x+velocity.x*high,outlet.z+velocity.z*high};
			const auto wet=[&](glm::dvec2 p){
				const auto world=Scene::ApplyWorldDelta(boundary.waterlineOrigin,{{},{p.x,0,p.y}});
				if(!world.Succeeded())return false;const auto sample=ClassifyWaterFootprint(boundary,world.position);return sample.Succeeded()&&sample.wet;
			};
			if(!wet(first)||!wet(last)||!WaterPoolSegmentStaysWet(boundary,first,last))return false;
			if(!body.frame)return true;const auto& g=*body.frame->grid;
			const glm::dvec2 middle{outlet.x+velocity.x*((low+high)*.5),outlet.z+velocity.z*((low+high)*.5)};
			const auto q=(middle-g.minimumMetres)/g.cellSizeMetres-glm::dvec2{.5};
			const auto x=static_cast<std::uint32_t>(std::floor(std::clamp(q.x,0.0,double(g.width-1))));
			const auto z=static_cast<std::uint32_t>(std::floor(std::clamp(q.y,0.0,double(g.height-1))));
			const auto xx=std::min(x+1,g.width-1),zz=std::min(z+1,g.height-1);
			for(const auto cell:std::array{z*g.width+x,z*g.width+xx,zz*g.width+x,zz*g.width+xx})if(g.wet[cell]!=1)return false;
			const auto node=[&](std::uint32_t ix,std::uint32_t iz){return g.minimumMetres+(glm::dvec2{ix,iz}+glm::dvec2{.5})*g.cellSizeMetres;};
			const auto a=glm::min(node(x,z),glm::min(first,last)),b=glm::max(node(xx,zz),glm::max(first,last));
			const std::array<glm::dvec2,4> corners{a,glm::dvec2{b.x,a.y},b,glm::dvec2{a.x,b.y}};
			for(std::size_t i=0;i<4;++i)if(!wet(corners[i])||!WaterPoolSegmentStaysWet(boundary,corners[i],corners[(i+1)%4]))return false;
			const auto contains=[&](const WaterRing& ring){for(const auto& p:ring.vertices)if(p.x>=a.x&&p.x<=b.x&&p.y>=a.y&&p.y<=b.y)return true;return false;};
			if(contains(boundary.outer))return false;for(const auto& hole:boundary.cutouts)if(contains(hole))return false;
			// Reuse the real solver validator and exact canonical stencil. This
			// also detects bad settings and rounding onto a different support.
			const auto point=Scene::ApplyWorldDelta(boundary.waterlineOrigin,{{},{middle.x,0,middle.y}});
			if(!point.Succeeded())return false;const auto stencil=PrepareWaterRippleStencil(body.frame->grid,point.position);
			const std::array expected{z*g.width+x,z*g.width+xx,zz*g.width+x,zz*g.width+xx};
			if(stencil.reason!=WaterRippleReason::None||!stencil.stencil.wet||stencil.stencil.count!=4)return false;
			for(std::size_t i=0;i<4;++i)if(stencil.stencil.cells[i]!=expected[i])return false;
			return true;
		}
		double Read(const FrozenPoolSourceBody& body,std::uint32_t x,std::uint32_t z)
		{
			if(!body.frame)return 0;const auto& g=*body.frame->grid;const auto at=body.tileLookup[(z/16)*g.tilesX+x/16];
			return at<0?0:body.frame->tiles[std::size_t(at)].displacementMetres[(z%16)*16+x%16];
		}
		struct Polynomial {double a=0,b=0,c=0;};
		Polynomial Difference(const FrozenPoolSourceBody& body,glm::dvec3 outlet,glm::dvec3 velocity,double gravity,double middle)
		{
			if(!body.frame)return {.5*gravity,velocity.y+gravity*middle,outlet.y+velocity.y*middle+.5*gravity*middle*middle};
			const auto& g=*body.frame->grid;std::uint32_t x,z;double u0,u1,v0,v1;
			const auto axis=[](double p,double speed,double low,double spacing,std::uint32_t count,double t,std::uint32_t& index,double& base,double& slope)
			{const double q=(p+speed*t-low)/spacing-.5;if(q<=0){index=0;base=slope=0;}else if(q>=count-1){index=count-1;base=slope=0;}else{index=std::uint32_t(std::floor(q));base=q-index;slope=speed/spacing;}};
			axis(outlet.x,velocity.x,g.minimumMetres.x,g.cellSizeMetres.x,g.width,middle,x,u0,u1);axis(outlet.z,velocity.z,g.minimumMetres.y,g.cellSizeMetres.y,g.height,middle,z,v0,v1);
			const double h00=Read(body,x,z),h10=Read(body,std::min(x+1,g.width-1),z),h01=Read(body,x,std::min(z+1,g.height-1)),h11=Read(body,std::min(x+1,g.width-1),std::min(z+1,g.height-1));
			const double dx=h10-h00,dz=h01-h00,mixed=h11-h10-h01+h00;
			return {.5*gravity-mixed*u1*v1,velocity.y+gravity*middle-dx*u1-dz*v1-mixed*(u0*v1+u1*v0),outlet.y+velocity.y*middle+.5*gravity*middle*middle-h00-dx*u0-dz*v0-mixed*u0*v0};
		}
		bool Roots(Polynomial p,std::array<double,2>& roots,std::uint32_t& count)
		{
			count=0;if(!std::isfinite(p.a)||!std::isfinite(p.b)||!std::isfinite(p.c))return false;
			if(p.a==0){if(p.b==0)return std::abs(p.c)>1e-7;roots[count++]=-p.c/p.b;return std::isfinite(roots[0]);}
			const double square=p.b*p.b,product=4*p.a*p.c,discriminant=std::fma(p.b,p.b,-product),guard=64*std::numeric_limits<double>::epsilon()*std::max({square,std::abs(product),1e-20});
			// Near-double roots do not establish an entering crossing. Do not
			// manufacture a complete miss from numerically ambiguous tangency.
			if(std::abs(discriminant)<=guard)return false;if(discriminant<0)return true;
			const double q=-.5*(p.b+std::copysign(std::sqrt(discriminant),p.b));if(q==0)return false;
			roots[count++]=q/p.a;roots[count++]=p.c/q;if(roots[1]<roots[0])std::swap(roots[0],roots[1]);return std::isfinite(roots[0])&&std::isfinite(roots[1]);
		}
	}
	FrozenPoolSourcePreparation PrepareFrozenPoolSourceTraversal(std::shared_ptr<const WaterSurfaceState> water)
	{
		FrozenPoolSourcePreparation out;if(!water||!water->sceneGeneration||!water->publicationRevision||!water->time.epoch||!std::isfinite(water->time.seconds)||water->time.seconds<0||water->bodies.size()>8)return out;
		auto result=std::make_shared<FrozenPoolSourceTraversal>();result->water=water;
		for(std::size_t i=0;i<water->disturbances.size();++i)if(i&&!(water->disturbances[i-1].identity.objectId<water->disturbances[i].identity.objectId))return out;
		for(std::size_t index=0;index<water->bodies.size();++index)
		{for(std::size_t prior=0;prior<index;++prior)if(water->bodies[index]&&water->bodies[prior]&&water->bodies[index]->identity.objectId==water->bodies[prior]->identity.objectId)return out;}
		for(const auto& body:water->bodies)
		{
			if(!body)return out;if(!body->enabled)continue;if(body->outdoor){out.status=WaterSourceWetStatus::Unsupported;return out;}
			if(!body->boundary||body->identity.objectId==EMPTY_UUID||body->identity.sceneGeneration!=water->sceneGeneration||!body->identity.objectGeneration||!body->identity.authoredRevision||!body->componentGeneration||!body->transformRevision)return out;
			double orientation=0;if(!Convex(*body->boundary,orientation)){out.status=WaterSourceWetStatus::Unsupported;return out;}
			FrozenPoolSourceBody prepared;prepared.body=body;
			const auto row=std::find_if(water->disturbances.begin(),water->disturbances.end(),[&](const auto& r){return r.identity.objectId==body->identity.objectId;});
			if(row!=water->disturbances.end())
			{
				if(row->identity!=body->identity||row->componentGeneration!=body->componentGeneration||row->transformRevision!=body->transformRevision)return out;
				if(row->frame)
				{
					const auto& f=*row->frame;if(!f.grid||f.grid->identity!=body->identity||f.grid->boundary!=body->boundary||f.time.epoch!=water->time.epoch||f.time.tick!=water->time.tick||f.time.seconds!=water->time.seconds)return out;
					if(row->applySurfaceDisplacement&&!f.tiles.empty())
					{
						const auto& g=*f.grid;if(!row->mesh||row->mesh->grid!=f.grid||g.width<2||g.height<2||g.width>512||g.height>512||g.tilesX!=(g.width+15)/16||g.tilesZ!=(g.height+15)/16||g.wet.size()!=std::size_t(g.width)*g.height)return out;
						// A remote dry cell is not evidence about this trajectory. Mixed
						// stencils are rejected per visited interval below, before roots.
						if(!std::isfinite(g.minimumMetres.x)||!std::isfinite(g.minimumMetres.y)||!std::isfinite(g.cellSizeMetres.x)||!std::isfinite(g.cellSizeMetres.y)
							||g.cellSizeMetres.x<.001||g.cellSizeMetres.y<.001||std::any_of(g.wet.begin(),g.wet.end(),[](auto wet){return wet>1;}))return out;
						prepared.frame=row->frame;prepared.tileLookup.assign(std::size_t(g.tilesX)*g.tilesZ,-1);std::uint32_t previous=0;
						if(f.tiles.size()>kMaximumWaterRippleActiveTiles)return out;
						for(std::size_t t=0;t<f.tiles.size();++t){const auto& tile=f.tiles[t];if(tile.tileIndex>=prepared.tileLookup.size()||(t&&tile.tileIndex<=previous))return out;previous=tile.tileIndex;prepared.tileLookup[tile.tileIndex]=std::int32_t(t);
							for(std::size_t n=0;n<tile.displacementMetres.size();++n)if(!std::isfinite(tile.displacementMetres[n])||std::abs(tile.displacementMetres[n])>g.settings.maximumDisplacementMetres||!std::isfinite(tile.verticalVelocityMetresPerSecond[n])||std::abs(tile.verticalVelocityMetresPerSecond[n])>g.settings.maximumVelocityMetresPerSecond||!std::isfinite(tile.waveVelocityMetresPerSecond[n])||std::abs(tile.waveVelocityMetresPerSecond[n])>g.settings.maximumVelocityMetresPerSecond)return out;}
					}
				}
			}
			result->bodies.push_back(std::move(prepared));
		}
		out.status=WaterSourceWetStatus::Complete;out.value=result;return out;
	}
	WaterSourceWetReceipt TraceFrozenPoolSource(const FrozenPoolSourceTraversal& traversal,const WaterSourceSweep& sweep,std::uint32_t maximumIntervals,std::uint32_t maximumCandidates)
	{
		WaterSourceWetReceipt out;out.sweep=sweep;const auto unsupported=[&]{out.status=WaterSourceWetStatus::Unsupported;out.candidates.clear();return out;};
		if(!traversal.water||sweep.water!=traversal.water||!sweep.emission||!sweep.emission->recipe||sweep.key.source!=sweep.emission->recipe->source||sweep.key.source.scene!=traversal.water->sceneGeneration||sweep.key.source.objectId==EMPTY_UUID||!sweep.key.source.objectGeneration||!sweep.key.source.componentGeneration||!sweep.key.world.IsValid()||!sweep.key.frame.IsValid()||!sweep.key.providerTick||sweep.key.segmentSequence!=sweep.emission->sequence||!sweep.key.segmentSequence
			||sweep.key.waterEpoch!=traversal.water->time.epoch||sweep.key.waterTick!=traversal.water->time.tick||!std::isfinite(sweep.beginAgeSeconds)||!std::isfinite(sweep.endAgeSeconds)||sweep.beginAgeSeconds<0||sweep.endAgeSeconds<=sweep.beginAgeSeconds||!maximumIntervals||maximumIntervals>2048||!maximumCandidates||maximumCandidates>256){out.status=WaterSourceWetStatus::Invalid;return out;}
		const auto& e=*sweep.emission;if(!Finite(e.initialVelocity)||!Finite(e.gravity)){out.status=WaterSourceWetStatus::Invalid;return out;}if(e.gravity.x!=0||e.gravity.z!=0||std::abs(e.gravity.y)>100||glm::length(e.initialVelocity)>200||sweep.endAgeSeconds>30)return unsupported();
		const auto actualStart=SampleWaterSourceBallistic(e,sweep.beginAgeSeconds),actualEnd=SampleWaterSourceBallistic(e,sweep.endAgeSeconds);if(!actualStart.Succeeded()||!actualEnd.Succeeded()||actualStart.position!=sweep.start||actualEnd.position!=sweep.end){out.status=WaterSourceWetStatus::Invalid;return out;}
		std::uint32_t visited=0;std::uint64_t boundaryWork=0;
		for(const auto& body:traversal.bodies)
		{
			const auto local=Scene::LocalizeWorldPosition(e.recipe->outlet.position,body.body->boundary->waterlineOrigin,8192);if(!local.Succeeded())return unsupported();const auto p=local.offsetMetres;const auto v=e.initialVelocity;
			double orientation=0;if(!Convex(*body.body->boundary,orientation))return unsupported();double low=sweep.beginAgeSeconds,high=sweep.endAgeSeconds;bool miss=false;
			const auto& ring=body.body->boundary->outer.vertices;
			for(std::size_t i=0;i<ring.size();++i){const auto a=ring[i],edge=ring[(i+1)%ring.size()]-a;const double base=orientation*Cross(edge,{p.x-a.x,p.z-a.y}),slope=orientation*Cross(edge,{v.x,v.z});
				if(slope==0){if(base==0)return unsupported();if(base<0){miss=true;break;}}
				else{if(std::abs(slope)<1e-12)return unsupported();const double t=-base/slope;if(!std::isfinite(t))return unsupported();if(slope>0)low=std::max(low,t);else high=std::min(high,t);}}
			if(miss||low>high)continue;if(high-low<1e-12)return unsupported();
			std::vector<double> cuts{low,high};if(body.frame){const auto& g=*body.frame->grid;const auto axis=[&](double origin,double speed,double minimum,double cell,std::uint32_t count){if(speed==0)return;for(std::uint32_t i=0;i<count;++i){const double t=(minimum+(i+.5)*cell-origin)/speed;if(t>low&&t<high)cuts.push_back(t);}};axis(p.x,v.x,g.minimumMetres.x,g.cellSizeMetres.x,g.width);axis(p.z,v.z,g.minimumMetres.y,g.cellSizeMetres.y,g.height);}
			std::sort(cuts.begin(),cuts.end());cuts.erase(std::unique(cuts.begin(),cuts.end()),cuts.end());if(cuts.size()-1>maximumIntervals-visited)return unsupported();visited+=std::uint32_t(cuts.size()-1);
			// Certify every traversed cell before accepting even an early hit.
			// A later dry/cutout interval cannot be reported as a complete sweep.
			for(std::size_t i=0;i+1<cuts.size();++i)
				if(cuts[i+1]-cuts[i]<1e-12||!WetInterval(body,p,v,cuts[i],cuts[i+1],boundaryWork))return unsupported();
			for(std::size_t i=0;i+1<cuts.size();++i)
			{
				if(cuts[i+1]-cuts[i]<1e-12)return unsupported();const double middle=(cuts[i]+cuts[i+1])*.5;const auto polynomial=Difference(body,p,v,e.gravity.y,middle);std::array<double,2> roots{};std::uint32_t count=0;if(!Roots(polynomial,roots,count))return unsupported();bool found=false;
				for(std::uint32_t r=0;r<count;++r){const double age=middle+roots[r];if(age<cuts[i]||age>cuts[i+1])continue;const double derivative=2*polynomial.a*roots[r]+polynomial.b;if(derivative>=0)continue;if(std::abs(derivative)<1e-10)return unsupported();
					const double margin=1e-10*std::max(1.0,std::abs(age));if((std::abs(age-cuts[i])<=margin&&cuts[i]!=sweep.beginAgeSeconds)||(std::abs(age-cuts[i+1])<=margin&&cuts[i+1]!=sweep.endAgeSeconds))return unsupported();
					const auto point=SampleWaterSourceBallistic(e,age);if(!point.Succeeded())return unsupported();const auto sampled=SampleWaterSurfaceBody(*traversal.water,body.body->identity,point.position);if(!sampled.Succeeded()||!sampled.sample)return unsupported();
					const auto residual=Scene::LocalizeWorldPosition(point.position,sampled.sample->surfacePosition,1);if(!residual.Succeeded()||std::abs(residual.offsetMetres.y)>1e-7||glm::dot(v+e.gravity*age,sampled.sample->normal)>=-1e-10)return unsupported();
					if(out.candidates.size()>=maximumCandidates)return unsupported();out.candidates.push_back({body.body->identity,body.body->componentGeneration,(age-sweep.beginAgeSeconds)/(sweep.endAgeSeconds-sweep.beginAgeSeconds),point.position});found=true;break;
				}
				if(found)break;
				const auto value=[&](double age){const double t=age-middle;return std::fma(polynomial.a,t*t,std::fma(polynomial.b,t,polynomial.c));};
				double nearest=std::min(std::abs(value(cuts[i])),std::abs(value(cuts[i+1])));
				if(polynomial.a!=0){const double stationary=middle-polynomial.b/(2*polynomial.a);if(stationary>=cuts[i]&&stationary<=cuts[i+1])nearest=std::min(nearest,std::abs(value(stationary)));}
				if(nearest<=1e-7)return unsupported();
			}
		}
		std::sort(out.candidates.begin(),out.candidates.end(),[](const auto& a,const auto& b){return a.fraction<b.fraction||(a.fraction==b.fraction&&a.body.objectId<b.body.objectId);});out.status=WaterSourceWetStatus::Complete;return out;
	}
}
