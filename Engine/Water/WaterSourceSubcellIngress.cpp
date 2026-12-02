// Conservative particle-in-cell deposit of the existing compact radial kernel.
#include "Water/WaterSourceSubcellIngress.h"
#include <algorithm>
#include <cmath>
#include <numbers>
namespace TerraEngine::Water
{
	WaterSourceScatterResult PrepareWaterSourceSubcellScatter(std::shared_ptr<const WaterRippleGrid> grid,
		std::shared_ptr<const WaterSourceStepRow> row,std::shared_ptr<const WaterSurfaceState> water,std::size_t index,WaterTime target)
	{
		WaterSourceScatterResult out;
		if(!grid||!grid->boundary||!row||!water||index>=row->impacts.size()||row->status!=WaterSourceRuntimeReason::None||!row->state) return out;
		const auto& hit=row->impacts[index];const auto& impulse=hit.impulse;
		if(!hit.emission||!hit.emission->recipe||!row->state->recipe||row->state->recipe->source!=row->source||row->source!=hit.key.source||row->source!=hit.emission->recipe->source
			||row->frame!=hit.key.frame||!hit.key.world.IsValid()||!hit.key.frame.IsValid()||!hit.key.providerTick||hit.key.segmentSequence!=hit.emission->sequence
			||impulse.sourceId!=row->source.objectId||impulse.sourceId==EMPTY_UUID||impulse.sequence!=hit.emission->sequence||!impulse.sequence
			||impulse.body!=grid->identity||hit.surface.identity!=grid->identity||impulse.position.cell!=hit.surface.surfacePosition.cell||impulse.position.offsetMetres!=hit.surface.surfacePosition.offsetMetres) return out;
		const auto body=std::find_if(water->bodies.begin(),water->bodies.end(),[&](const auto& b){return b&&b->identity==grid->identity;});
		if(body==water->bodies.end()||(*body)->boundary!=grid->boundary||(*body)->componentGeneration!=hit.bodyComponentGeneration
			||hit.surface.time.epoch!=water->time.epoch||hit.surface.time.tick!=water->time.tick||hit.surface.time.seconds!=water->time.seconds
			||hit.publicationRevision!=water->publicationRevision||water->sceneGeneration!=row->source.scene||hit.key.waterEpoch!=water->time.epoch
			||hit.key.waterTick!=water->time.tick||target.epoch!=water->time.epoch||target.tick!=impulse.targetTick||impulse.epoch!=target.epoch
			||target.tick<=water->time.tick||!std::isfinite(target.seconds)||target.seconds<=water->time.seconds)
		{out.reason=WaterSourceScatterReason::Stale;return out;}
		if(!std::isfinite(impulse.radiusMetres)||impulse.radiusMetres<=0||!std::isfinite(impulse.velocityImpulseMetresPerSecond)
			||std::abs(impulse.velocityImpulseMetresPerSecond)>grid->settings.maximumVelocityMetresPerSecond||grid->width<2||grid->height<2
			||grid->wet.size()!=std::size_t(grid->width)*grid->height||!std::isfinite(grid->cellSizeMetres.x)||!std::isfinite(grid->cellSizeMetres.y)
			||grid->cellSizeMetres.x<=0||grid->cellSizeMetres.y<=0||grid->width>kMaximumWaterRippleAxisCells||grid->height>kMaximumWaterRippleAxisCells
			||!std::isfinite(grid->minimumMetres.x)||!std::isfinite(grid->minimumMetres.y)) return out;
		if(impulse.radiusMetres>0.5*std::min(grid->cellSizeMetres.x,grid->cellSizeMetres.y)){out.reason=WaterSourceScatterReason::UnsupportedScale;return out;}
		const auto delta=Scene::LocalizeWorldPosition(impulse.position,grid->boundary->waterlineOrigin,2*kMaximumWaterBoundaryCoordinateMetres);
		if(!delta.Succeeded()) return out;const glm::dvec2 p{delta.offsetMetres.x,delta.offsetMetres.z};
		const auto q=(p-grid->minimumMetres)/grid->cellSizeMetres-glm::dvec2{.5};
		// No clamping or wet-node renormalization: either would move the centroid.
		if(q.x<0||q.y<0||q.x>=grid->width-1||q.y>=grid->height-1){out.reason=WaterSourceScatterReason::UnsupportedBoundary;return out;}
		const auto x=std::uint32_t(std::floor(q.x)),z=std::uint32_t(std::floor(q.y));const auto f=q-glm::dvec2{x,z};
		const auto low=grid->minimumMetres+(glm::dvec2{x,z}+glm::dvec2{.5})*grid->cellSizeMetres;
		const auto high=low+grid->cellSizeMetres;const auto a=glm::min(low,p-glm::dvec2{impulse.radiusMetres}),b=glm::max(high,p+glm::dvec2{impulse.radiusMetres});
		const std::array<glm::dvec2,4> corners{a,glm::dvec2{b.x,a.y},b,glm::dvec2{a.x,b.y}};
		for(std::size_t i=0;i<4;++i)if(!WaterPoolSegmentStaysWet(*grid->boundary,corners[i],corners[(i+1)%4])){out.reason=WaterSourceScatterReason::UnsupportedBoundary;return out;}
		// A dry hole or concave wall entirely inside the rectangle would evade
		// edge tests. Reject every boundary vertex inside/on the full rectangle.
		const auto inside=[&](const auto& ring){for(const auto& v:ring.vertices)if(v.x>=a.x&&v.x<=b.x&&v.y>=a.y&&v.y<=b.y)return true;return false;};
		if(inside(grid->boundary->outer)){out.reason=WaterSourceScatterReason::UnsupportedBoundary;return out;}
		for(const auto& hole:grid->boundary->cutouts)if(inside(hole)){out.reason=WaterSourceScatterReason::UnsupportedBoundary;return out;}
		for(std::uint32_t dz=0;dz<2;++dz)for(std::uint32_t dx=0;dx<2;++dx)
			if(!grid->wet[(z+dz)*grid->width+x+dx]){out.reason=WaterSourceScatterReason::UnsupportedBoundary;return out;}
		if(impulse.velocityImpulseMetresPerSecond==0){out.reason=WaterSourceScatterReason::NoImpulse;return out;}
		auto result=std::shared_ptr<WaterSourceSubcellScatter>(new WaterSourceSubcellScatter);result->grid=grid;result->row=row;result->water=water;result->index=index;result->target=target;
		// Integral over a disk of v*(1-rho^2)^2 is v*pi*r^2/3 (m^3/s).
		// This is local velocity-area, not water volume or an authored level change.
		result->integral=impulse.velocityImpulseMetresPerSecond*std::numbers::pi*impulse.radiusMetres*impulse.radiusMetres/3;
		const double amplitude=result->integral/(grid->cellSizeMetres.x*grid->cellSizeMetres.y);
		if(!std::isfinite(amplitude))return out;
		if(amplitude==0&&impulse.velocityImpulseMetresPerSecond!=0){out.reason=WaterSourceScatterReason::UnsupportedScale;return out;}
		for(std::uint32_t dz=0;dz<2;++dz)for(std::uint32_t dx=0;dx<2;++dx)
		{
			if(!grid->wet[(z+dz)*grid->width+x+dx]){out.reason=WaterSourceScatterReason::UnsupportedBoundary;return out;}
			const double w=(dx?f.x:1-f.x)*(dz?f.y:1-f.y);result->nodes[dz*2+dx]={x+dx,z+dz,amplitude*w};
		}
		out.reason=WaterSourceScatterReason::Ready;out.scatter=std::move(result);return out;
	}
}
