#include "Water/WaterFrozenPoolContact.h"
#include "Water/WaterSourceFrozenPool.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
namespace TerraEngine::Water
{
	namespace
	{
		// A remote dry cell does not invalidate a safe interior trajectory. Only
		// a complete wet bilinear support may use the polynomial below; mixed
		// wet-normalized stencils remain unsupported rather than leaking holes.
		bool SupportsWetInterval(const FrozenPoolSourceBody& frozen,glm::dvec3 p,glm::dvec3 d,double begin,double end,std::uint64_t& work)
		{
			if(!frozen.frame)return true;const auto& grid=*frozen.frame->grid;const auto& boundary=*frozen.body->boundary;
			std::uint64_t edges=boundary.outer.vertices.size();for(const auto& hole:boundary.cutouts)edges+=hole.vertices.size();
			if(edges>kMaximumWaterBoundaryVertices||work>kMaximumWaterRippleBoundaryTests||edges>(kMaximumWaterRippleBoundaryTests-work)/20)return false;work+=20*edges;
			const auto world=[&](glm::dvec2 point){return Scene::ApplyWorldDelta(boundary.waterlineOrigin,{{},{point.x,0,point.y}});};
			const auto wet=[&](glm::dvec2 point){const auto at=world(point);if(!at.Succeeded())return false;const auto value=ClassifyWaterFootprint(boundary,at.position);return value.Succeeded()&&value.wet;};
			const glm::dvec2 first{p.x+d.x*begin,p.z+d.z*begin},last{p.x+d.x*end,p.z+d.z*end},middle{p.x+d.x*((begin+end)*.5),p.z+d.z*((begin+end)*.5)};
			if(!wet(first)||!wet(last)||!WaterPoolSegmentStaysWet(boundary,first,last))return false;
			const auto q=(middle-grid.minimumMetres)/grid.cellSizeMetres-glm::dvec2{.5};
			const auto x=std::uint32_t(std::floor(std::clamp(q.x,0.0,double(grid.width-1)))),z=std::uint32_t(std::floor(std::clamp(q.y,0.0,double(grid.height-1))));
			const auto xx=std::min(x+1,grid.width-1),zz=std::min(z+1,grid.height-1);
			const std::array cells{z*grid.width+x,z*grid.width+xx,zz*grid.width+x,zz*grid.width+xx};for(const auto cell:cells)if(grid.wet[cell]!=1)return false;
			const auto node=[&](std::uint32_t a,std::uint32_t b){return grid.minimumMetres+(glm::dvec2{a,b}+glm::dvec2{.5})*grid.cellSizeMetres;};
			const auto a=glm::min(node(x,z),glm::min(first,last)),b=glm::max(node(xx,zz),glm::max(first,last));
			const std::array<glm::dvec2,4> corners{a,glm::dvec2{b.x,a.y},b,glm::dvec2{a.x,b.y}};
			for(std::size_t i=0;i<4;++i)if(!wet(corners[i])||!WaterPoolSegmentStaysWet(boundary,corners[i],corners[(i+1)%4]))return false;
			const auto contains=[&](const WaterRing& ring){for(const auto& v:ring.vertices)if(v.x>=a.x&&v.x<=b.x&&v.y>=a.y&&v.y<=b.y)return true;return false;};
			if(contains(boundary.outer))return false;for(const auto& hole:boundary.cutouts)if(contains(hole))return false;
			const auto at=world(middle);if(!at.Succeeded())return false;const auto stencil=PrepareWaterRippleStencil(frozen.frame->grid,at.position);
			if(stencil.reason!=WaterRippleReason::None||!stencil.stencil.wet||stencil.stencil.count!=4)return false;
			for(std::size_t i=0;i<4;++i)if(stencil.stencil.cells[i]!=cells[i])return false;
			return true;
		}

		double Read(const FrozenPoolSourceBody& body,std::uint32_t x,std::uint32_t z)
		{
			if(!body.frame)return 0;
			const auto& grid=*body.frame->grid;
			const auto tile=body.tileLookup[(z/16)*grid.tilesX+x/16];
			return tile<0?0:body.frame->tiles[std::size_t(tile)].displacementMetres[(z%16)*16+x%16];
		}
		struct Polynomial {double a=0,b=0,c=0;};
		// Within one bilinear cell, height on a straight XZ path is quadratic.
		// Coefficients are localized at the interval midpoint to avoid world-Y
		// precision loss. Clamp regions use a zero slope exactly like the sampler.
		Polynomial Difference(const FrozenPoolSourceBody& body,glm::dvec3 p,glm::dvec3 d,double middle)
		{
			if(!body.frame)return {0,d.y,p.y+d.y*middle};
			const auto& grid=*body.frame->grid;
			std::uint32_t x=0,z=0;double u=0,du=0,v=0,dv=0;
			const auto axis=[](double origin,double delta,double low,double spacing,std::uint32_t count,double t,std::uint32_t& index,double& base,double& slope)
			{
				const double q=(origin+delta*t-low)/spacing-.5;
				if(q<=0){index=0;base=slope=0;}
				else if(q>=count-1){index=count-1;base=slope=0;}
				else{index=std::uint32_t(std::floor(q));base=q-index;slope=delta/spacing;}
			};
			axis(p.x,d.x,grid.minimumMetres.x,grid.cellSizeMetres.x,grid.width,middle,x,u,du);
			axis(p.z,d.z,grid.minimumMetres.y,grid.cellSizeMetres.y,grid.height,middle,z,v,dv);
			const double h00=Read(body,x,z),h10=Read(body,std::min(x+1,grid.width-1),z);
			const double h01=Read(body,x,std::min(z+1,grid.height-1)),h11=Read(body,std::min(x+1,grid.width-1),std::min(z+1,grid.height-1));
			const double dx=h10-h00,dz=h01-h00,mixed=h11-h10-h01+h00;
			return {-mixed*du*dv,d.y-dx*du-dz*dv-mixed*(u*dv+du*v),p.y+d.y*middle-h00-dx*u-dz*v-mixed*u*v};
		}
		bool Roots(Polynomial p,std::array<double,2>& roots,std::size_t& count)
		{
			count=0;
			if(!std::isfinite(p.a)||!std::isfinite(p.b)||!std::isfinite(p.c))return false;
			const double epsilon=128*std::numeric_limits<double>::epsilon()*std::max(1.0,std::abs(p.c));
			if(std::abs(p.a)+std::abs(p.b)+std::abs(p.c)<=epsilon)return false;
			if(p.a==0){if(p.b==0)return std::abs(p.c)>epsilon;roots[count++]=-p.c/p.b;return std::isfinite(roots[0]);}
			const double product=4*p.a*p.c,disc=std::fma(p.b,p.b,-product);
			const double guard=64*std::numeric_limits<double>::epsilon()*std::max({p.b*p.b,std::abs(product),1e-20});
			if(std::abs(disc)<=guard)return false;
			if(disc<0)return true;
			const double q=-.5*(p.b+std::copysign(std::sqrt(disc),p.b));
			if(q==0)return false;
			roots[count++]=q/p.a;roots[count++]=p.c/q;
			return std::isfinite(roots[0])&&std::isfinite(roots[1]);
		}
	}
	FrozenPoolContactPartition PrepareFrozenPoolContactPartition(std::shared_ptr<const WaterSurfaceState> water,
		const WaterPreparedBody& body,const Scene::WorldPosition& from,const Scene::WorldPosition& to,
		double half,double hysteresis,const WaterPoolSweepResult& footprint)
	{
		FrozenPoolContactPartition out;
		if(!water||water->disturbances.size()!=1)return out;
		// Reuse the actual Source frozen-root qualification: exact body/grid/time,
		// bounded finite tiles and convex outer footprint. Wet cells qualify below.
		// Ordinary undisturbed rings/holes continue through the original kernel.
		const auto prepared=PrepareFrozenPoolSourceTraversal(water);
		if(prepared.status!=WaterSourceWetStatus::Complete||!prepared.value||prepared.value->bodies.size()!=1
			||prepared.value->bodies.front().body.get()!=&body)return out;
		const auto& frozen=prepared.value->bodies.front();
		const auto a=Scene::LocalizeWorldPosition(from,body.boundary->waterlineOrigin,8192);
		const auto b=Scene::LocalizeWorldPosition(to,body.boundary->waterlineOrigin,8192);
		if(!a.Succeeded()||!b.Succeeded())return out;
		const auto p=a.offsetMetres,d=b.offsetMetres-p;
		std::vector<double> cells{0,1};
		if(d.y!=0){const double t=(-body.boundary->bottomDepthMetres-p.y)/d.y;if(t>0&&t<1)cells.push_back(t);}
		for(const auto& interval:footprint.intervals){cells.push_back(interval.begin);cells.push_back(interval.end);}
		if(frozen.frame)
		{
			const auto& grid=*frozen.frame->grid;
			const auto axis=[&](double origin,double delta,double low,double spacing,std::uint32_t count)
			{
				if(delta==0)return;
				for(std::uint32_t i=0;i<count;++i){const double t=(low+(i+.5)*spacing-origin)/delta;if(t>0&&t<1)cells.push_back(t);}
			};
			axis(p.x,d.x,grid.minimumMetres.x,grid.cellSizeMetres.x,grid.width);
			axis(p.z,d.z,grid.minimumMetres.y,grid.cellSizeMetres.y,grid.height);
		}
		std::sort(cells.begin(),cells.end());cells.erase(std::unique(cells.begin(),cells.end()),cells.end());
		if(cells.size()>126){out.reason=WaterPoolSweepReason::Capacity;return out;}
		out.cuts=cells;std::uint64_t boundaryWork=0;
		for(std::size_t i=1;i<cells.size();++i)
		{
			const double middle=(cells[i-1]+cells[i])*.5;
			if(middle==cells[i-1]||middle==cells[i])return {};
			const auto center=Scene::ApplyWorldDelta(from,{{},d*middle});if(!center.Succeeded())return {};
			const auto footprintAtCenter=ClassifyWaterFootprint(*body.boundary,center.position);if(!footprintAtCenter.Succeeded())return {};
			// Footprint cuts already partition dry intervals. Height is irrelevant
			// there; a wet interval needs every actual stencil to be certified.
			if(!footprintAtCenter.wet)continue;
			if(!SupportsWetInterval(frozen,p,d,cells[i-1],cells[i],boundaryWork)){out.reason=WaterPoolSweepReason::NumericallyAmbiguous;return out;}
			const auto polynomial=Difference(frozen,p,d,middle);
			// Every signed-thickness and hysteresis threshold has an exact cut.
			// A tangent, constant threshold or unresolved near-double root fails
			// closed rather than granting complete coverage from endpoint signs.
			for(double threshold:{-half,half,half-hysteresis,half+hysteresis})
			{
				auto equation=polynomial;equation.c-=threshold;
				std::array<double,2> roots{};std::size_t count=0;
				if(!Roots(equation,roots,count)){out.reason=WaterPoolSweepReason::UnsupportedSkimming;return out;}
				for(std::size_t j=0;j<count;++j)
				{
					const double t=middle+roots[j];
					if(t>cells[i-1]&&t<cells[i])out.cuts.push_back(t);
				}
			}
			// Check the polynomial against the authoritative bilinear sampler.
			// This is a numerical-consistency guard, never an enlarged wet band.
			const auto at=Scene::ApplyWorldDelta(from,{{},d*middle});
			if(!at.Succeeded())return {};
			const auto footprintAt=ClassifyWaterFootprint(*body.boundary,at.position);
			if(!footprintAt.Succeeded())return {};
			if(footprintAt.wet)
			{
				const auto sample=SampleWaterSurfaceBody(*water,body.identity,at.position);
				// Points below the authored floor have no Surface sample. Their
				// own floor cuts are already supplied by the still-volume kernel.
				if(sample.sample)
				{
					const auto residual=Scene::LocalizeWorldPosition(at.position,sample.sample->surfacePosition,8192);
					const double guard=256*std::numeric_limits<double>::epsilon()*std::max({1.0,std::abs(p.y),std::abs(d.y)});
					if(!sample.Succeeded()||!residual.Succeeded()||std::abs(residual.offsetMetres.y-polynomial.c)>guard)return {};
				}
				else if(!sample.Succeeded()||p.y+d.y*middle>=-body.boundary->bottomDepthMetres)return {};
			}
		}
		std::sort(out.cuts.begin(),out.cuts.end());out.cuts.erase(std::unique(out.cuts.begin(),out.cuts.end()),out.cuts.end());
		out.reason=out.cuts.size()>126?WaterPoolSweepReason::Capacity:WaterPoolSweepReason::Complete;
		if(out.reason!=WaterPoolSweepReason::Complete)out.cuts.clear();
		return out;
	}
	bool MatchesFrozenPoolContactResources(std::shared_ptr<const WaterSurfaceState> water,const WaterPreparedBody& body,
		const WaterBodyDisturbanceState* field,const std::shared_ptr<const WaterPoolPreparedResources>& resource)
	{
		const auto prepared=PrepareFrozenPoolSourceTraversal(water);
		if(prepared.status!=WaterSourceWetStatus::Complete||!prepared.value||prepared.value->bodies.size()!=1
			||prepared.value->bodies.front().body.get()!=&body)return false;
		if(water->disturbances.empty())return !field;
		if(water->disturbances.size()!=1||!resource||!resource->controls)return false;
		const auto row=std::find_if(water->disturbances.begin(),water->disturbances.end(),[&](const auto& item){return item.identity==body.identity;});
		return row!=water->disturbances.end()&&field==&*row&&field->frame&&resource&&field->preparedResources==resource
			&&field->frame->grid==resource->grid&&MatchesWaterPoolPreparedMesh(*field)&&field->controls==resource->controls
			&&field->simulationEnabled==resource->controls->simulationEnabled
			&&field->applySurfaceDisplacement==resource->controls->applySurfaceDisplacement;
	}
}
