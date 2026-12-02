// Typed copied Inspector support. Provider qualification is deliberately not
// inferred from authored flags, a Physics snapshot, or a successful scene edit.
#pragma once
#include "Components/WaterInteractionComponent.h"
#include "Components/WaterSourceComponent.h"
#include "Scene/SceneMutationQueue.h"
#include <array>
#include <optional>
class ObjectManager;
namespace TerraEngine::Editor::WaterControlAuthoring
{
	enum class Kind { Interaction,Source };
	struct Target { UUID objectId=EMPTY_UUID;std::uint64_t scene=0,object=0,component=0;Kind kind=Kind::Interaction;bool operator==(const Target&)const=default; };
	template<class T>struct Snapshot {Target target;Scene::TransactionReadSet observations;T authored;std::optional<Scene::WorldPose> pose;};
	using InteractionSnapshot=Snapshot<WaterInteractionComponent>;
	using SourceSnapshot=Snapshot<WaterSourceComponent>;
	struct Edit {Scene::Transaction transaction;Target target;};
	const char* ComponentName(Kind) noexcept;
	bool HasExactNativeGuard(Kind);
	std::optional<InteractionSnapshot> CaptureInteraction(ObjectManager&,UUID,std::string& reason);
	std::optional<SourceSnapshot> CaptureSource(ObjectManager&,UUID,std::string& reason);
	std::optional<Edit> BuildEdit(const InteractionSnapshot&,const WaterInteractionComponent&,std::string id,std::string& reason);
	std::optional<Edit> BuildEdit(const SourceSnapshot&,const WaterSourceComponent&,std::string id,std::string& reason);
	std::optional<Edit> BuildMembership(ObjectManager&,UUID,Kind,bool add,std::string id,std::string& reason);
	bool DrawFields(WaterInteractionComponent&);
	bool DrawFields(WaterSourceComponent&);
	const char* RuntimeStatus(const WaterInteractionComponent&,bool hasAuthoredRigidBody) noexcept;
	const char* RuntimeStatus(const WaterSourceComponent&,bool hasAuthoredRigidBody) noexcept;
	class Pending
	{
	public:
		bool IsPending(const Target&) const noexcept;
		bool Enqueue(Edit,Scene::SceneMutationQueue&,std::string& reason);
		std::optional<Target> Observe(const Scene::EditorTransactionCompletion&);
		void RetireScene(std::uint64_t) noexcept;
		const std::string* Message(const Target&) const noexcept;
		void ClearMessage(const Target&) noexcept;
	private:
		struct Row {std::string id;Target target;};std::array<std::optional<Row>,8> rows;
		std::optional<Target> messageTarget;std::string message;
	};
}
