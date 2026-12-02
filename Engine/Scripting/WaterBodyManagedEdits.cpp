#include "WaterBodyManagedEdits.h"
#include <charconv>
#include <cmath>
#include <unordered_set>
namespace TerraEngine::Water::ManagedBody
{
	nlohmann::json EncodeAuthoringSnapshot(const AuthoringSnapshot& value)
	{
		// Native read adapter serializes only a retained immutable authoring row,
		// never a managed-worker lookup of live object/component storage.
		return {{"entity",value.entity},{"objectId",ToHexString(value.objectId)},{"sceneGeneration",std::to_string(value.sceneGeneration)},{"objectGeneration",std::to_string(value.objectGeneration)},{"componentGeneration",std::to_string(value.componentGeneration)},{"transformRevision",std::to_string(value.transformRevision)},{"playSessionGeneration",std::to_string(value.playSessionGeneration)},{"authoringLease",std::to_string(value.authoringLease)},{"snapshotFrameId",std::to_string(value.snapshotFrameId)},{"activeInHierarchy",value.activeInHierarchy},{"authored",WaterBodyComponent::SerializeAuthored(value.authored)}};
	}
	bool DecodeEdit(std::string_view text,EditRequest& destination,std::string& reason)
	{
		if(text.empty()||text.size()>kBodyEditMaximumBytes){reason="Body edit byte bound.";return false;}
		try {
			std::vector<std::unordered_set<std::string>> keys;auto callback=[&](int depth,nlohmann::json::parse_event_t event,nlohmann::json& value){if(depth>12)throw std::invalid_argument("Body edit nesting bound.");if(event==nlohmann::json::parse_event_t::object_start)keys.emplace_back();if(event==nlohmann::json::parse_event_t::key&&!keys.back().insert(value.get<std::string>()).second)throw std::invalid_argument("Duplicate body edit key.");if(event==nlohmann::json::parse_event_t::object_end)keys.pop_back();return true;};
			const auto root=nlohmann::json::parse(text,callback);const auto exact=[](const auto& object,std::initializer_list<const char*> names){if(!object.is_object()||object.size()!=names.size())return false;for(const auto* name:names)if(!object.contains(name))return false;return true;};
			if(!exact(root,{"schemaVersion","baseline","patch"})||!root["schemaVersion"].is_number_integer()||root["schemaVersion"]!=1)throw std::invalid_argument("Invalid body edit v1 envelope.");
			const auto& base=root["baseline"];if(!exact(base,{"entity","objectId","sceneGeneration","objectGeneration","componentGeneration","transformRevision","playSessionGeneration","authoringLease","snapshotFrameId","activeInHierarchy","authored"}))throw std::invalid_argument("Invalid complete body snapshot.");
			auto u64=[](const nlohmann::json& j){if(!j.is_string())throw std::invalid_argument("Body identity needs a decimal string.");const auto& s=j.get_ref<const std::string&>();std::uint64_t v=0;const auto [end,error]=std::from_chars(s.data(),s.data()+s.size(),v);if(error!=std::errc{}||end!=s.data()+s.size()||std::to_string(v)!=s)throw std::invalid_argument("Noncanonical body generation.");return v;};
			EditRequest next;auto& b=next.expected;if(!base["activeInHierarchy"].is_boolean())throw std::invalid_argument("Body hierarchy activity must be copied Boolean metadata.");b.activeInHierarchy=base["activeInHierarchy"].get<bool>();if(!base["entity"].is_number_integer()||base["entity"].is_boolean()||base["entity"]<0||base["entity"]>=UINT32_MAX)throw std::invalid_argument("Invalid body entity.");b.entity=base["entity"].get<std::uint32_t>();
			const auto id=base["objectId"].is_string()?ParseUUID(base["objectId"].get<std::string>()):std::nullopt;if(!id||*id==EMPTY_UUID||ToHexString(*id)!=base["objectId"])throw std::invalid_argument("Invalid body UUID.");b.objectId=*id;
			b.sceneGeneration=u64(base["sceneGeneration"]);b.objectGeneration=u64(base["objectGeneration"]);b.componentGeneration=u64(base["componentGeneration"]);b.transformRevision=u64(base["transformRevision"]);b.playSessionGeneration=u64(base["playSessionGeneration"]);b.authoringLease=u64(base["authoringLease"]);b.snapshotFrameId=u64(base["snapshotFrameId"]);
			if(!b.sceneGeneration||!b.objectGeneration||!b.componentGeneration||!b.transformRevision||!b.authoringLease||!b.snapshotFrameId)throw std::invalid_argument("Incomplete body lifetime.");
			if(!WaterBodyComponent::DeserializeAuthored(b.authored,base["authored"])||WaterBodyComponent::SerializeAuthored(b.authored)!=base["authored"])throw std::invalid_argument("Body baseline must retain the full current native schema.");
			const auto& patch=root["patch"];if(!patch.is_object()||patch.empty()||patch.size()>13)throw std::invalid_argument("Empty/oversized body patch.");
			for(const auto& [name,value]:patch.items()){
				if(name=="active"||name=="localDisturbancesEnabled"||name=="localDisplacementEnabled"||name=="ambientStill"||name=="meanCurrentEnabled"){if(!value.is_boolean())throw std::invalid_argument("Body enable must be Boolean.");const bool v=value.get<bool>();if(name=="active")next.patch.active=v;else if(name=="localDisturbancesEnabled")next.patch.localDisturbancesEnabled=v;else if(name=="localDisplacementEnabled")next.patch.localDisplacementEnabled=v;else if(name=="ambientStill")next.patch.ambientStill=v;else next.patch.meanCurrentEnabled=v;}
				else if(name=="waveAmplitude"){
					if(!exact(value,{"band","sourceIndex","amplitudeMetres"})||!value["band"].is_number_integer()||value["band"].is_boolean()||value["band"]<0||value["band"]>1||!value["sourceIndex"].is_number_integer()||value["sourceIndex"].is_boolean()||value["sourceIndex"]<0||value["sourceIndex"]>UINT32_MAX||!value["amplitudeMetres"].is_number()||value["amplitudeMetres"].is_boolean()||!std::isfinite(value["amplitudeMetres"].get<double>())||value["amplitudeMetres"]<0||value["amplitudeMetres"]>kMaximumAuthoredWaveAmplitude)throw std::invalid_argument("Invalid typed wave amplitude patch.");
					next.patch.waveAmplitude=WaveAmplitudePatch{static_cast<WaveBand>(value["band"].get<std::uint32_t>()),value["sourceIndex"].get<std::uint32_t>(),value["amplitudeMetres"].get<double>()};
				}
				else if(name=="preset"){if(!value.is_number_integer()||value.is_boolean()||value<0||value>3)throw std::invalid_argument("Unsupported body preset.");next.patch.preset=value.get<std::uint32_t>();}
				else {if(!value.is_number()||value.is_boolean()||!std::isfinite(value.get<double>()))throw std::invalid_argument("Body metric needs a finite scalar.");const double v=value.get<double>();if(name=="riverCurrentSpeedMetresPerSecond")next.patch.riverCurrentSpeedMetresPerSecond=v;else if(name=="widthMetres")next.patch.widthMetres=v;else if(name=="lengthMetres")next.patch.lengthMetres=v;else if(name=="yawRadians")next.patch.yawRadians=v;else if(name=="waterlineMetres")next.patch.waterlineMetres=v;else if(name=="bottomDepthMetres")next.patch.bottomDepthMetres=v;else throw std::invalid_argument("Unknown body edit property.");}
			}
			destination=std::move(next);reason.clear();return true;
		}catch(const std::exception& error){reason=error.what();return false;}
	}
	std::optional<Scene::Transaction> PrepareEdit(const EditRequest& request,const AuthoringSnapshot& current,std::uint64_t id,std::string& reason)
	{
		const auto& expected=request.expected;
		if(!id||current.objectId==EMPTY_UUID||!current.sceneGeneration||!current.objectGeneration||!current.componentGeneration||!current.transformRevision||!current.authoringLease||expected.authoringLease!=current.authoringLease||expected.entity!=current.entity||expected.objectId!=current.objectId||expected.sceneGeneration!=current.sceneGeneration||expected.objectGeneration!=current.objectGeneration||expected.componentGeneration!=current.componentGeneration||expected.transformRevision!=current.transformRevision||expected.playSessionGeneration!=current.playSessionGeneration||!expected.snapshotFrameId||expected.snapshotFrameId>current.snapshotFrameId||!WaterBodyComponent::MatchesAuthoredValues(expected.authored,current.authored)){reason="Stale body lease/lifetime/authored baseline.";return {};}
		auto candidate=current.authored;const auto& p=request.patch;
		if(p.active)candidate.active=*p.active;if(p.ambientStill)candidate.waves.still=*p.ambientStill;if(p.preset)candidate.SetPreset(*p.preset);
		if((p.widthMetres||p.lengthMetres)&&(candidate.preset!=WaterPreset::Pool||!candidate.boundary.outer.vertices.empty())){reason="Pool dimensions cannot reinterpret an outdoor or custom-ring footprint.";return {};}
		if(p.widthMetres)candidate.SetWidthMetres(*p.widthMetres);if(p.lengthMetres)candidate.SetLengthMetres(*p.lengthMetres);if(p.yawRadians)candidate.SetYawRadians(*p.yawRadians);if(p.waterlineMetres)candidate.SetWaterlineMetres(*p.waterlineMetres);if(p.bottomDepthMetres)candidate.SetBottomDepthMetres(*p.bottomDepthMetres);if(p.localDisturbancesEnabled)candidate.localDisturbancesEnabled=*p.localDisturbancesEnabled;if(p.localDisplacementEnabled)candidate.localDisplacementEnabled=*p.localDisplacementEnabled;
		if(p.waveAmplitude){const auto& wave=*p.waveAmplitude;if(wave.band!=WaveBand::Swell&&wave.band!=WaveBand::Wind){reason="Unsupported wave band.";return {};}auto& sources=wave.band==WaveBand::Swell?candidate.waves.swell:candidate.waves.wind;if(wave.sourceIndex>=sources.size()){reason="Wave source index is unavailable.";return {};}sources[wave.sourceIndex].amplitudeMetres=wave.amplitudeMetres;}
		if((p.meanCurrentEnabled||p.riverCurrentSpeedMetresPerSecond)&&candidate.preset!=WaterPreset::River){reason="Only River has an authored downstream mean current.";return {};}
		if(p.meanCurrentEnabled)candidate.waves.meanCurrentEnabled=*p.meanCurrentEnabled;
		if(p.riverCurrentSpeedMetresPerSecond)for(auto& knot:candidate.river.knots)knot.downstreamSpeedMetresPerSecond=*p.riverCurrentSpeedMetresPerSecond;
		if(!WaterBodyComponent::ValidateCompleteAuthored(candidate,reason))return {};
		Scene::TransactionalMutationBuilder builder("managed-request/water-body/"+std::to_string(id),Scene::TransactionOrigin::ManagedCallback,"WaterBody authored request");builder.ExpectAuthoredComponentValue({current.objectId,current.sceneGeneration,current.objectGeneration,current.componentGeneration,std::string(WaterBodyComponent::kComponentName),std::make_shared<TypedPreparedComponentValue<WaterBodyComponent>>(expected.authored)});
		const auto put=[&](const char* name,auto value){builder.UpdateComponentProperty(Scene::ExistingObject(current.objectId),std::string(WaterBodyComponent::kComponentName),name,Reflection::Variant{value});};
		if(p.active)put("active",candidate.active);if(p.ambientStill||p.meanCurrentEnabled||p.waveAmplitude)put("waves",candidate.waves);if(p.riverCurrentSpeedMetresPerSecond)put("river",candidate.river);if(p.preset)put("preset",candidate.GetPreset());if(p.widthMetres)put("widthMetres",candidate.GetWidthMetres());if(p.lengthMetres)put("lengthMetres",candidate.GetLengthMetres());if(p.yawRadians)put("yawRadians",candidate.GetYawRadians());if(p.waterlineMetres)put("waterlineMetres",candidate.GetWaterlineMetres());if(p.bottomDepthMetres)put("bottomDepthMetres",candidate.GetBottomDepthMetres());if(p.localDisturbancesEnabled)put("localDisturbancesEnabled",candidate.localDisturbancesEnabled);if(p.localDisplacementEnabled)put("localDisplacementEnabled",candidate.localDisplacementEnabled);
		auto transaction=builder.Build();if(transaction.writeSet.operations.empty()){reason="Empty body patch.";return {};}
		auto conditions=std::move(transaction.readSet.componentValues);transaction.readSet=current.observations;transaction.readSet.componentValues.insert(transaction.readSet.componentValues.end(),std::make_move_iterator(conditions.begin()),std::make_move_iterator(conditions.end()));reason.clear();return transaction;
	}
}
