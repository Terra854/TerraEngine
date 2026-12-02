// Continuous integral phase and height derivatives over detached prepared rows.
#include "Water/WaterWaveKernels.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace TerraEngine::Water
{
	WaveResult<PreparedWaveSpatialSample> SamplePreparedWaveSpatial(const PreparedWave& wave, glm::dvec2 position) noexcept
	{
		if(wave.rows.empty()||!std::isfinite(position.x)||!std::isfinite(position.y)
			||!std::isfinite(wave.angularFrequency)||wave.angularFrequency<=0.0)
			return {WaveReason::InvalidInput, std::nullopt};
		double amplitude=wave.rows.front().amplitudeMetres,amplitudeDerivative=0.0;
		double cross=wave.rows.front().crossWaveNumber,phase=cross*position.x;
		if(wave.rows.size()>1u)
		{
			if(position.x<wave.rows.front().distanceMetres||position.x>wave.rows.back().distanceMetres)
				return {WaveReason::OutsideProfile, std::nullopt};
			const auto upper=std::upper_bound(wave.rows.begin(),wave.rows.end(),position.x,
				[](double x,const auto& row){return x<row.distanceMetres;});
			const std::size_t i=std::min<std::size_t>(std::size_t(upper-wave.rows.begin())-1u,wave.rows.size()-2u);
			const auto& a=wave.rows[i]; const auto& b=wave.rows[i+1];
			const double h=b.distanceMetres-a.distanceMetres,s=position.x-a.distanceMetres,u=s/h,u2=u*u,u3=u2*u;
			cross=a.crossWaveNumber+(b.crossWaveNumber-a.crossWaveNumber)*u;
			phase=a.spatialPhase+a.crossWaveNumber*s+0.5*(b.crossWaveNumber-a.crossWaveNumber)*s*u;
			amplitude=(2*u3-3*u2+1)*a.amplitudeMetres+(u3-2*u2+u)*h*a.amplitudeSlope
				+(-2*u3+3*u2)*b.amplitudeMetres+(u3-u2)*h*b.amplitudeSlope;
			amplitudeDerivative=((6*u2-6*u)*a.amplitudeMetres+(3*u2-4*u+1)*h*a.amplitudeSlope
				+(-6*u2+6*u)*b.amplitudeMetres+(3*u2-2*u)*h*b.amplitudeSlope)/h;
		}
		return {WaveReason::None, PreparedWaveSpatialSample{amplitude, amplitudeDerivative, phase,
			{cross, wave.alongWaveNumber}}};
	}

	WaveResult<WaveSample> SamplePreparedWave(const PreparedWave& wave,glm::dvec2 position,double seconds) noexcept
	{
		WaveResult<WaveSample> out;
		if (!std::isfinite(seconds) || seconds < 0.0)
			return {WaveReason::InvalidInput, std::nullopt};
		const auto spatial = SamplePreparedWaveSpatial(wave, position);
		if (!spatial.Succeeded())
			return {spatial.reason, std::nullopt};
		const auto& [amplitude, amplitudeDerivative, spatialPhase, gradient] = *spatial.value;
		double phase = spatialPhase + (wave.alongWaveNumber*position.y-wave.angularFrequency*seconds+wave.phaseRadians);
		if(!std::isfinite(phase)||!std::isfinite(amplitude)||!std::isfinite(amplitudeDerivative))
		{ out.reason=WaveReason::InvalidInput; return out; }
		phase=std::remainder(phase,2.0*std::numbers::pi);
		const double sine=std::sin(phase),cosine=std::cos(phase);
		WaveSample sample; sample.heightMetres=amplitude*cosine;
		sample.phaseGradient=gradient;
		sample.heightGradient={amplitudeDerivative*cosine-amplitude*gradient.x*sine,-amplitude*gradient.y*sine};
		sample.verticalVelocityMetresPerSecond=amplitude*wave.angularFrequency*sine;
		if(!std::isfinite(sample.heightMetres)||!std::isfinite(sample.heightGradient.x)
			||!std::isfinite(sample.heightGradient.y)||!std::isfinite(sample.verticalVelocityMetresPerSecond)
			||!std::isfinite(sample.phaseGradient.x)||!std::isfinite(sample.phaseGradient.y))
		{ out.reason=WaveReason::InvalidInput; return out; }
		out.value=sample; return out;
	}
	WaveResult<WaveSample> SampleAmbientWaves(std::span<const PreparedWave> swell,std::span<const PreparedWave> wind,
		glm::dvec2 position,double seconds,bool still) noexcept
	{
		WaveResult<WaveSample> out;
		if(!std::isfinite(position.x)||!std::isfinite(position.y)||!std::isfinite(seconds)||seconds<0.0)
		{ out.reason=WaveReason::InvalidInput; return out; }
		WaveSample total;
		if(still) { out.value=total; return out; }
		if(wind.size()>kMaximumAmbientWaveComponents||swell.size()>kMaximumAmbientWaveComponents-wind.size())
		{ out.reason=WaveReason::InputLimit; return out; }
		for(const auto& wave:swell) if(wave.band!=WaveBand::Swell) { out.reason=WaveReason::InvalidInput; return out; }
		for(const auto& wave:wind) if(wave.band!=WaveBand::Wind) { out.reason=WaveReason::InvalidInput; return out; }
		for(const auto band:{swell,wind}) for(const auto& wave:band)
		{
			const auto sampled=SamplePreparedWave(wave,position,seconds);
			if(!sampled.Succeeded()) { out.reason=sampled.reason; return out; }
			total.heightMetres+=sampled.value->heightMetres;
			total.heightGradient+=sampled.value->heightGradient;
			total.verticalVelocityMetresPerSecond+=sampled.value->verticalVelocityMetresPerSecond;
		}
		// PhaseGradient belongs to a single component, not to an additive field.
		if(!std::isfinite(total.heightMetres)||!std::isfinite(total.heightGradient.x)||!std::isfinite(total.heightGradient.y)
			||!std::isfinite(total.verticalVelocityMetresPerSecond)) { out.reason=WaveReason::InvalidInput; return out; }
		out.value=total; return out;
	}
}
