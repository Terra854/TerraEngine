// Canonical, detached outdoor point gestures. No renderer or live ECS is owned.
#pragma once
#include "WaterOutdoorAuthoringControls.h"
namespace TerraEngine::Editor::WaterAuthoring
{
	enum class OutdoorPointKind { LakeShoreline,LakeCutout,RiverKnot,OceanExclusion };
	struct OutdoorPointAddress { OutdoorPointKind kind=OutdoorPointKind::LakeShoreline;std::uint32_t ring=0,point=0;bool operator==(const OutdoorPointAddress&) const=default; };
	std::optional<Scene::WorldPosition> ResolveOutdoorPoint(const Snapshot&,const WaterBodyComponent&,OutdoorPointAddress,std::string& reason);
	bool MoveOutdoorPoint(const Snapshot&,WaterBodyComponent&,OutdoorPointAddress,const Scene::WorldPosition&,std::string& reason);
	class OutdoorPointGesture
	{
	public:
		bool Begin(Snapshot,OutdoorPointAddress,std::string& reason);
		bool Update(const Snapshot&,const Scene::WorldPosition&,std::string& reason);
		std::optional<Edit> Finish(const Snapshot&,std::string transactionId,std::string& reason);
		bool IsCurrent(const Snapshot&) const noexcept;
		void Cancel() noexcept;
		const WaterBodyComponent* Draft() const noexcept {return draft?&*draft:nullptr;}
		OutdoorPointAddress Address() const noexcept {return address;}
		std::optional<Scene::WorldPosition> Point(std::string& reason) const;
	private:
		std::optional<Snapshot> baseline;
		std::optional<WaterBodyComponent> draft;
		OutdoorPointAddress address{};
	};
}
