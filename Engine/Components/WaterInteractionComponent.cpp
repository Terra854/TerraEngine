// Complete-candidate decoding preserves destination on every failed field.
#include "WaterInteractionComponent.h"
#include <cmath>
#include <stdexcept>

bool WaterInteractionComponent::ValidateCompleteAuthored(const WaterInteractionComponent& value, std::string& reason)
{
	if(value.samplePointsMetres.empty() || value.samplePointsMetres.size()>kMaximumSamplePoints)
	{ reason="Sample count is outside the bounded interaction budget."; return false; }
	for(const auto& point:value.samplePointsMetres)
		for(int axis=0;axis<3;++axis)
			if(!std::isfinite(point[axis]) || std::abs(point[axis])>kMaximumLocalCoordinateMetres)
			{ reason="Interaction sample coordinate is nonfinite or outside localization range."; return false; }
	reason.clear(); return true;
}
bool WaterInteractionComponent::MatchesAuthoredValues(const WaterInteractionComponent& a,const WaterInteractionComponent& b) noexcept
{
	return a.active==b.active&&a.surfaceContactEnabled==b.surfaceContactEnabled
		&&a.physicsForcesEnabled==b.physicsForcesEnabled&&a.samplePointsMetres==b.samplePointsMetres;
}
bool WaterInteractionComponent::ValidateAuthoredValues() const
{ std::string reason; return ValidateCompleteAuthored(*this,reason); }
nlohmann::json WaterInteractionComponent::SerializeAuthored(const WaterInteractionComponent& value)
{
	std::string reason;
	if(!ValidateCompleteAuthored(value,reason)) throw std::invalid_argument(reason);
	auto points=nlohmann::json::array();
	for(const auto& point:value.samplePointsMetres) points.push_back({point.x,point.y,point.z});
	return {{"active", value.active}, {"surfaceContactEnabled",value.surfaceContactEnabled},{"physicsForcesEnabled",value.physicsForcesEnabled},
		{"samplePointsMetres",std::move(points)}};
}
bool WaterInteractionComponent::DeserializeAuthored(WaterInteractionComponent& destination,const nlohmann::json& source)
{
	if(!source.is_object()) return false;
	try
	{
		WaterInteractionComponent candidate;
		for(const auto& [name,value]:source.items())
		{
			if (name == "active")
			{
				if (!value.is_boolean()) return false;
				candidate.active = value.get<bool>();
			}
			else if(name=="surfaceContactEnabled") { if(!value.is_boolean()) return false; candidate.surfaceContactEnabled=value.get<bool>(); }
			else if(name=="physicsForcesEnabled") { if(!value.is_boolean()) return false; candidate.physicsForcesEnabled=value.get<bool>(); }
			else if(name=="samplePointsMetres")
			{
				if(!value.is_array() || value.empty() || value.size()>kMaximumSamplePoints) return false;
				candidate.samplePointsMetres.clear(); candidate.samplePointsMetres.reserve(value.size());
				for(const auto& item:value)
				{
					if(!item.is_array() || item.size()!=3) return false;
					glm::dvec3 point;
					for(int axis=0;axis<3;++axis) { if(!item[axis].is_number()) return false; point[axis]=item[axis].get<double>(); }
					candidate.samplePointsMetres.push_back(point);
				}
			}
			else return false;
		}
		std::string reason;
		if(!ValidateCompleteAuthored(candidate,reason)) return false;
		destination=std::move(candidate); return true;
	}
	catch(const std::exception&) { return false; }
}
void WaterInteractionComponent::reflect(entt::meta_factory<WaterInteractionComponent>& factory)
{
	using namespace TerraEngine::Reflection;
	RegisterDataProperty<&WaterInteractionComponent::surfaceContactEnabled>(factory,"surfaceContactEnabled");
	RegisterDataProperty<&WaterInteractionComponent::physicsForcesEnabled>(factory,"physicsForcesEnabled");
	RegisterDataProperty<&WaterInteractionComponent::samplePointsMetres>(factory,"samplePointsMetres");
}
namespace TerraEngine::Water
{
	InteractionAdmission CheckInteractionProvider(const WaterInteractionComponent& settings,const InteractionProviderKey& captured,
		const InteractionProviderKey& current,bool actualDynamicBody) noexcept
	{
		// Avoid the diagnostic string/allocation validator in provider-facing code.
		if(settings.samplePointsMetres.empty() || settings.samplePointsMetres.size()>WaterInteractionComponent::kMaximumSamplePoints)
			return InteractionAdmission::InvalidAuthoring;
		for(const auto& point:settings.samplePointsMetres) for(int axis=0;axis<3;++axis)
			if(!std::isfinite(point[axis]) || std::abs(point[axis])>WaterInteractionComponent::kMaximumLocalCoordinateMetres)
				return InteractionAdmission::InvalidAuthoring;
		if (!settings.active || (!settings.surfaceContactEnabled && !settings.physicsForcesEnabled)) return InteractionAdmission::Disabled;
		if(!settings.physicsForcesEnabled) return InteractionAdmission::ContactOnly;
		if(captured!=current || !current.sceneGeneration || !current.objectGeneration || !current.rigidComponentGeneration
			|| !current.interactionGeneration || !current.world.IsValid() || !current.frame.IsValid() || !current.body.IsValid()
			|| current.body.worldId!=current.world.worldId || current.body.worldGeneration!=current.world.worldGeneration
			|| current.objectId==UUID{}) return InteractionAdmission::StaleProvider;
		return actualDynamicBody ? InteractionAdmission::ForcesQualified : InteractionAdmission::UnsupportedMotion;
	}
}
