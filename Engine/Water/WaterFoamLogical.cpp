#include "Water/WaterFoamLogical.h"
#include "Water/WaterInteraction.h"
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
namespace TerraEngine::Water
{
	namespace
	{
		constexpr std::uint64_t kMaximumCells=65536,kMaximumBoundaryTests=4000000;
		bool TimeEqual(WaterTime a,WaterTime b){return a.epoch==b.epoch&&a.tick==b.tick&&a.seconds==b.seconds;}
		bool SameMask(const FoamWetMask& a,const FoamWetMask& b)
		{
			// CreateWaterFoamField deliberately copies its validated mask. Compare
			// exact immutable values rather than requiring pointer aliasing.
			return a.body==b.body&&a.revision==b.revision&&a.origin==b.origin&&a.width==b.width&&a.height==b.height&&a.spacingMetres==b.spacingMetres&&a.wet==b.wet&&a.rightOpen==b.rightOpen&&a.upOpen==b.upOpen&&a.attenuation==b.attenuation&&a.presentationAttenuation==b.presentationAttenuation;
		}
		bool Matches(const WaterFoamDomain& d,const WaterSurfaceState& root){return d.body&&d.mask&&root.sceneGeneration==d.body->identity.sceneGeneration&&d.bodyOwners==root.bodies&&std::find(root.bodies.begin(),root.bodies.end(),d.body)!=root.bodies.end();}
		Scene::WorldPosition QueryHeight(const WaterPreparedBody& body,Scene::WorldPosition p)
		{
			const auto level=body.outdoor?(body.outdoor->ocean?body.outdoor->ocean->seaLevel:body.outdoor->boundsMaximum):body.boundary->waterlineOrigin;
			p.cell.y=level.cell.y;p.offsetMetres.y=level.offsetMetres.y;return p;
		}
		std::optional<WaterStillSample> Sample(const WaterSurfaceState& root,const WaterPreparedBody& body,Scene::WorldPosition p)
		{
			const auto sample=SampleWaterSurface(root,QueryHeight(body,p));if(!sample.Succeeded()||!sample.sample||sample.sample->identity!=body.identity)return {};if(body.outdoor&&body.outdoor->shoreDepth&&!body.outdoor->river&&sample.sample->depthSource!=WaterDepthSource::Authored)return {};return sample.sample;
		}
		bool TouchesSquare(glm::dvec2 low,double edge,glm::dvec2 a,glm::dvec2 b)
		{
			// Exact finite-square/closed-segment SAT with a conservative0.1mm
			// guard. Even a narrow hole wholly inside the cell is rejected.
			constexpr double guard=.0001;const glm::dvec2 high=low+edge;const auto e=b-a;std::array<glm::dvec2,3> axes{{{1,0},{0,1},{-e.y,e.x}}};
			for(auto axis:axes){const double length=glm::length(axis);if(length<1e-15)continue;axis/=length;const auto center=(low+high)*.5;const double middle=glm::dot(center,axis),radius=edge*.5*(std::abs(axis.x)+std::abs(axis.y));
				const double x=glm::dot(a,axis),y=glm::dot(b,axis);if(std::max(x,y)<middle-radius-guard||std::min(x,y)>middle+radius+guard)return false;}
			return true;
		}
		std::uint64_t Distance(std::int64_t a,std::int64_t b){return a>=b?std::uint64_t(a)-std::uint64_t(b):std::uint64_t(b)-std::uint64_t(a);}
		bool SquareWet(const WaterSurfaceState& root,const WaterPreparedBody& body,const FoamDomainGrid& grid,std::uint32_t x,std::uint32_t z,std::uint64_t& budget)
		{
			const glm::dvec2 low{double(x)*grid.spacingMetres,double(z)*grid.spacingMetres};
			for(const glm::dvec2 d:{glm::dvec2{0,0},glm::dvec2{1,0},glm::dvec2{0,1},glm::dvec2{1,1},glm::dvec2{.5,.5}}){const auto p=Scene::ApplyWorldDelta(grid.origin,{{},{low.x+d.x*grid.spacingMetres,0,low.y+d.y*grid.spacingMetres}});if(!p.Succeeded()||!Sample(root,body,p.position))return false;}
			const auto inspect=[&](const WaterPreparedBoundary& boundary){if(Distance(boundary.waterlineOrigin.cell.x,grid.origin.cell.x)>128||Distance(boundary.waterlineOrigin.cell.z,grid.origin.cell.z)>128)return true;
				auto plane=boundary.waterlineOrigin;plane.cell.y=grid.origin.cell.y;plane.offsetMetres.y=grid.origin.offsetMetres.y;const auto offset=Scene::LocalizeWorldPosition(plane,grid.origin,10000000);if(!offset.Succeeded())return false;
				const auto ring=[&](const WaterRing& ring){for(std::size_t i=0;i<ring.vertices.size();++i){if(++budget>kMaximumBoundaryTests)return false;const glm::dvec2 shift{offset.offsetMetres.x,offset.offsetMetres.z};if(TouchesSquare(low,grid.spacingMetres,ring.vertices[i]+shift,ring.vertices[(i+1)%ring.vertices.size()]+shift))return false;}return true;};
				if(!ring(boundary.outer))return false;for(const auto& hole:boundary.cutouts)if(!ring(hole))return false;return true;};
			if(body.boundary&&!inspect(*body.boundary))return false;if(body.outdoor&&body.outdoor->ocean)for(const auto& exclusion:body.outdoor->ocean->exclusions)if(!exclusion||!inspect(*exclusion))return false;
			// For a retained positive bilinear ShoreDepth map, a cell with no
			// missing stencil and positive sampled corners cannot hide a negative
			// interior depth. Missing/no-data is rejected rather than guessed wet.
			// The retained ShoreDepth preparation already validates all values.
			// Do not rescan the whole asset for every certified cell.
			return true;
		}

		void AppendStratifiedCells(std::span<const std::uint32_t> cells, std::uint32_t stride,
			glm::uvec2 origin, glm::uvec2 extent, std::uint32_t budget, std::vector<std::uint32_t>& selected)
		{
			if (!budget || cells.empty()) return;
			if (cells.size() <= budget)
			{
				selected.insert(selected.end(), cells.begin(), cells.end());
				return;
			}

			// Aspect-shaped tiles cover both axes and keep narrow regions dense
			// along their length. Empty tiles cannot create a source in dry cells.
			const auto columns = std::clamp(std::uint32_t(std::ceil(std::sqrt(double(budget) * extent.x / extent.y))), 1u, std::min(extent.x, budget));
			const auto rows = std::min(extent.y, std::max(1u, budget / columns));
			struct Tile
			{
				std::uint64_t sumX = 0, sumZ = 0;
				std::uint32_t count = 0, cell = UINT32_MAX;
				double distance = std::numeric_limits<double>::infinity();
			};
			std::vector<Tile> tiles(std::size_t(columns) * rows);
			const auto tileAt = [&](std::uint32_t cell) -> Tile&
			{
				const auto x = cell % stride - origin.x;
				const auto z = cell / stride - origin.y;
				return tiles[(std::uint64_t(z) * rows / extent.y) * columns + std::uint64_t(x) * columns / extent.x];
			};
			for (const auto cell : cells)
			{
				auto& tile = tileAt(cell);
				tile.sumX += cell % stride;
				tile.sumZ += cell / stride;
				++tile.count;
			}
			for (const auto cell : cells)
			{
				auto& tile = tileAt(cell);
				const double dx = double(cell % stride) * tile.count - tile.sumX;
				const double dz = double(cell / stride) * tile.count - tile.sumZ;
				const double distance = dx * dx + dz * dz;
				if (distance < tile.distance || (distance == tile.distance && cell < tile.cell))
				{
					tile.distance = distance;
					tile.cell = cell;
				}
			}
			for (const auto& tile : tiles)
				if (tile.cell != UINT32_MAX) selected.push_back(tile.cell);
		}

		std::optional<std::vector<WaveCrestProbe>> MakeCrestProbes(const WaterFoamDomain& domain,
			std::uint32_t maximumProbes, const WaveCrestFoamSettings& settings)
		{
			const auto& mask = *domain.mask;
			const auto& outdoor = *domain.body->outdoor;
			std::vector<std::uint32_t> wet, shallow, selected;
			for (std::uint32_t i = 0; i < mask.wet.size(); ++i)
				if (mask.wet[i]) wet.push_back(i);

			const auto count = std::min(maximumProbes, std::uint32_t(wet.size()));
			selected.reserve(count);
			glm::uvec2 shallowMin{mask.width, mask.height}, shallowMax{0};
			const auto& depth = outdoor.shoreDepth;

			// Full ShoreDepth domains align exactly with the four source depth
			// nodes of each wet cell. Source-local grids have a separate origin.
			if (count < wet.size() && depth && !domain.sourceLocal && !outdoor.river &&
				mask.origin == depth->origin && mask.width + 1 == depth->width && mask.height + 1 == depth->height)
			{
				const auto& field = *outdoor.waveField;
				const auto local = Scene::LocalizeWorldPosition(mask.origin, field.anchor, 1e6);
				// The envelope is only an allocation hint. The ordinary
				// spatial plan still works if the field cannot be localized.
				std::vector<double> heightEnvelope(mask.width);
				for (std::uint32_t x = 0; local.Succeeded() && x < mask.width; ++x)
				{
					// Amplitude depends on the cross-shore coordinate only. Sum
					// both bands without applying time or directional phase.
					const double crossShore = local.offsetMetres.x + (x + .5) * mask.spacingMetres;
					for (const auto* band : {&field.swell, &field.wind})
						for (const auto& wave : *band)
						{
							const auto sample = SamplePreparedWaveSpatial(wave, {crossShore, 0});
							if (sample.Succeeded()) heightEnvelope[x] += std::abs(sample.value->amplitude);
						}
				}
				for (const auto cell : wet)
				{
					const auto x = cell % mask.width, z = cell / mask.width;
					const auto corner = std::size_t(z) * depth->width + x;
					const auto& nodes = depth->depthMetres;
					const double centreDepth = .25 * (nodes[corner] + nodes[corner + 1] +
						nodes[corner + depth->width] + nodes[corner + depth->width + 1]);
					if (centreDepth < settings.minimumDepthMetres ||
						2 * heightEnvelope[x] <= settings.minimumHeightDepthRatio * centreDepth) continue;
					shallow.push_back(cell);
					shallowMin = glm::min(shallowMin, glm::uvec2{x,z});
					shallowMax = glm::max(shallowMax, glm::uvec2{x,z});
				}
			}

			// Reserve some probes for a narrow shallow band while keeping the
			// majority distributed across the whole water body for steep crests.
			// The live crest sampler still decides whether any probe can break.
			const auto shoreBudget = shallow.size() * 2 < wet.size()
				? std::min(std::uint32_t(shallow.size()), count * 3 / 8) : 0u;
			AppendStratifiedCells(wet, mask.width, {0,0}, {mask.width,mask.height}, count - shoreBudget, selected);
			if (shoreBudget)
				AppendStratifiedCells(shallow, mask.width, shallowMin, shallowMax - shallowMin + glm::uvec2{1}, shoreBudget, selected);
			std::sort(selected.begin(), selected.end());
			selected.erase(std::unique(selected.begin(), selected.end()), selected.end());

			std::vector<WaveCrestProbe> probes;
			probes.reserve(selected.size());
			for (const auto cell : selected)
			{
				const auto position = Scene::ApplyWorldDelta(mask.origin, {{}, {
					(cell % mask.width + .5) * mask.spacingMetres, 0,
					(cell / mask.width + .5) * mask.spacingMetres}});
				if (!position.Succeeded()) return {};
				// Both position and ID follow the retained wet cell, never a
				// view, time, or previous frame's chosen crest.
				probes.push_back({std::uint64_t(cell) + 1, QueryHeight(*domain.body, position.position)});
			}
			return probes;
		}

	}
	std::optional<FoamDomainGrid> WaterFoamFiniteGrid(const WaterPreparedBody& body,double spacing,std::uint64_t revision)
	{
		if(!body.boundary||!revision||!std::isfinite(spacing)||spacing<=0)return {};const auto& b=*body.boundary;const auto width=std::ceil((b.maximumMetres.x-b.minimumMetres.x)/spacing),height=std::ceil((b.maximumMetres.y-b.minimumMetres.y)/spacing);
		if(width<1||height<1||width>512||height>512||width*height>kMaximumCells)return {};const auto origin=Scene::ApplyWorldDelta(b.waterlineOrigin,{{},{b.minimumMetres.x,0,b.minimumMetres.y}});if(!origin.Succeeded())return {};return FoamDomainGrid{origin.position,std::uint32_t(width),std::uint32_t(height),spacing,revision};
	}
	std::optional<FoamDomainGrid> WaterFoamShoreGrid(const WaterPreparedBody& body,std::uint64_t revision)
	{
		if(!body.outdoor||!body.outdoor->shoreDepth||!revision)return {};const auto& d=*body.outdoor->shoreDepth;if(d.width<2||d.height<2||d.sampleSpacingMetres.x!=d.sampleSpacingMetres.y||std::uint64_t(d.width-1)*(d.height-1)>kMaximumCells)return {};
		return FoamDomainGrid{d.origin,d.width-1,d.height-1,d.sampleSpacingMetres.x,revision};
	}
	static FoamOwnerResult<WaterFoamDomain> PrepareFoamDomainImpl(std::shared_ptr<const WaterSurfaceState>,std::shared_ptr<const WaterPreparedBody>,const FoamDomainGrid&,const FoamDomainMaskInput&,bool);
	FoamOwnerResult<WaterFoamDomain> PrepareWaterFoamDomain(std::shared_ptr<const WaterSurfaceState> root,std::shared_ptr<const WaterPreparedBody> body,const FoamDomainGrid& grid)
	{
		return PrepareFoamDomainImpl(std::move(root),std::move(body),grid,FoamDomainMaskInput{},false);
	}
	FoamOwnerResult<WaterFoamDomain> PrepareWaterFoamDomain(std::shared_ptr<const WaterSurfaceState> root,std::shared_ptr<const WaterPreparedBody> body,const FoamDomainGrid& grid,const FoamDomainMaskInput& authored)
	{
		return PrepareFoamDomainImpl(std::move(root),std::move(body),grid,authored,false);
	}
	static FoamOwnerResult<WaterFoamDomain> PrepareFoamDomainImpl(std::shared_ptr<const WaterSurfaceState> root,std::shared_ptr<const WaterPreparedBody> body,const FoamDomainGrid& grid,const FoamDomainMaskInput& authored,bool sourceLocal)
	{
		FoamOwnerResult<WaterFoamDomain> out;if(!root||!body||!root->sceneGeneration||!root->publicationRevision||body->identity.sceneGeneration!=root->sceneGeneration||!body->componentGeneration||!body->transformRevision||std::find(root->bodies.begin(),root->bodies.end(),body)==root->bodies.end()||(!body->boundary&&(!body->outdoor||!body->outdoor->shoreDepth)))return {FoamOwnerReason::MissingDomain,{}};
		if(!grid.revision||!grid.width||!grid.height||std::uint64_t(grid.width)*grid.height>kMaximumCells||!std::isfinite(grid.spacingMetres)||grid.spacingMetres<=0||!Scene::NormalizeWorldPosition(grid.origin).Succeeded())return out;
		const auto cells=std::size_t(grid.width)*grid.height;
		for(const auto weights:{authored.formationAttenuation,authored.presentationAttenuation}){
			if(!weights.empty()&&weights.size()!=cells)return out;
			for(double value:weights)if(!std::isfinite(value)||value<0||value>1)return out;
		}
		if(authored.resource.assetId!=EMPTY_UUID||authored.resource.generation){
			if(authored.resource.assetId==EMPTY_UUID||!authored.resource.generation
				||(authored.formationAttenuation.empty()&&authored.presentationAttenuation.empty()))return out;
			if(std::find(body->resources.begin(),body->resources.end(),authored.resource)==body->resources.end())return {FoamOwnerReason::Stale,{}};
		}
		const auto finite=WaterFoamFiniteGrid(*body,grid.spacingMetres,grid.revision),shore=WaterFoamShoreGrid(*body,grid.revision);const auto same=[&](const auto& candidate){return candidate&&candidate->origin==grid.origin&&candidate->width==grid.width&&candidate->height==grid.height&&candidate->spacingMetres==grid.spacingMetres;};
		// A coarse finite-body cell could hide a dry ShoreDepth node inside it.
		// With sampled depth, require the exact aligned bilinear source cells.
		if(sourceLocal){
			if(!body->outdoor||!body->outdoor->hasFiniteBounds||!body->boundary||grid.width>512||grid.height>512)return {FoamOwnerReason::MissingDomain,{}};
			// Local grids retain the exact body/depth lattice. No larger-spacing
			// approximation may erase a small island or a dry ShoreDepth sample.
			Scene::WorldPosition origin=body->boundary->waterlineOrigin;
			if(body->outdoor->shoreDepth){const auto& d=*body->outdoor->shoreDepth;if(d.sampleSpacingMetres.x!=d.sampleSpacingMetres.y||grid.spacingMetres!=d.sampleSpacingMetres.x)return {FoamOwnerReason::MissingDomain,{}};origin=d.origin;}
			else{const auto base=Scene::ApplyWorldDelta(origin,{{},{body->boundary->minimumMetres.x,0,body->boundary->minimumMetres.y}});if(!base.Succeeded())return out;origin=base.position;}
			const auto delta=Scene::LocalizeWorldPosition(grid.origin,origin,1000000);if(!delta.Succeeded())return out;
			for(double value:{delta.offsetMetres.x/grid.spacingMetres,delta.offsetMetres.z/grid.spacingMetres})if(!std::isfinite(value)||std::abs(value-std::round(value))>1e-7)return out;
		}
		else if(body->outdoor&&body->outdoor->shoreDepth){if(!same(shore))return {FoamOwnerReason::MissingDomain,{}};}
		else if(!same(finite))return {FoamOwnerReason::MissingDomain,{}};
		auto mask=std::make_shared<FoamWetMask>();mask->body=body->identity;mask->revision=grid.revision;mask->origin=grid.origin;mask->width=grid.width;mask->height=grid.height;mask->spacingMetres=grid.spacingMetres;const auto count=std::size_t(grid.width)*grid.height;
		mask->wet.resize(count);mask->rightOpen.resize(count);mask->upOpen.resize(count);mask->attenuation.assign(count,1);
		if(!authored.formationAttenuation.empty())mask->attenuation.assign(authored.formationAttenuation.begin(),authored.formationAttenuation.end());
		if(!authored.presentationAttenuation.empty())mask->presentationAttenuation.assign(authored.presentationAttenuation.begin(),authored.presentationAttenuation.end());
		std::uint64_t budget=0;
		for(std::uint32_t z=0;z<grid.height;++z)for(std::uint32_t x=0;x<grid.width;++x)mask->wet[std::size_t(z)*grid.width+x]=SquareWet(*root,*body,grid,x,z,budget);
		if(budget>kMaximumBoundaryTests)return {FoamOwnerReason::Capacity,{}};
		for(std::uint32_t z=0;z<grid.height;++z)for(std::uint32_t x=0;x<grid.width;++x){const auto i=std::size_t(z)*grid.width+x;mask->rightOpen[i]=x+1<grid.width&&mask->wet[i]&&mask->wet[i+1];mask->upOpen[i]=z+1<grid.height&&mask->wet[i]&&mask->wet[i+grid.width];}
		if (!CreateWaterFoamField(*mask,root->time).Succeeded()) return out;
		auto domain = std::make_shared<WaterFoamDomain>();
		domain->body = body;
		domain->bodyOwners = root->bodies;
		domain->mask = mask;
		domain->maskResource = authored.resource;
		domain->sourceLocal = sourceLocal;
		// This domain is built on the preparation worker and reused on later
		// ticks. Cache the default static probe set alongside the wet mask.
		if (body->outdoor && body->outdoor->waveField && body->outdoor->waveField->HasDisplacement())
		{
			const WaterFoamOwnerSettings defaults;
			domain->defaultCrestProbes = MakeCrestProbes(*domain, defaults.maximumCrestProbes, defaults.crest);
			if (!domain->defaultCrestProbes) return out;
		}
		return {FoamOwnerReason::None, domain};
	}
	WaterFoamLocalPreparation PrepareWaterFoamLocalDomain(std::shared_ptr<const WaterSurfaceState> source,
		std::shared_ptr<const WaterPreparedBody> body,std::span<const WaterInteractionMark> marks,
		std::shared_ptr<const WaterFoamLogicalState> prior,double spacing,double elapsed,std::uint32_t maximumCells)
	{
		WaterFoamLocalPreparation out;out.prior=prior;
		if(!source||!source->sceneGeneration||!source->publicationRevision||!source->time.epoch||!std::isfinite(source->time.seconds)||source->time.seconds<0||!body||!body->outdoor||!body->outdoor->hasFiniteBounds||!body->boundary||
			!std::isfinite(spacing)||spacing<=0||!std::isfinite(elapsed)||elapsed<=0||elapsed>.25||!maximumCells||maximumCells>kMaximumCells||marks.size()>kMaximumFoamDeposits)return out;
		if(std::find(source->bodies.begin(),source->bodies.end(),body)==source->bodies.end())return {FoamOwnerReason::Stale,{},prior};
		Scene::WorldPosition anchor;
		if(body->outdoor->shoreDepth){anchor=body->outdoor->shoreDepth->origin;spacing=body->outdoor->shoreDepth->sampleSpacingMetres.x;}
		else{const auto base=Scene::ApplyWorldDelta(body->boundary->waterlineOrigin,{{},{body->boundary->minimumMetres.x,0,body->boundary->minimumMetres.y}});if(!base.Succeeded())return out;anchor=base.position;}
		if(!std::isfinite(spacing)||spacing<=0)return out;
		std::int64_t lowX=INT64_MAX,lowZ=INT64_MAX,highX=INT64_MIN,highZ=INT64_MIN;
		const auto include=[&](std::int64_t x,std::int64_t z){lowX=std::min(lowX,x);lowZ=std::min(lowZ,z);highX=std::max(highX,x);highZ=std::max(highZ,z);};
		const auto cell=[&](const Scene::WorldPosition& p)->std::optional<glm::i64vec2>{const auto local=Scene::LocalizeWorldPosition(p,anchor,1000000);if(!local.Succeeded())return {};const glm::dvec2 q{local.offsetMetres.x/spacing,local.offsetMetres.z/spacing};if(!std::isfinite(q.x)||!std::isfinite(q.y)||std::abs(q.x)>1e9||std::abs(q.y)>1e9)return {};return glm::i64vec2{std::int64_t(std::floor(q.x)),std::int64_t(std::floor(q.y))};};
		glm::i64vec2 oldOffset{};
		if(prior){
			if(!prior->domain||!prior->domain->mask||!prior->domain->mask->width||!prior->domain->mask->height||prior->domain->body!=body||prior->domain->bodyOwners!=source->bodies||prior->publication!=source||!prior->current||!prior->current->domain||!SameMask(*prior->current->domain,*prior->domain->mask)||!TimeEqual(prior->current->time,source->time)||prior->domain->mask->spacingMetres!=spacing)return {FoamOwnerReason::Stale,{},prior};
			const auto& mask=*prior->domain->mask;const auto delta=Scene::LocalizeWorldPosition(mask.origin,anchor,1000000);if(!delta.Succeeded())return {FoamOwnerReason::Stale,{},prior};
			const glm::dvec2 q{delta.offsetMetres.x/spacing,delta.offsetMetres.z/spacing};if(std::abs(q.x-std::round(q.x))>1e-7||std::abs(q.y-std::round(q.y))>1e-7||std::abs(q.x)>1e9||std::abs(q.y)>1e9)return {FoamOwnerReason::Stale,{},prior};oldOffset={std::int64_t(std::llround(q.x)),std::int64_t(std::llround(q.y))};
			if(prior->current->crest.size()!=mask.wet.size()||prior->current->interaction.size()!=mask.wet.size())return out;
			for(std::size_t i=0;i<mask.wet.size();++i){const auto a=prior->current->crest[i],b=prior->current->interaction[i];if(!std::isfinite(a)||!std::isfinite(b)||a<0||a>1||b<0||b>1)return out;if(a>0||b>0)include(oldOffset.x+std::int64_t(i%mask.width),oldOffset.y+std::int64_t(i/mask.width));}
		}
		for(const auto& mark:marks){if(mark.body!=body->identity||mark.componentGeneration!=body->componentGeneration||mark.transformRevision!=body->transformRevision||!TimeEqual(mark.time,source->time)||!std::isfinite(mark.intensity)||mark.intensity<0||mark.intensity>1)return {FoamOwnerReason::Stale,{},prior};if(mark.intensity==0)continue;const auto at=cell(mark.position);if(!at)return out;include(at->x,at->y);}
		if(lowX==INT64_MAX)return {FoamOwnerReason::Disabled,{},prior};
		// A finite-volume substep can move support one cell even at tiny CFL.
		// Bound the actual River's maximum face flux, not just physical distance,
		// and retain an extra zero margin to avoid artificial tile-edge walls.
		double speedX=0,speedZ=0;if(body->outdoor->river&&(!body->outdoor->waveField||body->outdoor->waveField->meanCurrentEnabled))for(const auto& v:body->outdoor->river->vertices){const double bound=std::abs(v.speedMetresPerSecond);speedX=std::max(speedX,bound);speedZ=std::max(speedZ,bound);}
		const double steps=std::ceil(2*(speedX+speedZ)*elapsed/spacing/.9);if(!std::isfinite(steps)||steps>64)return {FoamOwnerReason::Capacity,{},prior};
		const auto margin=std::int64_t(steps)+1;lowX-=margin;lowZ-=margin;highX+=margin;highZ+=margin;
		if(prior&&prior->domain->sourceLocal&&oldOffset.x<=lowX&&oldOffset.y<=lowZ&&oldOffset.x+prior->domain->mask->width>highX&&oldOffset.y+prior->domain->mask->height>highZ){out.reason=FoamOwnerReason::None;out.domain=prior->domain;out.reused=true;return out;}
		// Extra creation slack amortizes source motion; reuse needs only the
		// strict next-step stencil margin checked above.
		lowX-=7;lowZ-=7;highX+=7;highZ+=7;
		const auto width=std::uint64_t(highX-lowX+1),height=std::uint64_t(highZ-lowZ+1);
		if(width>512||height>512||width*height>maximumCells)return {FoamOwnerReason::Capacity,{},prior};
		const auto origin=Scene::ApplyWorldDelta(anchor,{{},{double(lowX)*spacing,0,double(lowZ)*spacing}});if(!origin.Succeeded())return out;
		const FoamDomainGrid grid{origin.position,std::uint32_t(width),std::uint32_t(height),spacing,body->identity.authoredRevision};
		FoamDomainMaskInput authored;std::vector<double> optical;
		if(body->outdoor->shoreDepth&&!body->outdoor->shoreDepth->foamAttenuation.empty()){
			optical.resize(std::size_t(width*height));for(std::size_t i=0;i<optical.size();++i){const auto p=Scene::ApplyWorldDelta(grid.origin,{{},{(i%grid.width+.5)*spacing,0,(i/grid.width+.5)*spacing}});if(!p.Succeeded())return out;const auto depth=SampleWaterShoreDepth(body->outdoor->shoreDepth.get(),p.position,body->outdoor->uniformBottomDepthMetres);if(depth.reason!=WaterDepthReason::None)return out;optical[i]=depth.foamAttenuation;}authored.presentationAttenuation=optical;authored.resource=body->outdoor->shoreDepth->identity;
		}
		const auto prepared=PrepareFoamDomainImpl(source,body,grid,authored,true);if(!prepared.value)return {prepared.reason,{},prior};out.domain=prepared.value;
		if(prior){
			auto field=std::make_shared<FoamField>();field->domain=out.domain->mask;field->time=prior->current->time;field->crest.resize(width*height);field->interaction.resize(width*height);
			const auto& old=*prior->current;const auto& mask=*old.domain;
			for(std::size_t i=0;i<mask.wet.size();++i)if(old.crest[i]>0||old.interaction[i]>0){const auto x=oldOffset.x+std::int64_t(i%mask.width)-lowX,z=oldOffset.y+std::int64_t(i/mask.width)-lowZ;if(x<0||z<0||std::uint64_t(x)>=width||std::uint64_t(z)>=height)return {FoamOwnerReason::Capacity,{},prior};const auto index=std::size_t(z)*width+std::size_t(x);if(!field->domain->wet[index])return {FoamOwnerReason::Stale,{},prior};field->crest[index]=old.crest[i];field->interaction[index]=old.interaction[i];}
			auto moved=std::make_shared<WaterFoamLogicalState>(*prior);moved->domain=out.domain;moved->current=std::move(field);out.prior=std::move(moved);
		}
		out.reason=FoamOwnerReason::None;return out;
	}
	CrestFoamReason PrepareWaterFoamCrestSources(const WaterFoamDomain& domain,std::shared_ptr<const WaterSurfaceState> root,WaterTime previous,std::uint32_t maximumProbes,const WaveCrestFoamSettings& settings,std::shared_ptr<const WaveCrestFoamPacket>& output)
	{
		if(!root||!Matches(domain,*root)||maximumProbes>4096)return CrestFoamReason::Stale;
		if(!domain.body->outdoor||!domain.body->outdoor->waveField||!maximumProbes){output.reset();return CrestFoamReason::None;}
		const auto& mask=*domain.mask;
		if(!mask.width||!mask.height||std::uint64_t(mask.width)*mask.height!=mask.wet.size()||mask.wet.size()>kMaximumCells)return CrestFoamReason::Invalid;
		const WaterFoamOwnerSettings defaults;
		const bool useCached = domain.defaultCrestProbes &&
			std::min<std::size_t>(maximumProbes, mask.wet.size()) == std::min<std::size_t>(defaults.maximumCrestProbes, mask.wet.size()) &&
			settings.minimumDepthMetres == defaults.crest.minimumDepthMetres &&
			settings.minimumHeightDepthRatio == defaults.crest.minimumHeightDepthRatio;
		std::optional<std::vector<WaveCrestProbe>> alternate;
		if (!useCached)
		{
			// Explicit caller overrides get the same deterministic planner
			// with their own budget and physical eligibility thresholds.
			alternate = MakeCrestProbes(domain, maximumProbes, settings);
			if (!alternate) return CrestFoamReason::SampleFailure;
		}
		const auto& probes = useCached ? *domain.defaultCrestProbes : *alternate;
		if (probes.empty()) { output.reset(); return CrestFoamReason::None; }
		const auto crest=PrepareWaveCrestFoam(root,domain.body,root->time,previous,probes,settings);if(!crest.packet)return crest.reason;output=crest.packet;return CrestFoamReason::None;
	}
	FoamOwnerResult<WaterFoamLogicalState> AdvanceWaterFoamOwner(std::shared_ptr<const WaterFoamLogicalState> prior,std::shared_ptr<const WaterFoamDomain> domain,std::shared_ptr<const WaterSurfaceState> root,WaterTime previous,const WaterFoamOwnerSettings& settings,std::shared_ptr<const WaveCrestFoamPacket> preparedCrests)
	{
		return AdvanceWaterFoamOwner(std::move(prior),std::move(domain),std::move(root),previous,settings,std::move(preparedCrests),{});
	}
	FoamOwnerResult<WaterFoamLogicalState> AdvanceWaterFoamOwner(std::shared_ptr<const WaterFoamLogicalState> prior,std::shared_ptr<const WaterFoamDomain> domain,std::shared_ptr<const WaterSurfaceState> root,WaterTime previous,const WaterFoamOwnerSettings& settings,std::shared_ptr<const WaveCrestFoamPacket> preparedCrests,std::span<const FoamDeposit> external)
	{
		FoamOwnerResult<WaterFoamLogicalState> out;out.value=prior;if(!root||!domain||!Matches(*domain,*root)||settings.maximumCrestProbes>4096)return {FoamOwnerReason::Stale,prior};
		if(external.size()>kMaximumFoamDeposits)return {FoamOwnerReason::Capacity,prior};
		// Validate before any same-time shortcut: stale input cannot be silently
		// accepted merely because a repeated target already has visible density.
		for(const auto& deposit:external)if(deposit.kind!=FoamDepositKind::Interaction||deposit.sourceTick!=previous.tick||
			!deposit.sequence||deposit.cell>=domain->mask->wet.size()||!std::isfinite(deposit.amount)||deposit.amount<0||deposit.amount>1)
			return {FoamOwnerReason::Stale,prior};
		auto state=std::make_shared<WaterFoamLogicalState>();state->domain=domain;state->publication=root;state->enabled=settings.enabled;
		if(prior&&(prior->domain!=domain||!prior->publication||(prior->enabled&&(!prior->current||!TimeEqual(prior->current->time,prior->publication->time)))))return {FoamOwnerReason::Stale,prior};
		if(settings.enabled&&prior&&prior->current&&prior->current->time.epoch!=root->time.epoch){const auto reset=CreateWaterFoamField(*domain->mask,root->time);if(!reset.Succeeded())return out;state->current=reset.value;state->previous=prior->current;return {FoamOwnerReason::Reset,state};}
		if(!settings.enabled)
		{
			if(prior&&!prior->enabled&&prior->publication==root)return {FoamOwnerReason::Disabled,prior};
			if(prior&&prior->current){const auto retired=RetireWaterFoam(prior->current);if(!retired.Succeeded())return out;state->previous=retired.value->previous;}
			// Disabled owns no current density or vertex buffer. The actual native
			// accepted ledger, not repeated zero grids, retains any old GPU use.
			return {FoamOwnerReason::Disabled,state};
		}
		const auto initial=prior&&prior->enabled?prior->current:CreateWaterFoamField(*domain->mask,previous).value;if(!initial)return out;
		if(TimeEqual(initial->time,root->time)){state->current=initial;state->previous=prior?prior->previous:nullptr;return {FoamOwnerReason::None,state};}
		if(!TimeEqual(initial->time,previous))return {FoamOwnerReason::Stale,prior};
		std::vector<FoamDeposit> deposits;
		const auto& mask=*domain->mask;
		std::vector<glm::dvec2> currents;
		const auto& outdoor=domain->body->outdoor;
		// The checked River strip is the only mean-flow authority here. For
		// still transport the validated grid needs no per-cell world conversion.
		if(outdoor&&outdoor->river&&(!outdoor->waveField||outdoor->waveField->meanCurrentEnabled))
		{
			currents.resize(mask.wet.size());
			for(std::uint32_t i=0;i<mask.wet.size();++i)if(mask.wet[i])
			{
				const auto p=Scene::ApplyWorldDelta(mask.origin,{{},{(i%mask.width+.5)*mask.spacingMetres,0,(i/mask.width+.5)*mask.spacingMetres}});
				if(!p.Succeeded())return out;
				const auto current=SampleWaterRiver(*outdoor->river,QueryHeight(*domain->body,p.position),WaterSampleDomain::Surface);
				if(current.reason!=WaterRiverReason::None||!current.sample.wet)return {FoamOwnerReason::Stale,prior};
				currents[i]={current.sample.meanCurrentMetresPerSecond.x,current.sample.meanCurrentMetresPerSecond.z};
			}
		}
		if(preparedCrests)
		{
			if(!domain->body->outdoor||preparedCrests->publication!=root||preparedCrests->body!=domain->body||preparedCrests->field!=domain->body->outdoor->waveField||!TimeEqual(preparedCrests->time,root->time)||!TimeEqual(preparedCrests->previousTime,previous))return {FoamOwnerReason::Stale,prior};
			state->crestSources=std::move(preparedCrests);
		}
		else if(PrepareWaterFoamCrestSources(*domain,root,previous,settings.maximumCrestProbes,settings.crest,state->crestSources)!=CrestFoamReason::None)return {FoamOwnerReason::TransportFailure,prior};
		if(state->crestSources&&PrepareWaveCrestFoamDeposits(*state->crestSources,mask,1,deposits)!=CrestFoamReason::None)return {FoamOwnerReason::TransportFailure,prior};
		if(external.size()>kMaximumFoamDeposits-deposits.size())return {FoamOwnerReason::Capacity,prior};
		deposits.insert(deposits.end(),external.begin(),external.end());
		const auto advanced=AdvanceWaterFoam(initial,mask.body,mask.revision,root->time,currents,deposits,settings.transport);if(!advanced.Succeeded())return {FoamOwnerReason::TransportFailure,prior};state->current=advanced.value->current;state->previous=initial;return {FoamOwnerReason::None,state};
	}
}
