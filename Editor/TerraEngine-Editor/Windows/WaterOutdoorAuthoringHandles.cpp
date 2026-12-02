#include "WaterOutdoorAuthoringHandles.h"
#include <cmath>
namespace TerraEngine::Editor::WaterAuthoring
{
	namespace
	{
		bool Frame(const Snapshot& source,const WaterBodyComponent& candidate,double& cosine,double& sine,std::string& reason){
			const auto up=source.target.pose.rotation*glm::vec3(0,1,0),forward=source.target.pose.rotation*glm::vec3(0,0,1);
			if(!std::isfinite(up.x)||!std::isfinite(up.y)||!std::isfinite(up.z)||glm::length(up-glm::vec3(0,1,0))>0.00001f
				||!std::isfinite(forward.x)||!std::isfinite(forward.z)||!std::isfinite(source.target.pose.scale.x)||!std::isfinite(source.target.pose.scale.y)||!std::isfinite(source.target.pose.scale.z)||glm::length(source.target.pose.scale-glm::vec3(1))>0.00001f){reason="Outdoor handles require the native flat, unit-scale owner pose.";return false;}
			const double yaw=candidate.boundary.yawRadians+std::atan2(double(forward.x),double(forward.z));cosine=std::cos(yaw);sine=std::sin(yaw);
			if(!std::isfinite(cosine)||!std::isfinite(sine)||!std::isfinite(candidate.boundary.waterlineMetres)){reason="Outdoor point frame is nonfinite.";return false;}return true;
		}
		glm::dvec2* Point(WaterBodyComponent& body,OutdoorPointAddress p,double*& elevation){
			elevation=nullptr;
			if(p.kind==OutdoorPointKind::RiverKnot&&body.preset==Water::WaterPreset::River&&p.point<body.river.knots.size()){auto& knot=body.river.knots[p.point];elevation=&knot.elevationMetres;return &knot.positionMetres;}
			Water::WaterRing* ring=nullptr;
			if(p.kind==OutdoorPointKind::LakeShoreline&&body.preset==Water::WaterPreset::Lake)ring=&body.boundary.outer;
			else if(p.kind==OutdoorPointKind::LakeCutout&&body.preset==Water::WaterPreset::Lake&&p.ring<body.boundary.cutouts.size())ring=&body.boundary.cutouts[p.ring];
			else if(p.kind==OutdoorPointKind::OceanExclusion&&body.preset==Water::WaterPreset::Ocean&&p.ring<body.oceanExclusions.size())ring=&body.oceanExclusions[p.ring];
			return ring&&p.point<ring->vertices.size()?&ring->vertices[p.point]:nullptr;
		}
		const glm::dvec2* Point(const WaterBodyComponent& body,OutdoorPointAddress p,const double*& elevation){
			elevation=nullptr;
			if(p.kind==OutdoorPointKind::RiverKnot&&body.preset==Water::WaterPreset::River&&p.point<body.river.knots.size()){const auto& knot=body.river.knots[p.point];elevation=&knot.elevationMetres;return &knot.positionMetres;}
			const Water::WaterRing* ring=nullptr;
			if(p.kind==OutdoorPointKind::LakeShoreline&&body.preset==Water::WaterPreset::Lake)ring=&body.boundary.outer;
			else if(p.kind==OutdoorPointKind::LakeCutout&&body.preset==Water::WaterPreset::Lake&&p.ring<body.boundary.cutouts.size())ring=&body.boundary.cutouts[p.ring];
			else if(p.kind==OutdoorPointKind::OceanExclusion&&body.preset==Water::WaterPreset::Ocean&&p.ring<body.oceanExclusions.size())ring=&body.oceanExclusions[p.ring];
			return ring&&p.point<ring->vertices.size()?&ring->vertices[p.point]:nullptr;
		}
	}
	std::optional<Scene::WorldPosition> ResolveOutdoorPoint(const Snapshot& source,const WaterBodyComponent& candidate,OutdoorPointAddress address,std::string& reason){
		const double* elevation=nullptr;const auto* p=Point(candidate,address,elevation);if(!p){reason="Outdoor point no longer exists in this preset.";return {};}
		double c=0,s=0;if(!Frame(source,candidate,c,s,reason))return {};
		// This is the exact native +Y yaw convention. Only a checked canonical
		// delta constructs the absolute point; no giant float position is created.
		const auto waterline=Scene::ApplyWorldDelta(source.target.pose.position,{{},{0,candidate.boundary.waterlineMetres,0}});
		if(!waterline.Succeeded()){reason="Outdoor waterline is not canonical.";return {};}
		const auto world=Scene::ApplyWorldDelta(waterline.position,{{},{c*p->x+s*p->y,elevation?*elevation:0,-s*p->x+c*p->y}});
		if(!world.Succeeded()){reason="Outdoor point could not be represented canonically.";return {};}reason.clear();return world.position;
	}
	bool MoveOutdoorPoint(const Snapshot& source,WaterBodyComponent& candidate,OutdoorPointAddress address,const Scene::WorldPosition& position,std::string& reason){
		double* elevation=nullptr;auto* p=Point(candidate,address,elevation);if(!p){reason="Outdoor point no longer exists in this preset.";return false;}
		double c=0,s=0;if(!Frame(source,candidate,c,s,reason))return false;
		const auto waterline=Scene::ApplyWorldDelta(source.target.pose.position,{{},{0,candidate.boundary.waterlineMetres,0}});
		if(!waterline.Succeeded()){reason="Outdoor waterline is not canonical.";return false;}
		const auto local=Scene::LocalizeWorldPosition(position,waterline.position,2*Water::kMaximumWaterBoundaryCoordinateMetres);
		if(!local.Succeeded()){reason="Outdoor point exceeds the native local authoring range.";return false;}
		// Invert owner+body yaw. Ring Y stays at the authored waterline; a River
		// knot additionally owns elevation, so ordinary XYZ translation is valid.
		*p={c*local.offsetMetres.x-s*local.offsetMetres.z,s*local.offsetMetres.x+c*local.offsetMetres.z};
		if(elevation)*elevation=local.offsetMetres.y;
		return WaterBodyComponent::ValidateCompleteAuthored(candidate,reason);
	}
	bool OutdoorPointGesture::Begin(Snapshot source,OutdoorPointAddress point,std::string& reason){
		Cancel();if(!source.target.identity.sceneGeneration||!source.target.identity.objectGeneration||!source.target.componentGeneration||source.target.identity.objectId==EMPTY_UUID||source.authored.preset==Water::WaterPreset::Pool||!WaterBodyComponent::ValidateCompleteAuthored(source.authored,reason)||!ResolveOutdoorPoint(source,source.authored,point,reason)){if(reason.empty())reason="Outdoor point requires an exact native authored target.";return false;}
		baseline=std::move(source);draft=baseline->authored;address=point;return true;
	}
	bool OutdoorPointGesture::IsCurrent(const Snapshot& current) const noexcept {return baseline&&baseline->target==current.target&&SameAuthored(baseline->authored,current.authored);}
	bool OutdoorPointGesture::Update(const Snapshot& current,const Scene::WorldPosition& position,std::string& reason){
		if(!IsCurrent(current)){Cancel();reason="Outdoor gesture became stale; accepted authoring retained.";return false;}
		auto candidate=*draft;if(!MoveOutdoorPoint(*baseline,candidate,address,position,reason)){Cancel();return false;}draft=std::move(candidate);return true;
	}
	std::optional<Edit> OutdoorPointGesture::Finish(const Snapshot& current,std::string id,std::string& reason){
		if(!IsCurrent(current)||!draft){Cancel();reason="Outdoor gesture changed before release.";return {};}
		auto edit=BuildOutdoorEdit(*baseline,*draft,std::move(id),"Edit Outdoor Water Point",reason);Cancel();return edit;
	}
	std::optional<Scene::WorldPosition> OutdoorPointGesture::Point(std::string& reason) const {return baseline&&draft?ResolveOutdoorPoint(*baseline,*draft,address,reason):std::nullopt;}
	void OutdoorPointGesture::Cancel() noexcept {baseline.reset();draft.reset();}
}
