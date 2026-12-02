#include "Water/WaterWaveAuthoring.h"
#include "Water/WaterTypes.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace TerraEngine::Water
{
	namespace
	{
		bool Range(double value,double lo,double hi) noexcept {return std::isfinite(value)&&value>=lo&&value<=hi;}
		bool SameSource(const WaveSource& a,const WaveSource& b) noexcept {return a.band==b.band&&a.angularFrequency==b.angularFrequency&&a.amplitudeMetres==b.amplitudeMetres&&a.direction==b.direction&&a.phaseRadians==b.phaseRadians;}
		bool Keys(const nlohmann::json& j,std::initializer_list<const char*> keys){if(!j.is_object()||j.size()!=keys.size())return false;for(const auto* k:keys)if(!j.contains(k))return false;return true;}
		bool Number(const nlohmann::json& j,double& out){if(!j.is_number())return false;out=j.get<double>();return std::isfinite(out);}
	}
	WaterWaveAuthoringValidation ValidateWaterAuthoredWaves(const WaterAuthoredWaveSettings& s) noexcept
	{
		if(s.swell.size()>kMaximumAmbientWaveComponents||s.wind.size()>kMaximumAmbientWaveComponents-s.swell.size())return {WaterWaveAuthoringReason::SourceLimit};
		if(!Range(s.referenceDepthMetres,.01,1'000'000))return {WaterWaveAuthoringReason::ReferenceDepth};
		if(!Range(s.limits.maximumSteepness,.000001,1)||!Range(s.limits.maximumHeightDepthRatio,.000001,2)||!Range(s.limits.maximumShoalingGain,1,16))return {WaterWaveAuthoringReason::Limits};
		double amplitude=0;
		for(const auto band:{WaveBand::Swell,WaveBand::Wind}){
			const auto& rows=band==WaveBand::Swell?s.swell:s.wind;
			for(std::size_t i=0;i<rows.size();++i){const auto& row=rows[i];
				if(row.band!=band)return {WaterWaveAuthoringReason::WrongBand,band,i};
				const auto directionLength=std::hypot(row.direction.x,row.direction.y);
				if(!Range(row.angularFrequency,kMinimumAuthoredWaveFrequency,kMaximumAuthoredWaveFrequency)||!Range(row.amplitudeMetres,0,kMaximumAuthoredWaveAmplitude)||!Range(row.phaseRadians,-kMaximumAuthoredWavePhase,kMaximumAuthoredWavePhase)
					||!Range(row.direction.x,-1,1)||!Range(row.direction.y,-1,1)||!Range(directionLength,.000001,2))return {WaterWaveAuthoringReason::SourceValue,band,i};
				amplitude+=row.amplitudeMetres;if(amplitude>kMaximumAuthoredWaveAmplitude)return {WaterWaveAuthoringReason::AmplitudeBudget,band,i};
			}
		}return {};
	}
	std::string_view ToString(WaterWaveAuthoringReason reason) noexcept {switch(reason){case WaterWaveAuthoringReason::None:return "none";case WaterWaveAuthoringReason::SourceLimit:return "source-limit";case WaterWaveAuthoringReason::ReferenceDepth:return "reference-depth";case WaterWaveAuthoringReason::Limits:return "wave-limits";case WaterWaveAuthoringReason::WrongBand:return "wrong-band";case WaterWaveAuthoringReason::SourceValue:return "source-value";case WaterWaveAuthoringReason::AmplitudeBudget:return "amplitude-budget";}return "unknown";}
	WaterAuthoredWaveSettings MakeDefaultWaterAuthoredWaves(WaterPreset preset)
	{
		WaterAuthoredWaveSettings s;
		if(preset==WaterPreset::Pool)return s; // Exact ambient zero, no hidden motion.
		if(preset!=WaterPreset::Lake&&preset!=WaterPreset::River&&preset!=WaterPreset::Ocean)throw std::invalid_argument("Unknown Water preset.");
		s.swell={{WaveBand::Swell,.75,.18,{1,0},0}};s.wind={{WaveBand::Wind,2.4,.035,{.8,.6},.7}};
		if(preset==WaterPreset::Ocean){s.still=false;s.swellEnabled=true;s.windEnabled=true;}
		// Lake/River are ambient-calm initially. River's actual downstream mean
		// flow remains enabled and is never synthesized from vertical wave speed.
		return s;
	}
	bool SameWaterAuthoredWaves(const WaterAuthoredWaveSettings& a,const WaterAuthoredWaveSettings& b) noexcept
	{
		return a.still==b.still&&a.swellEnabled==b.swellEnabled&&a.windEnabled==b.windEnabled&&a.meanCurrentEnabled==b.meanCurrentEnabled&&a.referenceDepthMetres==b.referenceDepthMetres
			&&a.limits.maximumSteepness==b.limits.maximumSteepness&&a.limits.maximumHeightDepthRatio==b.limits.maximumHeightDepthRatio&&a.limits.maximumShoalingGain==b.limits.maximumShoalingGain
			&&a.swell.size()==b.swell.size()&&a.wind.size()==b.wind.size()&&std::equal(a.swell.begin(),a.swell.end(),b.swell.begin(),SameSource)&&std::equal(a.wind.begin(),a.wind.end(),b.wind.begin(),SameSource);
	}
	bool ReadWaterAuthoredWaves(WaterAuthoredWaveSettings& destination,const nlohmann::json& j)
	{
		try{
			if(!Keys(j,{"schemaVersion","still","swellEnabled","windEnabled","meanCurrentEnabled","referenceDepthMetres","limits","swell","wind"})||!j["schemaVersion"].is_number_integer()||j["schemaVersion"]!=1)return false;
			for(const auto* name:{"still","swellEnabled","windEnabled","meanCurrentEnabled"})if(!j[name].is_boolean())return false;
			WaterAuthoredWaveSettings s;s.still=j["still"].get<bool>();s.swellEnabled=j["swellEnabled"].get<bool>();s.windEnabled=j["windEnabled"].get<bool>();s.meanCurrentEnabled=j["meanCurrentEnabled"].get<bool>();if(!Number(j["referenceDepthMetres"],s.referenceDepthMetres))return false;
			const auto& limits=j["limits"];if(!Keys(limits,{"maximumSteepness","maximumHeightDepthRatio","maximumShoalingGain"})||!Number(limits["maximumSteepness"],s.limits.maximumSteepness)||!Number(limits["maximumHeightDepthRatio"],s.limits.maximumHeightDepthRatio)||!Number(limits["maximumShoalingGain"],s.limits.maximumShoalingGain))return false;
			if(!j["swell"].is_array()||!j["wind"].is_array()||j["swell"].size()>kMaximumAmbientWaveComponents||j["wind"].size()>kMaximumAmbientWaveComponents-j["swell"].size())return false;
			for(const auto band:{WaveBand::Swell,WaveBand::Wind}){auto& rows=band==WaveBand::Swell?s.swell:s.wind;const auto& values=j[band==WaveBand::Swell?"swell":"wind"];rows.reserve(values.size());
				for(const auto& value:values){if(!Keys(value,{"angularFrequency","amplitudeMetres","direction","phaseRadians"})||!value["direction"].is_array()||value["direction"].size()!=2)return false;WaveSource row;row.band=band;
					if(!Number(value["angularFrequency"],row.angularFrequency)||!Number(value["amplitudeMetres"],row.amplitudeMetres)||!Number(value["phaseRadians"],row.phaseRadians)||!Number(value["direction"][0],row.direction.x)||!Number(value["direction"][1],row.direction.y))return false;rows.push_back(row);}
			}
			if(!ValidateWaterAuthoredWaves(s).Succeeded())return false;destination=std::move(s);return true;
		}catch(const std::exception&){return false;}
	}
	nlohmann::json WriteWaterAuthoredWaves(const WaterAuthoredWaveSettings& s)
	{
		if(!ValidateWaterAuthoredWaves(s).Succeeded())throw std::invalid_argument("Invalid authored Water waves.");
		nlohmann::json j={{"schemaVersion",1},{"still",s.still},{"swellEnabled",s.swellEnabled},{"windEnabled",s.windEnabled},{"meanCurrentEnabled",s.meanCurrentEnabled},{"referenceDepthMetres",s.referenceDepthMetres},
			{"limits",{{"maximumSteepness",s.limits.maximumSteepness},{"maximumHeightDepthRatio",s.limits.maximumHeightDepthRatio},{"maximumShoalingGain",s.limits.maximumShoalingGain}}},{"swell",nlohmann::json::array()},{"wind",nlohmann::json::array()}};
		for(const auto band:{WaveBand::Swell,WaveBand::Wind}){const auto& rows=band==WaveBand::Swell?s.swell:s.wind;auto& values=j[band==WaveBand::Swell?"swell":"wind"];for(const auto& r:rows)values.push_back({{"angularFrequency",r.angularFrequency},{"amplitudeMetres",r.amplitudeMetres},{"direction",{r.direction.x,r.direction.y}},{"phaseRadians",r.phaseRadians}});}return j;
	}
}
