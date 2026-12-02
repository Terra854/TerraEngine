// Draft-only operators: no ImGui, live ECS pointer, mutation, selection or undo.
// The protected editor adapter captures context and later admits the result.
#pragma once
#include "Components/WaterBodyComponent.h"
#include "Scene/TransactionalMutation.h"
#include "Water/WaterBoundary.h"
#include <optional>
#include <string>

namespace TerraEngine::Editor::WaterAuthoring
{
	struct Target
	{
		Water::WaterBodyIdentity identity;
		std::uint64_t componentGeneration = 0;
		Scene::WorldPose pose;
		bool operator==(const Target& other) const;
	};
	struct Snapshot
	{
		Target target;
		Scene::TransactionReadSet observations;
		WaterBodyComponent authored;
	};
	// This exact baseline is also retained in the transaction read conditions.
	// The duplicate copied value supports detached UI diagnostics only.
	struct ExpectedAuthored
	{
		Target target;
		WaterBodyComponent authored;
	};
	struct Edit
	{
		Scene::Transaction transaction;
		ExpectedAuthored expected;
	};
	struct Creation
	{
		Scene::Transaction transaction;
		std::int32_t localObjectId = 1;
	};
	struct CreateContext
	{
		Scene::TransactionReadSet observations;
		std::optional<UUID> parent;
		bool prefabEditing = false;
		std::optional<Scene::WorldPose> placement;
	};
	// An exact same-body authored comparison is linear in vertices.
	// It never triangulates and never rejects an independent body's edit.
	bool SameAuthored(const WaterBodyComponent&, const WaterBodyComponent&) noexcept;
	std::optional<Creation> BuildPoolCreation(const CreateContext&, std::string transactionId, std::string& reason);
	std::optional<Edit> BuildPoolEdit(const Snapshot&, const WaterBodyComponent& candidate,
		std::string transactionId, std::string label, std::string& reason);

	class Gesture
	{
	public:
		// Begin from a protected copied snapshot; selection/pick has no ownership here.
		bool Begin(Snapshot source, std::string& reason);
		bool Update(const Snapshot& current, const WaterBodyComponent& candidate, std::string& reason);
		std::optional<Edit> Finish(const Snapshot& current, std::string transactionId, std::string& reason);
		bool IsCurrent(const Snapshot&) const noexcept;
		void Cancel() noexcept;
		const WaterBodyComponent* Draft() const noexcept;
		std::shared_ptr<const Water::WaterPreparedBoundary> Preview() const noexcept;
	private:
		std::optional<Snapshot> baseline;
		std::optional<WaterBodyComponent> draft;
		std::shared_ptr<const Water::WaterPreparedBoundary> preview;
		bool changed = false;
	};

	struct PendingSelection
	{
		std::string transactionId;
		std::int32_t localObjectId = 1;
		std::uint64_t sceneGeneration = 0;
		std::uint64_t selectionVersion = 0;
	};
	// The sole editor receipt owner calls this after history settlement. It does
	// not drain a second receipt stream or mutate selection on queue admission.
	std::optional<UUID> ResolveCreatedSelection(const PendingSelection&, const Scene::TransactionResult&,
		std::uint64_t sceneGeneration, std::uint64_t selectionVersion);
}
