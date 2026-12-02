#include "WaterAuthoringHandles.h"
#include <cmath>
#include <utility>

namespace TerraEngine::Editor::WaterAuthoring
{
	namespace
	{
		bool Qualified(const Snapshot& source) noexcept
		{
			const bool identity = source.target.identity.objectId != EMPTY_UUID && source.target.identity.sceneGeneration != 0
				&& source.target.identity.objectGeneration != 0 && source.target.componentGeneration != 0
				&& source.observations.sceneGeneration == source.target.identity.sceneGeneration;
			if(!identity) return false;
			for(const auto& row : source.observations.objects)
				if(row.objectId == source.target.identity.objectId && row.lifetimeGeneration == source.target.identity.objectGeneration
					&& row.componentGeneration == source.target.componentGeneration && row.transformRevision == source.target.pose.transformRevision)
					return true;
			return false;
		}
		std::shared_ptr<const Water::WaterPreparedBoundary> PreparePreview(const Snapshot& source,
			const WaterBodyComponent& candidate, std::string& reason)
		{
			if(candidate.preset != Water::WaterPreset::Pool) { reason = "Pool preview requires Pool authoring."; return {}; }
			// Mirrors the current native body's supported flat unit-scale pose.
			// Before promotion, extract this pose policy with WaterSystem so a later
			// transform capability change cannot make the draft disagree with native.
			const auto up = source.target.pose.rotation * glm::vec3(0, 1, 0);
			const auto forward = source.target.pose.rotation * glm::vec3(0, 0, 1);
			if(!std::isfinite(up.x) || !std::isfinite(up.y) || !std::isfinite(up.z)
				|| glm::length(up - glm::vec3(0, 1, 0)) > 0.00001f
				|| !std::isfinite(forward.x) || !std::isfinite(forward.y) || !std::isfinite(forward.z)
				|| !std::isfinite(source.target.pose.scale.x) || !std::isfinite(source.target.pose.scale.y)
				|| !std::isfinite(source.target.pose.scale.z)
				|| glm::length(source.target.pose.scale - glm::vec3(1)) > 0.00001f)
			{
				reason = "Pool handles require a flat, unit-scale owner transform.";
				return {};
			}
			auto input = candidate.boundary;
			input.yawRadians += std::atan2(double(forward.x), double(forward.z));
			const auto prepared = Water::PrepareWaterBoundary(input, source.target.pose.position);
			if(!prepared.Succeeded())
			{
				reason = "Pool preview rejected (geometry reason " + std::to_string(static_cast<unsigned>(prepared.reason))
					+ ", ring " + std::to_string(prepared.offendingRing) + ", edge " + std::to_string(prepared.offendingEdge) + ").";
				return {};
			}
			return prepared.boundary;
		}
		bool SameCurrent(const Snapshot& baseline, const Snapshot& current) noexcept
		{
			// Global Water type revision is deliberately excluded: editing another
			// body must not invalidate this body's exact unchanged authored snapshot.
			return baseline.target == current.target && SameAuthored(baseline.authored, current.authored);
		}
	}
	bool Target::operator==(const Target& other) const
	{
		return identity.objectId == other.identity.objectId && identity.sceneGeneration == other.identity.sceneGeneration
			&& identity.objectGeneration == other.identity.objectGeneration && componentGeneration == other.componentGeneration
			&& pose.transformRevision == other.pose.transformRevision && pose.coordinateFrameRevision == other.pose.coordinateFrameRevision;
	}
	bool SameAuthored(const WaterBodyComponent& a, const WaterBodyComponent& b) noexcept
	{
		// The central authored matcher evolves with the component schema, so new
		// appearance fields cannot silently escape the same-body stale guard.
		return WaterBodyComponent::MatchesAuthoredValues(a, b);
	}
	std::optional<Creation> BuildPoolCreation(const CreateContext& context, std::string id, std::string& reason)
	{
		if(id.empty() || context.observations.sceneGeneration == 0
			|| (context.parent && *context.parent == EMPTY_UUID) || (context.prefabEditing && !context.parent))
		{
			reason = "Pool creation requires a current scene and an existing prefab parent when editing a prefab.";
			return {};
		}
		if(context.parent)
		{
			bool observed = false;
			for(const auto& row : context.observations.objects)
				observed |= row.objectId == *context.parent && row.lifetimeGeneration != 0;
			if(!observed) { reason = "Pool parent has no retained lifetime observation."; return {}; }
		}
		Scene::TransactionalMutationBuilder builder(std::move(id), Scene::TransactionOrigin::Editor, "CreateWaterPool");
		// A placed prefab child is created privately as a root, positioned, then
		// reparented with keep-world inside this same protected transaction. The
		// existing coordinator already admits canonical placement of a new root.
		builder.SetUndoGroup("Create Water Pool").CreateObject(1, "Pool", !context.placement && context.parent ? Scene::ExistingObject(*context.parent) : Scene::TransactionObjectRef{});
		if(context.placement) {
			Scene::TransactionWriteOperation place;
			place.kind = Scene::TransactionWriteKind::SetWorldTransform;
			place.target = Scene::LocalObject(1);
			place.worldPose = *context.placement;
			auto transaction = builder.Build();
			transaction.writeSet.operations.push_back(std::move(place));
			if(context.parent) {
				Scene::TransactionalMutationBuilder parent("pool-parent", Scene::TransactionOrigin::Editor);
				parent.ReparentObject(Scene::LocalObject(1), Scene::ExistingObject(*context.parent), true);
				transaction.writeSet.operations.push_back(parent.Build().writeSet.operations.front());
			}
			Scene::TransactionWriteOperation add;
			add.kind = Scene::TransactionWriteKind::AddComponent;
			add.target = Scene::LocalObject(1);
			add.componentName = std::string(WaterBodyComponent::kComponentName);
			transaction.writeSet.operations.push_back(std::move(add));
			transaction.readSet = context.observations;
			reason.clear();
			return Creation{std::move(transaction), 1};
		}
		builder.AddComponent(Scene::LocalObject(1), std::string(WaterBodyComponent::kComponentName));
		auto transaction = builder.Build();
		transaction.readSet = context.observations;
		reason.clear();
		return Creation{std::move(transaction), 1};
	}
	std::optional<Edit> BuildPoolEdit(const Snapshot& source, const WaterBodyComponent& candidate,
		std::string id, std::string label, std::string& reason)
	{
		if(!Qualified(source) || id.empty() || source.authored.preset != Water::WaterPreset::Pool || candidate.preset != Water::WaterPreset::Pool)
		{
			reason = "Pool edit requires an exact current Pool target."; return {};
		}
		if(!WaterBodyComponent::ValidateCompleteAuthored(candidate, reason)) return {};
		if(SameAuthored(source.authored, candidate)) { reason.clear(); return {}; }
		Scene::TransactionalMutationBuilder builder(std::move(id), Scene::TransactionOrigin::Editor, "EditWaterPool");
		builder.SetUndoGroup(std::move(label));
		builder.ExpectAuthoredComponentValue({source.target.identity.objectId,
			source.target.identity.sceneGeneration, source.target.identity.objectGeneration,
			source.target.componentGeneration, std::string(WaterBodyComponent::kComponentName),
			std::make_shared<TypedPreparedComponentValue<WaterBodyComponent>>(source.authored)});
		const auto object = source.target.identity.objectId;
		const auto component = std::string(WaterBodyComponent::kComponentName);
		if(!Water::SameWaterAuthoredWaves(source.authored.waves,candidate.waves))builder.UpdateComponentProperty(object,component,"waves",Reflection::Variant{candidate.waves});
		// Aggregate boundary preserves cutouts and changed fields together; the
		// native complete-candidate hook runs before the protected journal opens.
		builder.UpdateComponentProperty(object, component, "boundary", Reflection::Variant{candidate.boundary});
		if(source.authored.active != candidate.active) builder.UpdateComponentProperty(object, component, "active", Reflection::Variant{candidate.active});
		if(source.authored.priority != candidate.priority) builder.UpdateComponentProperty(object, component, "priority", Reflection::Variant{candidate.priority});
		if(source.authored.quality!=candidate.quality)builder.UpdateComponentProperty(object,component,"quality",Reflection::Variant{candidate.quality});
		if(source.authored.appearance.surfaceColorLinear != candidate.appearance.surfaceColorLinear) builder.UpdateComponentProperty(object, component, "surfaceColorLinear", Reflection::Variant{candidate.appearance.surfaceColorLinear});
		if(source.authored.appearance.surfaceOpacity != candidate.appearance.surfaceOpacity) builder.UpdateComponentProperty(object, component, "surfaceOpacity", Reflection::Variant{candidate.appearance.surfaceOpacity});
		if(source.authored.appearance.absorptionPerMetre != candidate.appearance.absorptionPerMetre) builder.UpdateComponentProperty(object, component, "absorptionPerMetre", Reflection::Variant{candidate.appearance.absorptionPerMetre});
		if(source.authored.appearance.indexOfRefraction != candidate.appearance.indexOfRefraction) builder.UpdateComponentProperty(object, component, "indexOfRefraction", Reflection::Variant{candidate.appearance.indexOfRefraction});
		if(source.authored.appearance.smoothness != candidate.appearance.smoothness) builder.UpdateComponentProperty(object, component, "smoothness", Reflection::Variant{candidate.appearance.smoothness});
		if(source.authored.appearance.reflectionStrength != candidate.appearance.reflectionStrength) builder.UpdateComponentProperty(object, component, "reflectionStrength", Reflection::Variant{candidate.appearance.reflectionStrength});
		if(source.authored.appearance.refractionStrength != candidate.appearance.refractionStrength) builder.UpdateComponentProperty(object, component, "refractionStrength", Reflection::Variant{candidate.appearance.refractionStrength});
		if(source.authored.appearance.causticsStrength != candidate.appearance.causticsStrength) builder.UpdateComponentProperty(object, component, "causticsStrength", Reflection::Variant{candidate.appearance.causticsStrength});
		if(source.authored.appearance.underwaterColorLinear != candidate.appearance.underwaterColorLinear) builder.UpdateComponentProperty(object, component, "underwaterColorLinear", Reflection::Variant{candidate.appearance.underwaterColorLinear});
		if(source.authored.appearance.visibilityMetres != candidate.appearance.visibilityMetres) builder.UpdateComponentProperty(object, component, "visibilityMetres", Reflection::Variant{candidate.appearance.visibilityMetres});
		auto transaction = builder.Build();
		auto conditions = std::move(transaction.readSet.componentValues);
		transaction.readSet = source.observations;
		transaction.readSet.componentValues.insert(transaction.readSet.componentValues.end(), conditions.begin(), conditions.end());
		reason.clear();
		return Edit{std::move(transaction), {source.target, source.authored}};
	}
	bool Gesture::Begin(Snapshot source, std::string& reason)
	{
		Cancel();
		if(!Qualified(source) || source.authored.preset != Water::WaterPreset::Pool) { reason = "Pool gesture target is unavailable."; return false; }
		auto prepared = PreparePreview(source, source.authored, reason);
		if(!prepared) return false;
		draft = source.authored; baseline = std::move(source); preview = std::move(prepared); changed = false;
		return true;
	}
	bool Gesture::Update(const Snapshot& current, const WaterBodyComponent& candidate, std::string& reason)
	{
		if(!baseline || !SameCurrent(*baseline, current)) { Cancel(); reason = "Pool gesture became stale; showing committed authoring."; return false; }
		auto prepared = PreparePreview(current, candidate, reason);
		if(!prepared) { Cancel(); return false; }
		draft = candidate; preview = std::move(prepared); changed = !SameAuthored(baseline->authored, candidate);
		return true;
	}
	std::optional<Edit> Gesture::Finish(const Snapshot& current, std::string id, std::string& reason)
	{
		if(!baseline || !draft || !changed) { Cancel(); reason.clear(); return {}; }
		if(!SameCurrent(*baseline, current)) { Cancel(); reason = "Pool gesture changed before release; no edit queued."; return {}; }
		auto result = BuildPoolEdit(*baseline, *draft, std::move(id), "Edit Water Pool Shape", reason);
		Cancel(); // A second release cannot enqueue a duplicate undo entry.
		return result;
	}
	bool Gesture::IsCurrent(const Snapshot& current) const noexcept { return baseline && SameCurrent(*baseline,current); }
	void Gesture::Cancel() noexcept { baseline.reset(); draft.reset(); preview.reset(); changed = false; }
	const WaterBodyComponent* Gesture::Draft() const noexcept { return draft ? &*draft : nullptr; }
	std::shared_ptr<const Water::WaterPreparedBoundary> Gesture::Preview() const noexcept { return preview; }
	std::optional<UUID> ResolveCreatedSelection(const PendingSelection& pending, const Scene::TransactionResult& receipt,
		std::uint64_t scene, std::uint64_t selection)
	{
		if(receipt.transactionId != pending.transactionId || receipt.status != Scene::TransactionStatus::Committed
			|| scene != pending.sceneGeneration || selection != pending.selectionVersion) return {};
		const auto created = receipt.createdObjects.find(pending.localObjectId);
		if(created == receipt.createdObjects.end() || created->second == EMPTY_UUID) return {};
		return created->second;
	}
}
