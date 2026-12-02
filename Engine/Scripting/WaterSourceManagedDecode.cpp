#include "WaterSourceManagedStore.h"
#include <charconv>
#include <nlohmann/json.hpp>
#include <unordered_set>
namespace TerraEngine::Water::ManagedSource
{
	bool DecodeRequest(std::string_view bytes,DecodedRequest& destination,std::string& reason)
	{
		if(bytes.empty()||bytes.size()>kSourceRequestByteLimit){reason="Source request byte limit.";return false;}
		try {
			// JSON compatibility ingress only. Duplicate keys, deep nesting and
			// unknown fields are rejected before allocating any persistent request.
			std::vector<std::unordered_set<std::string>> keys;
			auto callback=[&](int depth,nlohmann::json::parse_event_t event,nlohmann::json& value){
				if(depth>8)throw std::invalid_argument("Source request nesting limit.");
				if(event==nlohmann::json::parse_event_t::object_start)keys.emplace_back();
				if(event==nlohmann::json::parse_event_t::key&&!keys.back().insert(value.get<std::string>()).second)throw std::invalid_argument("Duplicate source request key.");
				if(event==nlohmann::json::parse_event_t::object_end)keys.pop_back();return true;
			};
			const auto root=nlohmann::json::parse(bytes,callback);const auto exact=[](const auto& object,std::initializer_list<const char*> names){if(!object.is_object()||object.size()!=names.size())return false;for(const auto* name:names)if(!object.contains(name))return false;return true;};
			if(!exact(root,{"schemaVersion","operation","baseline","flowCubicMetresPerSecond"})||!root["schemaVersion"].is_number_integer()||root["schemaVersion"]!=1)throw std::invalid_argument("Invalid source request v1 envelope.");
			const auto& base=root["baseline"];if(!exact(base,{"entity","objectId","sceneGeneration","objectGeneration","componentGeneration","playSessionGeneration","authoringLease","snapshotFrameId","activeInHierarchy","authored"}))throw std::invalid_argument("Invalid source baseline.");
			auto u64=[](const nlohmann::json& j){if(!j.is_string())throw std::invalid_argument("Generation must be a copied decimal string.");const auto& text=j.get_ref<const std::string&>();std::uint64_t value=0;const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);if(error!=std::errc{}||end!=text.data()+text.size()||std::to_string(value)!=text)throw std::invalid_argument("Noncanonical generation.");return value;};
			DecodedRequest next;next.authoringLease=u64(base["authoringLease"]);next.snapshotFrameId=u64(base["snapshotFrameId"]);if(!next.authoringLease||!next.snapshotFrameId||!base["activeInHierarchy"].is_boolean())throw std::invalid_argument("Invalid source snapshot lease/frame provenance.");if(!base["entity"].is_number_integer()||base["entity"].is_boolean()||base["entity"]<0||base["entity"]>=UINT32_MAX)throw std::invalid_argument("Invalid source entity.");next.entity=base["entity"].get<std::uint32_t>();
			if(!base["objectId"].is_string())throw std::invalid_argument("Missing source UUID.");const auto id=ParseUUID(base["objectId"].get<std::string>());if(!id||*id==EMPTY_UUID||ToHexString(*id)!=base["objectId"])throw std::invalid_argument("Invalid source UUID.");
			auto& target=next.request.baseline;target.objectId=*id;target.sceneGeneration=u64(base["sceneGeneration"]);target.objectGeneration=u64(base["objectGeneration"]);target.componentGeneration=u64(base["componentGeneration"]);target.playSessionGeneration=u64(base["playSessionGeneration"]);
			if(!target.sceneGeneration||!target.objectGeneration||!target.componentGeneration)throw std::invalid_argument("Missing source lifetime.");
			const auto& authored=base["authored"];if(!exact(authored,{"schemaVersion","active","enabled","localOutletMetres","localDirection","volumeFlowCubicMetresPerSecond","speedMetresPerSecond"})||!WaterSourceComponent::DeserializeAuthored(target.authored,authored))throw std::invalid_argument("Invalid complete source authoring.");
			const auto& op=root["operation"];if(op=="start")next.request.operation=Operation::Start;else if(op=="stop")next.request.operation=Operation::Stop;else if(op=="flow")next.request.operation=Operation::Flow;else throw std::invalid_argument("Unknown source operation.");
			const auto& flow=root["flowCubicMetresPerSecond"];if(next.request.operation==Operation::Flow){if(!flow.is_number()||flow.is_boolean())throw std::invalid_argument("Flow requires a finite scalar.");next.request.flow=flow.get<double>();auto candidate=target.authored;candidate.volumeFlowCubicMetresPerSecond=*next.request.flow;if(!WaterSourceComponent::ValidateCompleteAuthored(candidate,reason))return false;}else if(!flow.is_null())throw std::invalid_argument("Start/stop cannot carry a flow patch.");
			destination=std::move(next);reason.clear();return true;
		}catch(const std::exception& error){reason=error.what();return false;}
	}
}
