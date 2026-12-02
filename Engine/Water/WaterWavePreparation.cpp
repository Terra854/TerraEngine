// Source-frequency-preserving Airy dispersion and bounded coastal preparation.
#include "Water/WaterWaveKernels.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace TerraEngine::Water
{
	namespace
	{
		bool Positive(double x) { return std::isfinite(x) && x>0.0; }
		bool Valid(const WaveSource& s,const WaveLimits& l)
		{
			return (s.band==WaveBand::Swell || s.band==WaveBand::Wind) && Positive(s.angularFrequency)
				&& std::isfinite(s.amplitudeMetres) && s.amplitudeMetres>=0.0 && std::isfinite(s.phaseRadians)
				&& std::isfinite(s.direction.x) && std::isfinite(s.direction.y)
				&& Positive(std::hypot(s.direction.x,s.direction.y)) && Positive(l.maximumSteepness)
				&& Positive(l.maximumHeightDepthRatio) && Positive(l.maximumShoalingGain);
		}
		double Limit(double amplitude,double k,double depth,const WaveLimits& limits)
		{
			return std::min({amplitude,limits.maximumSteepness/k,0.5*limits.maximumHeightDepthRatio*depth});
		}
	}
	WaveResult<WaveDispersion> SolveWaveDispersion(double omega,double depth,double gravity) noexcept
	{
		WaveResult<WaveDispersion> out;
		if(!Positive(omega)||!Positive(depth)||!Positive(gravity)) { out.reason=WaveReason::InvalidInput; return out; }
		// Solve x*tanh(x)=omega^2*h/g in dimensionless x=kh. Bisection
		// has a monotone bracket and no Newton shallow-water division failure.
		const double q=(omega*omega/gravity)*depth;
		if(!Positive(q)) { out.reason=WaveReason::InvalidInput; return out; }
		double lo=0.0,hi=2.0*std::max(std::sqrt(q),q);
		if(!std::isfinite(hi)) { out.reason=WaveReason::DispersionFailure; return out; }
		for(unsigned i=0;i<120u;++i)
		{
			const double mid=0.5*(lo+hi);
			if(mid*std::tanh(mid)<q) lo=mid; else hi=mid;
		}
		const double x=0.5*(lo+hi),k=x/depth,c=omega/k;
		// Avoid sinh overflow in deep water. Its limiting contribution is zero.
		const double correction=x<1e-6 ? 1.0-(2.0/3.0)*x*x : (x>350.0 ? 0.0 : 2.0*x/std::sinh(2.0*x));
		const double group=0.5*c*(1.0+correction);
		if(!Positive(k)||!Positive(c)||!Positive(group)) { out.reason=WaveReason::DispersionFailure; return out; }
		out.value=WaveDispersion{k,c,group}; return out;
	}
	WaveResult<PreparedWave> PrepareUniformWave(const WaveSource& source,double referenceDepth,double localDepth,const WaveLimits& limits)
	{
		WaveResult<PreparedWave> out;
		if(!Valid(source,limits)) { out.reason=WaveReason::InvalidInput; return out; }
		const auto reference=SolveWaveDispersion(source.angularFrequency,referenceDepth),local=SolveWaveDispersion(source.angularFrequency,localDepth);
		if(!reference.Succeeded()||!local.Succeeded()) { out.reason=WaveReason::InvalidInput; return out; }
		const auto direction=source.direction/std::hypot(source.direction.x,source.direction.y);
		const double gain=std::min(limits.maximumShoalingGain,std::sqrt(reference.value->groupSpeed/local.value->groupSpeed));
		PreparedWave wave; wave.band=source.band; wave.angularFrequency=source.angularFrequency;
		wave.alongWaveNumber=local.value->waveNumber*direction.y; wave.phaseRadians=source.phaseRadians;
		wave.rows.push_back({0.0,localDepth,local.value->waveNumber*direction.x,0.0,
			Limit(source.amplitudeMetres*gain,local.value->waveNumber,localDepth,limits),0.0});
		out.value=std::move(wave); return out;
	}
	WaveResult<PreparedWave> PrepareWaveDepthProfile(const WaveSource& source,std::span<const WaveDepthRow> profile,const WaveLimits& limits)
	{
		WaveResult<PreparedWave> out;
		if(!Valid(source,limits)||profile.size()<2u) { out.reason=WaveReason::InvalidInput; return out; }
		if(profile.size()>kMaximumWaveProfileRows) { out.reason=WaveReason::InputLimit; return out; }
		const double length=std::hypot(source.direction.x,source.direction.y),cos0=source.direction.x/length;
		if(cos0<=0.0) { out.reason=WaveReason::TurningRay; return out; }
		const auto reference=SolveWaveDispersion(source.angularFrequency,profile.front().depthMetres);
		if(!reference.Succeeded()) { out.reason=WaveReason::InvalidInput; return out; }
		PreparedWave wave; wave.band=source.band; wave.angularFrequency=source.angularFrequency;
		wave.phaseRadians=source.phaseRadians; wave.alongWaveNumber=reference.value->waveNumber*source.direction.y/length;
		wave.rows.reserve(profile.size());
		std::vector<double> caps; caps.reserve(profile.size());
		for(const auto& row:profile)
		{
			if(!std::isfinite(row.distanceMetres)||(!wave.rows.empty()&&row.distanceMetres<=wave.rows.back().distanceMetres))
			{ out.reason=WaveReason::InvalidInput; return out; }
			const auto dispersion=SolveWaveDispersion(source.angularFrequency,row.depthMetres);
			if(!dispersion.Succeeded()) { out.reason=WaveReason::InvalidInput; return out; }
			const double k=dispersion.value->waveNumber,along=wave.alongWaveNumber;
			if(std::abs(along)>=k) { out.reason=WaveReason::TurningRay; return out; }
			const double cross=std::sqrt((k-along)*(k+along)),cosine=cross/k;
			const double gain=std::min(limits.maximumShoalingGain,
				std::sqrt(reference.value->groupSpeed*cos0/(dispersion.value->groupSpeed*cosine)));
			const double cap=Limit(std::numeric_limits<double>::max(),k,row.depthMetres,limits);
			const double phase=wave.rows.empty()?0.0:wave.rows.back().spatialPhase
				+0.5*(wave.rows.back().crossWaveNumber+cross)*(row.distanceMetres-wave.rows.back().distanceMetres);
			if(!std::isfinite(phase)||!std::isfinite(gain)) { out.reason=WaveReason::InvalidInput; return out; }
			wave.rows.push_back({row.distanceMetres,row.depthMetres,cross,phase,
				std::min(source.amplitudeMetres*gain,cap),0.0}); caps.push_back(cap);
		}
		// Neighbor minimum caps conservatively bound cubic amplitude throughout
		// each segment for monotonic depth; PCHIP slopes never overshoot node values.
		for(std::size_t i=0;i<wave.rows.size();++i)
		{
			double cap=caps[i]; if(i) cap=std::min(cap,caps[i-1]);
			if(i+1<caps.size()) cap=std::min(cap,caps[i+1]);
			wave.rows[i].amplitudeMetres=std::min(wave.rows[i].amplitudeMetres,cap);
		}
		for(std::size_t i=1;i+1<wave.rows.size();++i)
		{
			const auto& a=wave.rows[i-1]; auto& b=wave.rows[i]; const auto& c=wave.rows[i+1];
			const double h0=b.distanceMetres-a.distanceMetres,h1=c.distanceMetres-b.distanceMetres;
			const double d0=(b.amplitudeMetres-a.amplitudeMetres)/h0,d1=(c.amplitudeMetres-b.amplitudeMetres)/h1;
			if(d0*d1>0.0)
			{
				const double w0=2.0*h1+h0,w1=h1+2.0*h0;
				b.amplitudeSlope=(w0+w1)/(w0/d0+w1/d1);
			}
		}
		out.value=std::move(wave); return out;
	}
}
