#include "Water/WaterDisturbanceMeshTopology.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <unordered_map>

namespace TerraEngine::Water
{
	namespace
	{
		constexpr auto kInvalidVertex=~std::uint32_t{0};
		struct Failure {WaterDisturbanceMeshReason reason;};
		void Require(bool condition,WaterDisturbanceMeshReason reason)
		{
			if(!condition)throw Failure{reason};
		}
		bool ValidGrid(const WaterRippleGrid& grid)
		{
			return grid.boundary&&grid.width>=2&&grid.height>=2&&grid.width<=kMaximumWaterRippleAxisCells&&grid.height<=kMaximumWaterRippleAxisCells
				&&grid.tilesX==(grid.width+15)/16&&grid.tilesZ==(grid.height+15)/16
				&&grid.wet.size()==std::size_t(grid.width)*grid.height&&grid.neighbors.size()==grid.wet.size()
				&&std::isfinite(grid.minimumMetres.x)&&std::isfinite(grid.minimumMetres.y)
				&&std::isfinite(grid.cellSizeMetres.x)&&std::isfinite(grid.cellSizeMetres.y)&&grid.cellSizeMetres.x>0&&grid.cellSizeMetres.y>0;
		}
		double Plane(const WaterRippleGrid& grid,int axis,std::uint32_t index)
		{
			return grid.minimumMetres[axis]+double(index)*grid.cellSizeMetres[axis];
		}
		// Every contour edge must lie on an exact grid plane. No near-equality
		// or snapped coordinate can alter the original wet/cutout ownership.
		bool GridAlignedRing(const WaterRippleGrid& grid,const WaterRing& ring)
		{
			if(ring.vertices.size()<3||ring.vertices.size()>kMaximumWaterBoundaryVertices)return false;
			for(std::size_t i=0;i<ring.vertices.size();++i)
			{
				const auto a=ring.vertices[i],b=ring.vertices[(i+1)%ring.vertices.size()];
				if((a.x==b.x)==(a.y==b.y))return false;
				for(int axis=0;axis<2;++axis)
				{
					bool found=false;const auto count=axis==0?grid.width:grid.height;
					for(std::uint32_t j=0;j<=count;++j)if(Plane(grid,axis,j)==a[axis]){found=true;break;}
					if(!found)return false;
				}
			}
			return true;
		}
		bool ValidFrame(const WaterRippleFrame& frame)
		{
			if(!frame.grid||!frame.time.epoch||!std::isfinite(frame.time.seconds)||frame.time.seconds<0||frame.tiles.size()>kMaximumWaterRippleActiveTiles)return false;
			std::uint32_t previous=0;bool first=true;
			for(const auto& tile:frame.tiles)
			{
				if(tile.tileIndex>=frame.grid->tilesX*frame.grid->tilesZ||(!first&&tile.tileIndex<=previous))return false;
				previous=tile.tileIndex;first=false;
				for(std::size_t i=0;i<tile.displacementMetres.size();++i)
					if(!std::isfinite(tile.displacementMetres[i])||!std::isfinite(tile.verticalVelocityMetresPerSecond[i])||!std::isfinite(tile.waveVelocityMetresPerSecond[i])
						||std::abs(tile.displacementMetres[i])>frame.grid->settings.maximumDisplacementMetres
						||std::abs(tile.verticalVelocityMetresPerSecond[i])>frame.grid->settings.maximumVelocityMetresPerSecond
						||std::abs(tile.waveVelocityMetresPerSecond[i])>frame.grid->settings.maximumVelocityMetresPerSecond)return false;
			}
			return true;
		}
		std::size_t OwnedBytes(const WaterDisturbanceMeshCache& cache)
		{
			std::size_t bytes=sizeof(cache)+cache.vertices.capacity()*sizeof(WaterRippleMeshVertex)+cache.vertexKeys.capacity()*sizeof(std::uint64_t)
				+cache.tiles.capacity()*sizeof(WaterDisturbanceMeshTile);
			if(cache.fullMesh)bytes+=sizeof(WaterRippleMesh)+cache.fullMesh->vertices.capacity()*sizeof(WaterRippleMeshVertex)
				+cache.fullMesh->triangles.capacity()*sizeof(std::array<std::uint32_t,3>)+cache.fullMesh->patches.capacity()*sizeof(WaterRippleMeshPatch);
			for(const auto& tile:cache.tiles)bytes+=tile.perimeter.capacity()*sizeof(std::uint32_t)+tile.detailedTriangles.capacity()*sizeof(std::array<std::uint32_t,3>);
			return bytes;
		}
	}

	WaterDisturbanceMeshCacheResult PrepareWaterDisturbanceMeshCache(std::shared_ptr<const WaterRippleGrid> grid,
		const WaterRippleMeshSettings& limits,WaterDisturbanceMeshCacheLimits cacheLimits)
	{
		WaterDisturbanceMeshCacheResult result;
		try
		{
			Require(grid&&ValidGrid(*grid),WaterDisturbanceMeshReason::InvalidGrid);
			Require(grid->boundary->cutouts.size()<=kMaximumWaterBoundaryCutouts,WaterDisturbanceMeshReason::InvalidGrid);
			std::size_t contourVertices=grid->boundary->outer.vertices.size();
			Require(contourVertices<=kMaximumWaterBoundaryVertices,WaterDisturbanceMeshReason::InvalidGrid);
			for(const auto& hole:grid->boundary->cutouts){Require(hole.vertices.size()<=kMaximumWaterBoundaryVertices-contourVertices,WaterDisturbanceMeshReason::InvalidGrid);contourVertices+=hole.vertices.size();}
			Require(contourVertices<=kMaximumWaterBoundaryVertices,WaterDisturbanceMeshReason::InvalidGrid);
			Require(limits.maximumVertices&&limits.maximumVertices<=kMaximumWaterRippleMeshVertices&&limits.maximumTriangles
				&&limits.maximumTriangles<=kMaximumWaterRippleMeshTriangles&&cacheLimits.maximumBytes>0,WaterDisturbanceMeshReason::InputBudget);
			auto cache=std::make_shared<WaterDisturbanceMeshCache>();cache->grid=grid;cache->frameLimits=limits;
			// Preserve existing small/general-contour topology and its exact native
			// quality fences. Only a budget failure needs the compact alternative.
			const auto full=PrepareWaterRippleMesh(grid,limits);
			if(full.reason==WaterRippleReason::None&&full.mesh)
			{
				cache->fullMesh=full.mesh;cache->ownedBytes=OwnedBytes(*cache);
				Require(cache->ownedBytes<=cacheLimits.maximumBytes,WaterDisturbanceMeshReason::InputBudget);
				result.reason=WaterDisturbanceMeshReason::None;result.cache=std::move(cache);return result;
			}
			Require(GridAlignedRing(*grid,grid->boundary->outer),WaterDisturbanceMeshReason::UnsupportedDomain);
			for(const auto& hole:grid->boundary->cutouts)Require(GridAlignedRing(*grid,hole),WaterDisturbanceMeshReason::UnsupportedDomain);
			Require(full.reason==WaterRippleReason::InputBudget,WaterDisturbanceMeshReason::StencilFailure);
			const auto nodeCount=std::size_t(grid->width+1)*(grid->height+1);
			Require(nodeCount<=263169&&cacheLimits.maximumBytes>=nodeCount*(sizeof(WaterRippleMeshVertex)+sizeof(std::uint64_t)),WaterDisturbanceMeshReason::InputBudget);
			std::vector<std::uint32_t> corners(nodeCount,kInvalidVertex);
			std::unordered_map<std::uint64_t,std::uint32_t> keys;
			const auto vertex=[&](std::uint32_t x2,std::uint32_t z2)
			{
				const std::uint64_t key=(std::uint64_t(z2)<<32)|x2;
				const auto existing=keys.find(key);if(existing!=keys.end())return existing->second;
				const auto point=Scene::ApplyWorldDelta(grid->boundary->waterlineOrigin,{{},{grid->minimumMetres.x+double(x2)*.5*grid->cellSizeMetres.x,0,
					grid->minimumMetres.y+double(z2)*.5*grid->cellSizeMetres.y}});
				Require(point.Succeeded(),WaterDisturbanceMeshReason::WorldCoordinateFailure);
				const auto stencil=PrepareWaterRippleMeshStencil(grid,point.position);
				Require(stencil.reason==WaterRippleReason::None&&stencil.stencil.wet,WaterDisturbanceMeshReason::StencilFailure);
				const auto id=static_cast<std::uint32_t>(cache->vertices.size());cache->vertices.push_back({point.position,stencil.stencil});cache->vertexKeys.push_back(key);keys.emplace(key,id);return id;
			};
			const auto corner=[&](std::uint32_t x,std::uint32_t z)
			{
				auto& id=corners[std::size_t(z)*(grid->width+1)+x];if(id==kInvalidVertex)id=vertex(2*x,2*z);return id;
			};
			cache->tiles.resize(std::size_t(grid->tilesX)*grid->tilesZ);
			for(std::uint32_t tz=0;tz<grid->tilesZ;++tz)for(std::uint32_t tx=0;tx<grid->tilesX;++tx)
			{
				auto& tile=cache->tiles[tz*grid->tilesX+tx];tile.x0=tx*16;tile.x1=std::min(tile.x0+16,grid->width);
				tile.z0=tz*16;tile.z1=std::min(tile.z0+16,grid->height);tile.fullyWet=true;
				for(std::uint32_t z=tile.z0;z<tile.z1;++z)for(std::uint32_t x=tile.x0;x<tile.x1;++x)
				{
					const auto position=Scene::ApplyWorldDelta(grid->boundary->waterlineOrigin,{{},{Plane(*grid,0,x)+.5*grid->cellSizeMetres.x,0,Plane(*grid,1,z)+.5*grid->cellSizeMetres.y}});
					Require(position.Succeeded(),WaterDisturbanceMeshReason::WorldCoordinateFailure);
					const auto wet=ClassifyWaterFootprint(*grid->boundary,position.position);
					Require(wet.Succeeded()&&grid->wet[std::size_t(z)*grid->width+x]<=1&&wet.wet==bool(grid->wet[std::size_t(z)*grid->width+x]),WaterDisturbanceMeshReason::InvalidGrid);
					if(!wet.wet){tile.fullyWet=false;continue;}
					tile.empty=false;
					const auto a=corner(x,z),b=corner(x+1,z),c=corner(x,z+1),d=corner(x+1,z+1);
					tile.detailedTriangles.push_back({a,c,b});tile.detailedTriangles.push_back({b,c,d});
				}
				if(tile.empty||!tile.fullyWet)continue;
				// Every edge uses exactly the detailed neighbor's integer corners,
				// including partial tiles. The fan never creates a T-junction.
				for(std::uint32_t x=tile.x0;x<tile.x1;++x)tile.perimeter.push_back(corner(x,tile.z0));
				for(std::uint32_t z=tile.z0;z<tile.z1;++z)tile.perimeter.push_back(corner(tile.x1,z));
				for(std::uint32_t x=tile.x1;x>tile.x0;--x)tile.perimeter.push_back(corner(x,tile.z1));
				for(std::uint32_t z=tile.z1;z>tile.z0;--z)tile.perimeter.push_back(corner(tile.x0,z));
				tile.centerVertex=vertex(tile.x0+tile.x1,tile.z0+tile.z1);
			}
			cache->ownedBytes=OwnedBytes(*cache);Require(cache->ownedBytes<=cacheLimits.maximumBytes,WaterDisturbanceMeshReason::InputBudget);
			result.reason=WaterDisturbanceMeshReason::None;result.cache=std::move(cache);
		}
		catch(const Failure& failure){result.reason=failure.reason;}
		catch(const std::bad_alloc&){result.reason=WaterDisturbanceMeshReason::InputBudget;}
		return result;
	}

	WaterDisturbanceMeshFrameResult PrepareWaterDisturbanceMeshFrame(std::shared_ptr<const WaterDisturbanceMeshCache> cache,
		std::shared_ptr<const WaterRippleFrame> current,std::shared_ptr<const WaterRippleFrame> previous,
		const WaterDisturbanceMeshFrameResult* reuse)
	{
		WaterDisturbanceMeshFrameResult result;
		try
		{
			Require(cache&&current&&cache->grid==current->grid&&ValidFrame(*current),WaterDisturbanceMeshReason::InvalidFrame);
			Require(!previous||(previous->grid==cache->grid&&ValidFrame(*previous)&&previous->time.epoch==current->time.epoch
				&&previous->time.tick<=current->time.tick&&previous->time.seconds<=current->time.seconds
				&&(previous->time.tick!=current->time.tick||previous==current)),WaterDisturbanceMeshReason::InvalidFrame);
			result.cache=cache;result.current=current;result.previous=previous;
			if(cache->fullMesh){result.mesh=cache->fullMesh;result.usedFullMesh=true;result.reason=WaterDisturbanceMeshReason::None;return result;}
			Require(cache->tiles.size()==std::size_t(cache->grid->tilesX)*cache->grid->tilesZ&&cache->vertices.size()==cache->vertexKeys.size(),WaterDisturbanceMeshReason::InvalidGrid);
			std::vector<bool> detailed(cache->tiles.size(),false);
			const auto mark=[&](const auto& frame)
			{
				if(!frame)return;
				for(const auto& tile:frame->tiles){const auto x=tile.tileIndex%cache->grid->tilesX,z=tile.tileIndex/cache->grid->tilesX;
					for(int dz=-1;dz<=1;++dz)for(int dx=-1;dx<=1;++dx){const int xx=int(x)+dx,zz=int(z)+dz;
						if(xx>=0&&zz>=0&&xx<int(cache->grid->tilesX)&&zz<int(cache->grid->tilesZ))detailed[std::size_t(zz)*cache->grid->tilesX+xx]=true;}}
			};
			mark(current);mark(previous);
			// Geometry and cached stencils contain no sampled tick values. Reuse
			// only the exact cache and support closure, while returning the newly
			// supplied field owners for all current/previous native evaluation.
			if(reuse&&reuse->reason==WaterDisturbanceMeshReason::None&&!reuse->usedFullMesh&&reuse->cache==cache&&reuse->mesh
				&&reuse->mesh->grid==cache->grid&&reuse->vertexKeys.size()==reuse->mesh->vertices.size()
				&&reuse->mesh->vertices.size()<=cache->frameLimits.maximumVertices&&reuse->mesh->triangles.size()<=cache->frameLimits.maximumTriangles
				&&reuse->current&&reuse->current->grid==cache->grid&&ValidFrame(*reuse->current)
				&&reuse->current->time.epoch==current->time.epoch&&reuse->current->time.tick<=current->time.tick
				&&(!reuse->previous||(reuse->previous->grid==cache->grid&&ValidFrame(*reuse->previous))))
			{
				auto oldMask=detailed;std::fill(detailed.begin(),detailed.end(),false);
				mark(reuse->current);mark(reuse->previous);
				if(detailed==oldMask){result.mesh=reuse->mesh;result.vertexKeys=reuse->vertexKeys;result.detailedTileCount=reuse->detailedTileCount;
					result.reason=WaterDisturbanceMeshReason::None;return result;}
				detailed=std::move(oldMask);
			}

			auto mesh=std::make_shared<WaterRippleMesh>();mesh->grid=cache->grid;
			std::vector<std::uint32_t> remap(cache->vertices.size(),kInvalidVertex);
			const auto append=[&](std::uint32_t cached)
			{
				Require(cached<remap.size(),WaterDisturbanceMeshReason::InvalidGrid);
				auto& index=remap[cached];if(index!=kInvalidVertex)return index;
				Require(mesh->vertices.size()<cache->frameLimits.maximumVertices,WaterDisturbanceMeshReason::InputBudget);
				index=static_cast<std::uint32_t>(mesh->vertices.size());mesh->vertices.push_back(cache->vertices[cached]);result.vertexKeys.push_back(cache->vertexKeys[cached]);return index;
			};
			const auto triangle=[&](std::array<std::uint32_t,3> ids)
			{
				Require(mesh->triangles.size()<cache->frameLimits.maximumTriangles,WaterDisturbanceMeshReason::InputBudget);
				mesh->triangles.push_back({append(ids[0]),append(ids[1]),append(ids[2])});
			};
			for(std::size_t i=0;i<cache->tiles.size();++i)
			{
				const auto& tile=cache->tiles[i];if(tile.empty)continue;
				const auto first=static_cast<std::uint32_t>(mesh->triangles.size());
				if(detailed[i]||!tile.fullyWet)
				{
					++result.detailedTileCount;for(const auto& ids:tile.detailedTriangles)triangle(ids);
				}
				else
				{
					const auto flat=[&](std::uint32_t v)
					{
						Require(v<cache->vertices.size(),WaterDisturbanceMeshReason::InvalidGrid);
						for(const auto& field:{current,previous})if(field){const auto sampled=SampleWaterRippleStencil(*field,cache->vertices[v].stencil);
							Require(sampled.reason==WaterRippleReason::None&&sampled.sample.displacementMetres==0&&sampled.sample.gradient==glm::dvec2(0)
								&&sampled.sample.verticalVelocityMetresPerSecond==0,WaterDisturbanceMeshReason::InvalidFrame);}
					};
					flat(tile.centerVertex);for(auto v:tile.perimeter)flat(v);
					for(std::size_t edge=0;edge<tile.perimeter.size();++edge)triangle({tile.centerVertex,tile.perimeter[(edge+1)%tile.perimeter.size()],tile.perimeter[edge]});
				}
				const auto& grid=*cache->grid;
				const auto low=Scene::ApplyWorldDelta(grid.boundary->waterlineOrigin,{{},{Plane(grid,0,tile.x0),-grid.settings.maximumDisplacementMetres,Plane(grid,1,tile.z0)}});
				const auto high=Scene::ApplyWorldDelta(grid.boundary->waterlineOrigin,{{},{Plane(grid,0,tile.x1),grid.settings.maximumDisplacementMetres,Plane(grid,1,tile.z1)}});
				Require(low.Succeeded()&&high.Succeeded(),WaterDisturbanceMeshReason::WorldCoordinateFailure);
				mesh->patches.push_back({static_cast<std::uint32_t>(i),first,static_cast<std::uint32_t>(mesh->triangles.size())-first,low.position,high.position});
			}
			result.mesh=std::move(mesh);result.reason=WaterDisturbanceMeshReason::None;
		}
		catch(const Failure& failure){result.reason=failure.reason;result.mesh.reset();result.vertexKeys.clear();}
		catch(const std::bad_alloc&){result.reason=WaterDisturbanceMeshReason::InputBudget;result.mesh.reset();result.vertexKeys.clear();}
		return result;
	}
}
