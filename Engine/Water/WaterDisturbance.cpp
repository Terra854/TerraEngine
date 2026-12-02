// Fixed-step damped wave solver over detached sparse tiles. Independent bodies
// run on caller-owned workers. Substeps are sequential because each consumes
// the preceding state; cells/tiles within one substep read only that old state.
#include "Water/WaterDisturbance.h"
#include "Water/WaterContactSubcellIngress.h"
#include "Water/WaterDisturbanceMeshTopology.h"
#include "Water/WaterSourceSubcellIngress.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace TerraEngine::Water
{
	namespace
	{
		using Point=glm::dvec2;
		bool Finite(Point p) noexcept { return std::isfinite(p.x)&&std::isfinite(p.y); }
		bool IdentityValid(const WaterBodyIdentity& id) noexcept
		{ return id.objectId!=EMPTY_UUID&&id.sceneGeneration&&id.objectGeneration&&id.authoredRevision; }
		bool TimeValid(WaterTime time) noexcept { return time.epoch&&std::isfinite(time.seconds)&&time.seconds>=0.0; }
		bool SettingsValid(const WaterRippleSettings& s) noexcept
		{
			const std::array values{s.cellSpacingMetres,s.propagationSpeedMetresPerSecond,s.fixedStepSeconds,s.velocityDampingPerSecond,s.displacementDampingPerSecond,s.retireHeightMetres,s.retireVelocityMetresPerSecond,s.maximumDisplacementMetres,s.maximumVelocityMetresPerSecond};
			for(double x:values) if(!std::isfinite(x)) return false;
			return s.cellSpacingMetres>0&&s.propagationSpeedMetresPerSecond>0&&s.fixedStepSeconds>0
				&&s.velocityDampingPerSecond>=0&&s.displacementDampingPerSecond>0
				&&s.retireHeightMetres>0&&s.retireVelocityMetresPerSecond>0
				&&s.maximumDisplacementMetres>s.retireHeightMetres&&s.maximumVelocityMetresPerSecond>s.retireVelocityMetresPerSecond;
		}
		Point Node(const WaterRippleGrid& g,std::uint32_t x,std::uint32_t z) noexcept
		{ return g.minimumMetres+Point{(static_cast<double>(x)+0.5)*g.cellSizeMetres.x,(static_cast<double>(z)+0.5)*g.cellSizeMetres.y}; }
		std::uint32_t TileIndex(const WaterRippleGrid& g,std::uint32_t x,std::uint32_t z) noexcept
		{ return (z/kWaterRippleTileSide)*g.tilesX+x/kWaterRippleTileSide; }
		std::size_t Slot(std::uint32_t x,std::uint32_t z) noexcept
		{ return (z%kWaterRippleTileSide)*kWaterRippleTileSide+x%kWaterRippleTileSide; }
		bool GridValid(const WaterRippleGrid& g) noexcept
		{
			return g.boundary&&IdentityValid(g.identity)&&SettingsValid(g.settings)&&g.width>=2&&g.height>=2
				&&g.width<=kMaximumWaterRippleAxisCells&&g.height<=kMaximumWaterRippleAxisCells
				&&g.tilesX==(g.width+15)/16&&g.tilesZ==(g.height+15)/16
				&&g.wet.size()==static_cast<std::size_t>(g.width)*g.height&&g.neighbors.size()==g.wet.size()
				&&Finite(g.minimumMetres)&&Finite(g.cellSizeMetres)&&g.cellSizeMetres.x>0&&g.cellSizeMetres.y>0
				&&std::isfinite(g.courantNumber)&&g.courantNumber<=0.9;
		}
		bool TilesValid(const WaterRippleGrid& g,const std::vector<WaterRippleTile>& tiles) noexcept
		{
			if(tiles.size()>kMaximumWaterRippleActiveTiles) return false;
			std::uint32_t previous=0;bool first=true;
			for(const auto& tile:tiles)
			{
				if(tile.tileIndex>=g.tilesX*g.tilesZ||(!first&&tile.tileIndex<=previous)) return false;
				first=false;previous=tile.tileIndex;
				for(std::size_t i=0;i<tile.displacementMetres.size();++i)
					if(!std::isfinite(tile.displacementMetres[i])||!std::isfinite(tile.verticalVelocityMetresPerSecond[i])||!std::isfinite(tile.waveVelocityMetresPerSecond[i])
						||std::abs(tile.displacementMetres[i])>g.settings.maximumDisplacementMetres
						||std::abs(tile.verticalVelocityMetresPerSecond[i])>g.settings.maximumVelocityMetresPerSecond||std::abs(tile.waveVelocityMetresPerSecond[i])>g.settings.maximumVelocityMetresPerSecond) return false;
			}
			return true;
		}
		std::vector<std::int32_t> Lookup(const WaterRippleGrid& g,const std::vector<WaterRippleTile>& tiles)
		{
			std::vector<std::int32_t> result(g.tilesX*g.tilesZ,-1);
			for(std::size_t i=0;i<tiles.size();++i) result[tiles[i].tileIndex]=static_cast<std::int32_t>(i);
			return result;
		}
		double Read(const WaterRippleGrid& g,const std::vector<WaterRippleTile>& tiles,const std::vector<std::int32_t>& lookup,std::uint32_t cell,bool velocity=false) noexcept
		{
			const auto x=cell%g.width,z=cell/g.width;const auto index=lookup[TileIndex(g,x,z)];
			if(index<0) return 0.0;
			return velocity ? tiles[index].waveVelocityMetresPerSecond[Slot(x,z)] : tiles[index].displacementMetres[Slot(x,z)];
		}
		WaterRippleTile& EnsureTile(std::vector<WaterRippleTile>& tiles,std::uint32_t index)
		{
			const auto at=std::lower_bound(tiles.begin(),tiles.end(),index,[](const auto& tile,std::uint32_t key){return tile.tileIndex<key;});
			if(at!=tiles.end()&&at->tileIndex==index) return *at;
			WaterRippleTile tile;tile.tileIndex=index;return *tiles.insert(at,std::move(tile));
		}
		Scene::WorldCoordinateResult WorldPoint(const WaterRippleGrid& g,Point point)
		{ return Scene::ApplyWorldDelta(g.boundary->waterlineOrigin,{{},{point.x,0.0,point.y}}); }
	}

	WaterRippleGridResult PrepareWaterRippleGrid(WaterBodyIdentity identity,std::shared_ptr<const WaterPreparedBoundary> boundary,
		const WaterRippleSettings& settings)
	{
		WaterRippleGridResult result;
		if(!IdentityValid(identity)) { result.reason=WaterRippleReason::InvalidIdentity;return result; }

		if(!SettingsValid(settings)) { result.reason=WaterRippleReason::InvalidSettings;return result; }
		if(!boundary||!Finite(boundary->minimumMetres)||!Finite(boundary->maximumMetres)) { result.reason=WaterRippleReason::FootprintFailure;return result; }
		const Point extent=boundary->maximumMetres-boundary->minimumMetres;
		const double nx=std::max(2.0,std::ceil(extent.x/settings.cellSpacingMetres)),nz=std::max(2.0,std::ceil(extent.y/settings.cellSpacingMetres));
		if(!Finite(extent)||extent.x<=0||extent.y<=0||!std::isfinite(nx)||!std::isfinite(nz)||nx>kMaximumWaterRippleAxisCells||nz>kMaximumWaterRippleAxisCells) { result.reason=WaterRippleReason::InputBudget;return result; }
		std::uint64_t edges=boundary->outer.vertices.size();for(const auto& hole:boundary->cutouts) edges+=hole.vertices.size();
		if(edges<3||edges>kMaximumWaterBoundaryVertices||2*static_cast<std::uint64_t>(nx*nz)*edges>kMaximumWaterRippleBoundaryTests) { result.reason=WaterRippleReason::InputBudget;return result; }
		auto grid=std::make_shared<WaterRippleGrid>();grid->identity=identity;grid->boundary=std::move(boundary);grid->settings=settings;
		grid->minimumMetres=grid->boundary->minimumMetres;grid->width=static_cast<std::uint32_t>(nx);grid->height=static_cast<std::uint32_t>(nz);
		grid->tilesX=(grid->width+15)/16;grid->tilesZ=(grid->height+15)/16;grid->cellSizeMetres=extent/Point{nx,nz};
		grid->courantNumber=settings.propagationSpeedMetresPerSecond*settings.fixedStepSeconds*std::hypot(1.0/grid->cellSizeMetres.x,1.0/grid->cellSizeMetres.y);
		if(!std::isfinite(grid->courantNumber)||grid->courantNumber>0.9) { result.reason=WaterRippleReason::CflUnstable;return result; }
		grid->wet.resize(static_cast<std::size_t>(grid->width)*grid->height,0);grid->neighbors.resize(grid->wet.size(),{-1,-1,-1,-1});
		std::size_t wet=0;
		for(std::uint32_t z=0;z<grid->height;++z) for(std::uint32_t x=0;x<grid->width;++x)
		{
			const auto point=WorldPoint(*grid,Node(*grid,x,z));
			if(!point.Succeeded()) { result.reason=WaterRippleReason::WorldCoordinateFailure;result.worldError=point.error;return result; }
			const auto sample=ClassifyWaterFootprint(*grid->boundary,point.position);
			if(!sample.Succeeded()) { result.reason=WaterRippleReason::FootprintFailure;result.worldError=sample.worldError;return result; }
			grid->wet[z*grid->width+x]=sample.wet ? 1 : 0;wet+=sample.wet ? 1 : 0;
		}
		if(!wet) { result.reason=WaterRippleReason::UnresolvedGrid;return result; }
		for(std::uint32_t z=0;z<grid->height;++z) for(std::uint32_t x=0;x<grid->width;++x)
		{
			const auto cell=z*grid->width+x;if(!grid->wet[cell]) continue;
			// Prepare each undirected face once so the discrete Laplacian is
			// symmetric even when a conservative crossing test is uncertain.
			for(std::size_t direction : {std::size_t{1},std::size_t{3}})
			{
				const int dx=direction==1 ? 1 : 0,dz=direction==3 ? 1 : 0;
				const int xx=static_cast<int>(x)+dx,zz=static_cast<int>(z)+dz;
				if(xx<0||zz<0||xx>=static_cast<int>(grid->width)||zz>=static_cast<int>(grid->height)) continue;
				const auto neighbor=static_cast<std::uint32_t>(zz)*grid->width+static_cast<std::uint32_t>(xx);
				if(grid->wet[neighbor]&&WaterPoolSegmentStaysWet(*grid->boundary,Node(*grid,x,z),Node(*grid,xx,zz)))
				{ grid->neighbors[cell][direction]=static_cast<std::int32_t>(neighbor);grid->neighbors[neighbor][direction-1]=static_cast<std::int32_t>(cell); }
			}
		}
		result.grid=std::move(grid);return result;
	}

	WaterRippleResult CreateWaterRippleField(WaterBodyIdentity identity,std::shared_ptr<const WaterPreparedBoundary> boundary,const WaterRippleSettings& settings,WaterTime time)
	{
		WaterRippleResult result;if(!TimeValid(time)) { result.reason=WaterRippleReason::InvalidTime;return result; }
		const auto prepared=PrepareWaterRippleGrid(identity,std::move(boundary),settings);
		if(prepared.reason!=WaterRippleReason::None||!prepared.grid) { result.reason=prepared.reason;result.worldError=prepared.worldError;return result; }
		auto frame=std::make_shared<WaterRippleFrame>();frame->grid=prepared.grid;frame->time=time;result.current=std::move(frame);return result;
	}
	WaterRippleResult AdvanceWaterRipples(std::shared_ptr<const WaterRippleFrame> previous,WaterTime target,
		std::uint32_t substeps,std::span<const WaterRippleImpulse> impulses)
	{
		return AdvanceWaterRipplesBatch(std::move(previous),target,substeps,{impulses,{}});
	}
	WaterRippleResult AdvanceWaterRipplesBatch(std::shared_ptr<const WaterRippleFrame> previous,WaterTime target,
		std::uint32_t substeps,WaterRippleIngressBatch batch)
	{
		return AdvanceWaterRipplesWithSources(std::move(previous),target,substeps,batch,{});
	}
	WaterRippleResult AdvanceWaterRipplesWithSources(std::shared_ptr<const WaterRippleFrame> previous,WaterTime target,
		std::uint32_t substeps,WaterRippleIngressBatch batch,std::span<const std::shared_ptr<const WaterSourceSubcellScatter>> sources,
		std::span<const std::shared_ptr<const WaterContactSubcellScatter>> contactPlans)
	{
		WaterRippleResult result;result.previous=previous;
		if(!previous||!previous->grid||!GridValid(*previous->grid)||!TilesValid(*previous->grid,previous->tiles)) { result.reason=WaterRippleReason::InvalidFrame;return result; }
		const auto& grid=*previous->grid;const auto& settings=grid.settings;
		if(!substeps||substeps>kMaximumWaterRippleSubsteps||batch.existing.size()+batch.contacts.size()+sources.size()+contactPlans.size()>kMaximumWaterRippleImpulses) { result.reason=WaterRippleReason::InputBudget;return result; }
		const double expected=static_cast<double>(substeps)*settings.fixedStepSeconds;
		if(!TimeValid(previous->time)||!TimeValid(target)||previous->time.tick==std::numeric_limits<std::uint64_t>::max()||target.tick!=previous->time.tick+1||target.epoch!=previous->time.epoch
			||std::abs((target.seconds-previous->time.seconds)-expected)>expected*1e-8) { result.reason=WaterRippleReason::InvalidTime;return result; }
		auto frame=std::make_shared<WaterRippleFrame>();frame->grid=previous->grid;frame->time=target;frame->sourceWatermarks=previous->sourceWatermarks;
		const auto validDomain=[](WaterRippleIngressDomain d){return d==WaterRippleIngressDomain::Existing||d==WaterRippleIngressDomain::Contact||d==kWaterSourceRippleDomain;};
		const auto lessKey=[](const WaterRippleSourceWatermark& a,const WaterRippleSourceWatermark& b){return a.domain!=b.domain?a.domain<b.domain:a.sourceId<b.sourceId;};
		if(frame->sourceWatermarks.size()>kMaximumWaterRippleSources+kMaximumWaterContactRippleSources+kMaximumWaterSourceRippleSources){result.reason=WaterRippleReason::InvalidFrame;return result;}
		std::array<std::size_t,3> domainCounts{};
		for(std::size_t i=0;i<frame->sourceWatermarks.size();++i) {
			const auto& mark=frame->sourceWatermarks[i];
			if(!validDomain(mark.domain)||mark.sourceId==EMPTY_UUID||!mark.sequence||(i&&!lessKey(frame->sourceWatermarks[i-1],mark))) {result.reason=WaterRippleReason::InvalidFrame;return result;}
			++domainCounts[std::size_t(mark.domain)];
		}
		if(domainCounts[0]>kMaximumWaterRippleSources||domainCounts[1]>kMaximumWaterContactRippleSources||domainCounts[2]>kMaximumWaterSourceRippleSources){result.reason=WaterRippleReason::InvalidFrame;return result;}
		struct Ordered {const WaterRippleImpulse* impulse;WaterRippleIngressDomain domain;const WaterContactSubcellScatter* scatter=nullptr;};
		std::vector<Ordered> ordered;ordered.reserve(batch.existing.size()+batch.contacts.size()+contactPlans.size());
		for(const auto& impulse:batch.existing)ordered.push_back({&impulse,WaterRippleIngressDomain::Existing});
		for(const auto& impulse:batch.contacts)ordered.push_back({&impulse,WaterRippleIngressDomain::Contact});
		for (const auto &plan : contactPlans)
		{
			if (!plan || plan->Grid() != previous->grid || plan->Target().epoch != target.epoch ||
				plan->Target().tick != target.tick || plan->Target().seconds != target.seconds)
			{result.reason=WaterRippleReason::StaleImpulse;return result;}
			ordered.push_back({&plan->Impulse(), WaterRippleIngressDomain::Contact, plan.get()});
		}
		std::sort(ordered.begin(),ordered.end(),[](const auto& a,const auto& b){return a.domain!=b.domain?a.domain<b.domain:
			a.impulse->sourceId!=b.impulse->sourceId?a.impulse->sourceId<b.impulse->sourceId:a.impulse->sequence<b.impulse->sequence;});
		struct Deposit { const WaterRippleImpulse* impulse;Point local;const WaterContactSubcellScatter* scatter; };
		std::vector<Deposit> deposits;
		for(const auto& entry:ordered)
		{
			const auto* impulse=entry.impulse;
			if(impulse->body!=grid.identity||impulse->sourceId==EMPTY_UUID||!impulse->sequence||impulse->epoch!=target.epoch||impulse->targetTick!=target.tick
				||!std::isfinite(impulse->radiusMetres)||impulse->radiusMetres<=0||impulse->radiusMetres>kMaximumWaterBoundaryCoordinateMetres
				||!std::isfinite(impulse->velocityImpulseMetresPerSecond)||std::abs(impulse->velocityImpulseMetresPerSecond)>settings.maximumVelocityMetresPerSecond) { result.reason=WaterRippleReason::InvalidImpulse;return result; }
			const WaterRippleSourceWatermark key{impulse->sourceId,0,entry.domain};
			const auto mark=std::lower_bound(frame->sourceWatermarks.begin(),frame->sourceWatermarks.end(),key,lessKey);
			if(mark!=frame->sourceWatermarks.end()&&mark->domain==entry.domain&&mark->sourceId==impulse->sourceId)
			{if(impulse->sequence<=mark->sequence){result.reason=WaterRippleReason::StaleImpulse;return result;}mark->sequence=impulse->sequence;}
			else {
				const auto cap=entry.domain==WaterRippleIngressDomain::Existing?kMaximumWaterRippleSources:kMaximumWaterContactRippleSources;
				if(domainCounts[std::size_t(entry.domain)]>=cap){result.reason=WaterRippleReason::InputBudget;return result;}
				++domainCounts[std::size_t(entry.domain)];frame->sourceWatermarks.insert(mark,{impulse->sourceId,impulse->sequence,entry.domain});
			}
			const auto footprint=ClassifyWaterFootprint(*grid.boundary,impulse->position);
			if(!footprint.Succeeded()) { result.reason=WaterRippleReason::FootprintFailure;result.worldError=footprint.worldError;return result; }
			if(!footprint.wet) { ++result.missedImpulses;continue; }
			auto horizontal=impulse->position;horizontal.cell.y=grid.boundary->waterlineOrigin.cell.y;horizontal.offsetMetres.y=grid.boundary->waterlineOrigin.offsetMetres.y;
			const auto local=Scene::LocalizeWorldPosition(horizontal,grid.boundary->waterlineOrigin,2.0*kMaximumWaterBoundaryCoordinateMetres);
			if(!local.Succeeded()) { result.reason=WaterRippleReason::WorldCoordinateFailure;result.worldError=local.error;return result; }
			deposits.push_back({impulse,{local.offsetMetres.x,local.offsetMetres.z},entry.scatter});
		}
		auto tiles=previous->tiles;std::uint64_t depositionTests=0,edges=grid.boundary->outer.vertices.size();
		// Tiny authoritative deposits persist for this tick so a continuing wake
		// or pour can accumulate. After that the ordinary idle retirement applies.
		std::vector<std::uint8_t> subcellTouched;
		if (!contactPlans.empty() || !sources.empty()) subcellTouched.resize(std::size_t(grid.tilesX) * grid.tilesZ);
		const auto depositSubcell = [&](const auto &nodes) {
			for (const auto &node : nodes)
			{
				if (node.velocityDelta == 0) continue;
				const auto tileIndex = TileIndex(grid, node.x, node.z);
				subcellTouched[tileIndex] = 1;
				auto &tile = EnsureTile(tiles, tileIndex);
				if (tiles.size() > kMaximumWaterRippleActiveTiles) return WaterRippleReason::InputBudget;
				auto &velocity = tile.waveVelocityMetresPerSecond[Slot(node.x, node.z)];
				velocity += node.velocityDelta;
				if (!std::isfinite(velocity) || std::abs(velocity) > settings.maximumVelocityMetresPerSecond)
					return WaterRippleReason::AmplitudeLimit;
			}
			return WaterRippleReason::None;
		};
		for(const auto& hole:grid.boundary->cutouts) edges+=hole.vertices.size();
		for(const auto& deposit:deposits)
		{
			if (deposit.scatter)
			{
				result.reason = depositSubcell(deposit.scatter->Nodes());
				if (result.reason != WaterRippleReason::None) return result;
				continue;
			}
			const auto& impulse=*deposit.impulse;bool touched=false;
			// Narrow only after clipping the finite radius box to the real grid.
			const auto cellBound=[](double coordinate,double minimum,double spacing,std::uint32_t count) {
				return static_cast<std::uint32_t>(std::clamp(std::floor((coordinate-minimum)/spacing),0.0,static_cast<double>(count-1)));
			};
			const auto x0=cellBound(deposit.local.x-impulse.radiusMetres,grid.minimumMetres.x,grid.cellSizeMetres.x,grid.width);
			const auto x1=cellBound(deposit.local.x+impulse.radiusMetres,grid.minimumMetres.x,grid.cellSizeMetres.x,grid.width);
			const auto z0=cellBound(deposit.local.y-impulse.radiusMetres,grid.minimumMetres.y,grid.cellSizeMetres.y,grid.height);
			const auto z1=cellBound(deposit.local.y+impulse.radiusMetres,grid.minimumMetres.y,grid.cellSizeMetres.y,grid.height);
			depositionTests+=static_cast<std::uint64_t>(x1-x0+1)*(z1-z0+1)*edges;
			if(depositionTests>kMaximumWaterRippleBoundaryTests) { result.reason=WaterRippleReason::InputBudget;return result; }
			// Stable UUID/sequence then row-major order is independent of producer jobs.
			for(std::uint32_t z=z0;z<=z1;++z) for(std::uint32_t x=x0;x<=x1;++x)
			{
				if(!grid.wet[z*grid.width+x]) continue;
				const auto node=Node(grid,x,z);const double distance=glm::length(node-deposit.local);
				if(distance>=impulse.radiusMetres||!WaterPoolSegmentStaysWet(*grid.boundary,deposit.local,node)) continue;
				touched=true;if(impulse.velocityImpulseMetresPerSecond==0.0) continue;
				auto& tile=EnsureTile(tiles,TileIndex(grid,x,z));
				if(tiles.size()>kMaximumWaterRippleActiveTiles) { result.reason=WaterRippleReason::InputBudget;return result; }
				const double normalized=distance/impulse.radiusMetres,weight=(1-normalized*normalized)*(1-normalized*normalized);
				auto& velocity=tile.waveVelocityMetresPerSecond[Slot(x,z)];velocity+=impulse.velocityImpulseMetresPerSecond*weight;
				if(!std::isfinite(velocity)||std::abs(velocity)>settings.maximumVelocityMetresPerSecond) { result.reason=WaterRippleReason::AmplitudeLimit;return result; }
			}
			if(!touched&&impulse.velocityImpulseMetresPerSecond!=0.0) { result.reason=WaterRippleReason::UnresolvedGrid;return result; }
		}
		// Native Source-only subcell ingress is separately retained and replayed.
		// Private immutable plans qualify this exact wet grid, never managed input.
		std::vector<std::shared_ptr<const WaterSourceSubcellScatter>> orderedSources(sources.begin(),sources.end());
		for(const auto& source:orderedSources)if(!source||source->Grid()!=previous->grid||source->Target().epoch!=target.epoch
			||source->Target().tick!=target.tick||source->Target().seconds!=target.seconds){result.reason=WaterRippleReason::StaleImpulse;return result;}
		std::sort(orderedSources.begin(),orderedSources.end(),[](const auto& a,const auto& b){return a->Impulse().sourceId!=b->Impulse().sourceId?
			a->Impulse().sourceId<b->Impulse().sourceId:a->Impulse().sequence<b->Impulse().sequence;});
		// A tiny incoming volume can add less than the ordinary idle retirement
		// threshold. Keep its exact touched tiles for this logical tick so an
		// ongoing stream can accumulate real energy. Once no Source deposit
		// arrives, the existing decay and retirement apply to every tile again.
		for(const auto& source:orderedSources)
		{
			const auto& impulse=source->Impulse();const WaterRippleSourceWatermark key{impulse.sourceId,0,kWaterSourceRippleDomain};
			const auto mark=std::lower_bound(frame->sourceWatermarks.begin(),frame->sourceWatermarks.end(),key,lessKey);
			if(mark!=frame->sourceWatermarks.end()&&mark->domain==key.domain&&mark->sourceId==key.sourceId)
			{if(impulse.sequence<=mark->sequence){result.reason=WaterRippleReason::StaleImpulse;return result;}mark->sequence=impulse.sequence;}
			else{if(domainCounts[2]>=kMaximumWaterSourceRippleSources){result.reason=WaterRippleReason::InputBudget;return result;}
				++domainCounts[2];frame->sourceWatermarks.insert(mark,{impulse.sourceId,impulse.sequence,kWaterSourceRippleDomain});}
			result.reason = depositSubcell(source->Nodes());
			if (result.reason != WaterRippleReason::None) return result;
		}
		const double dt=settings.fixedStepSeconds,c2=settings.propagationSpeedMetresPerSecond*settings.propagationSpeedMetresPerSecond;
		const double dampVelocity=std::exp(-settings.velocityDampingPerSecond*dt),dampHeight=std::exp(-settings.displacementDampingPerSecond*dt);
		for(std::uint32_t step=0;step<substeps&&!tiles.empty();++step)
		{
			const auto lookup=Lookup(grid,tiles);std::vector<std::uint8_t> active(grid.tilesX*grid.tilesZ,0);
			for(const auto& tile:tiles)
			{
				const auto x=tile.tileIndex%grid.tilesX,z=tile.tileIndex/grid.tilesX;active[tile.tileIndex]=1;
				if(x) active[tile.tileIndex-1]=1;if(x+1<grid.tilesX) active[tile.tileIndex+1]=1;
				if(z) active[tile.tileIndex-grid.tilesX]=1;if(z+1<grid.tilesZ) active[tile.tileIndex+grid.tilesX]=1;
			}
			std::vector<WaterRippleTile> next;
			for(std::uint32_t index=0;index<active.size();++index) if(active[index])
			{
				WaterRippleTile tile;tile.tileIndex=index;
				bool retain = !subcellTouched.empty() && subcellTouched[index] != 0;
				const auto baseX=(index%grid.tilesX)*16,baseZ=(index/grid.tilesX)*16;
				for(std::uint32_t zz=0;zz<16;++zz) for(std::uint32_t xx=0;xx<16;++xx)
				{
					const auto x=baseX+xx,z=baseZ+zz;if(x>=grid.width||z>=grid.height) continue;
					const auto cell=z*grid.width+x;if(!grid.wet[cell]) continue;
					const double h=Read(grid,tiles,lookup,cell),v=Read(grid,tiles,lookup,cell,true);double laplacian=0.0;
					for(std::size_t direction=0;direction<4;++direction)
					{
						const auto neighbor=grid.neighbors[cell][direction];if(neighbor<0) continue; // Neumann zero flux, no dry ghost height.
						const double spacing=direction<2 ? grid.cellSizeMetres.x : grid.cellSizeMetres.y;
						laplacian+=(Read(grid,tiles,lookup,static_cast<std::uint32_t>(neighbor))-h)/(spacing*spacing);
					}
					const double velocity=(v+dt*c2*laplacian)*dampVelocity;
					// A separate displacement decay removes the Neumann constant mode.
					// This is an additive local response, never pool-volume accumulation.
					const double height=(h+dt*velocity)*dampHeight;
					if(!std::isfinite(height)||!std::isfinite(velocity)) { result.reason=WaterRippleReason::NonFiniteResult;return result; }
					if(std::abs(height)>settings.maximumDisplacementMetres||std::abs(velocity)>settings.maximumVelocityMetresPerSecond) { result.reason=WaterRippleReason::AmplitudeLimit;return result; }
					const double surfaceVelocity=(height-h)/dt;
					if(!std::isfinite(surfaceVelocity)||std::abs(surfaceVelocity)>settings.maximumVelocityMetresPerSecond) { result.reason=WaterRippleReason::AmplitudeLimit;return result; }
					tile.displacementMetres[Slot(x,z)]=height;tile.waveVelocityMetresPerSecond[Slot(x,z)]=velocity;tile.verticalVelocityMetresPerSecond[Slot(x,z)]=surfaceVelocity;
					retain=retain||std::abs(height)>settings.retireHeightMetres||std::abs(velocity)>settings.retireVelocityMetresPerSecond;
				}
				if(retain) next.push_back(std::move(tile));
			}
			if(next.size()>kMaximumWaterRippleActiveTiles) { result.reason=WaterRippleReason::InputBudget;return result; }
			tiles=std::move(next);
		}
		frame->tiles=std::move(tiles);result.current=std::move(frame);return result;
	}

	namespace
	{
		WaterRippleStencilResult BuildStencil(std::shared_ptr<const WaterRippleGrid> owner,const Scene::WorldPosition& position,bool requireWet) noexcept
		{
			WaterRippleStencilResult result;result.stencil.grid=owner;
			if(!owner||!GridValid(*owner)) { result.reason=WaterRippleReason::InvalidFrame;return result; }const auto& grid=*owner;
			const auto footprint=ClassifyWaterFootprint(*grid.boundary,position);
			if(!footprint.Succeeded()) { result.reason=WaterRippleReason::FootprintFailure;result.worldError=footprint.worldError;return result; }
			if(!footprint.wet&&requireWet) return result;result.stencil.wet=true;
			auto horizontal=position;horizontal.cell.y=grid.boundary->waterlineOrigin.cell.y;horizontal.offsetMetres.y=grid.boundary->waterlineOrigin.offsetMetres.y;
			const auto local=Scene::LocalizeWorldPosition(horizontal,grid.boundary->waterlineOrigin,2*kMaximumWaterBoundaryCoordinateMetres);
			if(!local.Succeeded()) { result.reason=WaterRippleReason::WorldCoordinateFailure;result.worldError=local.error;return result; }
			const Point point{local.offsetMetres.x,local.offsetMetres.z};const auto q=(point-grid.minimumMetres)/grid.cellSizeMetres-Point{.5};
			const double gx=std::clamp(q.x,0.0,static_cast<double>(grid.width-1)),gz=std::clamp(q.y,0.0,static_cast<double>(grid.height-1));
			const auto x0=static_cast<std::uint32_t>(std::floor(gx)),z0=static_cast<std::uint32_t>(std::floor(gz));const double tx=gx-x0,tz=gz-z0;
			double sum=0;Point derivativeSum{0.0};
			for(std::uint32_t dz=0;dz<2;++dz) for(std::uint32_t dx=0;dx<2;++dx)
			{
				const auto x=std::min(x0+dx,grid.width-1),z=std::min(z0+dz,grid.height-1);
				if(!grid.wet[z*grid.width+x]||!WaterPoolSegmentStaysWet(*grid.boundary,point,Node(grid,x,z))) continue;
				const double wx=dx ? tx : 1-tx,wz=dz ? tz : 1-tz;
				const auto i=result.stencil.count++;result.stencil.cells[i]=z*grid.width+x;result.stencil.weights[i]=wx*wz;
				result.stencil.gradientWeights[i]={q.x>0&&q.x<grid.width-1 ? (dx ? 1.0 : -1.0)*wz/grid.cellSizeMetres.x : 0.0,
					q.y>0&&q.y<grid.height-1 ? (dz ? 1.0 : -1.0)*wx/grid.cellSizeMetres.y : 0.0};
				sum+=result.stencil.weights[i];derivativeSum+=result.stencil.gradientWeights[i];
			}
			if(sum<=0) { result.reason=WaterRippleReason::UnresolvedGrid;return result; }
			for(std::uint32_t i=0;i<result.stencil.count;++i)
			{
				result.stencil.gradientWeights[i]=(result.stencil.gradientWeights[i]*sum-derivativeSum*result.stencil.weights[i])/(sum*sum);
				result.stencil.weights[i]/=sum;
				if(!std::isfinite(result.stencil.weights[i])||!Finite(result.stencil.gradientWeights[i])) { result.reason=WaterRippleReason::NonFiniteResult;return result; }
			}
			return result;
		}
	}
	WaterRippleStencilResult PrepareWaterRippleStencil(std::shared_ptr<const WaterRippleGrid> grid,const Scene::WorldPosition& position) noexcept
	{ return BuildStencil(std::move(grid),position,true); }

	WaterRippleStencilResult PrepareWaterRippleMeshStencil(std::shared_ptr<const WaterRippleGrid> grid,
		const Scene::WorldPosition &position) noexcept
	{
		// The render topology already proves the vertex is on a wet face. A
		// boundary vertex can sit on an edge that point queries classify dry.
		return BuildStencil(std::move(grid), position, false);
	}
	WaterRippleSampleResult SampleWaterRippleStencil(const WaterRippleFrame& frame,const WaterRippleStencil& stencil) noexcept
	{
		WaterRippleSampleResult result;
		if(!frame.grid||frame.grid!=stencil.grid||!TimeValid(frame.time)||stencil.count>4) { result.reason=WaterRippleReason::InvalidFrame;return result; }
		result.sample.wet=stencil.wet;if(!stencil.wet) return result;
		const auto& grid=*frame.grid;
		for(std::uint32_t i=0;i<stencil.count;++i)
		{
			const auto cell=stencil.cells[i];if(cell>=grid.wet.size()||!grid.wet[cell]) { result.reason=WaterRippleReason::InvalidFrame;return result; }
			const auto x=cell%grid.width,z=cell/grid.width,key=TileIndex(grid,x,z);
			const auto at=std::lower_bound(frame.tiles.begin(),frame.tiles.end(),key,[](const auto& tile,std::uint32_t index){return tile.tileIndex<index;});
			const double height=at!=frame.tiles.end()&&at->tileIndex==key ? at->displacementMetres[Slot(x,z)] : 0;
			const double velocity=at!=frame.tiles.end()&&at->tileIndex==key ? at->verticalVelocityMetresPerSecond[Slot(x,z)] : 0;
			result.sample.displacementMetres+=stencil.weights[i]*height;result.sample.verticalVelocityMetresPerSecond+=stencil.weights[i]*velocity;
			result.sample.gradient+=stencil.gradientWeights[i]*height;
		}
		if(!std::isfinite(result.sample.displacementMetres)||!std::isfinite(result.sample.verticalVelocityMetresPerSecond)||!Finite(result.sample.gradient)) result.reason=WaterRippleReason::NonFiniteResult;
		return result;
	}
	WaterRippleSampleResult SampleWaterRipple(const WaterRippleFrame& frame,const Scene::WorldPosition& position) noexcept
	{
		const auto stencil=PrepareWaterRippleStencil(frame.grid,position);
		if(stencil.reason!=WaterRippleReason::None) { WaterRippleSampleResult result;result.reason=stencil.reason;result.worldError=stencil.worldError;return result; }
		return SampleWaterRippleStencil(frame,stencil.stencil);
	}

	std::optional<std::array<double,2>> BoundWaterRippleHeightsInDisk(const WaterRippleFrame& frame,
		const Scene::WorldPosition& center,double radius) noexcept
	{
		if(!frame.grid||!GridValid(*frame.grid)||!TimeValid(frame.time)||!std::isfinite(radius)||radius<0)return {};
		const auto& grid=*frame.grid;
		// Any node used by the bilinear sampler is at most one cell diagonal
		// from the point. The expanded wet disk also contains connecting segments.
		if(!ContainsWaterFootprintDisk(*grid.boundary,center,radius+glm::length(grid.cellSizeMetres)))return {};
		const auto local=Scene::LocalizeWorldPosition(center,grid.boundary->waterlineOrigin,kMaximumWaterBoundaryCoordinateMetres);
		if(!local.Succeeded())return {};
		const Point position{local.offsetMetres.x,local.offsetMetres.z};
		const Point last{grid.width-1,grid.height-1};
		const auto gridCoordinate=[&](Point point){return glm::clamp((point-grid.minimumMetres)/grid.cellSizeMetres-Point{.5},Point{0},last);};
		const auto low=glm::uvec2(glm::floor(gridCoordinate(position-Point{radius})));
		const auto high=glm::uvec2(glm::min(glm::floor(gridCoordinate(position+Point{radius}))+Point{1},last));
		if(std::uint64_t(high.x-low.x+1)*(high.y-low.y+1)>4096)return {};
		std::array<double,2> heights{0,0};
		for(auto z=low.y;z<=high.y;++z)for(auto x=low.x;x<=high.x;++x){
			if(!grid.wet[z*grid.width+x])return {};
			const auto key=TileIndex(grid,x,z);
			const auto tile=std::lower_bound(frame.tiles.begin(),frame.tiles.end(),key,[](const auto& candidate,std::uint32_t index){return candidate.tileIndex<index;});
			const double value=tile!=frame.tiles.end()&&tile->tileIndex==key?tile->displacementMetres[Slot(x,z)]:0.0;
			if(!std::isfinite(value))return {};
			heights[0]=std::min(heights[0],value);
			heights[1]=std::max(heights[1],value);
		}
		return heights;
	}
	namespace
	{
		struct MeshFailure { WaterRippleReason reason;Scene::WorldCoordinateError world=Scene::WorldCoordinateError::None; };
		struct ClipPoint { Point p{};std::uint8_t originalEdges=0; };
		std::vector<ClipPoint> Clip(const std::vector<ClipPoint>& input,int axis,double bound,bool less,const std::array<Point,3>& source)
		{
			std::vector<ClipPoint> output;if(input.empty()) return output;
			const auto inside=[&](const ClipPoint& p){return less ? p.p[axis]<=bound : p.p[axis]>=bound;};
			const auto intersection=[&](const ClipPoint& a,const ClipPoint& b)
			{
				ClipPoint result;result.originalEdges=a.originalEdges&b.originalEdges;
				Point start=a.p,end=b.p;
				if(result.originalEdges)
				{
					std::size_t edge=0;while(!(result.originalEdges&(1u<<edge))) ++edge;
					start=source[edge];end=source[(edge+1)%3];
					if(start.x>end.x||(start.x==end.x&&start.y>end.y)) std::swap(start,end);
				}
				const auto other=1-axis;result.p[axis]=bound;
				if(start[other]==end[other]) result.p[other]=start[other];
				else
				{
					if(start[axis]==end[axis]) throw MeshFailure{WaterRippleReason::InvalidFrame};
					const double t=(bound-start[axis])/(end[axis]-start[axis]);result.p[other]=std::fma(t,end[other]-start[other],start[other]);
				}
				if(!Finite(result.p)) throw MeshFailure{WaterRippleReason::NonFiniteResult};return result;
			};
			for(std::size_t i=0;i<input.size();++i)
			{
				const auto& a=input[i];const auto& b=input[(i+1)%input.size()];const bool ia=inside(a),ib=inside(b);
				if(ia&&ib) output.push_back(b);else if(ia&&!ib) output.push_back(intersection(a,b));else if(!ia&&ib) { output.push_back(intersection(a,b));output.push_back(b); }
			}
			for(std::size_t i=0;i<output.size()&&output.size()>1;)
			{
				const auto next=(i+1)%output.size();if(output[i].p==output[next].p) { output[i].originalEdges|=output[next].originalEdges;output.erase(output.begin()+static_cast<std::ptrdiff_t>(next));if(next==0) i=0; }
				else ++i;
			}
			return output;
		}
	}
	WaterRippleMeshResult PrepareWaterRippleMesh(std::shared_ptr<const WaterRippleGrid> grid,const WaterRippleMeshSettings& settings)
	{
		WaterRippleMeshResult result;
		try
		{
			if(!grid||!GridValid(*grid)||!settings.maximumVertices||settings.maximumVertices>kMaximumWaterRippleMeshVertices
				||!settings.maximumTriangles||settings.maximumTriangles>kMaximumWaterRippleMeshTriangles||!settings.maximumClipCellPairs||settings.maximumClipCellPairs>500000) throw MeshFailure{WaterRippleReason::InvalidSettings};
			auto mesh=std::make_shared<WaterRippleMesh>();mesh->grid=grid;
			std::unordered_map<Scene::WorldPosition,std::uint32_t,Scene::WorldPositionHash> vertices;std::vector<Point> positions;
			std::vector<std::pair<std::uint32_t,std::array<std::uint32_t,3>>> triangles;std::uint64_t pairs=0;double expectedArea=0,actualArea=0;
			const auto addVertex=[&](Point point)
			{
				const auto world=WorldPoint(*grid,point);if(!world.Succeeded()) throw MeshFailure{WaterRippleReason::WorldCoordinateFailure,world.error};
				const auto found=vertices.find(world.position);if(found!=vertices.end()) return found->second;
				if(mesh->vertices.size()>=settings.maximumVertices) throw MeshFailure{WaterRippleReason::InputBudget};
				// This call is only for vertices produced by clipping actual validated
				// wet triangles. Hole-edge geometry uses the wet-side limit; ordinary
				// gameplay classification still treats the exact cutout edge as dry.
				const auto stencil=BuildStencil(grid,world.position,false);if(stencil.reason!=WaterRippleReason::None) throw MeshFailure{stencil.reason,stencil.worldError};
				const auto local=Scene::LocalizeWorldPosition(world.position,grid->boundary->waterlineOrigin,2*kMaximumWaterBoundaryCoordinateMetres);
				if(!local.Succeeded()) throw MeshFailure{WaterRippleReason::WorldCoordinateFailure,local.error};
				const auto index=static_cast<std::uint32_t>(mesh->vertices.size());mesh->vertices.push_back({world.position,stencil.stencil});positions.push_back({local.offsetMetres.x,local.offsetMetres.z});vertices.emplace(world.position,index);return index;
			};
			const auto cell=[&](double coordinate,int axis,std::uint32_t count) { return static_cast<std::uint32_t>(std::clamp(std::floor((coordinate-grid->minimumMetres[axis])/grid->cellSizeMetres[axis]),0.0,static_cast<double>(count-1))); };
			for(const auto& source:grid->boundary->triangles)
			{
				const auto a=source[1]-source[0],b=source[2]-source[0];expectedArea+=std::abs(std::fma(a.x,b.y,-a.y*b.x))*.5;
				const auto minimum=glm::min(source[0],glm::min(source[1],source[2])),maximum=glm::max(source[0],glm::max(source[1],source[2]));
				const auto x0=cell(minimum.x,0,grid->width),x1=cell(maximum.x,0,grid->width),z0=cell(minimum.y,1,grid->height),z1=cell(maximum.y,1,grid->height);
				pairs+=static_cast<std::uint64_t>(x1-x0+1)*(z1-z0+1);if(pairs>settings.maximumClipCellPairs) throw MeshFailure{WaterRippleReason::InputBudget};
				for(std::uint32_t z=z0;z<=z1;++z) for(std::uint32_t x=x0;x<=x1;++x)
				{
					std::vector<ClipPoint> polygon{{source[0],5},{source[1],3},{source[2],6}};
					polygon=Clip(polygon,0,grid->minimumMetres.x+x*grid->cellSizeMetres.x,false,source);
					polygon=Clip(polygon,0,grid->minimumMetres.x+(x+1)*grid->cellSizeMetres.x,true,source);
					polygon=Clip(polygon,1,grid->minimumMetres.y+z*grid->cellSizeMetres.y,false,source);
					polygon=Clip(polygon,1,grid->minimumMetres.y+(z+1)*grid->cellSizeMetres.y,true,source);
					if(polygon.size()<3) continue;
					for(std::size_t i=1;i+1<polygon.size();++i)
					{
						const auto u=polygon[i].p-polygon[0].p,v=polygon[i+1].p-polygon[0].p;const double rawArea=std::fma(u.x,v.y,-u.y*v.x);if(rawArea==0) continue;
						std::array indices{addVertex(polygon[0].p),addVertex(polygon[i].p),addVertex(polygon[i+1].p)};
						const auto aa=positions[indices[1]]-positions[indices[0]],bb=positions[indices[2]]-positions[indices[0]];const double area=std::fma(aa.x,bb.y,-aa.y*bb.x);if(area==0) continue;
						if(area>0) std::swap(indices[1],indices[2]);actualArea+=std::abs(area)*.5;
						if(triangles.size()>=settings.maximumTriangles) throw MeshFailure{WaterRippleReason::InputBudget};triangles.push_back({TileIndex(*grid,x,z),indices});
					}
				}
			}
			if(triangles.empty()||!std::isfinite(actualArea)||std::abs(actualArea-expectedArea)>expectedArea*1e-8) throw MeshFailure{WaterRippleReason::UnresolvedGrid};
			std::stable_sort(triangles.begin(),triangles.end(),[](const auto& a,const auto& b){return a.first<b.first;});
			for(const auto& entry:triangles)
			{
				if(mesh->patches.empty()||mesh->patches.back().tileIndex!=entry.first)
				{
					WaterRippleMeshPatch patch;patch.tileIndex=entry.first;patch.firstTriangle=static_cast<std::uint32_t>(mesh->triangles.size());
					const auto tx=(entry.first%grid->tilesX)*16,tz=(entry.first/grid->tilesX)*16;
					const auto low=grid->minimumMetres+Point{tx*grid->cellSizeMetres.x,tz*grid->cellSizeMetres.y};
					const auto high=grid->minimumMetres+Point{std::min(tx+16,grid->width)*grid->cellSizeMetres.x,std::min(tz+16,grid->height)*grid->cellSizeMetres.y};
					const auto minimum=Scene::ApplyWorldDelta(grid->boundary->waterlineOrigin,{{},{low.x,-grid->settings.maximumDisplacementMetres,low.y}}),maximum=Scene::ApplyWorldDelta(grid->boundary->waterlineOrigin,{{},{high.x,grid->settings.maximumDisplacementMetres,high.y}});
					if(!minimum.Succeeded()||!maximum.Succeeded()) throw MeshFailure{WaterRippleReason::WorldCoordinateFailure,!minimum.Succeeded() ? minimum.error : maximum.error};
					patch.boundsMinimum=minimum.position;patch.boundsMaximum=maximum.position;mesh->patches.push_back(patch);
				}
				mesh->triangles.push_back(entry.second);++mesh->patches.back().triangleCount;
			}
			result.mesh=std::move(mesh);
		}
		catch(const MeshFailure& failure) { result.reason=failure.reason;result.worldError=failure.world; }
		return result;
	}
	bool HasWaterPoolMeshPreparation(const WaterPoolPreparedResources &resources) noexcept
	{
		return resources.grid && ((resources.mesh && resources.mesh->grid == resources.grid) ||
			(resources.meshCache && resources.meshCache->grid == resources.grid && resources.controls &&
				resources.meshCache->frameLimits == resources.controls->meshSettings));
	}

	bool MatchesWaterPoolPreparedMesh(const WaterBodyDisturbanceState &state) noexcept
	{
		const auto &resources = state.preparedResources;
		if (!resources || !state.frame || resources->grid != state.frame->grid) return false;
		if (state.adaptiveMesh)
			return resources->meshCache && state.adaptiveMesh->cache == resources->meshCache &&
				state.adaptiveMesh->current == state.frame && state.mesh && state.adaptiveMesh->mesh == state.mesh &&
				state.mesh->grid == resources->grid;
		return state.mesh == resources->mesh &&
			(!state.applySurfaceDisplacement || (state.mesh && state.mesh->grid == resources->grid));
	}

	WaterPoolResourcesResult PrepareWaterPoolResources(const WaterPreparedBody& body,std::shared_ptr<const WaterPoolDisturbanceControls> controls,
		std::shared_ptr<const WaterPoolPreparedResources> reusable)
	{
		WaterPoolResourcesResult result;
		if(!body.enabled||!body.boundary||!controls||!controls->simulationEnabled||!SettingsValid(controls->settings)) { result.reason=WaterRippleReason::InvalidSettings;return result; }
		auto resources=std::make_shared<WaterPoolPreparedResources>();resources->identity=body.identity;resources->componentGeneration=body.componentGeneration;resources->transformRevision=body.transformRevision;resources->controls=controls;
		if(reusable&&reusable->identity==body.identity&&reusable->componentGeneration==body.componentGeneration&&reusable->transformRevision==body.transformRevision
			&&reusable->grid&&reusable->grid->boundary==body.boundary&&reusable->grid->settings==controls->settings)
		{
			resources->grid=reusable->grid;
			if (reusable->controls && reusable->controls->meshSettings == controls->meshSettings)
			{
				resources->mesh=reusable->mesh;
				resources->meshCache=reusable->meshCache;
			}
		}
		else
		{
			const auto prepared=PrepareWaterRippleGrid(body.identity,body.boundary,controls->settings);if(prepared.reason!=WaterRippleReason::None||!prepared.grid) { result.reason=prepared.reason;result.worldError=prepared.worldError;return result; }resources->grid=prepared.grid;
		}
		if(controls->applySurfaceDisplacement)
		{
			if(resources->mesh&&(resources->mesh->vertices.size()>controls->meshSettings.maximumVertices||resources->mesh->triangles.size()>controls->meshSettings.maximumTriangles)) { result.reason=WaterRippleReason::InputBudget;return result; }
			if(!HasWaterPoolMeshPreparation(*resources))
			{
				const auto prepared = PrepareWaterDisturbanceMeshCache(resources->grid, controls->meshSettings);
				if (!prepared.cache)
				{
					result.reason = prepared.reason == WaterDisturbanceMeshReason::InvalidGrid
						? WaterRippleReason::InvalidFrame : WaterRippleReason::InputBudget;
					return result;
				}
				resources->mesh = prepared.cache->fullMesh;
				if (!resources->mesh) resources->meshCache = prepared.cache;
			}
		}
		result.resources=std::move(resources);return result;
	}
	WaterPoolBodyPreparationResult PrepareWaterPoolBodyDisturbance(const WaterPreparedBody& body,const WaterBodyDisturbanceState* previous,
		WaterTime base,std::span<const WaterTime> steps,std::shared_ptr<const WaterPoolDisturbanceControls> controls,std::span<const WaterRippleImpulse> impulses,
		std::shared_ptr<const WaterPoolPreparedResources> prepared)
	{
		return PrepareWaterPoolBodyDisturbanceBatch(body,previous,base,steps,std::move(controls),impulses,std::move(prepared),{});
	}
	WaterPoolBodyPreparationResult PrepareWaterPoolBodyDisturbanceBatch(const WaterPreparedBody& body,const WaterBodyDisturbanceState* previous,
		WaterTime base,std::span<const WaterTime> steps,std::shared_ptr<const WaterPoolDisturbanceControls> controls,std::span<const WaterRippleImpulse> impulses,
		std::shared_ptr<const WaterPoolPreparedResources> prepared,std::span<const WaterRippleImpulse> contactImpulses)
	{
		return PrepareWaterPoolBodyDisturbanceWithSources(body,previous,base,steps,std::move(controls),impulses,std::move(prepared),contactImpulses,{});
	}
	WaterPoolBodyPreparationResult PrepareWaterPoolBodyDisturbanceWithSources(const WaterPreparedBody& body,const WaterBodyDisturbanceState* previous,
		WaterTime base,std::span<const WaterTime> steps,std::shared_ptr<const WaterPoolDisturbanceControls> controls,std::span<const WaterRippleImpulse> impulses,
		std::shared_ptr<const WaterPoolPreparedResources> prepared,std::span<const WaterRippleImpulse> contactImpulses,
		std::span<const std::shared_ptr<const WaterSourceSubcellScatter>> sourcePlans,
		std::span<const std::shared_ptr<const WaterContactSubcellScatter>> contactPlans)
	{
		WaterPoolBodyPreparationResult result;auto& row=result.state;row.identity=body.identity;row.componentGeneration=body.componentGeneration;row.transformRevision=body.transformRevision;
		if(!body.enabled||!body.boundary||!IdentityValid(body.identity)||!controls||!TimeValid(base)||!SettingsValid(controls->settings)) { result.reason=WaterRippleReason::InvalidFrame;return result; }
		const auto ingressCount = impulses.size()+contactImpulses.size()+sourcePlans.size()+contactPlans.size();
		if(steps.size()>kMaximumWaterPoolLogicalSteps||ingressCount>kMaximumWaterRippleImpulses) { result.reason=WaterRippleReason::InputBudget;return result; }
		row.controls=controls;row.simulationEnabled=controls->simulationEnabled;row.applySurfaceDisplacement=controls->applySurfaceDisplacement;
		auto preceding=base;for(const auto step:steps) { const double count=(step.seconds-preceding.seconds)/controls->settings.fixedStepSeconds,rounded=std::round(count);if(!TimeValid(step)||step.epoch!=preceding.epoch||preceding.tick==std::numeric_limits<std::uint64_t>::max()||step.tick!=preceding.tick+1||!std::isfinite(count)||rounded<1||rounded>kMaximumWaterRippleSubsteps||std::abs(count-rounded)>1e-8) { result.reason=WaterRippleReason::InvalidTime;return result; }preceding=step; }
		const auto target=steps.empty() ? base : steps.back();bool excitation=false;std::uint32_t dry=0;
		const std::array<std::span<const WaterRippleImpulse>,2> inputBatches{impulses,contactImpulses};
		for(const auto batch:inputBatches)for(const auto& impulse:batch)
		{
			if(impulse.body!=body.identity||impulse.sourceId==EMPTY_UUID||!impulse.sequence||impulse.epoch!=base.epoch||impulse.targetTick<=base.tick||impulse.targetTick>target.tick||!std::isfinite(impulse.radiusMetres)||impulse.radiusMetres<=0||impulse.radiusMetres>kMaximumWaterBoundaryCoordinateMetres||!std::isfinite(impulse.velocityImpulseMetresPerSecond)||std::abs(impulse.velocityImpulseMetresPerSecond)>controls->settings.maximumVelocityMetresPerSecond) { result.reason=WaterRippleReason::InvalidImpulse;return result; }
			const auto wet=ClassifyWaterFootprint(*body.boundary,impulse.position);if(!wet.Succeeded()) { result.reason=WaterRippleReason::FootprintFailure;result.worldError=wet.worldError;return result; }if(!wet.wet) ++dry;else excitation=excitation||impulse.velocityImpulseMetresPerSecond!=0;
		}
		const auto validateSubcell = [&](const auto &plans) {
		for(const auto& plan:plans)
		{
			if(!plan||!plan->Grid()||plan->Grid()->identity!=body.identity||plan->Grid()->boundary!=body.boundary||plan->Grid()->settings!=controls->settings
				||plan->Target().epoch!=base.epoch||plan->Target().tick<=base.tick||plan->Target().tick>target.tick)
				return WaterRippleReason::StaleImpulse;
			const auto actual=std::find_if(steps.begin(),steps.end(),[&](WaterTime step){return step.tick==plan->Target().tick&&step.epoch==plan->Target().epoch&&step.seconds==plan->Target().seconds;});
			if(actual==steps.end())return WaterRippleReason::InvalidTime;
			excitation=excitation||plan->Impulse().velocityImpulseMetresPerSecond!=0;
		}
		return WaterRippleReason::None;
		};
		result.reason = validateSubcell(sourcePlans);
		if (result.reason == WaterRippleReason::None) result.reason = validateSubcell(contactPlans);
		if (result.reason != WaterRippleReason::None) return result;
		if(!controls->simulationEnabled) { result.missedImpulses=static_cast<std::uint32_t>(ingressCount);return result; }
		if(previous)
		{
			if(previous->identity!=body.identity||previous->componentGeneration!=body.componentGeneration||previous->transformRevision!=body.transformRevision) { result.reason=WaterRippleReason::InvalidFrame;return result; }
			if(!prepared) prepared=previous->preparedResources;
			if(previous->frame)
			{
				if(previous->frame->time.epoch!=base.epoch||previous->frame->time.tick!=base.tick||previous->frame->time.seconds!=base.seconds||!previous->frame->grid||previous->frame->grid->identity!=body.identity||previous->frame->grid->boundary!=body.boundary) { result.reason=WaterRippleReason::InvalidFrame;return result; }row.frame=previous->frame;row.mesh=previous->mesh;
			}
		}
		if(prepared)
		{
			if(prepared->identity!=body.identity||prepared->componentGeneration!=body.componentGeneration||prepared->transformRevision!=body.transformRevision||!prepared->controls||*prepared->controls!=*controls||!prepared->grid||prepared->grid->identity!=body.identity||prepared->grid->settings!=controls->settings||prepared->grid->boundary!=body.boundary||(controls->applySurfaceDisplacement&&!HasWaterPoolMeshPreparation(*prepared))) { result.reason=WaterRippleReason::InvalidFrame;return result; }
			row.preparedResources=prepared;row.mesh=prepared->mesh;
		}
		if(!row.frame&&!excitation) { result.missedImpulses=dry;return result; }
		if(!prepared) { result.reason=WaterRippleReason::PendingPreparation;return result; }
		if(!row.frame||row.frame->grid!=prepared->grid)
		{
			auto frame=std::make_shared<WaterRippleFrame>();frame->grid=prepared->grid;frame->time=base;if(row.frame) frame->sourceWatermarks=row.frame->sourceWatermarks;row.frame=std::move(frame);
		}
		for(const auto step:steps)
		{
			const double count=(step.seconds-row.frame->time.seconds)/row.frame->grid->settings.fixedStepSeconds,rounded=std::round(count);
			if(!std::isfinite(count)||rounded<1||rounded>kMaximumWaterRippleSubsteps||std::abs(count-rounded)>1e-8) { result.reason=WaterRippleReason::InvalidTime;return result; }
			std::vector<WaterRippleImpulse> selected;for(const auto& impulse:impulses) if(impulse.targetTick==step.tick) selected.push_back(impulse);
			std::vector<WaterRippleImpulse> selectedContacts;for(const auto& impulse:contactImpulses)if(impulse.targetTick==step.tick)selectedContacts.push_back(impulse);
			std::vector<std::shared_ptr<const WaterSourceSubcellScatter>> selectedSources;
			for(const auto& plan:sourcePlans)if(plan->Target().tick==step.tick)selectedSources.push_back(plan);
			std::vector<std::shared_ptr<const WaterContactSubcellScatter>> selectedSubcellContacts;
			for (const auto &plan : contactPlans) if (plan->Target().tick == step.tick) selectedSubcellContacts.push_back(plan);
			const auto advanced=AdvanceWaterRipplesWithSources(row.frame,step,static_cast<std::uint32_t>(rounded),{selected,selectedContacts},selectedSources,selectedSubcellContacts);if(!advanced.Succeeded()) { result.reason=advanced.reason;result.worldError=advanced.worldError;return result; }row.frame=advanced.current;result.missedImpulses+=advanced.missedImpulses;
		}
		if (row.applySurfaceDisplacement && !row.frame->tiles.empty() && prepared->meshCache)
		{
			// Build once for the publication, after ordered physics substeps. Both
			// fields contribute support so newly quiet tiles still have old vertices.
			// The renderer separately checks its accepted previous field identity.
			const auto priorField = previous && previous->frame && previous->frame->grid == row.frame->grid
				? previous->frame : nullptr;
			auto mesh = PrepareWaterDisturbanceMeshFrame(prepared->meshCache, row.frame, priorField,
				previous ? previous->adaptiveMesh.get() : nullptr);
			if (!mesh.mesh) { result.reason=WaterRippleReason::InputBudget;return result; }
			row.mesh = mesh.mesh;
			row.adaptiveMesh = std::make_shared<const WaterDisturbanceMeshFrameResult>(std::move(mesh));
		}
		if(row.applySurfaceDisplacement&&!row.frame->tiles.empty()&&(!row.mesh||row.mesh->grid!=row.frame->grid)) { result.reason=WaterRippleReason::PendingPreparation;return result; }
		return result;
	}
}
