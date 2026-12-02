#include "WaterQuality.h"
#include <nlohmann/json.hpp>
namespace TerraEngine::Water
{
	bool ValidateWaterQuality(const WaterQualitySettings& v) noexcept
	{
		return v.waveTriangleBudget>0&&v.waveTriangleBudget<=kMaximumWaterQualityWaveTriangles
			&&v.localDisturbanceTriangleBudget>0&&v.localDisturbanceTriangleBudget<=kMaximumWaterQualityDisturbanceTriangles;
	}
	bool ReadWaterQuality(WaterQualitySettings& destination,const nlohmann::json& source)
	{
		// Decode a complete detached value. No partial mutation survives a bad key,
		// wrong JSON kind, overflow, unsupported version or invalid cost ceiling.
		if(!source.is_object()||source.size()!=6)return false;
		for(const auto* key:{"schemaVersion","waveTriangleBudget","localDisturbanceTriangleBudget","reflectionEnabled","foamEnabled","causticsEnabled"})if(!source.contains(key))return false;
		const auto readUnsigned=[](const nlohmann::json& j,std::uint32_t& v){
			if(!j.is_number_integer()||j.is_boolean())return false;
			if(j.is_number_unsigned()){const auto n=j.get<std::uint64_t>();if(n>UINT32_MAX)return false;v=static_cast<std::uint32_t>(n);return true;}
			const auto n=j.get<std::int64_t>();if(n<0||n>UINT32_MAX)return false;v=static_cast<std::uint32_t>(n);return true;
		};
		std::uint32_t version=0;WaterQualitySettings candidate;
		if(!readUnsigned(source["schemaVersion"],version)||version!=1
			||!readUnsigned(source["waveTriangleBudget"],candidate.waveTriangleBudget)
			||!readUnsigned(source["localDisturbanceTriangleBudget"],candidate.localDisturbanceTriangleBudget))return false;
		for(const auto* key:{"reflectionEnabled","foamEnabled","causticsEnabled"})if(!source[key].is_boolean())return false;
		candidate.reflectionEnabled=source["reflectionEnabled"].get<bool>();candidate.foamEnabled=source["foamEnabled"].get<bool>();candidate.causticsEnabled=source["causticsEnabled"].get<bool>();
		if(!ValidateWaterQuality(candidate))return false;destination=candidate;return true;
	}
	nlohmann::json WriteWaterQuality(const WaterQualitySettings& v)
	{
		// Callers validate the complete authored component before serialization.
		return {{"schemaVersion",1},{"waveTriangleBudget",v.waveTriangleBudget},{"localDisturbanceTriangleBudget",v.localDisturbanceTriangleBudget},{"reflectionEnabled",v.reflectionEnabled},{"foamEnabled",v.foamEnabled},{"causticsEnabled",v.causticsEnabled}};
	}
}
