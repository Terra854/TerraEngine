#include "Water/WaterContactSubcellIngress.h"
#include "Water/WaterNativeContactPublication.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
namespace TerraEngine::Water
{
	const WaterRippleImpulse& WaterContactSubcellScatter::Impulse() const noexcept{return authority->rows[rowIndex].preparedImpulses[impulseIndex];}
	WaterContactScatterResult PrepareWaterContactSubcellScatter(std::shared_ptr<const WaterRippleGrid> grid,
		std::shared_ptr<const WaterNativeContactPublication> authority,std::size_t rowIndex,std::size_t impulseIndex,WaterTime target)
	{
		WaterContactScatterResult out;
		if(!grid||!grid->boundary||!authority||!authority->surface||rowIndex>=authority->rows.size())return out;
		const auto& row=authority->rows[rowIndex];if(impulseIndex>=row.preparedImpulses.size())return out;
		const auto& impulse=row.preparedImpulses[impulseIndex];const auto& root=*authority->surface;
		// Geometry and provider authority do not extend the impulse lifetime.
		// A retained tuple may create scatter only for its admitted next tick.
		if(target.epoch!=root.time.epoch||root.time.tick==std::numeric_limits<std::uint64_t>::max()
			||target.tick!=root.time.tick+1||impulse.epoch!=target.epoch||impulse.targetTick!=target.tick
			||!std::isfinite(target.seconds)||target.seconds<=root.time.seconds)return out;
		const auto sameTime=[](WaterTime a,WaterTime b){return a.epoch==b.epoch&&a.tick==b.tick&&a.seconds==b.seconds;};
		if(!authority->schedule||authority->schedule->guard!=authority->guard||!authority->inputGeneration
			||authority->guard.sceneGeneration!=root.sceneGeneration||authority->guard.waterEpoch!=root.time.epoch
			||!authority->guard.authoredRevision||!authority->guard.physicsScheduleGeneration
			||row.recipe.source.scene!=root.sceneGeneration||!row.recipe.source.objectGeneration||!row.recipe.source.componentGeneration
			||!row.recipe.rigidComponentGeneration)return out;
		if(row.status!=WaterNativeContactStatus::Observed||!HasWaterNativeContactAuthority(row)
			||impulse.sourceId!=row.recipe.source.objectId||!impulse.sequence)return out;
		const auto body=std::find_if(root.bodies.begin(),root.bodies.end(),[&](const auto& b){return b&&b->enabled&&b->identity==impulse.body;});
		if(body==root.bodies.end()||(*body)->boundary!=grid->boundary||(*body)->outdoor||!(*body)->resources.empty())return out;
		const auto mark=std::find_if(row.observedMarks.begin(),row.observedMarks.end(),[&](const auto& m){return m.source==row.recipe.source&&m.body==impulse.body
			&&m.sequence==impulse.sequence&&m.position==impulse.position&&m.radiusMetres==impulse.radiusMetres&&sameTime(m.time,root.time)
			&&m.providerTick==WaterNativeContactProviderTick(row)&&m.componentGeneration==(*body)->componentGeneration&&m.transformRevision==(*body)->transformRevision;});
		if(mark==row.observedMarks.end())return out;
		const bool completed=std::any_of(authority->completed.begin(),authority->completed.end(),[&](const auto& done){return done&&sameTime(done->token.waterTime,root.time)
			&&done->token.frame==row.recipe.frame&&done->token.request.tick==mark->providerTick
			&&std::any_of(authority->schedule->slots.begin(),authority->schedule->slots.end(),[&](const auto& slot){return sameTime(slot.time,root.time)
				&&std::any_of(slot.consumers.begin(),slot.consumers.end(),[&](const auto& token){return token.scheduleId==done->token.scheduleId&&token.ordinal==done->token.ordinal
					&&token.frame==done->token.frame&&token.request.world==done->token.request.world&&token.request.tick==done->token.request.tick
					&&token.request.deltaTime==done->token.request.deltaTime&&sameTime(token.waterTime,done->token.waterTime);});})
			&&MatchesWaterNativeContactCompletion(row,*done);});
		if(!completed)return out;
		if(!std::isfinite(impulse.radiusMetres)||impulse.radiusMetres<=0||!std::isfinite(impulse.velocityImpulseMetresPerSecond)
			||impulse.velocityImpulseMetresPerSecond==0||!std::isfinite(grid->settings.maximumVelocityMetresPerSecond)
			||std::abs(impulse.velocityImpulseMetresPerSecond)>grid->settings.maximumVelocityMetresPerSecond
			||grid->width<2||grid->height<2||grid->width>kMaximumWaterRippleAxisCells||grid->height>kMaximumWaterRippleAxisCells
			||grid->wet.size()!=std::size_t(grid->width)*grid->height||!std::isfinite(grid->minimumMetres.x)||!std::isfinite(grid->minimumMetres.y)
			||!std::isfinite(grid->cellSizeMetres.x)||!std::isfinite(grid->cellSizeMetres.y)||grid->cellSizeMetres.x<=0||grid->cellSizeMetres.y<=0)
		{out.reason=WaterContactScatterReason::InvalidAmplitude;return out;}
		if(impulse.radiusMetres>std::min(grid->cellSizeMetres.x,grid->cellSizeMetres.y)){out.reason=WaterContactScatterReason::NotSubcell;return out;}
		auto horizontal=impulse.position;horizontal.cell.y=grid->boundary->waterlineOrigin.cell.y;horizontal.offsetMetres.y=grid->boundary->waterlineOrigin.offsetMetres.y;
		const auto local=Scene::LocalizeWorldPosition(horizontal,grid->boundary->waterlineOrigin,2*kMaximumWaterBoundaryCoordinateMetres);
		if(!local.Succeeded())return out;const glm::dvec2 point{local.offsetMetres.x,local.offsetMetres.z};
		const auto q=(point-grid->minimumMetres)/grid->cellSizeMetres-glm::dvec2{.5};
		// The center must lie in the positive four-center convex hull. Clamping
		// or deleting/renormalizing dry nodes would move the physical centroid.
		if(q.x<0||q.y<0||q.x>=grid->width-1||q.y>=grid->height-1){out.reason=WaterContactScatterReason::UnsupportedBoundary;return out;}
		const auto x=std::uint32_t(std::floor(q.x)),z=std::uint32_t(std::floor(q.y));const auto fraction=q-glm::dvec2{x,z};
		const auto low=grid->minimumMetres+(glm::dvec2{x,z}+glm::dvec2{.5})*grid->cellSizeMetres;
		const auto high=low+grid->cellSizeMetres;
		const auto a=glm::min(low,point-glm::dvec2{impulse.radiusMetres}),b=glm::max(high,point+glm::dvec2{impulse.radiusMetres});
		const std::array<glm::dvec2,4> corners{a,glm::dvec2{b.x,a.y},b,glm::dvec2{a.x,b.y}};
		for(std::size_t i=0;i<4;++i){
			const auto world=Scene::ApplyWorldDelta(grid->boundary->waterlineOrigin,{{},{corners[i].x,0,corners[i].y}});
			if(!world.Succeeded()){out.reason=WaterContactScatterReason::UnsupportedBoundary;return out;}
			const auto wet=ClassifyWaterFootprint(*grid->boundary,world.position);
			if(!wet.Succeeded()||!wet.wet||!WaterPoolSegmentStaysWet(*grid->boundary,corners[i],corners[(i+1)%4])){out.reason=WaterContactScatterReason::UnsupportedBoundary;return out;}
		}
		const auto contains=[&](const WaterRing& ring){for(const auto& v:ring.vertices)if(v.x>=a.x&&v.x<=b.x&&v.y>=a.y&&v.y<=b.y)return true;return false;};
		if(contains(grid->boundary->outer)){out.reason=WaterContactScatterReason::UnsupportedBoundary;return out;}
		for(const auto& hole:grid->boundary->cutouts)if(contains(hole)){out.reason=WaterContactScatterReason::UnsupportedBoundary;return out;}
		for(std::uint32_t dz=0;dz<2;++dz)for(std::uint32_t dx=0;dx<2;++dx)
			if(grid->wet[(z+dz)*grid->width+x+dx]!=1){out.reason=WaterContactScatterReason::UnsupportedBoundary;return out;}
		const auto stencil=PrepareWaterRippleStencil(grid,horizontal);
		if(stencil.reason!=WaterRippleReason::None||!stencil.stencil.wet||stencil.stencil.count!=4){out.reason=WaterContactScatterReason::UnsupportedBoundary;return out;}
		for(std::uint32_t dz=0;dz<2;++dz)for(std::uint32_t dx=0;dx<2;++dx)
			if(stencil.stencil.cells[dz*2+dx]!=(z+dz)*grid->width+x+dx){out.reason=WaterContactScatterReason::UnsupportedBoundary;return out;}
		// Preserve signed velocity-area exactly. Deposit once per actual event,
		// before substeps: no extra dt/frequency factor or authored-level change.
		const double integral=impulse.velocityImpulseMetresPerSecond*std::numbers::pi*impulse.radiusMetres*impulse.radiusMetres/3;
		const double amplitude=integral/(grid->cellSizeMetres.x*grid->cellSizeMetres.y);
		if(!std::isfinite(amplitude)||amplitude==0||std::abs(amplitude)>grid->settings.maximumVelocityMetresPerSecond){out.reason=WaterContactScatterReason::InvalidAmplitude;return out;}
		auto packet=std::shared_ptr<WaterContactSubcellScatter>(new WaterContactSubcellScatter);packet->grid=grid;packet->authority=std::move(authority);
		packet->rowIndex=rowIndex;packet->impulseIndex=impulseIndex;packet->target=target;packet->integral=integral;
		for(std::uint32_t dz=0;dz<2;++dz)for(std::uint32_t dx=0;dx<2;++dx)
			packet->nodes[dz*2+dx]={x+dx,z+dz,amplitude*(dx?fraction.x:1-fraction.x)*(dz?fraction.y:1-fraction.y)};
		out.reason=WaterContactScatterReason::Ready;out.scatter=std::move(packet);return out;
	}
}
