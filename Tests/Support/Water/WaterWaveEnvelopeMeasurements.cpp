#include "WaterWaveEnvelopeMeasurements.h"
#include "WaterWaveEnvelopeFit.h"
#include "Water/WaterOutdoorPreparation.h"
#include <algorithm>
#include <stdexcept>
namespace TerraEngine::TestSupport::WaterVisible
{
	namespace
	{
		using Json=nlohmann::json;
		void Require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
	}
	void ValidateEnvelopeRequests(const Json& coast)
	{
		if(!coast.contains("envelopeRequests"))return;const auto& requests=coast.at("envelopeRequests");
		Require(requests.is_array()&&requests.size()<=2,"Envelope measurement supports at most two bounded sampling windows.");std::size_t total=0;
		for(const auto& r:requests){Require(r.is_object()&&r.size()==6&&r.contains("id")&&r.contains("minimumCrossShoreMetres")&&r.contains("spacingMetres")
			&&r.contains("sampleCount")&&r.contains("alongshoreMetres")&&r.contains("sectionsCrossShoreMetres"),"Envelope request contains unknown/missing fields.");
			Require(r.at("id").is_string()&&!r.at("id").get<std::string>().empty()&&r.at("id").get<std::string>().size()<=64,"Invalid envelope request identity.");
			Require(r.at("sampleCount").is_number_unsigned(),"Envelope sample count must be unsigned.");const auto n=r.at("sampleCount").get<std::uint64_t>();
			Require(n>=32&&n<=4096&&total+n<=4096,"Envelope physical sample budget exceeded.");total+=std::size_t(n);
			for(const auto* name:{"minimumCrossShoreMetres","spacingMetres","alongshoreMetres"})Require(r.at(name).is_number()&&std::isfinite(r.at(name).get<double>()),"Envelope coordinates must be finite.");
			const double x=r.at("minimumCrossShoreMetres"),step=r.at("spacingMetres");Require(std::abs(x)<=1000000&&step>=.0001&&step<=10000
				&&std::abs(x+step*double(n-1))<=1000000&&std::abs(r.at("alongshoreMetres").get<double>())<=1000000,"Envelope sampling extent is unsupported.");
			const auto& sections=r.at("sectionsCrossShoreMetres");Require(sections.is_array()&&!sections.empty()&&sections.size()<=8,"Envelope requires one to eight fixed sections.");
			for(const auto& section:sections)Require(section.is_number()&&std::isfinite(section.get<double>())&&section.get<double>()>=x&&section.get<double>()<=x+step*double(n-1),"Envelope fixed section lies outside measured samples.");}
	}
	Json DescribeMeasuredEnvelopes(const Water::WaterSurfaceState& water,const Water::WaterPreparedBody& body,const Json& coast)
	{
		Json result=Json::array();if(!coast.contains("envelopeRequests"))return result;ValidateEnvelopeRequests(coast);
		for(const auto& request:coast.at("envelopeRequests")){
			Json row={{"request",request},{"status","Unsupported"},{"reason","Requires the exact isolated two-uniform-swell retained field."},
				{"samples",Json::array()},{"sections",Json::array()},{"fit",nullptr}};
			const auto field=body.outdoor?body.outdoor->waveField:nullptr;
			const bool retained=std::any_of(water.bodies.begin(),water.bodies.end(),[&](const auto& b){return b.get()==&body;});
			const bool disturbed=std::any_of(water.disturbances.begin(),water.disturbances.end(),[&](const auto& d){return d.identity==body.identity;});
			if(!retained||!field||!Water::MatchesWaterOutdoorBody(body)||field->swell.size()!=2||!field->wind.empty()||field->maximumAttenuationEdgeMetres!=0
				||body.outdoor->shoreDepth||disturbed){result.push_back(std::move(row));continue;}
			const auto& a=field->swell[0];const auto& b=field->swell[1];
			if(a.rows.size()!=1||b.rows.size()!=1||a.alongWaveNumber!=0||b.alongWaveNumber!=0||a.rows[0].amplitudeMetres!=b.rows[0].amplitudeMetres
				||a.rows[0].amplitudeMetres<=0||a.rows[0].depthMetres!=b.rows[0].depthMetres||a.rows[0].crossWaveNumber<=0
				||b.rows[0].crossWaveNumber<=a.rows[0].crossWaveNumber||b.rows[0].crossWaveNumber>a.rows[0].crossWaveNumber*1.25){result.push_back(std::move(row));continue;}
			const auto& level=body.outdoor->ocean?body.outdoor->ocean->seaLevel:body.boundary->waterlineOrigin;
			const std::size_t n=request.at("sampleCount");const double first=request.at("minimumCrossShoreMetres"),spacing=request.at("spacingMetres"),z=request.at("alongshoreMetres");
			std::vector<EnvelopeHeightSample> heights;heights.reserve(n);bool ready=true;
			for(std::size_t i=0;i<n;++i){const double x=first+double(i)*spacing;auto point=Scene::ApplyWorldDelta(field->anchor,{{},{x,0,z}});
				if(!point.Succeeded()){ready=false;break;}point.position.cell.y=level.cell.y;point.position.offsetMetres.y=level.offsetMetres.y;
				const auto sample=Water::SampleWaterSurfaceBody(water,body.identity,point.position);if(!sample.Succeeded()||!sample.sample||sample.sample->normal.y<=0||sample.sample->bottomDepthMetres!=a.rows[0].depthMetres){ready=false;break;}
				const auto height=Scene::LocalizeWorldPosition(sample.sample->surfacePosition,point.position,1000000);if(!height.Succeeded()){ready=false;break;}
				heights.push_back({x,height.offsetMetres.y});const auto& normal=sample.sample->normal;
				row["samples"].push_back({{"crossShoreMetres",x},{"heightMetres",height.offsetMetres.y},{"heightGradient",{-normal.x/normal.y,-normal.z/normal.y}},
					{"verticalVelocity",sample.sample->surfaceVelocityMetresPerSecond.y},{"depthMetres",sample.sample->bottomDepthMetres}});}
			if(!ready){row["reason"]="At least one physical sample is stale, dry, nonuniform or unsupported.";result.push_back(std::move(row));continue;}
			const auto fit=FitMeasuredEnvelope(heights,{a.rows[0].crossWaveNumber,b.rows[0].crossWaveNumber});if(!fit){row["reason"]="Measured spatial samples do not support a well-conditioned fit.";result.push_back(std::move(row));continue;}
			row["fit"]={{"coefficients",fit->coefficients},{"rms",fit->rms},{"waveNumbers",fit->waveNumbers}};
			for(const auto& section:request.at("sectionsCrossShoreMetres")){const double x=section;const auto measured=EvaluateMeasuredEnvelope(*fit,x);
				row["sections"].push_back({{"crossShoreMetres",x},{"amplitude",measured.amplitude},{"squaredEnvelopeGradient",measured.squaredEnvelopeGradient},{"squaredEnvelopeCurvature",measured.squaredEnvelopeCurvature}});}
			row["status"]="Observed";row["reason"]="Actual combined-field fixed samples; periodic beat envelope fitted independently each completed frame.";result.push_back(std::move(row));}
		return result;
	}
}
