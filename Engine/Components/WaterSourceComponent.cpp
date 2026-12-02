// Explicit complete-candidate codec: malformed input never partially changes
// live values. Owner world rotation/scale are checked later by T062 capture.
#include "WaterSourceComponent.h"
#include <cmath>
#include <stdexcept>
namespace
{
	bool Scalar(const nlohmann::json& value,double& output)
	{if(!value.is_number())return false;output=value.get<double>();return std::isfinite(output);}
	bool Vector(const nlohmann::json& value,glm::dvec3& output)
	{return value.is_array()&&value.size()==3&&Scalar(value[0],output.x)&&Scalar(value[1],output.y)&&Scalar(value[2],output.z);}
}
namespace
{
	const char* AuthoredIssue(const WaterSourceComponent& value) noexcept
	{
	for(int axis=0;axis<3;++axis)if(!std::isfinite(value.localOutletMetres[axis])||std::abs(value.localOutletMetres[axis])>WaterSourceComponent::kMaximumLocalOutletMetres
		||!std::isfinite(value.localDirection[axis])) {return "Source outlet/direction must be finite and bounded.";}
	const auto& p=value.localOutletMetres;const auto& d=value.localDirection;
	if(p.x*p.x+p.y*p.y+p.z*p.z>WaterSourceComponent::kMaximumLocalOutletMetres*WaterSourceComponent::kMaximumLocalOutletMetres)
	{return "Source outlet exceeds safe local radius.";}
	const double directionSquared=d.x*d.x+d.y*d.y+d.z*d.z;
	if(!std::isfinite(directionSquared)||std::abs(directionSquared-1.0)>1e-6)
	{return "Source direction must be unit length; invalid directions are not silently normalized.";}
	if(!std::isfinite(value.volumeFlowCubicMetresPerSecond)||value.volumeFlowCubicMetresPerSecond<0||value.volumeFlowCubicMetresPerSecond>WaterSourceComponent::kMaximumFlowCubicMetresPerSecond
		||!std::isfinite(value.speedMetresPerSecond)||value.speedMetresPerSecond<0||value.speedMetresPerSecond>WaterSourceComponent::kMaximumSpeedMetresPerSecond
		||(value.volumeFlowCubicMetresPerSecond>0&&value.speedMetresPerSecond<=0))
	{return "Source flow/speed is out of range or positive flow has zero speed.";}
	return nullptr;
	}
}
bool WaterSourceComponent::ValidateCompleteAuthored(const WaterSourceComponent& value,std::string& reason)
{
	if(const auto* issue=AuthoredIssue(value)){reason=issue;return false;}
	reason.clear();return true;
}
bool WaterSourceComponent::ValidateAuthoredValues() const
{std::string reason;return ValidateCompleteAuthored(*this,reason);}
bool WaterSourceComponent::MatchesAuthoredValues(const WaterSourceComponent& a,const WaterSourceComponent& b) noexcept
{return a.active==b.active&&a.enabled==b.enabled&&a.localOutletMetres==b.localOutletMetres&&a.localDirection==b.localDirection
	&&a.volumeFlowCubicMetresPerSecond==b.volumeFlowCubicMetresPerSecond&&a.speedMetresPerSecond==b.speedMetresPerSecond;}
nlohmann::json WaterSourceComponent::SerializeAuthored(const WaterSourceComponent& value)
{
	std::string reason;if(!ValidateCompleteAuthored(value,reason))throw std::invalid_argument(reason);
	return {{"schemaVersion",1u},{"active",value.active},{"enabled",value.enabled},
		{"localOutletMetres",{value.localOutletMetres.x,value.localOutletMetres.y,value.localOutletMetres.z}},
		{"localDirection",{value.localDirection.x,value.localDirection.y,value.localDirection.z}},
		{"volumeFlowCubicMetresPerSecond",value.volumeFlowCubicMetresPerSecond},{"speedMetresPerSecond",value.speedMetresPerSecond}};
}
bool WaterSourceComponent::DeserializeAuthored(WaterSourceComponent& destination,const nlohmann::json& source)
{
	try
	{
		if(!source.is_object())return false;WaterSourceComponent candidate;
		for(const auto& [name,value]:source.items())
		{
			if(name=="schemaVersion"){if(!value.is_number_integer()||value!=1u)return false;}
			else if(name=="active"){if(!value.is_boolean())return false;candidate.active=value.get<bool>();}
			else if(name=="enabled"){if(!value.is_boolean())return false;candidate.enabled=value.get<bool>();}
			else if(name=="localOutletMetres"){if(!Vector(value,candidate.localOutletMetres))return false;}
			else if(name=="localDirection"){if(!Vector(value,candidate.localDirection))return false;}
			else if(name=="volumeFlowCubicMetresPerSecond"){if(!Scalar(value,candidate.volumeFlowCubicMetresPerSecond))return false;}
			else if(name=="speedMetresPerSecond"){if(!Scalar(value,candidate.speedMetresPerSecond))return false;}
			else return false;
		}
		std::string reason;if(!ValidateCompleteAuthored(candidate,reason))return false;
		destination=std::move(candidate);return true;
	}
	catch(const std::exception&){return false;}
}
void WaterSourceComponent::reflect(entt::meta_factory<WaterSourceComponent>& factory)
{
	using namespace TerraEngine::Reflection;
	RegisterDataProperty<&WaterSourceComponent::enabled>(factory,"enabled");
	RegisterDataProperty<&WaterSourceComponent::localOutletMetres>(factory,"localOutletMetres");
	RegisterDataProperty<&WaterSourceComponent::localDirection>(factory,"localDirection");
	RegisterDataProperty<&WaterSourceComponent::volumeFlowCubicMetresPerSecond>(factory,"volumeFlowCubicMetresPerSecond");
	RegisterDataProperty<&WaterSourceComponent::speedMetresPerSecond>(factory,"speedMetresPerSecond");
	RegisterAccessorProperty<&WaterSourceComponent::SetOutletX,&WaterSourceComponent::GetOutletX>(factory,"outletXMetres");
	RegisterAccessorProperty<&WaterSourceComponent::SetOutletY,&WaterSourceComponent::GetOutletY>(factory,"outletYMetres");
	RegisterAccessorProperty<&WaterSourceComponent::SetOutletZ,&WaterSourceComponent::GetOutletZ>(factory,"outletZMetres");
}

namespace TerraEngine::Water
{
	WaterSourceWorldOutlet ResolveWaterSourceOutlet(const WaterSourceComponent& source,const Scene::WorldPose& pose)
	{
		WaterSourceWorldOutlet output;output.transformRevision=pose.transformRevision;
		if(AuthoredIssue(source))return output;
		for(int axis=0;axis<3;++axis)if(!std::isfinite(pose.scale[axis])||pose.scale[axis]!=1.0f)
		{output.reason=WaterSourceOutletReason::UnsupportedTransform;return output;}
		glm::dquat rotation{pose.rotation.w,pose.rotation.x,pose.rotation.y,pose.rotation.z};
		const double norm=glm::dot(rotation,rotation);
		if(!std::isfinite(norm)||std::abs(norm-1.0)>1e-5)
		{output.reason=WaterSourceOutletReason::UnsupportedTransform;return output;}
		// The canonical owner quaternion is already unit within float storage
		// precision. Remove only that rounding; reject arbitrary rotations above.
		rotation=glm::normalize(rotation);
		const auto position=Scene::ApplyWorldDelta(pose.position,{{},rotation*source.localOutletMetres});
		if(!position.Succeeded())
		{output.reason=WaterSourceOutletReason::CoordinateFailure;output.worldError=position.error;return output;}
		output.position=position.position;output.direction=rotation*source.localDirection;
		output.reason=WaterSourceOutletReason::Ready;return output;
	}
}
