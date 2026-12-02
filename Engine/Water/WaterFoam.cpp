// Deterministic finite-volume foam transport over the exact supplied wet grid.
#include "Water/WaterFoam.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <tuple>
#include <limits>

namespace TerraEngine::Water
{
	namespace
	{
		bool Unit(double x) { return std::isfinite(x)&&x>=0.0&&x<=1.0; }
		bool ValidTime(WaterTime t) { return t.epoch!=0u&&std::isfinite(t.seconds)&&t.seconds>=0.0; }
		bool ValidMask(const FoamWetMask& mask)
		{
			const std::size_t n=std::size_t(mask.width)*mask.height;
			if(!mask.width||!mask.height||n>kMaximumFoamCells||mask.body.objectId==EMPTY_UUID
				||!mask.body.sceneGeneration||!mask.body.objectGeneration||!mask.body.authoredRevision||!mask.revision
				||!std::isfinite(mask.spacingMetres)||mask.spacingMetres<=0.0
				||mask.wet.size()!=n||mask.rightOpen.size()!=n||mask.upOpen.size()!=n||mask.attenuation.size()!=n
				||(!mask.presentationAttenuation.empty()&&mask.presentationAttenuation.size()!=n)
				||!Scene::NormalizeWorldPosition(mask.origin).Succeeded()) return false;
			const double extentX=double(mask.width)*mask.spacingMetres,extentZ=double(mask.height)*mask.spacingMetres;
			if(!std::isfinite(extentX)||!std::isfinite(extentZ)
				||!Scene::ApplyWorldDelta(mask.origin,{{},{extentX,0.0,extentZ}}).Succeeded()) return false;
			for(std::size_t i=0;i<n;++i)
			{
				if(mask.wet[i]>1u||mask.rightOpen[i]>1u||mask.upOpen[i]>1u||!Unit(mask.attenuation[i])
					||(!mask.presentationAttenuation.empty()&&!Unit(mask.presentationAttenuation[i]))) return false;
				if(mask.rightOpen[i]&&(!mask.wet[i]||i%mask.width+1u>=mask.width||!mask.wet[i+1u])) return false;
				if(mask.upOpen[i]&&(!mask.wet[i]||i/mask.width+1u>=mask.height||!mask.wet[i+mask.width])) return false;
			}
			return true;
		}
		bool ValidField(const FoamField& field)
		{
			if(!field.domain||!ValidMask(*field.domain)||!ValidTime(field.time)
				||field.crest.size()!=field.domain->wet.size()||field.interaction.size()!=field.domain->wet.size()) return false;
			for(std::size_t i=0;i<field.crest.size();++i)
				if(!Unit(field.crest[i])||!Unit(field.interaction[i])
					||(!field.domain->wet[i]&&(field.crest[i]!=0.0||field.interaction[i]!=0.0))) return false;
			return true;
		}
		std::vector<std::uint8_t> Coverage(const FoamField& field)
		{
			std::vector<std::uint8_t> out(field.crest.size());
			for(std::size_t i=0;i<out.size();++i) out[i]=(field.crest[i]>0.0||field.interaction[i]>0.0)?1u:0u;
			return out;
		}
	}
	FoamResult<FoamField> CreateWaterFoamField(const FoamWetMask& source,WaterTime time)
	{
		FoamResult<FoamField> out;
		if(!ValidMask(source)) { out.reason=FoamReason::InvalidMask; return out; }
		if(!ValidTime(time)) { out.reason=FoamReason::InvalidTime; return out; }
		auto domain=std::make_shared<FoamWetMask>(source);
		domain->origin=Scene::NormalizeWorldPosition(domain->origin).position;
		auto field=std::make_shared<FoamField>();field->domain=std::move(domain);field->time=time;
		field->crest.resize(source.wet.size());field->interaction.resize(source.wet.size());out.value=std::move(field);return out;
	}
	FoamResult<FoamPublication> AdvanceWaterFoam(std::shared_ptr<const FoamField> previous,
		const WaterBodyIdentity& body,std::uint64_t revision,WaterTime target,
		std::span<const glm::dvec2> velocities,std::span<const FoamDeposit> deposits,const FoamSettings& settings)
	{
		FoamResult<FoamPublication> out;
		if(!previous||!ValidField(*previous)) { out.reason=FoamReason::InvalidInput;return out; }
		const auto& mask=*previous->domain;const auto n=mask.wet.size();
		if(body!=mask.body||revision!=mask.revision) { out.reason=FoamReason::StaleIdentity;return out; }
		const double elapsed=target.seconds-previous->time.seconds;
		if(!ValidTime(target)||target.epoch!=previous->time.epoch||target.tick<=previous->time.tick||elapsed<=0.0
			||!std::isfinite(settings.maximumElapsedSeconds)||settings.maximumElapsedSeconds<=0.0||settings.maximumElapsedSeconds>8.0
			||elapsed>settings.maximumElapsedSeconds) { out.reason=FoamReason::InvalidTime;return out; }
		const bool moving = !velocities.empty();
		if((moving&&velocities.size()!=n)||deposits.size()>kMaximumFoamDeposits||!std::isfinite(settings.decayPerSecond)||settings.decayPerSecond<0.0
			||!Unit(settings.retirementThreshold)||!settings.maximumSubsteps||settings.maximumSubsteps>128u)
		{ out.reason=FoamReason::InvalidInput;return out; }
		for(auto velocity:velocities) if(!std::isfinite(velocity.x)||!std::isfinite(velocity.y)) { out.reason=FoamReason::InvalidInput;return out; }
		std::vector<FoamDeposit> ordered(deposits.begin(),deposits.end());
		std::sort(ordered.begin(),ordered.end(),[](const auto& a,const auto& b){return std::tie(a.kind,a.sequence,a.cell)<std::tie(b.kind,b.sequence,b.cell);});
		for(std::size_t i=0;i<ordered.size();++i)
		{
			const auto& d=ordered[i];
			if(d.sourceTick!=previous->time.tick||!d.sequence||d.cell>=n||!Unit(d.amount)
				||(d.kind!=FoamDepositKind::Crest&&d.kind!=FoamDepositKind::Interaction)) { out.reason=FoamReason::InvalidInput;return out; }
			if(i&&d.kind==ordered[i-1].kind&&d.sequence==ordered[i-1].sequence) { out.reason=FoamReason::DuplicateEvent;return out; }
		}
		// Face fluxes are prepared once from this exact copied current field.
		// All source cells advance simultaneously; a loop order never advects a
		// freshly received value a second time within the same substep.
		std::vector<double> right,up;
		std::uint32_t steps=1;
		if(moving)
		{
			right.resize(n);up.resize(n);
			std::vector<double> outgoing(n);
			for(std::size_t i=0;i<n;++i)
			{
				if(mask.rightOpen[i])
				{
					right[i]=(velocities[i].x*0.5+velocities[i+1].x*0.5)/mask.spacingMetres;
					outgoing[right[i]>0.0?i:i+1]+=std::abs(right[i]);
				}
				if(mask.upOpen[i])
				{
					up[i]=(velocities[i].y*0.5+velocities[i+mask.width].y*0.5)/mask.spacingMetres;
					outgoing[up[i]>0.0?i:i+mask.width]+=std::abs(up[i]);
				}
			}
			const double needed=std::ceil(*std::max_element(outgoing.begin(),outgoing.end())*elapsed/0.9);
			if(!std::isfinite(needed)||needed>settings.maximumSubsteps) { out.reason=FoamReason::Saturated;return out; }
			steps=std::max<std::uint32_t>(1u,static_cast<std::uint32_t>(needed));
		}
		const double dt=elapsed/steps,decay=std::exp(-settings.decayPerSecond*dt);
		auto field=std::make_shared<FoamField>(*previous);field->time=target;
		for(const auto& deposit:ordered) if(mask.wet[deposit.cell])
		{
			auto& channel=deposit.kind==FoamDepositKind::Crest?field->crest:field->interaction;
			channel[deposit.cell]=std::min(1.0,channel[deposit.cell]+deposit.amount*mask.attenuation[deposit.cell]);
		}
		// Exact zero flux still ages and retires both density channels each
		// tick, without allocating or visiting any transport faces.
		std::vector<double> delta(moving ? n : 0);
		for(std::uint32_t step=0;step<steps;++step) for(auto* channel:{&field->crest,&field->interaction})
		{
			std::fill(delta.begin(),delta.end(),0.0);
			for(std::size_t i=0;i<delta.size();++i)
			{
				if(mask.rightOpen[i])
				{
					const double flux=dt*right[i]*(*channel)[right[i]>=0.0?i:i+1];delta[i]-=flux;delta[i+1]+=flux;
				}
				if(mask.upOpen[i])
				{
					const double flux=dt*up[i]*(*channel)[up[i]>=0.0?i:i+mask.width];delta[i]-=flux;delta[i+mask.width]+=flux;
				}
			}
			for(std::size_t i=0;i<n;++i)
			{
				// Compression may saturate coverage; finite-volume transfer remains
				// conservative until this explicit physical coverage cap or retirement.
				const double value=std::clamp(((*channel)[i]+(moving ? delta[i] : 0.0))*decay,0.0,1.0);
				(*channel)[i]=value<settings.retirementThreshold?0.0:value;
			}
		}
		auto publication=std::make_shared<FoamPublication>();publication->previous=std::move(previous);publication->current=std::move(field);
		publication->previousCoverage=Coverage(*publication->previous);publication->currentCoverage=Coverage(*publication->current);
		out.value=std::move(publication);return out;
	}
	namespace
	{
		FoamReason CoverageShape(const FoamField& field) noexcept
		{
			if (!field.domain || !ValidTime(field.time)) return FoamReason::InvalidInput;
			const auto& mask = *field.domain;
			const auto count = std::uint64_t(mask.width) * mask.height;
			if (!mask.width || !mask.height || count > kMaximumFoamCells || mask.wet.size() != count
				|| mask.rightOpen.size() != count || mask.upOpen.size() != count
				|| field.crest.size() != count || field.interaction.size() != count
				|| (!mask.presentationAttenuation.empty() && mask.presentationAttenuation.size() != count)
				|| !std::isfinite(mask.spacingMetres) || mask.spacingMetres <= 0)
				return FoamReason::InvalidMask;
			return FoamReason::None;
		}
		FoamCoverageSample CoverageAtLocal(const FoamField& field, const glm::dvec3& local, bool connectedCrests) noexcept
		{
			FoamCoverageSample out;
			const auto& mask = *field.domain;
			const glm::dvec2 cell{local.x / mask.spacingMetres, local.z / mask.spacingMetres};
			if (cell.x < 0 || cell.y < 0 || cell.x >= mask.width || cell.y >= mask.height) return out;
			out.inDomain = true;
			const auto index = std::size_t(cell.y) * mask.width + std::size_t(cell.x);
			const double optical = mask.presentationAttenuation.empty() ? 1 : mask.presentationAttenuation[index];
			if (mask.wet[index] > 1 || !Unit(optical) || !Unit(field.crest[index]) || !Unit(field.interaction[index]))
			{
				out.reason = FoamReason::InvalidInput;
				return out;
			}
			out.wet = mask.wet[index] != 0;
			if (!out.wet) return out;
			double crest = field.crest[index];
			if (connectedCrests && crest > 0)
			{
				// A crest probe deposits into a single grid cell. Limit that
				// cell's brightness to the strongest connected wet neighbor so
				// isolated probes do not appear as evenly spaced white stamps.
				// Only the ambient channel uses this rule. Wakes and splashes
				// can begin as a single valid interaction deposit.
				const auto x = index % mask.width;
				const auto z = index / mask.width;
				double support = 0;
				const auto include = [&](std::size_t neighbor)
				{
					if (mask.wet[neighbor] && Unit(field.crest[neighbor]))
						support = std::max(support, field.crest[neighbor]);
				};
				if (x > 0 && mask.rightOpen[index - 1]) include(index - 1);
				if (x + 1 < mask.width && mask.rightOpen[index]) include(index + 1);
				if (z > 0 && mask.upOpen[index - mask.width]) include(index - mask.width);
				if (z + 1 < mask.height && mask.upOpen[index]) include(index + mask.width);
				crest = std::min(crest, support);
			}
			out.coverage = (1 - (1 - crest) * (1 - field.interaction[index])) * optical;
			return out;
		}
		FoamCoverageSample CoverageAtWorld(const FoamField& field, const Scene::WorldPosition& position, bool connectedCrests) noexcept
		{
			FoamCoverageSample out;
			out.reason = CoverageShape(field);
			if (out.reason != FoamReason::None) return out;
			const auto point = Scene::LocalizeWorldPosition(position, field.domain->origin, 1000000);
			if (!point.Succeeded()) { out.reason = FoamReason::InvalidInput; return out; }
			return CoverageAtLocal(field, point.offsetMetres, connectedCrests);
		}
	}
	FoamCoverageSample SampleWaterFoamCoverage(const FoamField& field,const Scene::WorldPosition& position) noexcept
	{
		return CoverageAtWorld(field, position, false);
	}
	WaterFoamCoverageLookup::WaterFoamCoverageLookup(const FoamField& value, const Scene::WorldPosition& shaderReference) noexcept
		: field(&value), reference(shaderReference)
	{
		if (CoverageShape(value) != FoamReason::None) return;
		const auto source = Scene::NormalizeWorldPosition(reference);
		const auto mask = Scene::NormalizeWorldPosition(value.domain->origin);
		if (!source.Succeeded() || !mask.Succeeded()) return;
		// This proves the signed cell subtractions are representable before we
		// cache their exact power-of-two metre contribution. Boundary cases keep
		// using the original checked routines below.
		if (!Scene::LocalizeWorldPosition(source.position, mask.position, 1000000).Succeeded()) return;
		normalizedReference = source.position;
		normalizedMask = mask.position;
		const std::array<std::int64_t,3> difference{
			normalizedReference.cell.x - normalizedMask.cell.x,
			normalizedReference.cell.y - normalizedMask.cell.y,
			normalizedReference.cell.z - normalizedMask.cell.z};
		for (unsigned axis = 0; axis < 3; ++axis)
			cellOffsets[axis] = static_cast<long double>(difference[axis]) * Scene::kWorldCellEdgeMetres;
		ready = true;
	}
	FoamCoverageSample WaterFoamCoverageLookup::Sample(const glm::vec3& position) const noexcept
	{
		return SampleLocal(position, false);
	}
	FoamCoverageSample WaterFoamCoverageLookup::SampleForSurface(const glm::vec3& position) const noexcept
	{
		return SampleLocal(position, true);
	}
	FoamCoverageSample WaterFoamCoverageLookup::SampleLocal(const glm::vec3& position, bool connectedCrests) const noexcept
	{
		if (ready)
		{
			glm::dvec3 local;
			bool bounded = true;
			for (unsigned axis = 0; axis < 3; ++axis)
			{
				const double delta = position[axis];
				const double world = normalizedReference.offsetMetres[axis] + delta;
				constexpr double upperGuard = Scene::kWorldCellHalfEdgeMetres * (1.0 - std::numeric_limits<double>::epsilon());
				// Keep a two-ULP upper guard: rounding in the checked normalizer
				// can attempt an intermediate carry even just below the boundary.
				// No carry means the original normalization subtracts exactly zero.
				// Preserve the original add, then offset subtraction, then cell add;
				// regrouping these operations can select a different foam cell.
				if (!std::isfinite(delta) || delta < -Scene::kWorldCellHalfEdgeMetres || delta >= Scene::kWorldCellHalfEdgeMetres
					|| !std::isfinite(world) || world < -Scene::kWorldCellHalfEdgeMetres || world >= upperGuard)
				{ bounded = false; break; }
				const long double relative = cellOffsets[axis]
					+ static_cast<long double>(world - normalizedMask.offsetMetres[axis]);
				if (std::abs(relative) > 1000000) { bounded = false; break; }
				local[axis] = static_cast<double>(relative);
			}
			if (bounded) return CoverageAtLocal(*field, local, connectedCrests);
		}
		const auto world = Scene::ApplyWorldDelta(reference, {{}, glm::dvec3(position)});
		if (world.Succeeded()) return CoverageAtWorld(*field, world.position, connectedCrests);
		FoamCoverageSample out;
		out.reason = FoamReason::InvalidInput;
		return out;
	}

	FoamResult<FoamPublication> RetireWaterFoam(std::shared_ptr<const FoamField> previous)
	{
		FoamResult<FoamPublication> out;
		if(!previous||!ValidField(*previous)) { out.reason=FoamReason::InvalidInput;return out; }
		auto publication=std::make_shared<FoamPublication>();publication->previous=std::move(previous);
		publication->previousCoverage=Coverage(*publication->previous);
		publication->currentCoverage.resize(publication->previousCoverage.size());out.value=std::move(publication);return out;
	}
}
