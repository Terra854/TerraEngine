// CPU-only dyadic leaf clip levels. Canonical addresses anchor every lattice
// point; a viewer origin/rebase is deliberately absent from this interface.
#include "Water/WaterOceanBoundary.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <optional>
#include <queue>
#include <tuple>
#include <unordered_map>
namespace TerraEngine::Water
{
	namespace
	{
		struct Failure { WaterOceanReason reason;Scene::WorldCoordinateError world=Scene::WorldCoordinateError::None; };
		Scene::WorldPosition Apply(const Scene::WorldPosition& origin,glm::dvec3 delta)
		{
			const auto result=Scene::ApplyWorldDelta(origin,{{},delta});
			if(!result.Succeeded()) throw Failure{WaterOceanReason::WorldCoordinateFailure,result.error};return result.position;
		}
		int Compare(std::int64_t a,double ao,std::int64_t b,double bo) noexcept
		{ return a<b ? -1 : (a>b ? 1 : (ao<bo ? -1 : (ao>bo ? 1 : 0))); }
		bool Overlaps(const Scene::WorldPosition& a,const Scene::WorldPosition& b,const Scene::WorldPosition& c,const Scene::WorldPosition& d) noexcept
		{
			return Compare(a.cell.x,a.offsetMetres.x,d.cell.x,d.offsetMetres.x)<=0&&Compare(c.cell.x,c.offsetMetres.x,b.cell.x,b.offsetMetres.x)<=0
				&&Compare(a.cell.z,a.offsetMetres.z,d.cell.z,d.offsetMetres.z)<=0&&Compare(c.cell.z,c.offsetMetres.z,b.cell.z,b.offsetMetres.z)<=0;
		}
		bool PowerOfTwo(double value) noexcept
		{ int exponent=0;return std::isfinite(value)&&value>0&&std::frexp(value,&exponent)==0.5; }
		bool PowerOfTwo(std::uint32_t value) noexcept { return value&&!(value&(value-1)); }
		void SnapAxis(std::int64_t& cell,double& offset,double spacing)
		{
			if(spacing<=Scene::kWorldCellEdgeMetres) { offset=std::floor(offset/spacing)*spacing;return; }
			const auto stride=static_cast<std::int64_t>(spacing/Scene::kWorldCellEdgeMetres);
			auto quotient=cell/stride;auto remainder=cell%stride;
			if(remainder<0) { --quotient;remainder+=stride; }
			if(remainder==0&&offset<0) --quotient;
			if(quotient<std::numeric_limits<std::int64_t>::min()/stride||quotient>std::numeric_limits<std::int64_t>::max()/stride)
				throw Failure{WaterOceanReason::WorldCoordinateFailure,Scene::WorldCoordinateError::CellOverflow};
			cell=quotient*stride;offset=0;
		}
		struct Cell
		{
			std::uint32_t x=0,z=0,level=0;
			bool operator==(const Cell&) const = default;
		};
		double VisibleWavePriority(const WaterOceanVisibleWaveError& policy,
			const glm::dvec3& root, const Cell& cell, double finest, double envelope)
		{
			const double side=std::ldexp(finest,cell.level);
			const double error=std::min(2*envelope,policy.curvaturePerMetre*side*side/8);
			if(error<=policy.maximumHeightErrorMetres)return 0;
			std::array<glm::dvec4,8> clips;std::size_t index=0;
			for(unsigned z=0;z<2;++z)for(unsigned y=0;y<2;++y)for(unsigned x=0;x<2;++x)
			{
				const glm::dvec4 point{root.x+cell.x*finest+x*side,root.y+(y?envelope:-envelope),root.z+cell.z*finest+z*side,1};
				auto& clip=clips[index++];
				for(unsigned row=0;row<4;++row){clip[row]=0;for(unsigned column=0;column<4;++column)clip[row]+=policy.viewProjection[column*4+row]*point[column];}
			}
			// Reject only when every corner lies outside the same clip plane.
			// This retains shoreline/near-plane crossings conservatively.
			for(unsigned plane=0;plane<6;++plane)
			{
				bool outside=true;
				for(const auto& p:clips){const double d=plane==0?p.w+p.x:plane==1?p.w-p.x:plane==2?p.w+p.y:plane==3?p.w-p.y:plane==4?p.z:p.w-p.z;outside=outside&&d<0;}
				if(outside)return 0;
			}
			double minimumW=std::numeric_limits<double>::infinity(),numerator=0;
			for(const auto& p:clips)
			{
				minimumW=std::min(minimumW,p.w);
				for(unsigned axis=0;axis<2;++axis)numerator=std::max(numerator,
					std::abs(policy.viewProjection[4+axis]*p.w-p[axis]*policy.viewProjection[7])*policy.rasterExtent[axis]*.5);
			}
			// The numerator is affine over the slab; the smallest positive w
			// bounds the entire projection derivative, not merely its centre.
			const double pixels=minimumW<=1e-9?std::numeric_limits<double>::infinity():error*numerator/(minimumW*minimumW);
			// Physical parity remains mandatory even when the deviation is
			// subpixel. Projected error orders work; it never excuses a visible
			// triangle that exceeds the authored physical accuracy target.
			return std::max(pixels/policy.maximumRasterErrorPixels,std::numeric_limits<double>::epsilon());
		}
		struct CellHash
		{
			std::size_t operator()(const Cell& c) const noexcept
			{ auto h=std::hash<std::uint64_t>{}((static_cast<std::uint64_t>(c.x)<<32)|c.z);return h^(static_cast<std::size_t>(c.level)*0x9e3779b9u); }
		};
		using Cells=std::unordered_map<Cell,std::size_t,CellHash>;
		Cells Index(const std::vector<Cell>& cells)
		{ Cells result;for(std::size_t i=0;i<cells.size();++i) result.emplace(cells[i],i);return result; }
		std::optional<std::size_t> Find(const Cells& cells,std::int64_t x,std::int64_t z,std::uint32_t extent,std::uint32_t levels)
		{
			if(x<0||z<0||x>=extent||z>=extent) return {};
			for(std::uint32_t level=0;level<levels;++level)
			{
				const auto xx=static_cast<std::uint32_t>(x)>>level<<level,zz=static_cast<std::uint32_t>(z)>>level<<level;
				const auto at=cells.find({xx,zz,level});if(at!=cells.end()) return at->second;
			}
			throw Failure{WaterOceanReason::TopologyFailure};
		}
		std::pair<std::int64_t,std::int64_t> Across(const Cell& cell,std::uint32_t edge)
		{
			const auto size=std::int64_t{1}<<cell.level;const std::int64_t x=cell.x,z=cell.z;
			if(edge==0) return {x-1,z+size/2};if(edge==1) return {x+size/2,z+size};
			if(edge==2) return {x+size,z+size/2};return {x+size/2,z-1};
		}
		void Sort(std::vector<Cell>& cells)
		{ std::sort(cells.begin(),cells.end(),[](const Cell& a,const Cell& b){return std::tie(a.z,a.x,a.level)<std::tie(b.z,b.x,b.level);}); }
	}
	WaterOceanBoundaryResult PrepareWaterOceanBoundary(const Scene::WorldPosition& seaLevel,std::span<const WaterOceanExclusionInput> exclusions)
	{
		WaterOceanBoundaryResult result;
		const auto sea=Scene::NormalizeWorldPosition(seaLevel);
		if(!sea.Succeeded()) { result.reason=WaterOceanReason::WorldCoordinateFailure;result.worldError=sea.error;return result; }
		if(exclusions.size()>kMaximumWaterBoundaryCutouts) { result.reason=WaterOceanReason::InputBudget;return result; }
		std::size_t vertices=0;for(const auto& exclusion:exclusions)
		{ if(exclusion.ring.vertices.size()>kMaximumWaterBoundaryVertices-vertices) { result.reason=WaterOceanReason::InputBudget;return result; }vertices+=exclusion.ring.vertices.size(); }
		auto boundary=std::make_shared<WaterPreparedOceanBoundary>();boundary->seaLevel=sea.position;
		for(const auto& exclusion:exclusions)
		{
			if(exclusion.ring.vertices.empty()) { result.reason=WaterOceanReason::InvalidValue;return result; }
			auto anchor=exclusion.anchor;anchor.cell.y=sea.position.cell.y;anchor.offsetMetres.y=sea.position.offsetMetres.y;
			WaterBoundaryInput input;input.outer=exclusion.ring;
			const auto prepared=PrepareWaterBoundary(input,anchor);
			if(!prepared.Succeeded()) { result.reason=WaterOceanReason::GeometryRejected;result.geometryReason=prepared.reason;result.worldError=prepared.worldError;return result; }
			boundary->exclusions.push_back(prepared.boundary);
		}
		result.boundary=std::move(boundary);return result;
	}
	WaterOceanWetResult ClassifyWaterOcean(const WaterPreparedOceanBoundary& boundary,const Scene::WorldPosition& position) noexcept
	{
		WaterOceanWetResult result;
		const auto normalized=Scene::NormalizeWorldPosition(position),sea=Scene::NormalizeWorldPosition(boundary.seaLevel);
		if(!normalized.Succeeded()||!sea.Succeeded()) { result.reason=WaterOceanReason::WorldCoordinateFailure;result.worldError=!normalized.Succeeded() ? normalized.error : sea.error;return result; }
		for(const auto& exclusion:boundary.exclusions)
		{
			if(!exclusion) { result.reason=WaterOceanReason::GeometryRejected;return result; }
			const auto inside=ClassifyWaterFootprint(*exclusion,normalized.position);
			if(!inside.Succeeded()) { result.reason=WaterOceanReason::GeometryRejected;result.worldError=inside.worldError;return result; }
			if(inside.wet) return result; // Union of closed exclusion rings is dry.
		}
		result.wet=true;return result;
	}
	WaterOceanTopologyResult PrepareWaterOceanTopology(std::shared_ptr<const WaterPreparedOceanBoundary> boundary,
		const Scene::WorldPosition& camera,double radius,const WaterOceanTopologySettings& settings)
	{
		WaterOceanTopologyResult result;
		try
		{
			if(!boundary||!PowerOfTwo(settings.finestCellMetres)||settings.finestCellMetres<1.0/16.0||settings.finestCellMetres>Scene::kWorldCellEdgeMetres
				||!PowerOfTwo(settings.rootCellsPerAxis)||settings.rootCellsPerAxis<4||settings.rootCellsPerAxis>16||!settings.maximumLevels||settings.maximumLevels>kMaximumWaterOceanLevels
				||settings.refinementRadiusCells<2||settings.refinementRadiusCells>8||!settings.maximumPatches||settings.maximumPatches>kMaximumWaterOceanPatches
				||!settings.maximumTriangles||settings.maximumTriangles>kMaximumWaterOceanTriangles
				||!std::isfinite(radius)||radius<=0||!std::isfinite(settings.maximumDisplacementMetres)||settings.maximumDisplacementMetres<0) throw Failure{WaterOceanReason::InvalidValue};
			const auto normalized=Scene::NormalizeWorldPosition(camera),sea=Scene::NormalizeWorldPosition(boundary->seaLevel);
			if(!normalized.Succeeded()||!sea.Succeeded()) throw Failure{WaterOceanReason::WorldCoordinateFailure,!normalized.Succeeded() ? normalized.error : sea.error};
			auto topology=std::make_shared<WaterOceanTopology>();topology->boundary=std::move(boundary);topology->settings=settings;
			std::uint32_t levels=1;
			while(levels<settings.maximumLevels&&(settings.rootCellsPerAxis/2-1)*std::ldexp(settings.finestCellMetres,levels-1)<radius) ++levels;
			const double coarse=std::ldexp(settings.finestCellMetres,levels-1);
			if((settings.rootCellsPerAxis/2-1)*coarse<radius) throw Failure{WaterOceanReason::InsufficientReach};
			auto snapped=normalized.position;snapped.cell.y=sea.position.cell.y;snapped.offsetMetres.y=sea.position.offsetMetres.y;
			SnapAxis(snapped.cell.x,snapped.offsetMetres.x,coarse);SnapAxis(snapped.cell.z,snapped.offsetMetres.z,coarse);
			const auto snap=Scene::NormalizeWorldPosition(snapped);if(!snap.Succeeded()) throw Failure{WaterOceanReason::WorldCoordinateFailure,snap.error};
			const double half=settings.rootCellsPerAxis*.5*coarse;
			topology->rootOrigin=Apply(snap.position,{-half,0,-half});topology->levels=levels;topology->rootExtentUnits=settings.rootCellsPerAxis*(std::uint32_t{1}<<(levels-1));
			const double extent=topology->rootExtentUnits*settings.finestCellMetres;
			const auto rootMaximum = Apply(topology->rootOrigin,{extent,settings.maximumDisplacementMetres,extent});
			(void)Apply(topology->rootOrigin,{0,-settings.maximumDisplacementMetres,0});
			auto horizontal=normalized.position;horizontal.cell.y=sea.position.cell.y;horizontal.offsetMetres.y=sea.position.offsetMetres.y;
			const auto local=Scene::LocalizeWorldPosition(horizontal,topology->rootOrigin,2*extent);
			if(!local.Succeeded()) throw Failure{WaterOceanReason::WorldCoordinateFailure,local.error};
			topology->coveredRadiusMetres=std::min({local.offsetMetres.x,local.offsetMetres.z,extent-local.offsetMetres.x,extent-local.offsetMetres.z});
			if(topology->coveredRadiusMetres<radius) throw Failure{WaterOceanReason::InsufficientReach};
			const double cameraX=local.offsetMetres.x/settings.finestCellMetres,cameraZ=local.offsetMetres.z/settings.finestCellMetres;
			std::optional<glm::dvec2> focus;
			if(settings.visibleRefinementFocus){
				if(settings.visibleRefinementRadiusCells<2||settings.visibleRefinementRadiusCells>8)throw Failure{WaterOceanReason::InvalidValue};
				const auto point=Scene::LocalizeWorldPosition(*settings.visibleRefinementFocus,topology->rootOrigin,2*extent);
				if(!point.Succeeded())throw Failure{WaterOceanReason::WorldCoordinateFailure,point.error};
				focus=glm::dvec2(point.offsetMetres.x,point.offsetMetres.z)/settings.finestCellMetres;
			}
			std::optional<std::array<glm::dvec2, 2>> attenuation;
			if (settings.waveAttenuationRegion)
			{
				const auto low = Scene::NormalizeWorldPosition(settings.waveAttenuationRegion->minimum);
				const auto high = Scene::NormalizeWorldPosition(settings.waveAttenuationRegion->maximum);
				if (!low.Succeeded() || !high.Succeeded() ||
					Compare(low.position.cell.x, low.position.offsetMetres.x, high.position.cell.x, high.position.offsetMetres.x) >= 0 ||
					Compare(low.position.cell.z, low.position.offsetMetres.z, high.position.cell.z, high.position.offsetMetres.z) >= 0)
					throw Failure{WaterOceanReason::InvalidValue};
				if (Overlaps(topology->rootOrigin, rootMaximum, low.position, high.position))
				{
					const auto toGrid = [&](Scene::WorldPosition position) {
						position.cell.y = sea.position.cell.y;
						position.offsetMetres.y = sea.position.offsetMetres.y;
						const auto localPosition = Scene::LocalizeWorldPosition(position, topology->rootOrigin,
							2 * extent + 2 * kMaximumWaterBoundaryCoordinateMetres);
						if (!localPosition.Succeeded()) throw Failure{WaterOceanReason::WorldCoordinateFailure, localPosition.error};
						return glm::dvec2{localPosition.offsetMetres.x, localPosition.offsetMetres.z} / settings.finestCellMetres;
					};
					attenuation = std::array{toGrid(low.position), toGrid(high.position)};
				}
			}
			std::optional<glm::dvec3> waveRoot;
			if(settings.visibleWaveError)
			{
				const auto& p=*settings.visibleWaveError;
				if(!p.rasterExtent[0]||!p.rasterExtent[1]||!std::isfinite(p.curvaturePerMetre)||p.curvaturePerMetre<0
					||!std::isfinite(p.maximumHeightErrorMetres)||p.maximumHeightErrorMetres<=0
					||!std::isfinite(p.maximumRasterErrorPixels)||p.maximumRasterErrorPixels<=0
					||!std::all_of(p.viewProjection.begin(),p.viewProjection.end(),[](double x){return std::isfinite(x);}))throw Failure{WaterOceanReason::InvalidValue};
				const auto relative=Scene::LocalizeWorldPosition(topology->rootOrigin,p.reference,2*extent+1e6);
				if(!relative.Succeeded())throw Failure{WaterOceanReason::WorldCoordinateFailure,relative.error};
				waveRoot=relative.offsetMetres;
			}
			std::vector<Cell> cells;
			const auto append=[&](Cell cell) { if(cells.size()>=settings.maximumPatches) throw Failure{WaterOceanReason::InputBudget};cells.push_back(cell); };
			std::function<void(Cell)> refine=[&](Cell cell)
			{
				const double size=std::ldexp(1.0,cell.level);
				const double dx=std::max({static_cast<double>(cell.x)-cameraX,0.0,cameraX-(cell.x+size)}),dz=std::max({static_cast<double>(cell.z)-cameraZ,0.0,cameraZ-(cell.z+size)});
				bool refineVisible=false;
				if(focus){const double fx=std::max({static_cast<double>(cell.x)-focus->x,0.0,focus->x-(cell.x+size)}),fz=std::max({static_cast<double>(cell.z)-focus->y,0.0,focus->y-(cell.z+size)});refineVisible=std::max(fx,fz)<settings.visibleRefinementRadiusCells*size*.5;}
				// Refine only leaves intersecting the actual mask rectangle. The
				// ordinary balance pass then stitches them to the horizon mesh.
				const bool refineAttenuation = attenuation && cell.x < (*attenuation)[1].x && cell.z < (*attenuation)[1].y &&
					cell.x + size > (*attenuation)[0].x && cell.z + size > (*attenuation)[0].y;
				if(cell.level&&(std::max(dx,dz)<settings.refinementRadiusCells*size*.5||refineVisible||refineAttenuation))
				{
					const auto halfSize=std::uint32_t{1}<<(cell.level-1);
					for(std::uint32_t z=0;z<2;++z) for(std::uint32_t x=0;x<2;++x) refine({cell.x+x*halfSize,cell.z+z*halfSize,cell.level-1});
				}
				else append(cell);
			};
			const auto rootSize=std::uint32_t{1}<<(levels-1);
			for(std::uint32_t z=0;z<settings.rootCellsPerAxis;++z) for(std::uint32_t x=0;x<settings.rootCellsPerAxis;++x) refine({x*rootSize,z*rootSize,levels-1});
			// Balance by querying each fine leaf's adjacent coarse owner. No dense
			// finest grid or world-sized integer coordinate array is allocated.
			for(std::uint32_t pass=0;pass<levels;++pass)
			{
				Sort(cells);const auto index=Index(cells);std::vector<std::uint8_t> split(cells.size(),0);bool changed=false;
				for(const auto& cell:cells) for(std::uint32_t edge=0;edge<4;++edge)
				{
					const auto [x,z]=Across(cell,edge);const auto neighbor=Find(index,x,z,topology->rootExtentUnits,levels);
					if(neighbor&&cells[*neighbor].level>cell.level+1) { split[*neighbor]=1;changed=true; }
				}
				if(!changed) break;
				std::vector<Cell> next;
				for(std::size_t i=0;i<cells.size();++i)
				{
					const auto cell=cells[i];if(!split[i]) next.push_back(cell);
					else { const auto h=std::uint32_t{1}<<(cell.level-1);for(std::uint32_t z=0;z<2;++z) for(std::uint32_t x=0;x<2;++x) next.push_back({cell.x+x*h,cell.z+z*h,cell.level-1}); }
					if(next.size()>settings.maximumPatches) throw Failure{WaterOceanReason::InputBudget};
				}
				cells=std::move(next);
			}
			const auto refineVisible=[&](std::vector<Cell>& cells,std::size_t leafBudget)
			{
				if(!waveRoot)return;
				struct Candidate{double priority;Cell cell;};
				const auto less=[](const Candidate& a,const Candidate& b){return a.priority!=b.priority?a.priority<b.priority:std::tie(a.cell.z,a.cell.x,a.cell.level)>std::tie(b.cell.z,b.cell.x,b.cell.level);};
				std::priority_queue<Candidate,std::vector<Candidate>,decltype(less)> candidates(less);
				auto active=Index(cells);
				const auto offer=[&](Cell cell){const double score=VisibleWavePriority(*settings.visibleWaveError,*waveRoot,cell,settings.finestCellMetres,settings.maximumDisplacementMetres);if(score>0){if(cell.level)candidates.push({score,cell});else topology->visibleWaveRefinementBudgetLimited=true;}};
				for(const auto& cell:cells)offer(cell);
				while(!candidates.empty())
				{
					const auto chosen=candidates.top().cell;candidates.pop();if(!active.contains(chosen))continue;
					// Atomically reserve this split and every coarser neighbour it
					// needs. A rejected split leaves the exact old 2:1 mesh intact.
					std::vector<Cell> split{chosen};
					for(std::size_t i=0;i<split.size();++i)for(unsigned edge=0;edge<4;++edge)
					{
						const auto [x,z]=Across(split[i],edge);
						if(x<0||z<0||x>=topology->rootExtentUnits||z>=topology->rootExtentUnits)continue;
						Cell key;bool found=false;
						for(unsigned l=0;l<levels;++l){key={static_cast<std::uint32_t>(x)>>l<<l,static_cast<std::uint32_t>(z)>>l<<l,l};if(active.contains(key)){found=true;break;}}
						if(found&&key.level>split[i].level&&std::find(split.begin(),split.end(),key)==split.end())split.push_back(key);
					}
					if(active.size()+3*split.size()>leafBudget){topology->visibleWaveRefinementBudgetLimited=true;continue;}
					for(const auto& parent:split)
					{
						active.erase(parent);const auto h=std::uint32_t{1}<<(parent.level-1);
						for(unsigned z=0;z<2;++z)for(unsigned x=0;x<2;++x){const Cell child{parent.x+x*h,parent.z+z*h,parent.level-1};active.emplace(child,0);offer(child);}
					}
				}
				cells.clear();cells.reserve(active.size());for(const auto& [cell,unused]:active)cells.push_back(cell);
						};
			const auto meshLeafBudget=std::min(settings.maximumTriangles/6,(kMaximumWaterOceanVertices-2)/3);
			refineVisible(cells,std::min<std::size_t>(settings.maximumPatches,std::max<std::size_t>(cells.size(),meshLeafBudget)));
			Sort(cells);const auto patchCells=cells;const auto patchIndex=Index(patchCells);
			// Draw patches are culling/owner units, not a triangle budget. Retain
			// them exactly while spending otherwise unused bounded mesh storage
			// on a finer stitched lattice. Each hanging midpoint consumes one
			// coarse and two fine edge incidences, so H<=4N/3 and the centre
			// fans need 4N+H < 6N triangles. A dyadic split adds at most four boundary
			// or hanging vertices for three new leaves; Euler then bounds total
			// vertices by 3N+2. Reserve both arrays before any split.
			if(waveRoot)
			{
				topology->visibleWaveRefinementBudgetLimited=false;
				refineVisible(cells,std::max<std::size_t>(cells.size(),meshLeafBudget));
			}
			Sort(cells);const auto index=Index(cells);
			// One bounded contiguous work array avoids one heap allocation per
			// draw patch when the camera genuinely needs fresh topology.
			std::vector<std::pair<std::size_t,Cell>> drawCells;drawCells.reserve(cells.size());
			for(const auto& cell:cells){const auto owner=Find(patchIndex,cell.x,cell.z,topology->rootExtentUnits,levels);if(!owner)throw Failure{WaterOceanReason::TopologyFailure};drawCells.emplace_back(*owner,cell);}
			std::sort(drawCells.begin(),drawCells.end(),[](const auto& a,const auto& b){return std::tie(a.first,a.second.z,a.second.x,a.second.level)<std::tie(b.first,b.second.z,b.second.x,b.second.level);});
			std::size_t nextDrawCell=0;
			std::unordered_map<std::uint64_t,std::uint32_t> vertexIndices;
			const auto vertex=[&](std::uint32_t x2,std::uint32_t z2)
			{
				const auto key=(static_cast<std::uint64_t>(x2)<<32)|z2;const auto at=vertexIndices.find(key);if(at!=vertexIndices.end()) return at->second;
				if(topology->vertices.size()>=kMaximumWaterOceanVertices) throw Failure{WaterOceanReason::InputBudget};
				const auto id=static_cast<std::uint32_t>(topology->vertices.size());
				topology->vertices.push_back({Apply(topology->rootOrigin,{x2*settings.finestCellMetres*.5,0,z2*settings.finestCellMetres*.5}),x2,z2});vertexIndices.emplace(key,id);return id;
			};
			std::vector<std::pair<Scene::WorldPosition,Scene::WorldPosition>> exclusionBounds;
			for(const auto& exclusion:topology->boundary->exclusions)
			{
				if(!exclusion) throw Failure{WaterOceanReason::GeometryRejected};
				exclusionBounds.emplace_back(Apply(exclusion->waterlineOrigin,{exclusion->minimumMetres.x,0,exclusion->minimumMetres.y}),Apply(exclusion->waterlineOrigin,{exclusion->maximumMetres.x,0,exclusion->maximumMetres.y}));
			}
			for(std::size_t patchId=0;patchId<patchCells.size();++patchId)
			{
				const auto& owner=patchCells[patchId];const auto ownerSize=std::uint32_t{1}<<owner.level;
				WaterOceanPatch patch;patch.x=owner.x;patch.z=owner.z;patch.level=owner.level;
				const double x=owner.x*settings.finestCellMetres,z=owner.z*settings.finestCellMetres,span=ownerSize*settings.finestCellMetres;
				patch.minimumSurface=Apply(topology->rootOrigin,{x,0,z});patch.boundsMinimum=Apply(topology->rootOrigin,{x,-settings.maximumDisplacementMetres,z});patch.boundsMaximum=Apply(topology->rootOrigin,{x+span,settings.maximumDisplacementMetres,z+span});
				for(std::size_t i=0;i<exclusionBounds.size();++i)if(Overlaps(patch.boundsMinimum,patch.boundsMaximum,exclusionBounds[i].first,exclusionBounds[i].second))patch.exclusionCandidates.push_back(static_cast<std::uint32_t>(i));
				patch.requiresExclusionClip=!patch.exclusionCandidates.empty();
				patch.firstTriangle=static_cast<std::uint32_t>(topology->triangles.size());
				while(nextDrawCell<drawCells.size()&&drawCells[nextDrawCell].first==patchId)
				{
					const auto cell=drawCells[nextDrawCell++].second;
					const auto size=std::uint32_t{1}<<cell.level;std::array<bool,4> midpoint{};
					for(std::uint32_t edge=0;edge<4;++edge)
					{
						const auto [x,z]=Across(cell,edge);const auto neighbor=Find(index,x,z,topology->rootExtentUnits,levels);
						if(neighbor){if(cells[*neighbor].level>cell.level+1||cell.level>cells[*neighbor].level+1)throw Failure{WaterOceanReason::TopologyFailure};midpoint[edge]=cells[*neighbor].level<cell.level;}
					}
					const auto x2=cell.x*2,z2=cell.z*2,s2=size*2;std::vector<std::uint32_t> outline;
					outline.push_back(vertex(x2,z2));if(midpoint[0])outline.push_back(vertex(x2,z2+size));
					outline.push_back(vertex(x2,z2+s2));if(midpoint[1])outline.push_back(vertex(x2+size,z2+s2));
					outline.push_back(vertex(x2+s2,z2+s2));if(midpoint[2])outline.push_back(vertex(x2+s2,z2+size));
					outline.push_back(vertex(x2+s2,z2));if(midpoint[3])outline.push_back(vertex(x2+size,z2));
					const auto center=vertex(x2+size,z2+size);
					for(std::size_t i=0;i<outline.size();++i){if(topology->triangles.size()>=settings.maximumTriangles)throw Failure{WaterOceanReason::InputBudget};topology->triangles.push_back({center,outline[i],outline[(i+1)%outline.size()]});}
				}
				patch.triangleCount=static_cast<std::uint32_t>(topology->triangles.size())-patch.firstTriangle;
				topology->patches.push_back(std::move(patch));
			}
			result.topology=std::move(topology);
		}
		catch(const Failure& failure) { result.reason=failure.reason;result.worldError=failure.world; }
		return result;
	}
}
