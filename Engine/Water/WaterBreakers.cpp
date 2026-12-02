// Track conserved component phase through the same prepared depth profile.
#include "Water/WaterBreakers.h"
#include <algorithm>
#include <cmath>
#include <numbers>
namespace TerraEngine::Water
{
	WaterCrestResult ObserveWaterCrestPhase(std::shared_ptr<const WaterSurfaceState> publication,
		std::shared_ptr<const WaterPreparedBody> body,const WaterTime& expected,const WaterCrestPhaseKey& key)
	{
		WaterCrestResult out;
		if(!publication||!publication->sceneGeneration||!publication->publicationRevision||!body||!expected.epoch||!std::isfinite(expected.seconds)||expected.seconds<0
			||!std::isfinite(key.alongshoreMetres)||std::abs(key.alongshoreMetres)>1000000
			||key.ordinal< -1000000||key.ordinal>1000000
			||(key.band!=WaveBand::Swell&&key.band!=WaveBand::Wind))return out;
		if(!body->outdoor||!MatchesWaterOutdoorBody(*body)||!body->outdoor->waveField
			||body->outdoor->preset==WaterPreset::River)return out;
		if(publication->time.epoch!=expected.epoch||publication->time.tick!=expected.tick||publication->time.seconds!=expected.seconds
			||body->identity.sceneGeneration!=publication->sceneGeneration
			||std::find(publication->bodies.begin(),publication->bodies.end(),body)==publication->bodies.end()){
			out.reason=WaterCrestReason::Stale;return out;
		}
		const auto field=body->outdoor->waveField;
		const auto& band=key.band==WaveBand::Swell?field->swell:field->wind;
		if(key.componentIndex>=band.size())return out;
		const auto& wave=band[key.componentIndex];
		if(wave.band!=key.band||wave.rows.empty()||wave.rows.size()>kMaximumWaveProfileRows
			||!std::isfinite(wave.angularFrequency)||wave.angularFrequency<=0||!std::isfinite(wave.alongWaveNumber)||!std::isfinite(wave.phaseRadians))return out;
		// These checks also make the monotone phase search safe for diagnostic
		// callers: a malformed copied profile never creates a plausible crest.
		for(std::size_t i=0;i<wave.rows.size();++i){const auto& row=wave.rows[i];
			if(!std::isfinite(row.distanceMetres)||!std::isfinite(row.spatialPhase)||!std::isfinite(row.crossWaveNumber)
				||!std::isfinite(row.amplitudeMetres)||row.amplitudeMetres<0||!std::isfinite(row.amplitudeSlope))return out;
			if(wave.rows.size()>1&&(row.crossWaveNumber<=0||(i&&(row.distanceMetres<=wave.rows[i-1].distanceMetres||row.spatialPhase<=wave.rows[i-1].spatialPhase))))return out;
		}
		const double target=2*std::numbers::pi*double(key.ordinal)+wave.angularFrequency*expected.seconds
			-wave.alongWaveNumber*key.alongshoreMetres-wave.phaseRadians;
		if(!std::isfinite(target))return out;
		double x=0,spatial=0;
		if(wave.rows.size()==1){
			const double k=wave.rows.front().crossWaveNumber;
			if(std::abs(k)<1e-12)return out;
			x=target/k;spatial=k*x;
			if(!std::isfinite(x)||std::abs(x)>1000000){out.reason=WaterCrestReason::OutsideProfile;return out;}
		}else{
			if(target<wave.rows.front().spatialPhase||target>wave.rows.back().spatialPhase){out.reason=WaterCrestReason::OutsideProfile;return out;}
			const auto upper=std::upper_bound(wave.rows.begin(),wave.rows.end(),target,[](double phase,const auto& row){return phase<row.spatialPhase;});
			const auto index=std::min<std::size_t>(std::size_t(upper-wave.rows.begin())-1,wave.rows.size()-2);
			const auto& a=wave.rows[index];const auto& b=wave.rows[index+1];
			const double h=b.distanceMetres-a.distanceMetres,slope=(b.crossWaveNumber-a.crossWaveNumber)/h,phase=target-a.spatialPhase;
			const double discriminant=a.crossWaveNumber*a.crossWaveNumber+2*slope*phase;
			if(!std::isfinite(discriminant)||discriminant<0)return out;
			// Stable quadratic inversion avoids subtracting two nearly equal
			// positive wave numbers. The result stays inside this real depth row.
			const double denominator=a.crossWaveNumber+std::sqrt(discriminant);
			if(denominator<=0)return out;
			const double s=2*phase/denominator;
			if(!std::isfinite(s)||s<0||s>h)return out;
			x=a.distanceMetres+s;spatial=a.spatialPhase+a.crossWaveNumber*s+.5*slope*s*s;
		}
		const auto point=Scene::ApplyWorldDelta(field->anchor,{{},{x,0,key.alongshoreMetres}});
		if(!point.Succeeded()){out.reason=WaterCrestReason::SampleFailure;return out;}
		auto canonical=point.position;
		const auto& level=body->outdoor->ocean?body->outdoor->ocean->seaLevel:body->boundary->waterlineOrigin;
		canonical.cell.y=level.cell.y;canonical.offsetMetres.y=level.offsetMetres.y;
		const auto actual=SampleWaterSurfaceBody(*publication,body->identity,canonical,WaterSampleDomain::Surface);
		if(!actual.Succeeded()){out.reason=WaterCrestReason::SampleFailure;return out;}
		if(!actual.sample){out.reason=WaterCrestReason::Dry;return out;}
		const auto component=SamplePreparedWave(wave,{x,key.alongshoreMetres},expected.seconds);
		if(!component.Succeeded()){out.reason=WaterCrestReason::SampleFailure;return out;}
		const double k=glm::length(component.value->phaseGradient);
		if(!std::isfinite(k)||k<=0)return out;
		WaterCrestObservation result;result.publication=publication;result.body=body;result.field=field;result.key=key;result.phasePosition=canonical;result.surface=*actual.sample;
		result.phaseGradient=component.value->phaseGradient;result.wavelengthMetres=2*std::numbers::pi/k;
		result.normalPhaseSpeedMetresPerSecond=wave.angularFrequency/k;
		result.componentAmplitudeMetres=component.value->heightMetres;result.componentSteepness=std::abs(result.componentAmplitudeMetres)*k;
		result.angleToCrossShoreNormalRadians=std::atan2(std::abs(result.phaseGradient.y),std::abs(result.phaseGradient.x));
		result.phaseResidualRadians=spatial-target;
		out.reason=WaterCrestReason::None;out.observation=std::move(result);return out;
	}
}
