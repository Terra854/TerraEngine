// Authored Water Body bytes contain durable values only. Geometry preparation
// is pure; decoding never changes the destination until every field is valid.
#include "Components/WaterBodyComponent.h"
#include "Water/WaterBoundary.h"
#include "Water/WaterOceanBoundary.h"

#include <cmath>
#include <limits>
#include <stdexcept>

namespace
{
	using Json = nlohmann::json;
	using namespace TerraEngine::Water;
	const char* GeometryReasonText(WaterGeometryReason reason)
	{
		switch(reason)
		{
		case WaterGeometryReason::NonFiniteValue: return "nonfinite value";
		case WaterGeometryReason::InvalidDimensions: return "invalid width, length or depth";
		case WaterGeometryReason::InputLimit: return "vertex or cutout limit exceeded";
		case WaterGeometryReason::CoordinateRange: return "local coordinate exceeds supported range";
		case WaterGeometryReason::WorldCoordinateFailure: return "world coordinate cannot be represented";
		case WaterGeometryReason::InvalidRing: return "ring requires distinct unclosed vertices";
		case WaterGeometryReason::DegenerateEdge: return "edge is too short";
		case WaterGeometryReason::DegenerateArea: return "ring has zero area";
		case WaterGeometryReason::NumericallyAmbiguous: return "topology cannot be classified reliably";
		case WaterGeometryReason::SelfIntersection: return "ring intersects itself";
		case WaterGeometryReason::CutoutOutside: return "cutout is not strictly inside the outer ring";
		case WaterGeometryReason::CutoutIntersection: return "cutouts intersect or touch";
		case WaterGeometryReason::TriangulationFailure: return "boundary could not be triangulated";
		default: return "invalid prepared geometry";
		}
	}
	bool Scalar(const Json& source, double& value)
	{
		if(!source.is_number()) return false;
		value = source.get<double>();
		return std::isfinite(value);
	}
	// Decode into the detached value and validate all ranges before publishing.
	bool ReadOpticalValue(const Json& source, float& value)
	{
		double input;
		if(!Scalar(source, input) || std::abs(input) > std::numeric_limits<float>::max()) return false;
		value = static_cast<float>(input);
		return true;
	}
	bool ReadOpticalValue(const Json& source, glm::vec3& value)
	{
		return source.is_array() && source.size() == 3u
			&& ReadOpticalValue(source[0], value.x) && ReadOpticalValue(source[1], value.y)
			&& ReadOpticalValue(source[2], value.z);
	}
	bool OpticalRange(float value, float minimum, float maximum)
	{
		return std::isfinite(value) && value >= minimum && value <= maximum;
	}
	bool OpticalRange(const glm::vec3& value, float minimum, float maximum)
	{
		return OpticalRange(value.x, minimum, maximum) && OpticalRange(value.y, minimum, maximum)
			&& OpticalRange(value.z, minimum, maximum);
	}
	Json OpticsJson(const glm::vec3& value)
	{
		return Json::array({value.x, value.y, value.z});
	}
	bool ReadAppearance(const Json& source, WaterAppearanceSettings& appearance)
	{
		if(!source.is_object()) return false;
		for(const auto& [name, value] : source.items())
		{
			if(name == "surfaceColorLinear") { if(!ReadOpticalValue(value, appearance.surfaceColorLinear)) return false; }
			else if(name == "surfaceOpacity") { if(!ReadOpticalValue(value, appearance.surfaceOpacity)) return false; }
			else if(name == "absorptionPerMetre") { if(!ReadOpticalValue(value, appearance.absorptionPerMetre)) return false; }
			else if(name == "indexOfRefraction") { if(!ReadOpticalValue(value, appearance.indexOfRefraction)) return false; }
			else if(name == "smoothness") { if(!ReadOpticalValue(value, appearance.smoothness)) return false; }
			else if(name == "reflectionStrength") { if(!ReadOpticalValue(value, appearance.reflectionStrength)) return false; }
			else if(name == "refractionStrength") { if(!ReadOpticalValue(value, appearance.refractionStrength)) return false; }
			else if(name == "causticsStrength") { if(!ReadOpticalValue(value, appearance.causticsStrength)) return false; }
			else if(name == "underwaterColorLinear") { if(!ReadOpticalValue(value, appearance.underwaterColorLinear)) return false; }
			else if(name == "visibilityMetres") { if(!ReadOpticalValue(value, appearance.visibilityMetres)) return false; }
			else return false;
		}
		return true;
	}
	bool ValidateAppearance(const WaterAppearanceSettings& appearance)
	{
		return OpticalRange(appearance.surfaceColorLinear, 0.0f, 1.0f)
			&& OpticalRange(appearance.surfaceOpacity, 0.0f, 1.0f)
			&& OpticalRange(appearance.absorptionPerMetre, 0.0f, 64.0f)
			&& OpticalRange(appearance.indexOfRefraction, 1.0f, 2.5f)
			&& OpticalRange(appearance.smoothness, 0.0f, 1.0f)
			&& OpticalRange(appearance.reflectionStrength, 0.0f, 1.0f)
			&& OpticalRange(appearance.refractionStrength, 0.0f, 1.0f)
			&& OpticalRange(appearance.causticsStrength, 0.0f, 1.0f)
			&& OpticalRange(appearance.underwaterColorLinear, 0.0f, 1.0f)
			&& OpticalRange(appearance.visibilityMetres, 0.01f, 10000.0f);
	}
	bool Point(const Json& source, glm::dvec2& value)
	{
		return source.is_array() && source.size() == 2u
			&& Scalar(source[0], value.x) && Scalar(source[1], value.y);
	}
	bool Ring(const Json& source, WaterRing& destination, std::size_t& remaining)
	{
		// Bound allocation before copying untrusted JSON. T007 owns topology,
		// finite coordinates, winding-independent coverage and cutout validation.
		if(!source.is_array() || source.size() > remaining) return false;
		remaining -= source.size();
		destination.vertices.reserve(source.size());
		for(const auto& entry : source)
		{
			glm::dvec2 point;
			if(!Point(entry, point)) return false;
			destination.vertices.push_back(point);
		}
		return true;
	}
	bool Boundary(const Json& source, WaterBoundaryInput& destination)
	{
		if(!source.is_object()) return false;
		// Count the generated pool rectangle as part of the same shared budget.
		const auto outer = source.find("outer");
		std::size_t remaining = kMaximumWaterBoundaryVertices;
		if(outer == source.end() || (outer->is_array() && outer->empty())) remaining -= 4u;
		for(const auto& [name, value] : source.items())
		{
			if(name == "poolSizeMetres") { if(!Point(value, destination.poolSizeMetres)) return false; }
			else if(name == "yawRadians") { if(!Scalar(value, destination.yawRadians)) return false; }
			else if(name == "waterlineMetres") { if(!Scalar(value, destination.waterlineMetres)) return false; }
			else if(name == "bottomDepthMetres") { if(!Scalar(value, destination.bottomDepthMetres)) return false; }
			else if(name == "outer") { if(!Ring(value, destination.outer, remaining)) return false; }
			else if(name == "cutouts")
			{
				if(!value.is_array() || value.size() > kMaximumWaterBoundaryCutouts) return false;
				destination.cutouts.reserve(value.size());
				for(const auto& entry : value)
				{
					WaterRing ring;
					if(!Ring(entry, ring, remaining)) return false;
					destination.cutouts.push_back(std::move(ring));
				}
			}
			else return false;
		}
		return true;
	}
	Json RingJson(const WaterRing& ring)
	{
		auto result = Json::array();
		for(const auto& point : ring.vertices) result.push_back({point.x, point.y});
		return result;
	}
}

namespace
{
namespace WaterOutdoorAuthoredCodec
{
	using Json=nlohmann::json;
	using namespace TerraEngine::Water;
	bool Scalar(const Json& source,double& value)
	{
		if(!source.is_number()) return false;
		value=source.get<double>();return std::isfinite(value);
	}
	bool Point(const Json& source,glm::dvec2& value)
	{
		return source.is_array()&&source.size()==2&&Scalar(source[0],value.x)&&Scalar(source[1],value.y);
	}
	bool ReadRiver(const Json& source,WaterRiverInput& destination)
	{
		if(!source.is_object()) return false;
		WaterRiverInput candidate;
		for(const auto& [name,value]:source.items())
		{
			if(name=="maximumMiterRatio") { if(!Scalar(value,candidate.maximumMiterRatio)) return false; }
			else if(name=="knots")
			{
				// Never reserve or copy an unbounded untrusted point array.
				if(!value.is_array()||value.size()<2||value.size()>kMaximumWaterRiverKnots) return false;
				candidate.knots.reserve(value.size());
				for(const auto& entry:value)
				{
					if(!entry.is_object()||!entry.contains("positionMetres")) return false;
					WaterRiverKnot knot;
					for(const auto& [field,input]:entry.items())
					{
						if(field=="positionMetres") { if(!Point(input,knot.positionMetres)) return false; }
						else if(field=="elevationMetres") { if(!Scalar(input,knot.elevationMetres)) return false; }
						else if(field=="widthMetres") { if(!Scalar(input,knot.widthMetres)) return false; }
						else if(field=="downstreamSpeedMetresPerSecond") { if(!Scalar(input,knot.downstreamSpeedMetresPerSecond)) return false; }
						else if(field=="bottomDepthMetres") { if(!Scalar(input,knot.bottomDepthMetres)) return false; }
						else return false;
					}
					candidate.knots.push_back(knot);
				}
			}
			else return false;
		}
		if(candidate.knots.empty()) return false;
		destination=std::move(candidate);return true;
	}
	bool ReadOcean(const Json& source,std::vector<WaterRing>& destination)
	{
		if(!source.is_object()) return false;
		std::vector<WaterRing> candidate;std::size_t remaining=kMaximumWaterBoundaryVertices;
		for(const auto& [name,value]:source.items())
		{
			if(name!="exclusions"||!value.is_array()||value.size()>kMaximumWaterBoundaryCutouts) return false;
			candidate.reserve(value.size());
			for(const auto& input:value)
			{
				if(!input.is_array()||input.size()<3||input.size()>remaining) return false;
				remaining-=input.size();WaterRing ring;ring.vertices.reserve(input.size());
				for(const auto& entry:input) { glm::dvec2 point;if(!Point(entry,point)) return false;ring.vertices.push_back(point); }
				candidate.push_back(std::move(ring));
			}
		}
		destination=std::move(candidate);return true;
	}
	bool ReadDepthAsset(const Json& source,TerraEngine::UUID& destination)
	{
		if(source.is_null()) { destination=TerraEngine::EMPTY_UUID;return true; }
		if(!source.is_string()) return false;
		const auto value=TerraEngine::ParseUUID(source.get_ref<const std::string&>());
		if(!value||*value==TerraEngine::EMPTY_UUID) return false;
		destination=*value;return true;
	}
	Json RiverJson(const WaterRiverInput& source)
	{
		auto knots=Json::array();
		for(const auto& k:source.knots) knots.push_back({{"positionMetres",{k.positionMetres.x,k.positionMetres.y}},
			{"elevationMetres",k.elevationMetres},{"widthMetres",k.widthMetres},
			{"downstreamSpeedMetresPerSecond",k.downstreamSpeedMetresPerSecond},{"bottomDepthMetres",k.bottomDepthMetres}});
		return {{"maximumMiterRatio",source.maximumMiterRatio},{"knots",std::move(knots)}};
	}
	Json OceanJson(const std::vector<WaterRing>& source)
	{
		auto rings=Json::array();
		for(const auto& ring:source) { auto points=Json::array();for(const auto& p:ring.vertices) points.push_back({p.x,p.y});rings.push_back(std::move(points)); }
		return {{"exclusions",std::move(rings)}};
	}
	WaterOceanBoundaryResult PrepareOcean(const std::vector<WaterRing>& rings,const WaterBoundaryInput& pose,const TerraEngine::Scene::WorldPosition& owner)
	{
		WaterOceanBoundaryResult failure;
		if(!std::isfinite(pose.yawRadians)||!std::isfinite(pose.waterlineMetres)) { failure.reason=WaterOceanReason::InvalidValue;return failure; }
		if(rings.size()>kMaximumWaterBoundaryCutouts) { failure.reason=WaterOceanReason::InputBudget;return failure; }
		std::size_t count=0;for(const auto& ring:rings) { if(ring.vertices.size()>kMaximumWaterBoundaryVertices-count) { failure.reason=WaterOceanReason::InputBudget;return failure; }count+=ring.vertices.size(); }
		const auto sea=TerraEngine::Scene::ApplyWorldDelta(owner,{{},{0,pose.waterlineMetres,0}});
		if(!sea.Succeeded()) { failure.reason=WaterOceanReason::WorldCoordinateFailure;failure.worldError=sea.error;return failure; }
		std::vector<WaterOceanExclusionInput> inputs;inputs.reserve(rings.size());
		const double c=std::cos(pose.yawRadians),s=std::sin(pose.yawRadians);
		for(const auto& ring:rings)
		{
			WaterOceanExclusionInput input;input.anchor=sea.position;input.ring=ring;
			for(auto& p:input.ring.vertices) p={c*p.x+s*p.y,-s*p.x+c*p.y};
			inputs.push_back(std::move(input));
		}
		return PrepareWaterOceanBoundary(sea.position,inputs);
	}
	bool SameInputs(const WaterRiverInput& aRiver,const std::vector<WaterRing>& aOcean,const TerraEngine::UUID& aDepth,
		const WaterRiverInput& bRiver,const std::vector<WaterRing>& bOcean,const TerraEngine::UUID& bDepth)
	{
		if(aDepth!=bDepth||aRiver.maximumMiterRatio!=bRiver.maximumMiterRatio
			||aRiver.knots.size()!=bRiver.knots.size()||aOcean.size()!=bOcean.size()) return false;
		for(std::size_t i=0;i<aRiver.knots.size();++i)
		{
			const auto& x=aRiver.knots[i];const auto& y=bRiver.knots[i];
			if(x.positionMetres!=y.positionMetres||x.elevationMetres!=y.elevationMetres||x.widthMetres!=y.widthMetres
				||x.downstreamSpeedMetresPerSecond!=y.downstreamSpeedMetresPerSecond||x.bottomDepthMetres!=y.bottomDepthMetres) return false;
		}
		for(std::size_t i=0;i<aOcean.size();++i) if(aOcean[i].vertices!=bOcean[i].vertices) return false;
		return true;
	}
}
}

bool WaterBodyComponent::ValidateCompleteAuthored(const WaterBodyComponent& candidate, std::string& reason)
{
	// Disabled data must remain valid: enabling it later must not reveal an
	// unchecked contour. Do not read live transforms, resources or publications.
	if(static_cast<std::uint32_t>(candidate.preset) > static_cast<std::uint32_t>(TerraEngine::Water::WaterPreset::Ocean))
	{
		reason = "Water preset is unknown.";
		return false;
	}
	if(!TerraEngine::Water::ValidateWaterQuality(candidate.quality)) {reason="Water quality cost budgets are outside their supported bounds.";return false;}
	const auto waveValidation=TerraEngine::Water::ValidateWaterAuthoredWaves(candidate.waves);
	if(!waveValidation.Succeeded()) {
		reason=std::string("Water waves rejected (")+std::string(TerraEngine::Water::ToString(waveValidation.reason))+", band "+std::to_string(static_cast<unsigned>(waveValidation.band))+", row "+std::to_string(waveValidation.row)+").";return false;
	}
	if(candidate.preset==TerraEngine::Water::WaterPreset::Pool&&!candidate.waves.still) {reason="Pool ambient waves must remain exactly still; explicit local disturbances are separate.";return false;}
	// Validate retained inputs before switching modes. Inactive geometry has
	// the same authored contract and never bypasses detached validation.
	if(!TerraEngine::Water::PrepareAuthoredWaterRiver(candidate.river, candidate.boundary, {}).Succeeded())
	{
		reason = "River knots do not form a valid connected strip.";
		return false;
	}
	if(!WaterOutdoorAuthoredCodec::PrepareOcean(candidate.oceanExclusions, candidate.boundary, {}).Succeeded())
	{
		reason = "Ocean exclusion rings do not satisfy their canonical boundary rules.";
		return false;
	}
	if(candidate.shoreDepthAsset != TerraEngine::EMPTY_UUID
		&& candidate.preset != TerraEngine::Water::WaterPreset::Lake
		&& candidate.preset != TerraEngine::Water::WaterPreset::Ocean)
	{
		reason = "Only Lake and Ocean bodies accept authored shore-depth fields.";
		return false;
	}
	if(candidate.preset == TerraEngine::Water::WaterPreset::Lake && candidate.boundary.outer.vertices.empty())
	{
		reason = "Lake authoring requires an explicit finite outer ring.";
		return false;
	}
	if(!ValidateAppearance(candidate.appearance))
	{
		reason = "Water appearance is nonfinite or outside the supported optical ranges.";
		return false;
	}
	const auto prepared = TerraEngine::Water::PrepareWaterBoundary(candidate.boundary, {});
	if(!prepared.Succeeded())
	{
		reason = std::string("Water boundary rejected (") + GeometryReasonText(prepared.reason)
			+ ", ring " + std::to_string(prepared.offendingRing) + ", edge " + std::to_string(prepared.offendingEdge) + ").";
		return false;
	}
	reason.clear();
	return true;
}

bool WaterBodyComponent::MatchesAuthoredValues(const WaterBodyComponent& a, const WaterBodyComponent& b) noexcept
{
	// Each contour is already authored data. Equality is linear, never invokes
	// triangulation and does not inspect the global Water mutation revision.
	const auto ringEqual = [](const TerraEngine::Water::WaterRing& x, const TerraEngine::Water::WaterRing& y) {
		if(x.vertices.size() != y.vertices.size()) return false;
		for(std::size_t i = 0; i < x.vertices.size(); ++i)
			if(x.vertices[i].x != y.vertices[i].x || x.vertices[i].y != y.vertices[i].y) return false;
		return true;
	};
	const auto& x = a.boundary; const auto& y = b.boundary;
	if(a.active != b.active || a.preset != b.preset || a.priority != b.priority
		|| a.quality != b.quality
		|| a.appearance != b.appearance
		|| !TerraEngine::Water::SameWaterAuthoredWaves(a.waves,b.waves)
		|| a.localDisturbancesEnabled != b.localDisturbancesEnabled
		|| a.localDisplacementEnabled != b.localDisplacementEnabled
		|| x.poolSizeMetres.x != y.poolSizeMetres.x || x.poolSizeMetres.y != y.poolSizeMetres.y
		|| x.yawRadians != y.yawRadians || x.waterlineMetres != y.waterlineMetres
		|| x.bottomDepthMetres != y.bottomDepthMetres || !ringEqual(x.outer, y.outer)
		|| x.cutouts.size() != y.cutouts.size()
		|| !WaterOutdoorAuthoredCodec::SameInputs(a.river, a.oceanExclusions, a.shoreDepthAsset,
			b.river, b.oceanExclusions, b.shoreDepthAsset)) return false;
	for(std::size_t i = 0; i < x.cutouts.size(); ++i) if(!ringEqual(x.cutouts[i], y.cutouts[i])) return false;
	return true;
}

bool WaterBodyComponent::ValidateAuthoredValues() const
{
	std::string reason;
	return ValidateCompleteAuthored(*this, reason);
}

nlohmann::json WaterBodyComponent::SerializeAuthored(const WaterBodyComponent& source)
{
	std::string reason;
	if(!ValidateCompleteAuthored(source, reason)) throw std::invalid_argument(reason);
	auto cutouts = Json::array();
	for(const auto& ring : source.boundary.cutouts) cutouts.push_back(RingJson(ring));
	const auto& optics = source.appearance;
	return {{"schemaVersion", 1u}, {"active", source.active}, {"preset", source.GetPreset()}, {"priority", source.priority},
		{"waves", TerraEngine::Water::WriteWaterAuthoredWaves(source.waves)},
		{"quality", TerraEngine::Water::WriteWaterQuality(source.quality)},
		{"localDisturbancesEnabled", source.localDisturbancesEnabled},
		{"localDisplacementEnabled", source.localDisplacementEnabled},
		{"appearance", {{"surfaceColorLinear", OpticsJson(optics.surfaceColorLinear)}, {"surfaceOpacity", optics.surfaceOpacity},
			{"absorptionPerMetre", OpticsJson(optics.absorptionPerMetre)}, {"indexOfRefraction", optics.indexOfRefraction},
			{"smoothness", optics.smoothness}, {"reflectionStrength", optics.reflectionStrength},
			{"refractionStrength", optics.refractionStrength}, {"causticsStrength", optics.causticsStrength},
			{"underwaterColorLinear", OpticsJson(optics.underwaterColorLinear)}, {"visibilityMetres", optics.visibilityMetres}}},
		{"river", WaterOutdoorAuthoredCodec::RiverJson(source.river)},
		{"ocean", WaterOutdoorAuthoredCodec::OceanJson(source.oceanExclusions)},
		{"shoreDepthAsset", source.shoreDepthAsset == TerraEngine::EMPTY_UUID ? Json(nullptr)
			: Json(TerraEngine::ToHexString(source.shoreDepthAsset))},
		{"boundary", {{"poolSizeMetres", {source.boundary.poolSizeMetres.x, source.boundary.poolSizeMetres.y}},
			{"yawRadians", source.boundary.yawRadians}, {"waterlineMetres", source.boundary.waterlineMetres},
			{"bottomDepthMetres", source.boundary.bottomDepthMetres}, {"outer", RingJson(source.boundary.outer)}, {"cutouts", std::move(cutouts)}}}};
}

bool WaterBodyComponent::DeserializeAuthored(WaterBodyComponent& destination, const nlohmann::json& source)
{
	try
	{
		if(!source.is_object()) return false;
		WaterBodyComponent candidate; // {} is the genuine built-in pool default.
		for(const auto& [name, value] : source.items())
		{
			if(name == "schemaVersion") { if(!value.is_number_integer() || value != 1u) return false; }
			else if(name == "active") { if(!value.is_boolean()) return false; candidate.active = value.get<bool>(); }
			else if(name == "preset")
			{
				if(!value.is_number_integer() || value < 0 || value > 3u) return false;
				candidate.SetPreset(value.get<std::uint32_t>());
			}
			else if(name == "priority")
			{
				if(!value.is_number_integer() || value < std::numeric_limits<std::int32_t>::min()
					|| value > std::numeric_limits<std::int32_t>::max()) return false;
				candidate.priority = value.get<std::int32_t>();
			}
			else if(name == "quality") { if(!TerraEngine::Water::ReadWaterQuality(candidate.quality,value)) return false; }
			else if(name == "waves") { if(!TerraEngine::Water::ReadWaterAuthoredWaves(candidate.waves,value)) return false; }
			else if(name == "river") { if(!WaterOutdoorAuthoredCodec::ReadRiver(value, candidate.river)) return false; }
			else if(name == "ocean") { if(!WaterOutdoorAuthoredCodec::ReadOcean(value, candidate.oceanExclusions)) return false; }
			else if(name == "shoreDepthAsset") { if(!WaterOutdoorAuthoredCodec::ReadDepthAsset(value, candidate.shoreDepthAsset)) return false; }
			else if(name == "boundary") { if(!Boundary(value, candidate.boundary)) return false; }
			else if(name == "appearance") { if(!ReadAppearance(value, candidate.appearance)) return false; }
			else if(name == "localDisturbancesEnabled")
			{
				if (!value.is_boolean()) return false;
				candidate.localDisturbancesEnabled = value.get<bool>();
			}
			else if(name == "localDisplacementEnabled")
			{
				if (!value.is_boolean()) return false;
				candidate.localDisplacementEnabled = value.get<bool>();
			}
			else return false;
		}
		std::string reason;
		if(!ValidateCompleteAuthored(candidate, reason)) return false;
		destination = std::move(candidate);
		return true;
	}
	catch(const std::exception&) { return false; }
}

void WaterBodyComponent::SetPreset(std::uint32_t value)
{
	if(value > static_cast<std::uint32_t>(TerraEngine::Water::WaterPreset::Ocean))
		throw std::invalid_argument("Water preset is unknown.");
	preset = static_cast<TerraEngine::Water::WaterPreset>(value);
}

void WaterBodyComponent::reflect(entt::meta_factory<WaterBodyComponent>& factory)
{
	using namespace TerraEngine::Reflection;
	RegisterAccessorProperty<&WaterBodyComponent::SetPreset, &WaterBodyComponent::GetPreset>(factory, "preset");
	RegisterDataProperty<&WaterBodyComponent::boundary>(factory, "boundary");
	RegisterDataProperty<&WaterBodyComponent::waves>(factory, "waves");
	RegisterDataProperty<&WaterBodyComponent::quality>(factory, "quality");
	RegisterDataProperty<&WaterBodyComponent::river>(factory, "river");
	RegisterDataProperty<&WaterBodyComponent::oceanExclusions>(factory, "oceanExclusions");
	RegisterDataProperty<&WaterBodyComponent::shoreDepthAsset>(factory, "shoreDepthAsset");
	RegisterDataProperty<&WaterBodyComponent::priority>(factory, "priority");
	RegisterDataProperty<&WaterBodyComponent::localDisturbancesEnabled>(factory, "localDisturbancesEnabled");
	RegisterDataProperty<&WaterBodyComponent::localDisplacementEnabled>(factory, "localDisplacementEnabled");
	RegisterAccessorProperty<&WaterBodyComponent::SetWidthMetres, &WaterBodyComponent::GetWidthMetres>(factory, "widthMetres");
	RegisterAccessorProperty<&WaterBodyComponent::SetLengthMetres, &WaterBodyComponent::GetLengthMetres>(factory, "lengthMetres");
	RegisterAccessorProperty<&WaterBodyComponent::SetYawRadians, &WaterBodyComponent::GetYawRadians>(factory, "yawRadians");
	RegisterAccessorProperty<&WaterBodyComponent::SetWaterlineMetres, &WaterBodyComponent::GetWaterlineMetres>(factory, "waterlineMetres");
	RegisterAccessorProperty<&WaterBodyComponent::SetBottomDepthMetres, &WaterBodyComponent::GetBottomDepthMetres>(factory, "bottomDepthMetres");
	RegisterAccessorProperty<&WaterBodyComponent::SetSurfaceColorLinear, &WaterBodyComponent::GetSurfaceColorLinear>(factory, "surfaceColorLinear");
	RegisterAccessorProperty<&WaterBodyComponent::SetSurfaceOpacity, &WaterBodyComponent::GetSurfaceOpacity>(factory, "surfaceOpacity");
	RegisterAccessorProperty<&WaterBodyComponent::SetAbsorptionPerMetre, &WaterBodyComponent::GetAbsorptionPerMetre>(factory, "absorptionPerMetre");
	RegisterAccessorProperty<&WaterBodyComponent::SetIndexOfRefraction, &WaterBodyComponent::GetIndexOfRefraction>(factory, "indexOfRefraction");
	RegisterAccessorProperty<&WaterBodyComponent::SetSmoothness, &WaterBodyComponent::GetSmoothness>(factory, "smoothness");
	RegisterAccessorProperty<&WaterBodyComponent::SetReflectionStrength, &WaterBodyComponent::GetReflectionStrength>(factory, "reflectionStrength");
	RegisterAccessorProperty<&WaterBodyComponent::SetRefractionStrength, &WaterBodyComponent::GetRefractionStrength>(factory, "refractionStrength");
	RegisterAccessorProperty<&WaterBodyComponent::SetCausticsStrength, &WaterBodyComponent::GetCausticsStrength>(factory, "causticsStrength");
	RegisterAccessorProperty<&WaterBodyComponent::SetUnderwaterColorLinear, &WaterBodyComponent::GetUnderwaterColorLinear>(factory, "underwaterColorLinear");
	RegisterAccessorProperty<&WaterBodyComponent::SetVisibilityMetres, &WaterBodyComponent::GetVisibilityMetres>(factory, "visibilityMetres");
}
