// The authored wave phase is independent of camera/reference rebases.
#include "Water/WaterWaveField.h"
#include "Water/WaterShoreDepth.h"
#include "Water/WaterBoundary.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <limits>

namespace TerraEngine::Water
{
	double BoundWaterWaveHeightCurvature(const WaterPreparedWaveField& field) noexcept
	{
		double total=0;
		const auto add=[&](const PreparedWave& wave)
		{
			double bound=0;
			for(std::size_t i=0;i<wave.rows.size();++i)
			{
				const auto& a=wave.rows[i];double amplitude=std::abs(a.amplitudeMetres),slope=0,second=0;
				double k=std::abs(a.crossWaveNumber),kSlope=0;
				if(i+1<wave.rows.size())
				{
					const auto& b=wave.rows[i+1];const double width=b.distanceMetres-a.distanceMetres;
					if(!(width>0)){bound=std::numeric_limits<double>::infinity();break;}
					// Cubic Hermite amplitude equals a Bezier polynomial. Its
					// control hull bounds A, A' and A'' over the whole segment.
					const std::array p{a.amplitudeMetres,a.amplitudeMetres+width*a.amplitudeSlope/3,
						b.amplitudeMetres-width*b.amplitudeSlope/3,b.amplitudeMetres};
					for(double value:p)amplitude=std::max(amplitude,std::abs(value));
					for(unsigned j=0;j<3;++j)slope=std::max(slope,3*std::abs(p[j+1]-p[j])/width);
					for(unsigned j=0;j<2;++j)second=std::max(second,6*std::abs(p[j+2]-2*p[j+1]+p[j])/(width*width));
					k=std::max(k,std::abs(b.crossWaveNumber));kSlope=std::abs(b.crossWaveNumber-a.crossWaveNumber)/width;
				}
				const double gradient=k+std::abs(wave.alongWaveNumber);
				bound=std::max(bound,second+2*slope*gradient+amplitude*(gradient*gradient+kSlope));
			}
			total+=bound;
		};
		for(const auto& wave:field.swell)add(wave);
		for(const auto& wave:field.wind)add(wave);
		return total;
	}
	namespace
	{
		constexpr double kTurn = 2.0 * std::numbers::pi;
		constexpr double kDepthTaperMetres = 0.25;

		double CellPhase(std::int64_t cell, double radiansPerCell) noexcept
		{
			// Reduce large integer cells modulo a turn before any floating-point
			// position conversion. INT64_MIN remains representable as a magnitude.
			const bool negative = cell < 0;
			auto remaining = negative ? std::uint64_t(-(cell + 1)) + 1u : std::uint64_t(cell);
			double result = 0.0;
			auto step = std::remainder(radiansPerCell, kTurn);
			while (remaining)
			{
				if (remaining & 1u)
					result = std::remainder(result + step, kTurn);
				step = std::remainder(step + step, kTurn);
				remaining >>= 1u;
			}
			return negative ? -result : result;
		}

		double PlanePhase(const Scene::WorldPosition& point, const Scene::WorldPosition& anchor,
			const glm::dvec2& frequency) noexcept
		{
			const double x = CellPhase(point.cell.x, frequency.x * Scene::kWorldCellEdgeMetres)
				- CellPhase(anchor.cell.x, frequency.x * Scene::kWorldCellEdgeMetres)
				+ frequency.x * (point.offsetMetres.x - anchor.offsetMetres.x);
			const double z = CellPhase(point.cell.z, frequency.y * Scene::kWorldCellEdgeMetres)
				- CellPhase(anchor.cell.z, frequency.y * Scene::kWorldCellEdgeMetres)
				+ frequency.y * (point.offsetMetres.z - anchor.offsetMetres.z);
			return std::remainder(x + z, kTurn);
		}

		WaveResult<PreparedWaveSpatialSample> CanonicalPlaneSpatial(const PreparedWave& wave,
			const Scene::WorldPosition& point, const Scene::WorldPosition& anchor) noexcept
		{
			if (wave.rows.empty())
				return {WaveReason::InvalidInput, std::nullopt};
			const auto* row = &wave.rows.front();
			auto origin = anchor;
			double endpointPhase = 0;
			if (wave.rows.size() > 1)
			{
				// Outside the finite strip, continue its constant endpoint plane.
				const auto final = Scene::ApplyWorldDelta(anchor, {{}, {wave.rows.back().distanceMetres, 0.0, 0.0}});
				if (!final.Succeeded())
					return {WaveReason::OutsideProfile, std::nullopt};
				const bool rightSide = point.cell.x > final.position.cell.x
					|| (point.cell.x == final.position.cell.x && point.offsetMetres.x > final.position.offsetMetres.x);
				row = rightSide ? &wave.rows.back() : &wave.rows.front();
				const auto endpoint = Scene::ApplyWorldDelta(anchor, {{}, {row->distanceMetres, 0.0, 0.0}});
				if (!endpoint.Succeeded())
					return {WaveReason::OutsideProfile, std::nullopt};
				origin = endpoint.position;
				endpointPhase = row->spatialPhase;
			}
			const glm::dvec2 gradient{row->crossWaveNumber, wave.alongWaveNumber};
			return {WaveReason::None, PreparedWaveSpatialSample{row->amplitudeMetres, 0.0,
				PlanePhase(point, origin, gradient) + endpointPhase + wave.phaseRadians, gradient}};
		}

		WaveResult<WaveSample> SampleCanonical(const PreparedWave& wave, const Scene::WorldPosition& point,
			const Scene::WorldPosition& anchor, double seconds) noexcept
		{
			if (wave.rows.empty())
				return {WaveReason::InvalidInput, std::nullopt};
			if (wave.rows.size() > 1)
			{
				// The prepared depth strip has a finite cross-shore domain. Use
				// the actual depth transform, never the camera's local axes.
				const auto local = Scene::LocalizeWorldPosition(point, anchor, 1.0e6);
				if (local.Succeeded() && local.offsetMetres.x >= wave.rows.front().distanceMetres
					&& local.offsetMetres.x <= wave.rows.back().distanceMetres)
					return SamplePreparedWave(wave, {local.offsetMetres.x, local.offsetMetres.z}, seconds);

			}

			const auto spatial = CanonicalPlaneSpatial(wave, point, anchor);
			if (!spatial.Succeeded())
				return {spatial.reason, std::nullopt};
			const auto& terms = *spatial.value;
			const double phase = std::remainder(terms.phase
				- std::remainder(wave.angularFrequency * seconds, kTurn), kTurn);
			const double derivative = -terms.amplitude * std::sin(phase);
			WaveSample output;
			output.heightMetres = terms.amplitude * std::cos(phase);
			output.phaseGradient = terms.phaseGradient;
			output.heightGradient = derivative * terms.phaseGradient;
			output.verticalVelocityMetresPerSecond = -derivative * wave.angularFrequency;
			return {WaveReason::None, output};
		}
	}

	WaveResult<std::shared_ptr<const WaterPreparedWaveField>> PrepareWaterWaveField(
		const WaterPreparedBody& body, const Scene::WorldPosition& anchor, const WaterWaveFieldInput& input)
	{
		const auto normalized = Scene::NormalizeWorldPosition(anchor);
		if (!normalized.Succeeded() || body.identity.objectId == EMPTY_UUID || !body.identity.sceneGeneration
			|| !body.identity.objectGeneration || !body.identity.authoredRevision || !body.componentGeneration
			|| !std::isfinite(input.referenceDepthMetres) || input.referenceDepthMetres <= 0.0
			|| !std::isfinite(input.uniformDepthMetres) || input.uniformDepthMetres <= 0.0)
			return {WaveReason::InvalidInput, std::nullopt};
		if (input.swell.size() > kMaximumAmbientWaveComponents
			|| input.wind.size() > kMaximumAmbientWaveComponents - input.swell.size())
			return {WaveReason::InputLimit, std::nullopt};

		auto owner = std::make_shared<WaterPreparedWaveField>();
		owner->identity = body.identity;
		owner->componentGeneration = body.componentGeneration;
		owner->transformRevision = body.transformRevision;
		owner->anchor = normalized.position;
		owner->meanCurrentEnabled = input.meanCurrentEnabled;
		if(input.waveAttenuation)
		{
			const auto& mask=*input.waveAttenuation;
			if(mask.identity.assetId==EMPTY_UUID||!mask.identity.generation
				||std::find(body.resources.begin(),body.resources.end(),mask.identity)==body.resources.end()
				||mask.width<2||mask.height<2||mask.width>kMaximumWaterDepthAxisSamples||mask.height>kMaximumWaterDepthAxisSamples
				||!std::isfinite(mask.sampleSpacingMetres.x)||!std::isfinite(mask.sampleSpacingMetres.y)
				||mask.sampleSpacingMetres.x<kMinimumWaterBoundaryEdgeMetres||mask.sampleSpacingMetres.y<kMinimumWaterBoundaryEdgeMetres)
				return {WaveReason::InvalidInput,std::nullopt};
			const auto count=std::size_t(mask.width)*mask.height;
			if(mask.depthMetres.size()!=count||(!mask.valid.empty()&&mask.valid.size()!=count))return {WaveReason::InvalidInput,std::nullopt};
			if(!mask.waveAttenuation.empty())
			{
				if(mask.waveAttenuation.size()!=count||(!mask.valid.empty()&&(mask.valid.size()!=count
					||std::any_of(mask.valid.begin(),mask.valid.end(),[](auto value){return value!=1;}))))
					return {WaveReason::InvalidInput,std::nullopt};
				bool nonUnity=false;
				for(std::size_t i=0;i<count;++i){const double value=mask.waveAttenuation[i];
					const auto x=i%mask.width,z=i/mask.width;
					if(!std::isfinite(value)||value<0||value>1||((x==0||z==0||x+1==mask.width||z+1==mask.height)&&value!=1))
						return {WaveReason::InvalidInput,std::nullopt};
					nonUnity=nonUnity||value!=1;}
				if(nonUnity)owner->maximumAttenuationEdgeMetres=.5*std::min(mask.sampleSpacingMetres.x,mask.sampleSpacingMetres.y);
			}
			owner->waveAttenuation=input.waveAttenuation;
		}
		if (input.still)
			return {WaveReason::None, std::move(owner)};

		const auto prepareBand = [&](std::span<const WaveSource> sources, WaveBand band, std::vector<PreparedWave>& destination) {
			destination.reserve(sources.size());
			for (const auto& source : sources)
			{
				if (source.band != band)
					return WaveReason::InvalidInput;
				auto prepared = input.crossShoreDepth.empty()
					? PrepareUniformWave(source, input.referenceDepthMetres, input.uniformDepthMetres, input.limits)
					: PrepareWaveDepthProfile(source, input.crossShoreDepth, input.limits);
				if (!prepared.Succeeded())
					return prepared.reason;
				// The shape-preserving amplitude interpolation cannot exceed
				// the maximum authored/prepared row amplitude of this band.
				const auto strongest = std::max_element(prepared.value->rows.begin(), prepared.value->rows.end(),
					[](const auto& a, const auto& b) { return a.amplitudeMetres < b.amplitudeMetres; });
				owner->maximumDisplacementMetres += strongest->amplitudeMetres;
				if (strongest->amplitudeMetres > 0.0)
					for (const auto& row : prepared.value->rows)
						owner->maximumSpatialWaveNumber = std::max(owner->maximumSpatialWaveNumber,
							std::hypot(prepared.value->alongWaveNumber, row.crossWaveNumber));
				destination.push_back(std::move(*prepared.value));
			}
			return WaveReason::None;
		};

		const auto swell = prepareBand(input.swell, WaveBand::Swell, owner->swell);
		if (swell != WaveReason::None)
			return {swell, std::nullopt};
		const auto wind = prepareBand(input.wind, WaveBand::Wind, owner->wind);
		if (wind != WaveReason::None)
			return {wind, std::nullopt};
		return {WaveReason::None, std::move(owner)};
	}

	WaveResult<WaveSample> SampleWaterWaveField(const WaterPreparedWaveField& field, const Scene::WorldPosition& point,
		const WaterTime& time, double depthMetres, const glm::dvec2& depthGradient)
	{
		if (!time.epoch || !std::isfinite(time.seconds) || time.seconds < 0.0
			|| !std::isfinite(depthMetres) || depthMetres < 0.0
			|| !std::isfinite(depthGradient.x) || !std::isfinite(depthGradient.y))
			return {WaveReason::InvalidInput, std::nullopt};
		const auto normalized = Scene::NormalizeWorldPosition(point);
		if (!normalized.Succeeded())
			return {WaveReason::InvalidInput, std::nullopt};

		WaveSample sample;
		for (const auto* band : {&field.swell, &field.wind})
			for (const auto& wave : *band)
			{
				const auto term = SampleCanonical(wave, normalized.position, field.anchor, time.seconds);
				if (!term.Succeeded())
					return term;
				sample.heightMetres += term.value->heightMetres;
				sample.heightGradient += term.value->heightGradient;
				sample.verticalVelocityMetresPerSecond += term.value->verticalVelocityMetresPerSecond;
			}

		// Taper to zero at the actual dry edge. Its derivative must be included
		// so CPU normals and the rendered displaced geometry agree.
		const auto u = std::clamp(depthMetres / kDepthTaperMetres, 0.0, 1.0);
		const auto taper = u * u * (3.0 - 2.0 * u);
		const auto derivative = u > 0.0 && u < 1.0 ? 6.0 * u * (1.0 - u) / kDepthTaperMetres : 0.0;
		sample.heightGradient = sample.heightGradient * taper + sample.heightMetres * derivative * depthGradient;
		sample.heightMetres *= taper;
		sample.verticalVelocityMetresPerSecond *= taper;
		if(field.waveAttenuation&&field.maximumAttenuationEdgeMetres>0)
		{
			const auto attenuation=SampleWaterShoreDepth(field.waveAttenuation.get(),normalized.position,depthMetres);
			if(attenuation.reason!=WaterDepthReason::None)return {WaveReason::InvalidInput,std::nullopt};
			const double weight=attenuation.waveAttenuation;
			const auto gradient=attenuation.waveAttenuationGradient;
			if(!std::isfinite(weight)||weight<0||weight>1||!std::isfinite(gradient.x)||!std::isfinite(gradient.y))
				return {WaveReason::InvalidInput,std::nullopt};
			// Missing/outside coverage is exact unity. Preserve legacy bits,
			// including signed zero, rather than performing redundant products.
			if(weight!=1||gradient!=glm::dvec2(0))
			{
				// Static attenuation changes physical height, slope and vertical
				// rate together. The product rule uses already depth-tapered H;
				// phase, wet coverage, authored bed and mean current stay separate.
				sample.heightGradient=sample.heightGradient*weight+sample.heightMetres*gradient;
				sample.heightMetres*=weight;
				sample.verticalVelocityMetresPerSecond*=weight;
			}
		}
		return {WaveReason::None, sample};
	}

	std::shared_ptr<const WaterWaveSpatialBasis> PrepareWaterWaveSpatialBasis(const WaterPreparedWaveField& field,
		std::span<const Scene::WorldPosition> points, const WaterShoreDepth* shore, double fallbackDepth)
	{
		const auto count = field.swell.size() + field.wind.size();
		// Cache at most 16 MiB per retained geometry. Larger spectra and meshes
		// keep using the same scalar field instead of reducing mesh or wave detail.
		constexpr std::size_t maximumCoefficients = (16u << 20u) / sizeof(WaterWaveSpatialBasis::Coefficient);
		if (!count || count > kMaximumAmbientWaveComponents || points.size() > maximumCoefficients / count)
			return {};
		auto basis = std::make_shared<WaterWaveSpatialBasis>();
		basis->frequencies.reserve(count);
		basis->points.reserve(points.size() * count);
		for (const auto* band : {&field.swell, &field.wind})
			for (const auto& wave : *band)
				basis->frequencies.push_back(wave.angularFrequency);

		for (const auto& position : points)
		{
			const auto point = Scene::NormalizeWorldPosition(position);
			const auto depth = SampleWaterShoreDepth(shore, position, fallbackDepth);
			if (!point.Succeeded() || depth.reason != WaterDepthReason::None)
				return {};
			const auto local = Scene::LocalizeWorldPosition(point.position, field.anchor, 1.0e6);
			const double u = std::clamp(depth.depthMetres / kDepthTaperMetres, 0.0, 1.0);
			const double taper = u * u * (3.0 - 2.0 * u);
			const double taperDerivative = u > 0.0 && u < 1.0 ? 6.0 * u * (1.0 - u) / kDepthTaperMetres : 0.0;
			double weight = 1.0;
			glm::dvec2 weightGradient{0.0};
			if (field.waveAttenuation && field.maximumAttenuationEdgeMetres > 0)
			{
				const auto attenuation = SampleWaterShoreDepth(field.waveAttenuation.get(), point.position, depth.depthMetres);
				if (attenuation.reason != WaterDepthReason::None)
					return {};
				weight = attenuation.waveAttenuation;
				weightGradient = attenuation.waveAttenuationGradient;
			}
			const double gain = taper * weight;
			const glm::dvec2 gainGradient = depth.gradient * (taperDerivative * weight) + weightGradient * taper;
			for (const auto* band : {&field.swell, &field.wind})
				for (const auto& wave : *band)
				{
					const bool inStrip = wave.rows.size() > 1 && local.Succeeded()
						&& local.offsetMetres.x >= wave.rows.front().distanceMetres
						&& local.offsetMetres.x <= wave.rows.back().distanceMetres;
					const auto spatial = inStrip
						? SamplePreparedWaveSpatial(wave, {local.offsetMetres.x, local.offsetMetres.z})
						: CanonicalPlaneSpatial(wave, point.position, field.anchor);
					if (!spatial.Succeeded())
						return {};
					const auto& [amplitude, amplitudeDerivative, phase, gradient] = *spatial.value;
					const double angle = std::remainder(inStrip
						? phase + (wave.alongWaveNumber * local.offsetMetres.z + wave.phaseRadians) : phase, kTurn);
					const double cosine = std::cos(angle), sine = std::sin(angle);
					const double height = amplitude * gain;
					const glm::dvec2 slope = glm::dvec2(amplitudeDerivative * gain, 0.0) + amplitude * gainGradient;
					// cos(q-t) = cos(q)cos(t) + sin(q)sin(t). Apply the
					// same identity to spatial slopes and d(height)/dt.
					const double velocity = height * wave.angularFrequency;
					const glm::dvec2 slopeCos = slope * cosine - (height * sine) * gradient;
					const glm::dvec2 slopeSin = slope * sine + (height * cosine) * gradient;
					basis->points.push_back({{height * cosine, slopeCos.x, slopeCos.y, velocity * sine},
						{height * sine, slopeSin.x, slopeSin.y, -velocity * cosine}});
				}
		}
		return basis;
	}

	std::optional<WaterWaveTimeFactors> PrepareWaterWaveTimeFactors(const WaterWaveSpatialBasis& basis,
		const WaterTime& time) noexcept
	{
		if (!time.epoch || !std::isfinite(time.seconds) || time.seconds < 0.0
			|| basis.frequencies.size() > kMaximumAmbientWaveComponents)
			return std::nullopt;
		WaterWaveTimeFactors factors{};
		for (std::size_t i = 0; i < basis.frequencies.size(); ++i)
		{
			const double phase = std::remainder(basis.frequencies[i] * time.seconds, kTurn);
			if (!std::isfinite(phase))
				return std::nullopt;
			factors[i] = {std::cos(phase), std::sin(phase)};
		}
		return factors;
	}

	WaveSample ReadWaterWaveSpatialBasis(const WaterWaveSpatialBasis& basis,
		const WaterWaveTimeFactors& factors, std::size_t point) noexcept
	{
		const auto count = basis.frequencies.size();
		if (!count || count > factors.size() || point >= basis.points.size() / count)
			return {};
		const auto* coefficients = basis.points.data() + point * count;
		glm::dvec4 value{0.0};
		for (std::size_t i = 0; i < count; ++i)
			value += coefficients[i].cosine * factors[i].x + coefficients[i].sine * factors[i].y;
		return {value.x, {value.y, value.z}, value.w};
	}
}
