#include "Water/WaterShoreDepth.h"
#include "Water/WaterBoundary.h"
#include <algorithm>
#include <cmath>
namespace TerraEngine::Water
{
	namespace
	{
		bool Finite(glm::dvec2 p) noexcept { return std::isfinite(p.x)&&std::isfinite(p.y); }
		int Compare(std::int64_t ac,double ao,std::int64_t bc,double bo) noexcept
		{ return ac<bc ? -1 : (ac>bc ? 1 : (ao<bo ? -1 : (ao>bo ? 1 : 0))); }
	}
	WaterShoreDepthPreparationResult PrepareWaterShoreDepth(const WaterShoreDepthInput& input)
	{
		WaterShoreDepthPreparationResult result;
		if(input.identity.assetId==EMPTY_UUID||!input.identity.generation) { result.reason=WaterDepthReason::InvalidIdentity;return result; }
		if(input.width<2||input.height<2||input.width>kMaximumWaterDepthAxisSamples||input.height>kMaximumWaterDepthAxisSamples) { result.reason=WaterDepthReason::InputLimit;return result; }
		const auto count=static_cast<std::size_t>(input.width)*input.height;
		if(input.depthMetres.size()!=count||(!input.valid.empty()&&input.valid.size()!=count)||(!input.foamAttenuation.empty()&&input.foamAttenuation.size()!=count)
			||(!input.waveAttenuation.empty()&&input.waveAttenuation.size()!=count)) { result.reason=WaterDepthReason::InvalidValue;return result; }
		if(!Finite(input.sampleSpacingMetres)||input.sampleSpacingMetres.x<kMinimumWaterBoundaryEdgeMetres||input.sampleSpacingMetres.y<kMinimumWaterBoundaryEdgeMetres) { result.reason=WaterDepthReason::InvalidValue;return result; }
		const auto extent=input.sampleSpacingMetres*glm::dvec2{input.width-1,input.height-1};
		if(!Finite(extent)||extent.x>kMaximumWaterBoundaryCoordinateMetres||extent.y>kMaximumWaterBoundaryCoordinateMetres) { result.reason=WaterDepthReason::InputLimit;return result; }
		double maximumCoveredDepth = 0.0;
		for (std::size_t i = 0; i < count; ++i)
		{
			if (!std::isfinite(input.depthMetres[i]) || input.depthMetres[i] < 0
				|| (!input.valid.empty() && input.valid[i] > 1)
				||(!input.foamAttenuation.empty()&&(!std::isfinite(input.foamAttenuation[i])||input.foamAttenuation[i]<0||input.foamAttenuation[i]>1)))
			{
				result.reason = WaterDepthReason::InvalidValue;
				return result;
			}
			if (input.valid.empty() || input.valid[i] != 0)
				maximumCoveredDepth = std::max(maximumCoveredDepth, input.depthMetres[i]);
		}
		// Validate derivative representability while the whole candidate is still
		// detached, rather than publishing a field that later overflows sampling.
		for(std::uint32_t z=0;z<input.height;++z) for(std::uint32_t x=0;x<input.width;++x)
		{
			const auto i=z*input.width+x;
			if (!input.waveAttenuation.empty())
			{
				const double weight = input.waveAttenuation[i];
				// A full valid stencil and unity rim join the unmasked exterior
				// without a jump in displacement or its normal.
				const bool rim = x == 0 || z == 0 || x + 1 == input.width || z + 1 == input.height;
				if (!std::isfinite(weight) || weight < 0 || weight > 1 || (rim && weight != 1) ||
					(!input.valid.empty() && input.valid[i] == 0))
				{
					result.reason = WaterDepthReason::InvalidValue;
					return result;
				}
			}
			if((x+1<input.width&&!std::isfinite((input.depthMetres[i+1]-input.depthMetres[i])/input.sampleSpacingMetres.x))
				||(z+1<input.height&&!std::isfinite((input.depthMetres[i+input.width]-input.depthMetres[i])/input.sampleSpacingMetres.y))) { result.reason=WaterDepthReason::NonFiniteResult;return result; }
		}
		const auto origin=Scene::NormalizeWorldPosition(input.origin);
		if(!origin.Succeeded()) { result.reason=WaterDepthReason::WorldCoordinateFailure;result.worldError=origin.error;return result; }
		const auto maximum=Scene::ApplyWorldDelta(origin.position,{{},{extent.x,0,extent.y}});
		if(!maximum.Succeeded()) { result.reason=WaterDepthReason::WorldCoordinateFailure;result.worldError=maximum.error;return result; }
		auto field=std::make_shared<WaterShoreDepth>();field->identity=input.identity;field->origin=origin.position;field->maximumPosition=maximum.position;
		field->sampleSpacingMetres=input.sampleSpacingMetres;field->width=input.width;field->height=input.height;field->depthMetres=input.depthMetres;field->valid=input.valid;field->foamAttenuation=input.foamAttenuation;
		field->maximumCoveredDepthMetres = maximumCoveredDepth;
		field->waveAttenuation = input.waveAttenuation;
		result.field=std::move(field);return result;
	}
	WaterShoreDepthSample SampleWaterShoreDepth(const WaterShoreDepth* field,const Scene::WorldPosition& position,double fallback) noexcept
	{
		WaterShoreDepthSample result;
		if(!std::isfinite(fallback)||fallback<0) { result.reason=WaterDepthReason::InvalidValue;return result; }result.depthMetres=fallback;
		const auto normalized=Scene::NormalizeWorldPosition(position);
		if(!normalized.Succeeded()) { result.reason=WaterDepthReason::WorldCoordinateFailure;result.worldError=normalized.error;return result; }
		if(!field) { result.diagnostic=WaterDepthDiagnostic::MissingInput;return result; }
		result.resource=field->identity;
		if(field->identity.assetId==EMPTY_UUID||!field->identity.generation||field->width<2||field->height<2||field->width>kMaximumWaterDepthAxisSamples||field->height>kMaximumWaterDepthAxisSamples
			||field->depthMetres.size()!=static_cast<std::size_t>(field->width)*field->height||(!field->valid.empty()&&field->valid.size()!=field->depthMetres.size())
			||(!field->foamAttenuation.empty()&&field->foamAttenuation.size()!=field->depthMetres.size())
			||(!field->waveAttenuation.empty()&&field->waveAttenuation.size()!=field->depthMetres.size())
			||!Finite(field->sampleSpacingMetres)||field->sampleSpacingMetres.x<=0||field->sampleSpacingMetres.y<=0) { result.reason=WaterDepthReason::InvalidPreparedState;return result; }
		const auto& p=normalized.position;const auto& low=field->origin;const auto& high=field->maximumPosition;
		// Canonical comparisons distinguish normal uncovered water from malformed
		// coordinates, even if a far-cell difference would overflow int64.
		if(Compare(p.cell.x,p.offsetMetres.x,low.cell.x,low.offsetMetres.x)<0||Compare(p.cell.z,p.offsetMetres.z,low.cell.z,low.offsetMetres.z)<0
			||Compare(p.cell.x,p.offsetMetres.x,high.cell.x,high.offsetMetres.x)>0||Compare(p.cell.z,p.offsetMetres.z,high.cell.z,high.offsetMetres.z)>0) { result.diagnostic=WaterDepthDiagnostic::OutsideCoverage;return result; }
		auto horizontal=p;horizontal.cell.y=low.cell.y;horizontal.offsetMetres.y=low.offsetMetres.y;
		const auto local=Scene::LocalizeWorldPosition(horizontal,low,2*kMaximumWaterBoundaryCoordinateMetres);
		if(!local.Succeeded()) { result.reason=WaterDepthReason::WorldCoordinateFailure;result.worldError=local.error;return result; }
		const double gx=std::clamp(local.offsetMetres.x/field->sampleSpacingMetres.x,0.0,static_cast<double>(field->width-1));
		const double gz=std::clamp(local.offsetMetres.z/field->sampleSpacingMetres.y,0.0,static_cast<double>(field->height-1));
		const auto x=std::min(static_cast<std::uint32_t>(std::floor(gx)),field->width-2),z=std::min(static_cast<std::uint32_t>(std::floor(gz)),field->height-2);
		const double tx=gx-x,tz=gz-z;double depth=0,foam=field->foamAttenuation.empty()?1:0;glm::dvec2 gradient{0.0};
		glm::dvec2 waveBlend{0.0}, waveBlendDerivative{0.0};
		if (!field->waveAttenuation.empty())
		{
			waveBlend = {tx * tx * (3 - 2 * tx), tz * tz * (3 - 2 * tz)};
			waveBlendDerivative = {6 * tx * (1 - tx) / field->sampleSpacingMetres.x,
				6 * tz * (1 - tz) / field->sampleSpacingMetres.y};
		}
		double waveLoss = 0;
		glm::dvec2 waveGradient{0.0};
		for(std::uint32_t dz=0;dz<2;++dz) for(std::uint32_t dx=0;dx<2;++dx)
		{
			// The gradient needs the whole four-node interpolant, even when
			// one node happens to have zero value weight at this exact position.
			const auto index=(z+dz)*field->width+x+dx;const double wx=dx ? tx : 1-tx,wz=dz ? tz : 1-tz,weight=wx*wz;
			if(!field->valid.empty()&&!field->valid[index]) { result.diagnostic=WaterDepthDiagnostic::MissingSamples;return result; }
			const double value=field->depthMetres[index];
			if(!std::isfinite(value)||value<0) { result.reason=WaterDepthReason::InvalidPreparedState;return result; }
			if(!field->foamAttenuation.empty()){
				const double optical=field->foamAttenuation[index];
				if(!std::isfinite(optical)||optical<0||optical>1){result.reason=WaterDepthReason::InvalidPreparedState;return result;}
				foam+=weight*optical;
			}
			if (!field->waveAttenuation.empty())
			{
				const double weight = field->waveAttenuation[index];
				if (!std::isfinite(weight) || weight < 0 || weight > 1)
				{ result.reason = WaterDepthReason::InvalidPreparedState; return result; }
				// Smoothstep along each axis makes the authored physical mask C1
				// across cells. Depth and optical foam keep their own interpolants.
				const double ax = dx ? waveBlend.x : 1 - waveBlend.x, az = dz ? waveBlend.y : 1 - waveBlend.y;
				const double loss = 1 - weight;
				waveLoss += ax * az * loss;
				waveGradient.x -= (dx ? 1 : -1) * waveBlendDerivative.x * az * loss;
				waveGradient.y -= (dz ? 1 : -1) * waveBlendDerivative.y * ax * loss;
			}
			depth+=weight*value;gradient.x+=(dx ? 1.0 : -1.0)*wz*value/field->sampleSpacingMetres.x;gradient.y+=(dz ? 1.0 : -1.0)*wx*value/field->sampleSpacingMetres.y;
		}
		if(!std::isfinite(depth)||depth<0||!Finite(gradient)) { result.reason=WaterDepthReason::NonFiniteResult;return result; }
		result.source=WaterDepthSource::Authored;result.depthMetres=depth;result.gradient=gradient;result.foamAttenuation=std::clamp(foam,0.0,1.0); // Convex interpolation roundoff only; inputs were validated.
		result.waveAttenuation = std::clamp(1 - waveLoss, 0.0, 1.0);
		result.waveAttenuationGradient = waveGradient;
		return result;
	}
}
