// TransactionalMutation.cpp - validation and protected commit for scene STM.

#include "TransactionalMutation.h"
#include "Scene/TransactionCommitOutcome.h"

#include "Components/Transform.h"
#include "Components/AudioSourceComponent.h"
#include "Components/CameraComponent.h"
#include "Components/WaterBodyComponent.h"
#include "Components/WaterInteractionComponent.h"
#include "Components/WaterSourceComponent.h"
#include "Components/ScriptComponent.h"
#include "Components/AnimatorComponent.h"
#include "Components/NavigationAgentComponent.h"
#include "Components/CharacterLocomotionComponent.h"
#include "Core/Object/Component.h"
#include "Core/Object/Object.h"
#include "Core/Object/ObjectManager.h"
#include "Scene/Serializer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <sstream>
#include <unordered_set>

namespace TerraEngine::Scene {
	namespace {
		using Clock = std::chrono::steady_clock;

		// History/rollback supplies an exact pair; ordinary typed publications
		// derive the local pose against the current protected hierarchy instead.
		WorldCoordinateError PublishTransformPose(ObjectManager& objects, const Object& target,
			const WorldPose& pose, const std::optional<ParentRelativePose>& restoredRelative)
		{
			return restoredRelative ? objects.RestoreTransformPose(target, pose, *restoredRelative)
				: objects.SetCanonicalWorldPose(target, pose);
		}

		void ObserveTransformAncestry(TransactionalMutationBuilder& builder, ObjectManager& objects, TerraEngine::UUID objectId)
		{
			// World-to-local conversion reads the full parent chain. Observing only
			// the direct parent would miss a grandparent move between prepare/flush.
			for (auto object = objects.getObject(objectId); object; object = objects.getParent(*object))
				builder.ObserveObject(objects, objects.getUUID(*object));
		}

		std::uint64_t ElapsedNs(Clock::time_point start)
		{
			return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
		}

		std::optional<Object> ResolveRef(ObjectManager& objects, const TransactionObjectRef& ref, const std::unordered_map<std::int32_t, TerraEngine::UUID>& localObjects)
		{
			TerraEngine::UUID objectId = ref.objectId;
			if (ref.UsesLocalObject())
			{
				const auto local = localObjects.find(ref.localObjectId);
				if (local == localObjects.end())
				{
					return std::nullopt;
				}
				objectId = local->second;
			}
			if (objectId == TerraEngine::EMPTY_UUID)
			{
				return std::nullopt;
			}
			return objects.getObject(objectId);
		}

		void AddConflict(
			TransactionResult& result,
			TransactionConflictReason reason,
			TerraEngine::UUID target,
			std::size_t operationIndex,
			std::string message,
			std::uint64_t expected = 0,
			std::uint64_t actual = 0,
			std::string component = {},
			std::string property = {},
			TransactionWriteKind writeKind = TransactionWriteKind::CreateObject)
		{
			if (result.conflicts.size() >= 128)
			{
				return;
			}
			result.conflicts.push_back(TransactionConflictRecord{
				reason,
				target,
				std::move(component),
				std::move(property),
				writeKind,
				expected,
				actual,
				operationIndex,
				std::move(message)
			});
		}

		bool RequiresExistingTarget(TransactionWriteKind kind)
		{
			return kind != TransactionWriteKind::CreateObject
				&& kind != TransactionWriteKind::RestoreObjectSnapshot;
		}

		std::optional<TerraEngine::UUID> SnapshotObjectId(const nlohmann::json& snapshot)
		{
			if (!snapshot.is_object() || !snapshot.contains("uuid") || !snapshot["uuid"].is_string())
			{
				return std::nullopt;
			}
			return TerraEngine::ParseUUID(snapshot["uuid"].get<std::string>());
		}

		std::string MakeObjectRefKey(const TransactionObjectRef& ref);

		bool ValidateSnapshotTree(ObjectManager& objects, const nlohmann::json& snapshot,
			std::unordered_set<TerraEngine::UUID>& reservedIds, std::size_t maximumNodes,
			const std::unordered_set<std::string>& deletedTargets)
		{
			// Identity preflight is iterative and bounded before typed decoding.
			if (maximumNodes == 0U) return false;
			std::vector<const nlohmann::json*> pending{&snapshot};
			std::size_t visited = 0U;
			while (!pending.empty()) {
				const auto& node = *pending.back(); pending.pop_back(); ++visited;
				const auto objectId = SnapshotObjectId(node);
				if (!objectId || *objectId == TerraEngine::EMPTY_UUID
					|| !reservedIds.insert(*objectId).second
					|| (objects.getObject(*objectId) && !deletedTargets.contains(MakeObjectRefKey(ExistingObject(*objectId))))) return false;
				if (node.contains("name") && !node["name"].is_string()) return false;
				if (node.contains("components") && !node["components"].is_object()) return false;
				if (!node.contains("children")) continue;
				const auto& children = node["children"];
				if (!children.is_array() || children.size() > maximumNodes - visited - pending.size()) return false;
				for (const auto& child : children) pending.push_back(&child);
			}
			return true;
		}

		bool IsComponentWrite(TransactionWriteKind kind)
		{
			return kind == TransactionWriteKind::AddComponent
				|| kind == TransactionWriteKind::RemoveComponent
				|| kind == TransactionWriteKind::UpdateComponentProperty;
		}

		bool IsSpatialWrite(TransactionWriteKind kind)
		{
			return kind == TransactionWriteKind::SetWorldTransform
				|| kind == TransactionWriteKind::TranslateWorld
				|| kind == TransactionWriteKind::ChangeSimulationFrame;
		}


		bool SameObjectRef(const TransactionObjectRef& left, const TransactionObjectRef& right)
		{
			return left.objectId == right.objectId && left.localObjectId == right.localObjectId;
		}

		bool HasObjectRef(const TransactionObjectRef& ref)
		{
			return ref.UsesLocalObject() || ref.objectId != TerraEngine::EMPTY_UUID;
		}

		std::string MakeObjectRefKey(const TransactionObjectRef& ref)
		{
			return ref.UsesLocalObject()
				? "local:" + std::to_string(ref.localObjectId)
				: "uuid:" + TerraEngine::ToHexString(ref.objectId);
		}

		bool CanCoalesceWrite(const TransactionWriteOperation& operation)
		{
			switch (operation.kind)
			{
			case TransactionWriteKind::SetName:
			case TransactionWriteKind::SetTag:
			case TransactionWriteKind::SetLayer:
			case TransactionWriteKind::SetActive:
			case TransactionWriteKind::SetStatic:
			case TransactionWriteKind::UpdateComponentProperty:
				return true;
			default:
				return false;
			}
		}

		bool ReplacesEarlierWrite(const TransactionWriteOperation& earlier, const TransactionWriteOperation& later)
		{
			if (!CanCoalesceWrite(earlier) || earlier.kind != later.kind || !SameObjectRef(earlier.target, later.target))
			{
				return false;
			}
			if (earlier.kind == TransactionWriteKind::UpdateComponentProperty)
			{
				return earlier.componentName == later.componentName && earlier.propertyName == later.propertyName;
			}
			return true;
		}

		std::string MakeCoalescingKey(const TransactionWriteOperation& operation)
		{
			std::ostringstream stream;
			stream << static_cast<int>(operation.kind)
				<< "|uuid=" << TerraEngine::ToHexString(operation.target.objectId)
				<< "|local=" << operation.target.localObjectId;
			if (operation.kind == TransactionWriteKind::UpdateComponentProperty)
			{
				stream << "|component=" << operation.componentName
					<< "|property=" << operation.propertyName;
			}
			return stream.str();
		}

		Transaction NormalizeTransaction(Transaction transaction)
		{
			// Keep structural operations in source order, but collapse repeated
			// same-target scalar/property writes so worker batches do not spend
			// commit time applying values that are immediately overwritten. The
			// reverse scan is O(n) on average, which matters for script/editor
			// batches that may submit thousands of property writes in one frame.
			std::vector<TransactionWriteOperation> reversed;
			reversed.reserve(transaction.writeSet.operations.size());
			std::unordered_set<std::string> seenCoalescedWrites;
			for (auto operation = transaction.writeSet.operations.rbegin(); operation != transaction.writeSet.operations.rend(); ++operation)
			{
				if (CanCoalesceWrite(*operation))
				{
					const std::string key = MakeCoalescingKey(*operation);
					if (!seenCoalescedWrites.insert(key).second)
					{
						continue;
					}
				}
				reversed.push_back(std::move(*operation));
			}
			std::reverse(reversed.begin(), reversed.end());
			std::vector<TransactionWriteOperation> normalized = std::move(reversed);
			transaction.writeSet.operations = std::move(normalized);
			return transaction;
		}

		bool ValidateComponentPayload(const TransactionWriteOperation& operation)
		{
			if (!IsComponentWrite(operation.kind))
			{
				return true;
			}
			if (operation.componentName.empty())
			{
				return false;
			}
			if (operation.kind == TransactionWriteKind::UpdateComponentProperty)
			{
				return !operation.propertyName.empty() && TerraEngine::Reflection::IsValid(operation.propertyValue);
			}
			return true;
		}

		// Preflight writes into a detached candidate, then validates the complete
		// authored profile after the batch. This preserves transactional atomicity
		// for related values such as capsule height and permitted step height.
		bool ApplyNavigationAgentProperty(NavigationAgentComponent& candidate,
			std::string_view propertyName, const Reflection::Variant& value)
		{
			auto assignDouble = [&value](double& destination) {
				if(!Reflection::IsType<double>(value)) return false;
				const double converted = Reflection::GetValue<double>(value);
				if(!std::isfinite(converted)) return false;
				destination = converted;
				return true;
			};
			if(propertyName == "radiusMetres") return assignDouble(candidate.radiusMetres);
			if(propertyName == "heightMetres") return assignDouble(candidate.heightMetres);
			if(propertyName == "stepHeightMetres") return assignDouble(candidate.stepHeightMetres);
			if(propertyName == "maxSlopeDegrees") return assignDouble(candidate.maxSlopeDegrees);
			if(propertyName == "clearanceMarginMetres") return assignDouble(candidate.clearanceMarginMetres);
			if(propertyName == "horizontalResolutionMetres") return assignDouble(candidate.horizontalResolutionMetres);
			if(propertyName == "verticalResolutionMetres") return assignDouble(candidate.verticalResolutionMetres);
			if(propertyName == "arrivalToleranceMetres") return assignDouble(candidate.arrivalToleranceMetres);
			if(propertyName == "targetDisplacementThresholdMetres") return assignDouble(candidate.targetDisplacementThresholdMetres);
			if(propertyName == "minimumReplanIntervalSeconds") return assignDouble(candidate.minimumReplanIntervalSeconds);
			if(propertyName == "excludedAreasMask") {
				if(!Reflection::IsType<std::uint32_t>(value)) return false;
				candidate.excludedAreasMask = Reflection::GetValue<std::uint32_t>(value);
				return true;
			}
			if(propertyName == "areaPenalties") {
				using Penalties = decltype(candidate.areaPenalties);
				if(!Reflection::IsType<Penalties>(value)) return false;
				candidate.areaPenalties = Reflection::GetValue<Penalties>(value);
				return true;
			}
			if(propertyName == "active") {
				if(!Reflection::IsType<bool>(value)) return false;
				candidate.active = Reflection::GetValue<bool>(value);
				return true;
			}
			return false;
		}

		// Stage every locomotion authoring write into a detached full candidate.
		// Several writes may temporarily violate a cross-field rule; validation
		// occurs only after the final operation in the transaction has been staged.
		bool ApplyLocomotionProperty(CharacterLocomotionComponent& candidate,
			std::string_view propertyName, const Reflection::Variant& value)
		{
			auto assignDouble = [&value](double& destination) {
				if(!Reflection::IsType<double>(value)) return false;
				const double converted = Reflection::GetValue<double>(value);
				if(!std::isfinite(converted)) return false;
				destination = converted;
				return true;
			};
			auto assignInteger = [&value](std::uint32_t& destination) {
				if(!Reflection::IsType<std::uint32_t>(value)) return false;
				destination = Reflection::GetValue<std::uint32_t>(value);
				return true;
			};
			auto assignString = [&value](std::string& destination) {
				if(!Reflection::IsType<std::string>(value)) return false;
				destination = Reflection::GetValue<std::string>(value);
				return true;
			};
			if(propertyName == "active") {
				if(!Reflection::IsType<bool>(value)) return false;
				candidate.active = Reflection::GetValue<bool>(value);
				return true;
			}
			if(propertyName == "controllerBinding") return assignInteger(candidate.controllerBinding);
			if(propertyName == "navigationBinding") return assignInteger(candidate.navigationBinding);
			if(propertyName == "animatorBinding") return assignInteger(candidate.animatorBinding);
			if(propertyName == "animatorObjectId") {
				if(!Reflection::IsType<TerraEngine::UUID>(value)) return false;
				candidate.animatorObjectId = Reflection::GetValue<TerraEngine::UUID>(value);
				return true;
			}
			if(propertyName == "maximumSpeed") return assignDouble(candidate.maximumSpeed);
			if(propertyName == "acceleration") return assignDouble(candidate.acceleration);
			if(propertyName == "braking") return assignDouble(candidate.braking);
			if(propertyName == "turnRate") return assignDouble(candidate.turnRate);
			if(propertyName == "facing") return assignInteger(candidate.facing);
			if(propertyName == "initialMotionMode") return assignInteger(candidate.initialMotionMode);
			if(propertyName == "speedParameter") return assignString(candidate.speedParameter);
			if(propertyName == "localDirectionXParameter") return assignString(candidate.localDirectionXParameter);
			if(propertyName == "localDirectionZParameter") return assignString(candidate.localDirectionZParameter);
			if(propertyName == "groundedParameter") return assignString(candidate.groundedParameter);
			if(propertyName == "movingParameter") return assignString(candidate.movingParameter);
			return false;
		}

		TransactionResult ValidateTransaction(ObjectManager& objects, const Transaction& transaction)
		{
			TransactionResult result;
			result.transactionId = transaction.id;
			result.status = TransactionStatus::PreflightAccepted;

			if (transaction.canceled)
			{
				result.status = TransactionStatus::Canceled;
				AddConflict(result, TransactionConflictReason::Canceled, TerraEngine::EMPTY_UUID, 0, "Transaction was canceled before commit.");
				return result;
			}

			if (transaction.injectedFailureOperationIndex && transaction.origin != TransactionOrigin::Test)
			{
				result.status = TransactionStatus::Rejected;
				AddConflict(result, TransactionConflictReason::PolicyRejection, TerraEngine::EMPTY_UUID, *transaction.injectedFailureOperationIndex,
					"Commit fault injection is available only to test-origin transactions.");
				return result;
			}

			if (transaction.writeSet.operations.empty() && transaction.mode == TransactionMode::Commit)
			{
				result.status = TransactionStatus::Rejected;
				AddConflict(result, TransactionConflictReason::InvalidPayload, TerraEngine::EMPTY_UUID, 0, "Commit transaction contains no writes.");
				return result;
			}

			const std::size_t logicalWriteCount = LogicalWriteCount(transaction);
			if (logicalWriteCount > transaction.budget.maxWriteCount)
			{
				result.status = TransactionStatus::Rejected;
				result.rejectedWriteCount = logicalWriteCount;
				AddConflict(result, TransactionConflictReason::CommitBudgetRejection, TerraEngine::EMPTY_UUID, 0, "Transaction exceeds its configured write budget.", transaction.budget.maxWriteCount, logicalWriteCount);
				return result;
			}

			if (transaction.readSet.sceneGeneration != 0 && transaction.readSet.sceneGeneration != objects.GetSceneGeneration())
			{
				result.status = TransactionStatus::Conflicted;
				AddConflict(result, TransactionConflictReason::SceneUnloadedOrSwitched, TerraEngine::EMPTY_UUID, 0, "Scene lifetime changed after transaction preparation.", transaction.readSet.sceneGeneration, objects.GetSceneGeneration());
			}

			if (transaction.readSet.sceneRevision != 0 && transaction.readSet.sceneRevision != objects.GetHierarchyRevision())
			{
				result.status = TransactionStatus::Conflicted;
				AddConflict(result, TransactionConflictReason::HierarchyConflict, TerraEngine::EMPTY_UUID, 0, "Scene hierarchy revision changed after transaction preparation.", transaction.readSet.sceneRevision, objects.GetHierarchyRevision());
			}

			for (const TransactionObjectObservation& observation : transaction.readSet.objects)
			{
				const std::optional<Object> object = objects.getObject(observation.objectId);
				if (!object)
				{
					result.status = TransactionStatus::Conflicted;
					AddConflict(result, TransactionConflictReason::MissingTarget, observation.objectId, 0, "Observed object no longer exists.");
					continue;
				}
				const std::uint64_t lifetimeGeneration = objects.getObjectLifetimeGeneration(*object);
				if (observation.lifetimeGeneration != 0 && observation.lifetimeGeneration != lifetimeGeneration)
				{
					result.status = TransactionStatus::Conflicted;
					AddConflict(result, TransactionConflictReason::StaleObjectIdentity, observation.objectId, 0, "Observed object lifetime generation changed.", observation.lifetimeGeneration, lifetimeGeneration);
				}
				const std::uint64_t metadataGeneration = objects.getObjectMetadataGeneration(*object);
				if (observation.metadataGeneration != 0 && observation.metadataGeneration != metadataGeneration)
				{
					result.status = TransactionStatus::Conflicted;
					AddConflict(result, TransactionConflictReason::MetadataVersionMismatch, observation.objectId, 0, "Observed metadata revision changed.", observation.metadataGeneration, metadataGeneration);
				}
				const std::uint64_t componentGeneration = objects.getObjectComponentGeneration(*object);
				if (observation.componentGeneration != 0 && observation.componentGeneration != componentGeneration)
				{
					result.status = TransactionStatus::Conflicted;
					AddConflict(result, TransactionConflictReason::ComponentVersionMismatch, observation.objectId, 0, "Observed component revision changed.", observation.componentGeneration, componentGeneration);
				}
				if (observation.hierarchyRevision != 0 && observation.hierarchyRevision != objects.GetHierarchyRevision())
				{
					result.status = TransactionStatus::Conflicted;
					AddConflict(result, TransactionConflictReason::HierarchyConflict, observation.objectId, 0, "Observed hierarchy revision changed.", observation.hierarchyRevision, objects.GetHierarchyRevision());
				}
				const std::uint64_t transformRevision = objects.GetObjectTransformRevision(*object);
				if (observation.transformRevision != 0 && observation.transformRevision != transformRevision)
				{
					result.status = TransactionStatus::Conflicted;
					AddConflict(result, TransactionConflictReason::ComponentVersionMismatch, observation.objectId, 0, "Observed transform revision changed.", observation.transformRevision, transformRevision, std::string(Transform::kComponentName));
				}
				const std::optional<WorldPose> worldPose = objects.GetCanonicalWorldPose(*object);
				const std::uint64_t coordinateFrameRevision = worldPose ? worldPose->coordinateFrameRevision : 0U;
				if (observation.coordinateFrameRevision != 0U
					&& observation.coordinateFrameRevision != coordinateFrameRevision)
				{
					result.status = TransactionStatus::Conflicted;
					AddConflict(result, TransactionConflictReason::StaleSpatialPublication, observation.objectId, 0,
						"Observed canonical coordinate-frame revision changed.", observation.coordinateFrameRevision,
						coordinateFrameRevision, std::string(Transform::kComponentName));
				}

				const std::optional<Object> parent = objects.getParent(*object);
				const TerraEngine::UUID parentObjectId = parent ? objects.getUUID(*parent) : TerraEngine::EMPTY_UUID;
				if (observation.parentObjectId != parentObjectId)
				{
					result.status = TransactionStatus::Conflicted;
					AddConflict(result, TransactionConflictReason::HierarchyConflict, observation.objectId, 0, "Observed parent identity changed.");
				}
				if (parent)
				{
					const std::uint64_t parentLifetimeGeneration = objects.getObjectLifetimeGeneration(*parent);
					const std::uint64_t parentTransformRevision = objects.GetObjectTransformRevision(*parent);
					if (observation.parentLifetimeGeneration != 0 && observation.parentLifetimeGeneration != parentLifetimeGeneration)
					{
						result.status = TransactionStatus::Conflicted;
						AddConflict(result, TransactionConflictReason::StaleObjectIdentity, observation.objectId, 0, "Observed parent lifetime changed.", observation.parentLifetimeGeneration, parentLifetimeGeneration);
					}
					if (observation.parentTransformRevision != 0 && observation.parentTransformRevision != parentTransformRevision)
					{
						result.status = TransactionStatus::Conflicted;
						AddConflict(result, TransactionConflictReason::HierarchyConflict, observation.objectId, 0, "Observed parent transform revision changed.", observation.parentTransformRevision, parentTransformRevision);
					}
				}
			}

			// Expected-value rows are native typed read conditions, not setters. A
			// mismatch rejects before opening the journal; the second preflight
			// checks again after all detached candidate preparation has completed.
			if(transaction.readSet.componentValues.size() > transaction.budget.maxWriteCount) {
				result.status = TransactionStatus::Rejected;
				AddConflict(result, TransactionConflictReason::CommitBudgetRejection, TerraEngine::EMPTY_UUID, 0,
					"Authored read conditions exceed the configured transaction budget.");
				return result;
			}
			for(const auto& observation : transaction.readSet.componentValues) {
				if(observation.objectId == TerraEngine::EMPTY_UUID || observation.sceneGeneration == 0u
					|| observation.objectGeneration == 0u || observation.componentGeneration == 0u
					|| observation.componentName.empty() || !observation.expected) {
					result.status = TransactionStatus::Rejected;
					AddConflict(result, TransactionConflictReason::InvalidPayload, observation.objectId, 0,
						"Authored read condition requires a complete copied component baseline.");
					continue;
				}
				const auto object = objects.getObject(observation.objectId);
				if(objects.GetSceneGeneration() != observation.sceneGeneration || !object
					|| objects.getObjectLifetimeGeneration(*object) != observation.objectGeneration
					|| objects.getObjectComponentGeneration(*object) != observation.componentGeneration) {
					result.status = TransactionStatus::Conflicted;
					AddConflict(result, TransactionConflictReason::ComponentVersionMismatch, observation.objectId, 0,
						"Authored read condition belongs to a replaced scene, object or component attachment.",
						0, 0, observation.componentName);
					continue;
				}
				ComponentAccessFunctions access;
				{ std::lock_guard lock(ComponentAccessRegistryMutex());
					const auto found = ComponentAccessRegistry().find(observation.componentName);
					if(found != ComponentAccessRegistry().end()) access = found->second;
				}
				if(!access.entityHasComponent || !access.capturePrepared || !access.matchesPrepared) {
					result.status = TransactionStatus::Rejected;
					AddConflict(result, TransactionConflictReason::InvalidPayload, observation.objectId, 0,
						"Component does not support exact authored read conditions.", 0, 0, observation.componentName);
					continue;
				}
				// Release the access registry lock before acquiring a component lock.
				const auto current = access.entityHasComponent(objects.getRegistry(), object->EntityId())
					? access.capturePrepared(objects.getRegistry(), object->EntityId()) : nullptr;
				if(!current || !access.matchesPrepared(*observation.expected, *current)) {
					result.status = TransactionStatus::Conflicted;
					AddConflict(result, TransactionConflictReason::ComponentVersionMismatch, observation.objectId, 0,
						"Authored component values changed after the edit began.", 0, 0, observation.componentName);
				}
			}

			std::unordered_set<std::int32_t> localCreates;
			std::unordered_set<TerraEngine::UUID> snapshotRestoreIds;
			std::unordered_set<std::string> structurallyTouchedTargets;
			std::unordered_set<std::string> deletedTargets;
			// Retain only authored hierarchy edges. Deletion consults live children
			// and these edges, without cloning unrelated registry state.
			std::unordered_map<std::string, TransactionObjectRef> shadowParents;
			std::unordered_map<std::string, TransactionObjectRef> shadowReferences;
			auto existsInOrder = [&](const TransactionObjectRef& ref) {
				if (deletedTargets.contains(MakeObjectRefKey(ref))) return false;
				return ref.UsesLocalObject() ? localCreates.contains(ref.localObjectId)
					: snapshotRestoreIds.contains(ref.objectId) || objects.getObject(ref.objectId).has_value();
			};
			std::unordered_set<std::string> spatiallyTouchedTargets;
			std::unordered_map<std::string, bool> preparedComponentPresence;
			std::unordered_map<std::string, NavigationAgentComponent> preparedNavigationAgents;
			std::unordered_map<std::string, CharacterLocomotionComponent> preparedLocomotionComponents;
			std::unordered_set<TerraEngine::UUID> preparedAudioComponentTargets;
			for (const auto& write : transaction.writeSet.operations)
				if (IsComponentWrite(write.kind) && write.componentName == AudioSourceComponent::kComponentName)
					preparedAudioComponentTargets.insert(write.target.objectId);
			for (std::size_t index = 0; index < transaction.writeSet.operations.size(); ++index)
			{
				const TransactionWriteOperation& operation = transaction.writeSet.operations[index];
				if ((operation.kind != TransactionWriteKind::RestoreObjectSnapshot && HasObjectRef(operation.target) && deletedTargets.contains(MakeObjectRefKey(operation.target)))
					|| (HasObjectRef(operation.parent) && !existsInOrder(operation.parent))) {
					result.status = TransactionStatus::Conflicted;
					AddConflict(result, TransactionConflictReason::MissingTarget, operation.target.objectId, index,
						"Ordered target or parent was deleted or has not been created yet.", 0, 0, {}, {}, operation.kind);
					continue;
				}
				if (operation.kind == TransactionWriteKind::CreateObject)
				{
					if (operation.createdLocalObjectId == 0 || !localCreates.insert(operation.createdLocalObjectId).second)
					{
						result.status = TransactionStatus::Rejected;
						AddConflict(result, TransactionConflictReason::InvalidPayload, TerraEngine::EMPTY_UUID, index, "Created objects need unique nonzero transaction-local ids.", 0, 0, {}, {}, operation.kind);
					}
					// Only an earlier ordered deletion releases this exact stable identity.
					// Later writes must still use the new local reference, not the old lifetime.
					if (operation.createdStableObjectId != TerraEngine::EMPTY_UUID
						&& ((objects.getObject(operation.createdStableObjectId)
							&& !deletedTargets.contains(MakeObjectRefKey(ExistingObject(operation.createdStableObjectId))))
							|| !snapshotRestoreIds.insert(operation.createdStableObjectId).second)) {
						result.status = TransactionStatus::Rejected;
						AddConflict(result, TransactionConflictReason::InvalidPayload, operation.createdStableObjectId, index,
							"Reserved creation UUID already belongs to another ordered object.", 0, 0, {}, {}, operation.kind);
					}
					const auto createdRef = LocalObject(operation.createdLocalObjectId);
					shadowParents[MakeObjectRefKey(createdRef)] = operation.parent;
					shadowReferences[MakeObjectRefKey(createdRef)] = createdRef;
					if (operation.parent.UsesLocalObject() && !localCreates.contains(operation.parent.localObjectId))
					{
						result.status = TransactionStatus::Conflicted;
						AddConflict(result, TransactionConflictReason::MissingTarget, TerraEngine::EMPTY_UUID, index, "Created-object parent must refer to an earlier local object.", 0, 0, {}, {}, operation.kind);
					}
					else if (!operation.parent.UsesLocalObject() && operation.parent.objectId != TerraEngine::EMPTY_UUID && !existsInOrder(operation.parent))
					{
						result.status = TransactionStatus::Conflicted;
						AddConflict(result, TransactionConflictReason::MissingTarget, operation.parent.objectId, index, "Created-object parent no longer exists.", 0, 0, {}, {}, operation.kind);
					}
					continue;
				}
				if (operation.kind == TransactionWriteKind::RestoreObjectSnapshot)
				{
					const std::size_t maximumRestoreNodes = transaction.budget.maxWriteCount
						- std::min(transaction.budget.maxWriteCount, snapshotRestoreIds.size());
					const std::optional<TerraEngine::UUID> snapshotId = SnapshotObjectId(operation.serializedObject);
					const bool editorReplayOrigin = transaction.origin == TransactionOrigin::Editor
						|| transaction.origin == TransactionOrigin::Automation || transaction.origin == TransactionOrigin::Test;
					if (!editorReplayOrigin || operation.target.UsesLocalObject()
						|| !snapshotId || *snapshotId != operation.target.objectId
						|| !ValidateSnapshotTree(objects, operation.serializedObject, snapshotRestoreIds, maximumRestoreNodes, deletedTargets))
					{
						result.status = TransactionStatus::Rejected;
						AddConflict(result, TransactionConflictReason::InvalidPayload, operation.target.objectId, index,
							"Object snapshot replay needs a valid, collision-free serialized graph with the requested stable identity.",
							0, 0, {}, {}, operation.kind);
					}
					if (HasObjectRef(operation.parent) && !existsInOrder(operation.parent))
					{
						result.status = TransactionStatus::Conflicted;
						AddConflict(result, TransactionConflictReason::MissingTarget, operation.parent.objectId, index,
							"Object snapshot replay parent no longer exists.", 0, 0, {}, {}, operation.kind);
					}
					const PreparedObjectRestore prepared = Serializer::PrepareObjectRestore(operation.serializedObject, maximumRestoreNodes);
					if (!prepared.accepted || prepared.nodes.size() > transaction.budget.maxWriteCount) {
						result.status = TransactionStatus::Rejected;
						AddConflict(result, TransactionConflictReason::InvalidPayload, operation.target.objectId, index,
							prepared.accepted ? "Restore graph exceeds the preparation budget." : prepared.reason,
							0, 0, {}, {}, operation.kind);
					}
					for (const auto& node : prepared.nodes) {
						const auto nodeRef = ExistingObject(node.id);
						const auto keyId = MakeObjectRefKey(nodeRef);
						// A restore may replace only identities already deleted earlier in this batch.
						deletedTargets.erase(keyId);
						shadowReferences[keyId] = nodeRef;
						shadowParents[keyId] = node.parent ? ExistingObject(prepared.nodes[*node.parent].id) : operation.parent;
						const std::string key = MakeObjectRefKey(ExistingObject(node.id)) + "|component=";
						// A restored snapshot replaces the entire component set. Seed absent
						// components too, so later operations never consult deleted live storage.
						{
							std::lock_guard registryLock(ComponentAccessRegistryMutex());
							for (const auto& [name, access] : ComponentAccessRegistry()) {
								(void)access;
								preparedComponentPresence[key + name] = false;
							}
						}
						preparedComponentPresence[key + std::string(Transform::kComponentName)] = true;
						for (const auto& [name, value] : node.components) preparedComponentPresence[key + name] = true;
					}
					continue;
				}

				if (operation.kind == TransactionWriteKind::UpdateAudioSourceSettingsBatch)
				{
					// Every packet is bounded by actual field writes, not vector count.
					// Validate supplied lifetimes independently of optional generic reads.
					if (operation.audioSourceSettings.empty()) {
						result.status = TransactionStatus::Rejected;
						AddConflict(result, TransactionConflictReason::InvalidPayload, {}, index, "Audio settings batch is empty.", 0, 0, {}, {}, operation.kind);
					}
					std::unordered_set<TerraEngine::UUID> seen;
					for (const auto& update : operation.audioSourceSettings) {
						const auto& key = update.attachment;
						const auto target = objects.getObject(key.objectId);
						// Generic prepared setters retain full component candidates. Mixing
						// one with this typed packet could restore an unrelated earlier field.
						const bool overlapsPreparedComponent = preparedAudioComponentTargets.contains(key.objectId);
						if (!key.IsValid() || !seen.insert(key.objectId).second
							|| overlapsPreparedComponent
							|| (!update.volume && !update.pitch)
							|| (update.volume && !std::isfinite(*update.volume))
							|| (update.pitch && !std::isfinite(*update.pitch))) {
							result.status = TransactionStatus::Rejected;
							AddConflict(result, TransactionConflictReason::InvalidPayload, key.objectId, index, "Audio settings require unique valid attachments and finite nonempty fields.", 0, 0, "AudioSourceComponent", {}, operation.kind);
							continue;
						}
						if (key.sceneGeneration != objects.GetSceneGeneration()
							|| !target || deletedTargets.contains(MakeObjectRefKey(ExistingObject(key.objectId)))
							|| !objects.GetComponent<AudioSourceComponent>(*target)
							|| key.objectGeneration != objects.getObjectLifetimeGeneration(*target)
							|| key.componentGeneration != objects.getObjectComponentGeneration(*target)) {
							result.status = TransactionStatus::Conflicted;
							AddConflict(result, TransactionConflictReason::ComponentVersionMismatch, key.objectId, index, "Audio source attachment is missing or stale.", key.componentGeneration, target ? objects.getObjectComponentGeneration(*target) : 0U, "AudioSourceComponent", {}, operation.kind);
						}
					}
					continue;
				}
				if (operation.kind == TransactionWriteKind::UpdateTransformBatch)
				{
					if (operation.transformUpdates.empty())
					{
						result.status = TransactionStatus::Rejected;
						AddConflict(result, TransactionConflictReason::InvalidPayload, TerraEngine::EMPTY_UUID, index, "Transform publication batch contains no updates.", 0, 0, {}, {}, operation.kind);
						continue;
					}
					std::unordered_set<TerraEngine::UUID> batchTargets;
					batchTargets.reserve(operation.transformUpdates.size());
					for (const TransactionTransformUpdate& update : operation.transformUpdates)
					{
						if (update.objectId == TerraEngine::EMPTY_UUID || !batchTargets.insert(update.objectId).second)
						{
							result.status = TransactionStatus::Rejected;
							AddConflict(result, TransactionConflictReason::InvalidPayload, update.objectId, index, "Transform publication batch has an empty or duplicate target.", 0, 0, std::string(Transform::kComponentName), {}, operation.kind);
							continue;
						}
						const std::optional<Object> target = objects.getObject(update.objectId);
						if (deletedTargets.contains(MakeObjectRefKey(ExistingObject(update.objectId)))
							|| (!snapshotRestoreIds.contains(update.objectId) && (!target || !objects.GetComponent<Transform>(*target))))
						{
							result.status = TransactionStatus::Conflicted;
							AddConflict(result, TransactionConflictReason::MissingTarget, update.objectId, index, "Transform publication target no longer has a Transform component.", 0, 0, std::string(Transform::kComponentName), {}, operation.kind);
						}
					}
					continue;
				}
				if (IsSpatialWrite(operation.kind))
				{
					// Root creation already supplies a detached default Transform. Admit
					// its absolute pose without consulting an entity that does not exist
					// yet. Check current ordered hierarchy: an intervening reparent must
					// not admit unsupported local frame conversions.
					const auto orderedParent = shadowParents.find(MakeObjectRefKey(operation.target));
					const bool preparedLocalRoot = operation.kind == TransactionWriteKind::SetWorldTransform
						&& operation.target.UsesLocalObject() && existsInOrder(operation.target)
						&& orderedParent != shadowParents.end() && !HasObjectRef(orderedParent->second)
						&& std::any_of(transaction.writeSet.operations.begin(), transaction.writeSet.operations.begin() + index,
							[&](const auto& earlier) { return earlier.kind == TransactionWriteKind::CreateObject
								&& earlier.createdLocalObjectId == operation.target.localObjectId && !HasObjectRef(earlier.parent); });
					if (!preparedLocalRoot && (operation.target.UsesLocalObject() || operation.target.objectId == TerraEngine::EMPTY_UUID))
					{
						result.status = TransactionStatus::Rejected;
						AddConflict(result, TransactionConflictReason::InvalidPayload, operation.target.objectId, index,
							"Canonical spatial writes require an existing stable identity or an earlier live root creation with SetWorldTransform.", 0, 0, {}, {}, operation.kind);
						continue;
					}
					if (!spatiallyTouchedTargets.insert(MakeObjectRefKey(operation.target)).second)
					{
						result.status = TransactionStatus::Conflicted;
						AddConflict(result, TransactionConflictReason::PolicyRejection, operation.target.objectId, index,
							"A transaction cannot publish more than one canonical spatial write for an object.", 0, 0, {}, {}, operation.kind);
					}
					if (operation.kind == TransactionWriteKind::SetWorldTransform
						&& !NormalizeWorldPosition(operation.worldPose.position).Succeeded())
					{
						result.status = TransactionStatus::Rejected;
						AddConflict(result, TransactionConflictReason::InvalidCoordinate, operation.target.objectId, index,
							"SetWorldTransform contains a non-normalizable canonical position.", 0, 0, {}, {}, operation.kind);
					}
					if (operation.kind == TransactionWriteKind::TranslateWorld
						&& !NormalizeWorldDelta(operation.worldDelta).Succeeded())
					{
						result.status = TransactionStatus::Rejected;
						AddConflict(result, TransactionConflictReason::InvalidCoordinate, operation.target.objectId, index,
							"TranslateWorld contains a non-normalizable canonical delta.", 0, 0, {}, {}, operation.kind);
					}
					if (operation.kind == TransactionWriteKind::ChangeSimulationFrame
						&& (operation.sourceSimulationFrameGeneration == 0U
							|| operation.destinationSimulationFrameGeneration == 0U
							|| operation.sourceSimulationFrameGeneration == operation.destinationSimulationFrameGeneration))
					{
						result.status = TransactionStatus::Rejected;
						AddConflict(result, TransactionConflictReason::SimulationFrameConflict, operation.target.objectId, index,
							"Simulation-frame changes require distinct nonzero source and destination generations.",
							operation.sourceSimulationFrameGeneration, operation.destinationSimulationFrameGeneration, {}, {}, operation.kind);
					}
					continue;
				}

				if (operation.kind == TransactionWriteKind::PublishAnimationMutations)
				{
					if (operation.animationPublications.empty())
					{
						result.status = TransactionStatus::Rejected;
						AddConflict(result, TransactionConflictReason::InvalidPayload, TerraEngine::EMPTY_UUID, index, "Animation publication batch contains no typed records.", 0, 0, {}, {}, operation.kind);
						continue;
					}
					std::unordered_set<std::string> publicationTargets;
					for (const AnimationMutationPublication& publication : operation.animationPublications)
					{
						const std::string key = TerraEngine::ToHexString(publication.targetObjectId) + "|" + std::to_string(publication.animatorSlot);
						if (publication.targetObjectId == TerraEngine::EMPTY_UUID || publication.expectedComponentGeneration == 0U
							|| publication.animatorSlot == 0xffffffffU || publication.animatorGeneration == 0U
							|| publication.producerSequence == 0U || publication.commandCount == 0U
							|| !publicationTargets.insert(key).second)
						{
							result.status = TransactionStatus::Rejected;
							AddConflict(result, TransactionConflictReason::InvalidPayload, publication.targetObjectId, index, "Animation publication has an empty, stale-shaped, or duplicate typed record.", 0, 0, {}, {}, operation.kind);
							continue;
						}
						const std::optional<Object> target = objects.getObject(publication.targetObjectId);
						if (!target || objects.getObjectComponentGeneration(*target) != publication.expectedComponentGeneration)
						{
							result.status = TransactionStatus::Conflicted;
							AddConflict(result, TransactionConflictReason::ComponentVersionMismatch, publication.targetObjectId, index, "Animator component generation changed before typed publication.", publication.expectedComponentGeneration, target ? objects.getObjectComponentGeneration(*target) : 0U, {}, {}, operation.kind);
						}
						else if (objects.GetComponent<AnimatorComponent>(*target) == nullptr)
						{
							result.status = TransactionStatus::Conflicted;
							AddConflict(result, TransactionConflictReason::MissingTarget, publication.targetObjectId, index, "Animation publication target no longer has an AnimatorComponent.", 0U, 0U, std::string(AnimatorComponent::kComponentName), {}, operation.kind);
						}
					}
					continue;
				}

				if (operation.target.UsesLocalObject() && !localCreates.contains(operation.target.localObjectId))
				{
					result.status = TransactionStatus::Conflicted;
					AddConflict(result, TransactionConflictReason::MissingTarget, TerraEngine::EMPTY_UUID, index, "Write target refers to an undeclared or later local object.", 0, 0, operation.componentName, operation.propertyName, operation.kind);
					continue;
				}
				if (RequiresExistingTarget(operation.kind) && !operation.target.UsesLocalObject()
					&& !snapshotRestoreIds.contains(operation.target.objectId) && objects.getObject(operation.target.objectId) == std::nullopt)
				{
					result.status = TransactionStatus::Conflicted;
					AddConflict(result, TransactionConflictReason::MissingTarget, operation.target.objectId, index, "Write target no longer exists.", 0, 0, operation.componentName, operation.propertyName, operation.kind);
				}

				const std::string targetKey = MakeObjectRefKey(operation.target);
				if (deletedTargets.contains(targetKey))
				{
					result.status = TransactionStatus::Conflicted;
					AddConflict(result, TransactionConflictReason::PolicyRejection, operation.target.objectId, index, "A transaction cannot write an object after deleting it.", 0, 0, operation.componentName, operation.propertyName, operation.kind);
				}
				if (operation.kind == TransactionWriteKind::AddScriptBinding) {
					std::lock_guard lock(ComponentAccessRegistryMutex());
					const auto script = ComponentAccessRegistry().find(std::string(ScriptComponent::kComponentName));
					if (operation.stringValue.empty() || script == ComponentAccessRegistry().end() || !script->second.prepareDetachedScriptBinding) {
						result.status = TransactionStatus::Rejected;
						AddConflict(result, TransactionConflictReason::InvalidPayload, operation.target.objectId, index,
							"Script binding lacks a class name or safe authored preparation capability.", 0, 0, {}, {}, operation.kind);
					}
					preparedComponentPresence[targetKey + "|component=" + std::string(ScriptComponent::kComponentName)] = true;
					continue;
				}
				if (operation.kind == TransactionWriteKind::DeleteObject)
				{
					if (structurallyTouchedTargets.contains(targetKey) || !deletedTargets.insert(targetKey).second)
					{
						result.status = TransactionStatus::Conflicted;
						AddConflict(result, TransactionConflictReason::PolicyRejection, operation.target.objectId, index, "Object deletion conflicts with another structural write in the same transaction.", 0, 0, {}, {}, operation.kind);
					}
					structurallyTouchedTargets.insert(targetKey);
					// Deferred storage remains alive, but every current descendant is
					// logically deleted for the rest of this ordered transaction.
					std::vector<TransactionObjectRef> subtree{operation.target};
					std::unordered_set<std::string> visited;
					for (std::size_t childIndex = 0; childIndex < subtree.size(); ++childIndex) {
						const auto ref = subtree[childIndex];
						const auto key = MakeObjectRefKey(ref);
						if (!visited.insert(key).second) continue;
						deletedTargets.insert(key);
						if (!ref.UsesLocalObject()) if (const auto live = objects.getObject(ref.objectId)) {
							for (const Object& child : objects.getChildren(*live)) {
								const auto childRef = ExistingObject(objects.getUUID(child));
								const auto changed = shadowParents.find(MakeObjectRefKey(childRef));
								if (changed == shadowParents.end() || MakeObjectRefKey(changed->second) == key) subtree.push_back(childRef);
							}
						}
						for (const auto& [childKey, parentRef] : shadowParents) {
							if (MakeObjectRefKey(parentRef) == key && !visited.contains(childKey)) subtree.push_back(shadowReferences.at(childKey));
						}
					}
				}
				else if (operation.kind == TransactionWriteKind::ReparentObject)
				{
					const std::string structuralKey = targetKey + "|parent";
					if (!structurallyTouchedTargets.insert(structuralKey).second)
					{
						result.status = TransactionStatus::Conflicted;
						AddConflict(result, TransactionConflictReason::HierarchyConflict, operation.target.objectId, index, "Object is reparented more than once in one transaction.", 0, 0, {}, {}, operation.kind);
					}
					if (operation.parent.UsesLocalObject() && !localCreates.contains(operation.parent.localObjectId))
					{
						result.status = TransactionStatus::Conflicted;
						AddConflict(result, TransactionConflictReason::MissingTarget, TerraEngine::EMPTY_UUID, index, "Parent refers to an undeclared local object.", 0, 0, {}, {}, operation.kind);
					}
					else if (!operation.parent.UsesLocalObject() && operation.parent.objectId != TerraEngine::EMPTY_UUID && !existsInOrder(operation.parent))
					{
						result.status = TransactionStatus::Conflicted;
						AddConflict(result, TransactionConflictReason::MissingTarget, operation.parent.objectId, index, "Parent target no longer exists.", 0, 0, {}, {}, operation.kind);
					}
					shadowParents[targetKey] = operation.parent;
					shadowReferences[targetKey] = operation.target;
				}
				if (!ValidateComponentPayload(operation))
				{
					result.status = TransactionStatus::Rejected;
					AddConflict(result, TransactionConflictReason::InvalidPayload, operation.target.objectId, index, "Component write payload is incomplete.", 0, 0, operation.componentName, operation.propertyName, operation.kind);
				}
				if (IsComponentWrite(operation.kind))
				{
					std::lock_guard registryLock(ComponentAccessRegistryMutex());
					auto component = ComponentAccessRegistry().find(operation.componentName);
					if (component == ComponentAccessRegistry().end())
					{
						result.status = TransactionStatus::Rejected;
						AddConflict(result, TransactionConflictReason::InvalidPayload, operation.target.objectId, index, "Component type is not registered.", 0, 0, operation.componentName, operation.propertyName, operation.kind);
						continue;
					}
					if (!component->second.capturePrepared) {
						result.status = TransactionStatus::Rejected;
						AddConflict(result, TransactionConflictReason::InvalidPayload, operation.target.objectId, index,
							"Component has no safe transactional authored hooks.", 0, 0, operation.componentName, operation.propertyName, operation.kind);
						continue;
					}

					const std::string componentKey = targetKey + "|component=" + operation.componentName;
					bool componentPresent = false;
					if (const auto prepared = preparedComponentPresence.find(componentKey); prepared != preparedComponentPresence.end())
					{
						componentPresent = prepared->second;
					}
					else if (!operation.target.UsesLocalObject())
					{
						if (const std::optional<Object> target = objects.getObject(operation.target.objectId))
						{
							componentPresent = component->second.entityHasComponent(objects.getRegistry(), target->EntityId());
						}
					}
					else
					{
						// ObjectManager creates Transform with every object. Other component
						// types are absent until an earlier add operation publishes them.
						componentPresent = operation.componentName == Transform::kComponentName;
					}

					if (operation.kind == TransactionWriteKind::AddComponent)
					{
						if (componentPresent)
						{
							result.status = TransactionStatus::Conflicted;
							AddConflict(result, TransactionConflictReason::PolicyRejection, operation.target.objectId, index, "Component is already present.", 0, 0, operation.componentName, {}, operation.kind);
						}
						preparedComponentPresence[componentKey] = true;
						if(operation.componentName == NavigationAgentComponent::kComponentName) {
							preparedNavigationAgents.insert_or_assign(componentKey, NavigationAgentComponent{});
						}
						if(operation.componentName == CharacterLocomotionComponent::kComponentName) {
							preparedLocomotionComponents.insert_or_assign(componentKey, CharacterLocomotionComponent{});
						}
					}
					else if (operation.kind == TransactionWriteKind::RemoveComponent)
					{
						if (!componentPresent)
						{
							result.status = TransactionStatus::Conflicted;
							AddConflict(result, TransactionConflictReason::MissingTarget, operation.target.objectId, index, "Component is not present.", 0, 0, operation.componentName, {}, operation.kind);
						}
						preparedComponentPresence[componentKey] = false;
						preparedNavigationAgents.erase(componentKey);
						preparedLocomotionComponents.erase(componentKey);
					}
					else
					{
						const Reflection::Property property = Reflection::FindProperty(component->second.reflectionType, operation.propertyName);
						Reflection::Variant converted = Reflection::IsValid(property)
							? operation.propertyValue.allow_cast(Reflection::GetPropertyType(property))
							: Reflection::Variant{};
						if (!componentPresent || !Reflection::IsValid(property) || !Reflection::IsValid(converted))
						{
							result.status = TransactionStatus::Rejected;
							AddConflict(result, TransactionConflictReason::InvalidPayload, operation.target.objectId, index, "Reflected component property or value type is invalid.", 0, 0, operation.componentName, operation.propertyName, operation.kind);
						}
						else if(operation.componentName == NavigationAgentComponent::kComponentName)
						{
							auto staged = preparedNavigationAgents.find(componentKey);
							if(staged == preparedNavigationAgents.end()) {
								NavigationAgentComponent current{};
								if(!operation.target.UsesLocalObject()) {
									if(const std::optional<Object> target = objects.getObject(operation.target.objectId)) {
										if(const NavigationAgentComponent* live = objects.getRegistry().try_get<NavigationAgentComponent>(target->EntityId())) current = *live;
									}
								}
								staged = preparedNavigationAgents.emplace(componentKey, current).first;
							}
							if(!ApplyNavigationAgentProperty(staged->second, operation.propertyName, converted)) {
								result.status = TransactionStatus::Rejected;
								AddConflict(result, TransactionConflictReason::InvalidPayload, operation.target.objectId, index,
									"Navigation Agent property cannot form a finite authored candidate.", 0, 0,
									operation.componentName, operation.propertyName, operation.kind);
							}
						}
						else if(operation.componentName == CharacterLocomotionComponent::kComponentName)
						{
							auto staged = preparedLocomotionComponents.find(componentKey);
							if(staged == preparedLocomotionComponents.end()) {
								CharacterLocomotionComponent current{};
								if(!operation.target.UsesLocalObject()) {
									if(const std::optional<Object> target = objects.getObject(operation.target.objectId)) {
										if(const auto* live = objects.getRegistry().try_get<CharacterLocomotionComponent>(target->EntityId())) current = *live;
									}
								}
								staged = preparedLocomotionComponents.emplace(componentKey, current).first;
							}
							if(!ApplyLocomotionProperty(staged->second, operation.propertyName, converted)) {
								result.status = TransactionStatus::Rejected;
								AddConflict(result, TransactionConflictReason::InvalidPayload, operation.target.objectId, index,
									"Locomotion property cannot form an authored candidate.", 0, 0,
									operation.componentName, operation.propertyName, operation.kind);
							}
						}
					}
				}
			}
			for(const auto& [componentKey, candidate] : preparedNavigationAgents)
			{
				(void)componentKey;
				if(!candidate.ValidateAuthoredValues()) {
					result.status = TransactionStatus::Rejected;
					AddConflict(result, TransactionConflictReason::InvalidPayload, TerraEngine::EMPTY_UUID, 0U,
						"Navigation Agent settings violate their complete authored validation contract.", 0, 0,
						std::string(NavigationAgentComponent::kComponentName));
				}
			}
			for(const auto& [componentKey, candidate] : preparedLocomotionComponents)
			{
				(void)componentKey;
				if(!candidate.ValidateAuthoredValues()) {
					result.status = TransactionStatus::Rejected;
					AddConflict(result, TransactionConflictReason::InvalidPayload, TerraEngine::EMPTY_UUID, 0U,
						"Character Locomotion settings violate complete authored validation.", 0, 0,
						std::string(CharacterLocomotionComponent::kComponentName));
				}
			}

			if (!result.conflicts.empty() && result.status == TransactionStatus::PreflightAccepted)
			{
				result.status = TransactionStatus::Conflicted;
			}
			result.rejectedWriteCount = result.conflicts.empty() ? 0 : LogicalWriteCount(transaction);
			return result;
		}
	}

	std::size_t LogicalWriteCount(const TransactionWriteOperation& operation) noexcept
	{
		if (operation.kind == TransactionWriteKind::UpdateAudioSourceSettingsBatch) {
			std::size_t count = 0U;
			for (const auto& update : operation.audioSourceSettings)
				count += static_cast<std::size_t>(update.volume.has_value()) + static_cast<std::size_t>(update.pitch.has_value());
			return count;
		}
		// A typed packet represents one logical write per authored target/record.
		if (operation.kind == TransactionWriteKind::UpdateTransformBatch) return operation.transformUpdates.size();
		if (operation.kind == TransactionWriteKind::PublishAnimationMutations) return operation.animationPublications.size();
		return 1U;
	}

	std::size_t LogicalWriteCount(const Transaction& transaction) noexcept
	{
		std::size_t count = 0U;
		for (const auto& operation : transaction.writeSet.operations) count += LogicalWriteCount(operation);
		return count;
	}

	TransactionalMutationBuilder::TransactionalMutationBuilder(std::string id, TransactionOrigin origin, std::string originName)
	{
		transaction.id = std::move(id);
		transaction.origin = origin;
		transaction.originName = std::move(originName);
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::SetMode(TransactionMode mode)
	{
		transaction.mode = mode;
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::SetUndoGroup(std::string undoGroupName)
	{
		transaction.undoGroupName = std::move(undoGroupName);
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::SetBudget(TransactionBudget budget)
	{
		transaction.budget = budget;
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::ObserveScene(ObjectManager& objects)
	{
		transaction.readSet.sceneGeneration = objects.GetSceneGeneration();
		transaction.readSet.sceneRevision = objects.GetHierarchyRevision();
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::ExpectAuthoredComponentValue(TransactionAuthoredComponentObservation observation)
	{
		// Copy before appending. If copying/allocating fails, the builder has not
		// admitted a weaker or partially populated expected-value condition.
		if(observation.expected) observation.expected = observation.expected->Copy();
		transaction.readSet.componentValues.push_back(std::move(observation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::ObserveObject(ObjectManager& objects, TerraEngine::UUID objectId)
	{
		if (const std::optional<Object> object = objects.getObject(objectId))
		{
			const std::optional<Object> parent = objects.getParent(*object);
			const std::optional<WorldPose> canonicalPose = objects.GetCanonicalWorldPose(*object);
			transaction.readSet.objects.push_back(TransactionObjectObservation{
				.objectId = objectId,
				.lifetimeGeneration = objects.getObjectLifetimeGeneration(*object),
				.metadataGeneration = objects.getObjectMetadataGeneration(*object),
				.componentGeneration = objects.getObjectComponentGeneration(*object),
				.hierarchyRevision = objects.GetHierarchyRevision(),
				.transformRevision = objects.GetObjectTransformRevision(*object),
				.coordinateFrameRevision = canonicalPose ? canonicalPose->coordinateFrameRevision : 0U,
				.parentObjectId = parent ? objects.getUUID(*parent) : TerraEngine::EMPTY_UUID,
				.parentLifetimeGeneration = parent ? objects.getObjectLifetimeGeneration(*parent) : 0,
				.parentTransformRevision = parent ? objects.GetObjectTransformRevision(*parent) : 0
			});
		}
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::CreateObject(std::int32_t localObjectId, std::string displayName, TransactionObjectRef parent)
	{
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::CreateObject;
		operation.createdLocalObjectId = localObjectId;
		operation.displayName = std::move(displayName);
		operation.parent = parent;
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::DeleteObject(TerraEngine::UUID objectId)
	{
		return DeleteObject(ExistingObject(objectId));
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::DeleteObject(TransactionObjectRef object)
	{
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::DeleteObject;
		operation.target = object;
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::ReparentObject(TerraEngine::UUID objectId, TransactionObjectRef parent, bool keepWorld)
	{
		return ReparentObject(ExistingObject(objectId), parent, keepWorld);
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::ReparentObject(TransactionObjectRef object, TransactionObjectRef parent, bool keepWorld)
	{
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::ReparentObject;
		operation.target = object;
		operation.parent = parent;
		operation.keepWorldOnReparent = keepWorld;
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::SetName(TerraEngine::UUID objectId, std::string name)
	{
		return SetName(ExistingObject(objectId), std::move(name));
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::SetName(TransactionObjectRef object, std::string name)
	{
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::SetName;
		operation.target = object;
		operation.stringValue = std::move(name);
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::SetTag(TerraEngine::UUID objectId, std::string tag)
	{
		return SetTag(ExistingObject(objectId), std::move(tag));
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::SetTag(TransactionObjectRef object, std::string tag)
	{
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::SetTag;
		operation.target = object;
		operation.stringValue = std::move(tag);
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::SetLayer(TerraEngine::UUID objectId, std::string layer)
	{
		return SetLayer(ExistingObject(objectId), std::move(layer));
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::SetLayer(TransactionObjectRef object, std::string layer)
	{
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::SetLayer;
		operation.target = object;
		operation.stringValue = std::move(layer);
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::SetActive(TerraEngine::UUID objectId, bool active)
	{
		return SetActive(ExistingObject(objectId), active);
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::SetActive(TransactionObjectRef object, bool active)
	{
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::SetActive;
		operation.target = object;
		operation.boolValue = active;
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::SetStatic(TerraEngine::UUID objectId, bool isStatic)
	{
		return SetStatic(ExistingObject(objectId), isStatic);
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::SetStatic(TransactionObjectRef object, bool isStatic)
	{
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::SetStatic;
		operation.target = object;
		operation.boolValue = isStatic;
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::AddComponent(TerraEngine::UUID objectId, std::string componentName)
	{
		return AddComponent(ExistingObject(objectId), std::move(componentName));
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::AddComponent(TransactionObjectRef object, std::string componentName)
	{
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::AddComponent;
		operation.target = object;
		operation.componentName = std::move(componentName);
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::RemoveComponent(TerraEngine::UUID objectId, std::string componentName)
	{
		return RemoveComponent(ExistingObject(objectId), std::move(componentName));
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::RemoveComponent(TransactionObjectRef object, std::string componentName)
	{
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::RemoveComponent;
		operation.target = object;
		operation.componentName = std::move(componentName);
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::UpdateComponentProperty(TerraEngine::UUID objectId, std::string componentName, std::string propertyName, TerraEngine::Reflection::Variant value)
	{
		return UpdateComponentProperty(ExistingObject(objectId), std::move(componentName), std::move(propertyName), std::move(value));
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::UpdateComponentProperty(TransactionObjectRef object, std::string componentName, std::string propertyName, TerraEngine::Reflection::Variant value)
	{
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::UpdateComponentProperty;
		operation.target = object;
		operation.componentName = std::move(componentName);
		operation.propertyName = std::move(propertyName);
		operation.propertyValue = std::move(value);
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::SetWorldTransform(ObjectManager& objects, TerraEngine::UUID objectId, WorldPose pose)
	{
		// Capture the source revision before a worker releases its immutable input.
		// The protected boundary will reject the complete batch if this pose is stale.
		ObserveScene(objects);
		ObserveTransformAncestry(*this, objects, objectId);
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::SetWorldTransform;
		operation.target = ExistingObject(objectId);
		operation.worldPose = std::move(pose);
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::TranslateWorld(ObjectManager& objects, TerraEngine::UUID objectId, WorldDelta delta)
	{
		ObserveScene(objects);
		ObserveTransformAncestry(*this, objects, objectId);
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::TranslateWorld;
		operation.target = ExistingObject(objectId);
		operation.worldDelta = std::move(delta);
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::ChangeSimulationFrame(
		ObjectManager& objects,
		TerraEngine::UUID objectId,
		std::uint64_t sourceGeneration,
		std::uint64_t destinationGeneration)
	{
		ObserveScene(objects);
		ObserveObject(objects, objectId);
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::ChangeSimulationFrame;
		operation.target = ExistingObject(objectId);
		operation.sourceSimulationFrameGeneration = sourceGeneration;
		operation.destinationSimulationFrameGeneration = destinationGeneration;
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::InjectCommitFailureForTesting(std::size_t operationIndex)
	{
		transaction.injectedFailureOperationIndex = operationIndex;
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::UpdateAudioSourceSettingsBatch(std::vector<AudioSourceSettingsUpdate> updates)
	{
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::UpdateAudioSourceSettingsBatch;
		operation.audioSourceSettings = std::move(updates);
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::UpdateTransformBatch(ObjectManager& objects, std::vector<TransactionTransformUpdate> updates)
	{
		// Reserve once before capturing observations. Physics can publish thousands
		// of bodies, and repeated read-set growth would otherwise defeat batching.
		transaction.readSet.objects.reserve(transaction.readSet.objects.size() + updates.size());
		for (const TransactionTransformUpdate& update : updates)
		{
			ObserveTransformAncestry(*this, objects, update.objectId);
		}
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::UpdateTransformBatch;
		operation.transformUpdates = std::move(updates);
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	TransactionalMutationBuilder& TransactionalMutationBuilder::PublishAnimationMutations(ObjectManager& objects, std::vector<AnimationMutationPublication> publications)
	{
		// Capture every target generation while the producer owns ObjectManager. A
		// later protected flush rejects the complete batch if any target went stale.
		transaction.readSet.objects.reserve(transaction.readSet.objects.size() + publications.size());
		for (const AnimationMutationPublication& publication : publications)
		{
			ObserveObject(objects, publication.targetObjectId);
		}
		TransactionWriteOperation operation;
		operation.kind = TransactionWriteKind::PublishAnimationMutations;
		operation.animationPublications = std::move(publications);
		transaction.writeSet.operations.push_back(std::move(operation));
		return *this;
	}

	Transaction TransactionalMutationBuilder::Build() &
	{
		return NormalizeTransaction(transaction);
	}

	Transaction TransactionalMutationBuilder::Build() &&
	{
		return NormalizeTransaction(std::move(transaction));
	}

	std::string_view ToString(TransactionStatus status)
	{
		switch (status)
		{
		case TransactionStatus::Pending: return "pending";
		case TransactionStatus::Committed: return "committed";
		case TransactionStatus::Rejected: return "rejected";
		case TransactionStatus::Conflicted: return "conflicted";
		case TransactionStatus::Canceled: return "canceled";
		case TransactionStatus::Expired: return "expired";
		case TransactionStatus::PreflightAccepted: return "preflight-accepted";
		case TransactionStatus::PreflightRejected: return "preflight-rejected";
		}
		return "unknown";
	}

	std::string_view ToString(TransactionConflictReason reason)
	{
		switch (reason)
		{
		case TransactionConflictReason::None: return "none";
		case TransactionConflictReason::StaleObjectIdentity: return "stale-object-identity";
		case TransactionConflictReason::MissingTarget: return "missing-target";
		case TransactionConflictReason::ComponentVersionMismatch: return "component-version-mismatch";
		case TransactionConflictReason::HierarchyConflict: return "hierarchy-conflict";
		case TransactionConflictReason::MetadataVersionMismatch: return "metadata-version-mismatch";
		case TransactionConflictReason::PolicyRejection: return "policy-rejection";
		case TransactionConflictReason::InvalidPayload: return "invalid-payload";
		case TransactionConflictReason::CommitBudgetRejection: return "commit-budget-rejection";
		case TransactionConflictReason::SceneUnloadedOrSwitched: return "scene-unloaded-or-switched";
		case TransactionConflictReason::InvalidCoordinate: return "invalid-coordinate";
		case TransactionConflictReason::CoordinateOverflow: return "coordinate-overflow";
		case TransactionConflictReason::StaleSpatialPublication: return "stale-spatial-publication";
		case TransactionConflictReason::SimulationFrameConflict: return "simulation-frame-conflict";
		case TransactionConflictReason::InjectedCommitFailure: return "injected-commit-failure";
		case TransactionConflictReason::Canceled: return "canceled";
		case TransactionConflictReason::Expired: return "expired";
		}
		return "unknown";
	}

	TransactionObjectRef ExistingObject(TerraEngine::UUID objectId)
	{
		TransactionObjectRef ref;
		ref.objectId = objectId;
		return ref;
	}

	TransactionObjectRef LocalObject(std::int32_t localObjectId)
	{
		TransactionObjectRef ref;
		ref.localObjectId = localObjectId;
		return ref;
	}

	TransactionResult PreflightTransaction(ObjectManager& objects, const Transaction& transaction)
	{
		const Clock::time_point start = Clock::now();
		TransactionResult result = ValidateTransaction(objects, transaction);
		if (result.status == TransactionStatus::PreflightAccepted && transaction.mode == TransactionMode::PreflightOnly)
		{
			result.message = "Transaction preflight accepted.";
		}
		else if (transaction.mode == TransactionMode::PreflightOnly && result.status != TransactionStatus::PreflightAccepted)
		{
			result.status = TransactionStatus::PreflightRejected;
			result.message = "Transaction preflight rejected.";
		}
		result.validationCostNs = ElapsedNs(start);
		return result;
	}

	TransactionResult CommitTransaction(ObjectManager& objects, const Transaction& transaction)
	{
		TransactionCommitOutcome outcome;
		return CommitTransaction(objects, transaction, outcome);
	}

	TransactionResult CommitTransaction(ObjectManager& objects, const Transaction& transaction, TransactionCommitOutcome& outcome)
	{
		// Reset the caller's preallocated witness before any preparation can throw.
		outcome.committed = false;
		const Clock::time_point validateStart = Clock::now();
		TransactionResult result = ValidateTransaction(objects, transaction);
		result.validationCostNs = ElapsedNs(validateStart);
		if (transaction.mode == TransactionMode::PreflightOnly)
		{
			result.status = result.conflicts.empty() ? TransactionStatus::PreflightAccepted : TransactionStatus::PreflightRejected;
			result.message = result.conflicts.empty() ? "Transaction preflight accepted." : "Transaction preflight rejected.";
			return result;
		}
		if (!result.conflicts.empty() || result.status == TransactionStatus::Canceled || result.status == TransactionStatus::Rejected || result.status == TransactionStatus::Conflicted)
		{
			result.message = "Transaction rejected before commit.";
			return result;
		}

		const Clock::time_point commitStart = Clock::now();
		std::unordered_map<std::int32_t, TerraEngine::UUID> localObjects;
		std::vector<PreparedObjectRestore> restores(transaction.writeSet.operations.size());
		std::vector<std::shared_ptr<PreparedComponentValue>> restoredComponents(transaction.writeSet.operations.size());
		std::vector<std::shared_ptr<PreparedComponentValue>> preparedWrites(transaction.writeSet.operations.size());
		std::size_t maximumNewObjects = 0;
		std::size_t applyingIndex = 0;
		bool began = false;
		struct AbortGuard {
			ObjectManager& objects;
			~AbortGuard() {
				if (objects.IsProtectedMutationActive() && !objects.AbortProtectedMutation()) std::terminate();
			}
		} guard{objects};
		struct DeferredRemoval { Object target; ComponentAccessFunctions access; bool pending = true; std::string name; };
		std::vector<DeferredRemoval> removals;
		try {
			// Decode every restore graph and reserve journal/receipt arrays before
			// any live write. Runtime typed operations keep their compact payloads.
			std::size_t preparedRestoreNodeCount = 0U;
			for (std::size_t i = 0; i < transaction.writeSet.operations.size(); ++i) {
				applyingIndex = i;
				const auto& op = transaction.writeSet.operations[i];
				if (op.serializedComponent) {
					std::string reason;
					restoredComponents[i] = Serializer::PrepareComponentRestore(op.componentName, *op.serializedComponent, reason);
					if (!restoredComponents[i]) throw std::invalid_argument("Invalid history component snapshot: " + reason);
				}
				if (op.kind == TransactionWriteKind::CreateObject) ++maximumNewObjects;
				if (op.kind == TransactionWriteKind::RestoreObjectSnapshot) {
					restores[i] = Serializer::PrepareObjectRestore(op.serializedObject, transaction.budget.maxWriteCount - preparedRestoreNodeCount);
					if (!restores[i].accepted) throw std::invalid_argument(restores[i].reason);
					preparedRestoreNodeCount += restores[i].nodes.size();
					maximumNewObjects += restores[i].nodes.size();
				}
			}
			// Prepare every ordered component setter before opening the live journal.
			// Later setters copy the preceding candidate, preserving multiple edits
			// to one component and leaving unrelated runtime fields intact.
			std::unordered_map<std::string, std::shared_ptr<PreparedComponentValue>> authored;
			// Retain only opted-in dirty candidates, keyed by stable object/component.
			// Remove/re-add resets this entry so an earlier incarnation cannot qualify
			// or reject its replacement. No live component is touched here.
			struct CompleteCandidateCheck {
				std::string key;
				std::function<bool(const PreparedComponentValue&, std::string&)> validate;
				std::size_t operationIndex;
			};
			std::vector<CompleteCandidateCheck> completeChecks;
			std::unordered_map<std::string, std::string> aliases;
			auto authoredKey = [&](const TransactionObjectRef& ref) {
				const auto key = MakeObjectRefKey(ref);
				const auto alias = aliases.find(key);
				return alias == aliases.end() ? key : alias->second;
			};
			for (std::size_t index = 0; index < transaction.writeSet.operations.size(); ++index) {
				applyingIndex = index;
				const auto& op = transaction.writeSet.operations[index];
				if (op.kind == TransactionWriteKind::CreateObject) {
					const auto key = MakeObjectRefKey(LocalObject(op.createdLocalObjectId));
					if (op.createdStableObjectId != TerraEngine::EMPTY_UUID) aliases[MakeObjectRefKey(ExistingObject(op.createdStableObjectId))] = key;
					authored[key + "|component=" + std::string(Transform::kComponentName)] = std::make_shared<TypedPreparedComponentValue<Transform>>(Transform{});
				}
				if (op.kind == TransactionWriteKind::RestoreObjectSnapshot) {
					for (const auto& node : restores[index].nodes) {
						const auto key = MakeObjectRefKey(ExistingObject(node.id)) + "|component=";
						authored[key + std::string(Transform::kComponentName)] = std::make_shared<TypedPreparedComponentValue<Transform>>(Transform{});
						for (const auto& [name, value] : node.components) authored[key + name] = value->Copy();
					}
				}
				if (!IsComponentWrite(op.kind) && op.kind != TransactionWriteKind::AddScriptBinding) continue;
				const std::string name = op.kind == TransactionWriteKind::AddScriptBinding ? std::string(ScriptComponent::kComponentName) : op.componentName;
				const std::string key = authoredKey(op.target) + "|component=" + name;
				ComponentAccessFunctions access;
				{ std::lock_guard lock(ComponentAccessRegistryMutex()); access = ComponentAccessRegistry().at(name); }
				if (!authored.contains(key)) {
					const auto live = op.target.UsesLocalObject() ? std::optional<Object>{} : objects.getObject(op.target.objectId);
					authored[key] = live && access.entityHasComponent(objects.getRegistry(), live->EntityId())
						? access.capturePrepared(objects.getRegistry(), live->EntityId()) : nullptr;
				}
				std::string reason;
				if (access.validatePrepared && (op.kind == TransactionWriteKind::RemoveComponent || op.kind == TransactionWriteKind::AddComponent)) {
					std::erase_if(completeChecks, [&](const auto& check) { return check.key == key; });
				}
				if (op.kind == TransactionWriteKind::RemoveComponent) { authored[key].reset(); continue; }
				if (op.kind == TransactionWriteKind::AddComponent) {
					authored[key] = restoredComponents[index] ? restoredComponents[index]->Copy() : access.decodePrepared(nlohmann::json::object(), reason);
					if (!authored[key]) throw std::invalid_argument("Default component preparation failed: " + reason);
					continue;
				}
				if (op.kind == TransactionWriteKind::AddScriptBinding && !authored[key]) authored[key] = access.decodePrepared(nlohmann::json::object(), reason);
				if (!authored[key]) throw std::invalid_argument("Ordered authored component is absent.");
				preparedWrites[index] = op.kind == TransactionWriteKind::AddScriptBinding
					? access.prepareDetachedScriptBinding(*authored[key], op.stringValue, reason)
					: access.prepareDetachedProperty(*authored[key], op.propertyName, op.propertyValue, reason);
				if (!preparedWrites[index]) throw std::invalid_argument("Detached authored preparation failed: " + reason);
				authored[key] = preparedWrites[index];
				if (access.validatePrepared) {
					const auto existing = std::find_if(completeChecks.begin(), completeChecks.end(), [&](const auto& check) { return check.key == key; });
					if (existing == completeChecks.end()) completeChecks.push_back({key, access.validatePrepared, index});
					else existing->operationIndex = index;
				}
			}
			for (const auto& check : completeChecks) {
				applyingIndex = check.operationIndex;
				const auto candidate = authored.find(check.key);
				std::string reason;
				if (candidate != authored.end() && candidate->second && !check.validate(*candidate->second, reason))
					throw std::invalid_argument("Complete authored candidate rejected: " + reason);
			}
			// Recheck observations after detached setters and before opening live
			// storage. Protected ownership prevents writes between this and commit.
			const auto rechecked = ValidateTransaction(objects, transaction);
			if (!rechecked.conflicts.empty()) return rechecked;
			localObjects.reserve(transaction.writeSet.operations.size());
			result.createdObjects.reserve(transaction.writeSet.operations.size());
			result.inverseDeltas.reserve(transaction.writeSet.operations.size() * 2U);
			removals.reserve(transaction.writeSet.operations.size());
			objects.BeginProtectedMutation(maximumNewObjects);
			began = true;
		for (std::size_t index = 0; index < transaction.writeSet.operations.size(); ++index)
		{
			applyingIndex = index;
			const TransactionWriteOperation& operation = transaction.writeSet.operations[index];
			TransactionInverseDelta inverse;
			inverse.sourceOperationIndex = index;
			if (transaction.injectedFailureOperationIndex && *transaction.injectedFailureOperationIndex == index)
			{
				// This explicit test-only seam runs on the protected boundary after
				// earlier writes. It proves inverse capture restores a partial commit.
				AddConflict(result, TransactionConflictReason::InjectedCommitFailure, TerraEngine::EMPTY_UUID, index,
					"Test fault injection stopped protected transaction publication.", 0, 0, {}, {}, operation.kind);
				break;
			}

			if (operation.kind == TransactionWriteKind::CreateObject)
			{
				Object created = objects.createObject(operation.displayName.empty() ? "Object" : operation.displayName);
				if (operation.createdStableObjectId != TerraEngine::EMPTY_UUID) objects.UpdateObjectUUID(created, operation.createdStableObjectId);
				const TerraEngine::UUID createdId = objects.getUUID(created);
				localObjects[operation.createdLocalObjectId] = createdId;
				result.createdObjects[operation.createdLocalObjectId] = createdId;
				inverse.operation.kind = TransactionWriteKind::DeleteObject;
				inverse.operation.target = ExistingObject(createdId);
				result.inverseDeltas.push_back(std::move(inverse));

				if (HasObjectRef(operation.parent))
				{
					const std::optional<Object> parent = ResolveRef(objects, operation.parent, localObjects);
					if (!parent || !objects.setParent(created, parent))
					{
						AddConflict(result, TransactionConflictReason::HierarchyConflict, createdId, index, "Created object could not be attached to its prepared parent.", 0, 0, {}, {}, operation.kind);
						break;
					}
				}
				continue;
			}

			if (operation.kind == TransactionWriteKind::RestoreObjectSnapshot)
			{
				const entt::entity restoredEntity = Serializer::ApplyPreparedObjectRestore(restores[index]);
				const std::optional<Object> restored = objects.getObject(restoredEntity);
				if (!restored || objects.getUUID(*restored) != operation.target.objectId)
				{
					AddConflict(result, TransactionConflictReason::InvalidPayload, operation.target.objectId, index,
						"Serialized object graph could not be restored with its stable identity.", 0, 0, {}, {}, operation.kind);
					break;
				}
				inverse.operation.kind = TransactionWriteKind::DeleteObject;
				inverse.operation.target = operation.target;
				result.inverseDeltas.push_back(std::move(inverse));
				if (HasObjectRef(operation.parent))
				{
					const std::optional<Object> parent = ResolveRef(objects, operation.parent, localObjects);
					if (!parent || !objects.setParent(*restored, parent))
					{
						AddConflict(result, TransactionConflictReason::HierarchyConflict, operation.target.objectId, index,
							"Restored object graph could not be attached to its prepared parent.", 0, 0, {}, {}, operation.kind);
						break;
					}
				}
				continue;
			}

			if (operation.kind == TransactionWriteKind::UpdateAudioSourceSettingsBatch)
			{
				ComponentAccessFunctions access;
				{
					std::lock_guard registryLock(ComponentAccessRegistryMutex());
					access = ComponentAccessRegistry().at(std::string(AudioSourceComponent::kComponentName));
				}
				inverse.operation.kind = TransactionWriteKind::UpdateAudioSourceSettingsBatch;
				inverse.operation.restoreExactAudioSourceSettings = true;
				inverse.operation.audioSourceSettings.reserve(operation.audioSourceSettings.size());
				for (const auto& update : operation.audioSourceSettings) {
					const auto target = objects.getObject(update.attachment.objectId);
					auto* source = target ? objects.GetComponent<AudioSourceComponent>(*target) : nullptr;
					if (!source || update.attachment.sceneGeneration != objects.GetSceneGeneration()
						|| update.attachment.objectGeneration != objects.getObjectLifetimeGeneration(*target)
						|| update.attachment.componentGeneration != objects.getObjectComponentGeneration(*target))
						throw std::runtime_error("Audio source attachment changed before protected publication.");
					AudioSourceSettingsUpdate old{update.attachment};
					if (update.volume) old.volume = source->volume;
					if (update.pitch) old.pitch = source->pitch;
					inverse.operation.audioSourceSettings.push_back(old);
					// Retain the original component BEFORE its first write. Notification
					// alone can retain revisions but would capture an already changed value.
					objects.CaptureProtectedComponent(target->EntityId(), access);
					if (update.volume) source->volume = operation.restoreExactAudioSourceSettings ? *update.volume : Audio::NormalizeAudioUnit(*update.volume);
					// Runtime pitch historically permits .01, while authored SetPitch
					// clamps at .125. Keep the established runtime normalization here.
					if (update.pitch) source->pitch = operation.restoreExactAudioSourceSettings ? *update.pitch : Audio::NormalizeAudioPitch(*update.pitch);
					objects.notifyObjectComponentValueChanged(*target, AudioSourceComponent::kComponentName);
				}
				result.inverseDeltas.push_back(std::move(inverse));
				continue;
			}
			if (operation.kind == TransactionWriteKind::UpdateTransformBatch)
			{
				// Resolve every target before the first write. This retains all-or-nothing
				// semantics even though the fast path deliberately bypasses reflection.
				std::vector<std::pair<Object, Transform*>> targets;
				targets.reserve(operation.transformUpdates.size());
				for (const TransactionTransformUpdate& update : operation.transformUpdates)
				{
					const std::optional<Object> target = objects.getObject(update.objectId);
					Transform* transform = target ? objects.GetComponent<Transform>(*target) : nullptr;
					if (!target || !transform)
					{
						AddConflict(result, TransactionConflictReason::MissingTarget, update.objectId, index, "Transform publication target disappeared before publication.", 0, 0, std::string(Transform::kComponentName), {}, operation.kind);
						break;
					}
					targets.emplace_back(*target, transform);
				}
				if (!result.conflicts.empty()) break;

				inverse.operation.kind = TransactionWriteKind::UpdateTransformBatch;
				inverse.operation.transformUpdates.reserve(operation.transformUpdates.size());
				std::vector<std::pair<std::size_t, std::size_t>> publicationOrder;
				publicationOrder.reserve(targets.size());
				std::vector<WorldPose> publishedPoses;
				publishedPoses.reserve(targets.size());
				for (std::size_t updateIndex = 0U; updateIndex < operation.transformUpdates.size(); ++updateIndex)
				{
					const TransactionTransformUpdate& update = operation.transformUpdates[updateIndex];
					const Transform& before = *targets[updateIndex].second;
					inverse.operation.transformUpdates.push_back({update.objectId, before.worldPose, false, before.parentRelativePose});
					WorldPose publishedPose = update.pose;
					if (update.preserveScale)
					{
						// Capture inherited size before any parent in this batch changes.
						const auto resolved = objects.GetResolvedWorldPose(targets[updateIndex].first);
						if (!resolved)
						{
							AddConflict(result, TransactionConflictReason::InvalidCoordinate, update.objectId, index,
								"Cannot resolve the authored scale of a transform publication target.", 0, 0, {}, {}, operation.kind);
							break;
						}
						publishedPose.scale = resolved->scale;
					}
					publishedPoses.push_back(publishedPose);
					std::size_t depth = 0;
					for (auto parent = objects.getParent(targets[updateIndex].first); parent; parent = objects.getParent(*parent)) ++depth;
					publicationOrder.emplace_back(depth, updateIndex);
				}
				if (!result.conflicts.empty()) break;
				// Worker packet order is not hierarchy order. Publish ancestors first
				// so each child is converted against the parent's final batch pose.
				// This dependency-bound work stays inside the existing protected flush.
				// Root-only physics batches are already ordered: retain their linear
				// publication path instead of paying for an unnecessary sort each tick.
				if (!std::is_sorted(publicationOrder.begin(), publicationOrder.end()))
					std::sort(publicationOrder.begin(), publicationOrder.end());
				for (const auto& [depth, updateIndex] : publicationOrder)
				{
					const TransactionTransformUpdate& update = operation.transformUpdates[updateIndex];
					if (PublishTransformPose(objects, targets[updateIndex].first, publishedPoses[updateIndex], update.restoreParentRelativePose) != WorldCoordinateError::None)
					{
						AddConflict(result, TransactionConflictReason::InvalidCoordinate, update.objectId, index,
							"Canonical transform batch entry was rejected during protected publication.", 0, 0,
							std::string(Transform::kComponentName), {}, operation.kind);
						break;
					}
				}
				result.inverseDeltas.push_back(std::move(inverse));
				if (!result.conflicts.empty()) break;
				continue;
			}

			if (operation.kind == TransactionWriteKind::PublishAnimationMutations)
			{
				// Preflight already validated every copied record. This receipt becomes
				// observable only when the enclosing protected transaction commits.
				result.acceptedAnimationPublications.insert(result.acceptedAnimationPublications.end(),
					operation.animationPublications.begin(), operation.animationPublications.end());
				continue;
			}

			const std::optional<Object> target = ResolveRef(objects, operation.target, localObjects);
			if (!target)
			{
				AddConflict(result, TransactionConflictReason::MissingTarget, operation.target.objectId, index, "Prepared write target disappeared before publication.", 0, 0, operation.componentName, operation.propertyName, operation.kind);
				break;
			}
			const TerraEngine::UUID targetId = objects.getUUID(*target);
			inverse.operation.target = ExistingObject(targetId);

			switch (operation.kind)
			{
			case TransactionWriteKind::SetWorldTransform:
			{
				inverse.operation.kind = TransactionWriteKind::SetWorldTransform;
				inverse.operation.worldPose = *objects.GetCanonicalWorldPose(*target);
				inverse.operation.restoreParentRelativePose = objects.GetComponent<Transform>(*target)->parentRelativePose;
				if (PublishTransformPose(objects, *target, operation.worldPose, operation.restoreParentRelativePose) != WorldCoordinateError::None)
				{
					AddConflict(result, TransactionConflictReason::InvalidCoordinate, targetId, index,
						"Canonical world pose was rejected during protected publication.", 0, 0,
						std::string(Transform::kComponentName), {}, operation.kind);
					break;
				}
				result.inverseDeltas.push_back(std::move(inverse));
				break;
			}
			case TransactionWriteKind::TranslateWorld:
			{
				const auto resolvedPose = objects.GetResolvedWorldPose(*target);
				if (!resolvedPose)
				{
					AddConflict(result, TransactionConflictReason::InvalidCoordinate, targetId, index,
						"Cannot translate an unresolved hierarchy pose.", 0, 0, {}, {}, operation.kind);
					break;
				}
				const WorldPose previousPose = *resolvedPose;
				const auto translatedPosition = ApplyWorldDelta(previousPose.position, operation.worldDelta);
				if (!translatedPosition.Succeeded())
				{
					AddConflict(result, TransactionConflictReason::CoordinateOverflow, targetId, index,
						"Canonical translation overflowed or used an invalid world delta.", 0, 0,
						std::string(Transform::kComponentName), {}, operation.kind);
					break;
				}
				WorldPose translatedPose = previousPose;
				translatedPose.position = translatedPosition.position;
				inverse.operation.kind = TransactionWriteKind::SetWorldTransform;
				inverse.operation.worldPose = *objects.GetCanonicalWorldPose(*target);
				inverse.operation.restoreParentRelativePose = objects.GetComponent<Transform>(*target)->parentRelativePose;
				if (objects.SetCanonicalWorldPose(*target, translatedPose) != WorldCoordinateError::None)
				{
					AddConflict(result, TransactionConflictReason::InvalidCoordinate, targetId, index,
						"Translated canonical pose was rejected during protected publication.", 0, 0,
						std::string(Transform::kComponentName), {}, operation.kind);
					break;
				}
				result.inverseDeltas.push_back(std::move(inverse));
				break;
			}
			case TransactionWriteKind::ChangeSimulationFrame:
				// Physics owns provider staging. This typed scene receipt records the
				// validated boundary decision; later physics work consumes its identity.
				inverse.operation.kind = TransactionWriteKind::ChangeSimulationFrame;
				inverse.operation.sourceSimulationFrameGeneration = operation.destinationSimulationFrameGeneration;
				inverse.operation.destinationSimulationFrameGeneration = operation.sourceSimulationFrameGeneration;
				result.inverseDeltas.push_back(std::move(inverse));
				break;
			case TransactionWriteKind::DeleteObject:
			{
				inverse.operation.kind = TransactionWriteKind::CreateObject;
				inverse.serializedObject = Serializer::SerializeObject(target->EntityId());
				inverse.restoresSerializedObject = true;
				if (const std::optional<Object> parent = objects.getParent(*target))
				{
					inverse.operation.parent = ExistingObject(objects.getUUID(*parent));
				}
				objects.removeObject(*target);
				result.inverseDeltas.push_back(std::move(inverse));
				break;
			}
			case TransactionWriteKind::ReparentObject:
			{
				inverse.operation.kind = TransactionWriteKind::ReparentObject;
				const std::optional<WorldPose> previousPose = objects.GetCanonicalWorldPose(*target);
				const ParentRelativePose previousRelative = objects.GetComponent<Transform>(*target)->parentRelativePose;
				if (const std::optional<Object> previousParent = objects.getParent(*target))
				{
					inverse.operation.parent = ExistingObject(objects.getUUID(*previousParent));
				}
				const std::optional<Object> nextParent = HasObjectRef(operation.parent)
					? ResolveRef(objects, operation.parent, localObjects)
					: std::optional<Object>{};
				if (HasObjectRef(operation.parent) && !nextParent)
				{
					AddConflict(result, TransactionConflictReason::MissingTarget, targetId, index, "Prepared parent disappeared before publication.", 0, 0, {}, {}, operation.kind);
					break;
				}
				if (!objects.setParent(*target, nextParent, operation.keepWorldOnReparent ? ReparentMode::KeepWorld : ReparentMode::KeepLocal))
				{
					AddConflict(result, TransactionConflictReason::HierarchyConflict, targetId, index, "Hierarchy rejected the prepared parent change.", 0, 0, {}, {}, operation.kind);
					break;
				}
				result.inverseDeltas.push_back(std::move(inverse));
				if (!operation.keepWorldOnReparent && previousPose)
				{
					// Rollback runs inverse deltas in reverse. Restore the previous
					// canonical pose first, then KeepWorld-reparent it to the old parent
					// so a rejected KeepLocal change is fully atomic.
					TransactionInverseDelta poseInverse;
					poseInverse.sourceOperationIndex = index;
					poseInverse.operation.kind = TransactionWriteKind::SetWorldTransform;
					poseInverse.operation.target = operation.target;
					poseInverse.operation.worldPose = *previousPose;
					poseInverse.operation.restoreParentRelativePose = previousRelative;
					result.inverseDeltas.push_back(std::move(poseInverse));
				}
				break;
			}
			case TransactionWriteKind::SetName:
				inverse.operation.kind = operation.kind;
				inverse.operation.stringValue = objects.getObjectName(*target);
				objects.setObjectName(*target, operation.stringValue);
				result.inverseDeltas.push_back(std::move(inverse));
				break;
			case TransactionWriteKind::SetTag:
				inverse.operation.kind = operation.kind;
				inverse.operation.stringValue = objects.getObjectTag(*target);
				objects.setObjectTag(*target, operation.stringValue);
				result.inverseDeltas.push_back(std::move(inverse));
				break;
			case TransactionWriteKind::SetLayer:
				inverse.operation.kind = operation.kind;
				inverse.operation.stringValue = objects.getObjectLayer(*target);
				objects.setObjectLayer(*target, operation.stringValue);
				result.inverseDeltas.push_back(std::move(inverse));
				break;
			case TransactionWriteKind::SetActive:
				inverse.operation.kind = operation.kind;
				inverse.operation.boolValue = objects.isObjectActive(*target);
				objects.setObjectActive(*target, operation.boolValue);
				result.inverseDeltas.push_back(std::move(inverse));
				break;
			case TransactionWriteKind::SetStatic:
				inverse.operation.kind = operation.kind;
				inverse.operation.boolValue = objects.isObjectStatic(*target);
				objects.setObjectStatic(*target, operation.boolValue);
				result.inverseDeltas.push_back(std::move(inverse));
				break;
			case TransactionWriteKind::AddScriptBinding:
			{
				const std::string name(ScriptComponent::kComponentName);
				ComponentAccessFunctions access;
				{ std::lock_guard lock(ComponentAccessRegistryMutex()); access = ComponentAccessRegistry().at(name); }
				const bool existed = access.entityHasComponent(objects.getRegistry(), target->EntityId());
				objects.CaptureProtectedComponent(target->EntityId(), access);
				if (existed) {
					inverse.operation.kind = TransactionWriteKind::AddComponent;
					inverse.operation.componentName = name;
					inverse.serializedComponent = Serializer::SerializeComponentAuthored(name, objects.getRegistry(), target->EntityId());
					inverse.restoresSerializedComponent = true;
					result.inverseDeltas.push_back(inverse);
				}
				inverse = {};
				inverse.sourceOperationIndex = index;
				inverse.operation.kind = TransactionWriteKind::RemoveComponent;
				inverse.operation.target = ExistingObject(targetId); inverse.operation.componentName = name;
				preparedWrites[index]->Apply(objects.getRegistry(), target->EntityId());
				objects.notifyObjectStructureChanged(*target);
				result.inverseDeltas.push_back(std::move(inverse));
				break;
			}
			case TransactionWriteKind::AddComponent:
			case TransactionWriteKind::RemoveComponent:
			case TransactionWriteKind::UpdateComponentProperty:
			{
				ComponentAccessFunctions component;
				{
					std::lock_guard registryLock(ComponentAccessRegistryMutex());
					const auto found = ComponentAccessRegistry().find(operation.componentName);
					if (found == ComponentAccessRegistry().end()) {
						AddConflict(result, TransactionConflictReason::InvalidPayload, targetId, index, "Component type disappeared before publication.", 0, 0, operation.componentName, operation.propertyName, operation.kind);
						break;
					}
					component = found->second;
				}
				entt::registry& enttRegistry = objects.getRegistry();
				const entt::entity targetEntity = target->EntityId();
				objects.CaptureProtectedComponent(targetEntity, component);
				inverse.operation.componentName = operation.componentName;
				if (operation.kind == TransactionWriteKind::AddComponent)
				{
					inverse.operation.kind = TransactionWriteKind::RemoveComponent;
					const auto removed = std::find_if(removals.rbegin(), removals.rend(), [&](const auto& entry) {
						return entry.pending && entry.target.EntityId() == targetEntity && entry.name == operation.componentName;
					});
					if (removed != removals.rend()) {
						std::string reason;
						auto reset = component.decodePrepared(nlohmann::json::object(), reason);
						if (!reset) throw std::invalid_argument(reason);
						if (restoredComponents[index]) restoredComponents[index]->Apply(enttRegistry, targetEntity);
						else reset->Apply(enttRegistry, targetEntity);
						removed->pending = false;
					} else if (restoredComponents[index]) restoredComponents[index]->Apply(enttRegistry, targetEntity);
					else component.entityAddComponent(enttRegistry, targetEntity);
					objects.notifyObjectStructureChanged(*target);
					if (operation.componentName == Transform::kComponentName) objects.MarkObjectTransformDirty(*target);
				}
				else if (operation.kind == TransactionWriteKind::RemoveComponent)
				{
					inverse.operation.kind = TransactionWriteKind::AddComponent;
					inverse.serializedComponent = Serializer::SerializeComponentAuthored(operation.componentName, enttRegistry, targetEntity);
					inverse.restoresSerializedComponent = true;
					removals.push_back({*target, component, true, operation.componentName});
					objects.notifyObjectStructureChanged(*target);
				}
				else
				{
					inverse.operation.kind = TransactionWriteKind::UpdateComponentProperty;
					inverse.operation.propertyName = operation.propertyName;
					inverse.operation.propertyValue = component.entityGetter(enttRegistry, targetEntity, operation.propertyName);
					std::string reason;
					auto candidate = preparedWrites[index];
					if (!Reflection::IsValid(inverse.operation.propertyValue) || !candidate)
					{
						AddConflict(result, TransactionConflictReason::InvalidPayload, targetId, index, "Reflected component property write failed during publication.", 0, 0, operation.componentName, operation.propertyName, operation.kind);
						break;
					}
					candidate->Apply(enttRegistry, targetEntity);
					if (operation.componentName == Transform::kComponentName) objects.MarkObjectTransformDirty(*target);
					if (operation.componentName == AudioSourceComponent::kComponentName) {
						// A value edit, including a same-value authored edit, supersedes
						// runtime settings without replacing the source or managed facade.
						objects.notifyObjectComponentValueChanged(*target, AudioSourceComponent::kComponentName);
					} else if (operation.componentName == WaterBodyComponent::kComponentName) {
						// A durable Water edit advances its authored token while
						// retaining the exact component attachment and managed owner.
						objects.notifyObjectComponentValueChanged(*target, WaterBodyComponent::kComponentName);
					} else if (operation.componentName == WaterInteractionComponent::kComponentName
						|| operation.componentName == WaterSourceComponent::kComponentName) {
						// Keep the exact component attachment when editing runtime
						// intent. A queued change advances only the value revision.
						objects.notifyObjectComponentValueChanged(*target, operation.componentName);
					} else if (operation.componentName == CameraComponent::kComponentName && operation.propertyName == "PostProcessProfileId") {
						// Assigning a profile changes authored values while preserving
						// the running camera and its exact managed/render view binding.
						objects.notifyObjectComponentValueChanged(*target, CameraComponent::kComponentName);
					} else if (operation.componentName != Transform::kComponentName) {
						// The reflected Transform setter already publishes one
						// spatial revision. Avoid double-incrementing it while
						// retaining structural invalidation for other components.
						objects.notifyObjectStructureChanged(*target);
					}
				}
				result.inverseDeltas.push_back(std::move(inverse));
				break;
			}
			case TransactionWriteKind::CreateObject:
			case TransactionWriteKind::RestoreObjectSnapshot:
				break;
			}

			if (!result.conflicts.empty())
			{
				break;
			}
		}
			if (result.conflicts.empty()) {
				objects.PrepareProtectedMutationCommit();
				// Complete fallible receipt preparation while retained storage still
				// exists. Only no-fail removal/publication remains after this point.
				result.status = TransactionStatus::Committed;
				result.appliedWriteCount = LogicalWriteCount(transaction);
				result.message = "Transaction committed.";
				for (const auto& entry : removals) if (entry.pending) entry.access.entityRemoveComponent(objects.getRegistry(), entry.target.EntityId());
				objects.FinishProtectedMutation();
				outcome.committed = true;
			}
		} catch (const TransactionRestorationFailure&) { throw; }
		catch (const std::exception& error) {
			if (began && !objects.IsProtectedMutationActive()) {
				// Retain the committed fact before allocating an exception's message.
				outcome.committed = true;
				// A notification failed after commit. It is a fatal execution error,
				// never a truthful rejection of already published authored values.
				throw TransactionPublicationFailure(std::move(result), error.what());
			}
			AddConflict(result, TransactionConflictReason::InvalidPayload, TerraEngine::EMPTY_UUID, applyingIndex,
				error.what());
		} catch (...) {
			if (began && !objects.IsProtectedMutationActive()) {
				outcome.committed = true;
				throw TransactionPublicationFailure(std::move(result), "Post-commit notification failed.");
			}
			AddConflict(result, TransactionConflictReason::InvalidPayload, TerraEngine::EMPTY_UUID, applyingIndex,
				"Protected transaction application threw an unknown exception.");
		}
		result.commitCostNs = ElapsedNs(commitStart);
		if (!result.conflicts.empty())
		{
			const bool rollbackSucceeded = objects.AbortProtectedMutation();
			if (!rollbackSucceeded) throw TransactionRestorationFailure("Protected transaction journal could not restore retained authored state.");
			result.status = TransactionStatus::Rejected;
			result.appliedWriteCount = 0;
			result.rejectedWriteCount = LogicalWriteCount(transaction);
			result.message = rollbackSucceeded
				? "Transaction publication failed and all applied writes were rolled back."
				: "Transaction publication failed and rollback could not restore every write.";
			result.inverseDeltas.clear();
			result.createdObjects.clear();
			result.acceptedAnimationPublications.clear();
			return result;
		}
		result.status = TransactionStatus::Committed;
		result.appliedWriteCount = LogicalWriteCount(transaction);
		result.message = "Transaction committed.";
		return result;
	}

	TransactionPublicationGroupResult PreflightTransactionPublicationGroup(ObjectManager& objects, const TransactionPublicationGroup& group)
	{
		TransactionPublicationGroupResult result;
		result.groupId = group.groupId;
		result.aggregateResult.transactionId = group.groupId;
		// Worker completion order is intentionally irrelevant. Sorting complete
		// chunks by their stable producer transaction id gives one repeatable group
		// order without exposing a live scene object to worker threads.
		std::vector<const Transaction*> orderedChunks;
		orderedChunks.reserve(group.chunks.size());
		for (const Transaction& chunk : group.chunks)
		{
			orderedChunks.push_back(&chunk);
		}
		std::sort(orderedChunks.begin(), orderedChunks.end(), [](const Transaction* left, const Transaction* right) {
			return left->id < right->id;
		});

		std::unordered_set<std::string> transactionIds;
		std::unordered_set<TerraEngine::UUID> transformTargets;
		std::size_t totalWrites = 0U;
		result.chunkReceipts.reserve(orderedChunks.size());
		for (std::size_t chunkIndex = 0U; chunkIndex < orderedChunks.size(); ++chunkIndex)
		{
			result.chunkReceipts.push_back(TransactionPublicationChunkReceipt{
				.transactionId = orderedChunks[chunkIndex]->id,
				.chunkIndex = chunkIndex,
				.writeCount = LogicalWriteCount(*orderedChunks[chunkIndex])});
			totalWrites += result.chunkReceipts.back().writeCount;
		}
		// Even cancellation before payload validation settles every admitted chunk.
		// Seed the complete rejected count before any early preflight return.
		result.rejectedWriteCount = totalWrites;
		result.aggregateResult.rejectedWriteCount = totalWrites;

		if (group.groupId.empty() || group.chunks.empty() || group.canceled)
		{
			result.status = group.canceled ? TransactionStatus::Canceled : TransactionStatus::Rejected;
			result.aggregateResult.status = result.status;
			for (auto& receipt : result.chunkReceipts) receipt.status = result.status;
			result.message = group.canceled
				? "Publication group was canceled before preflight."
				: "Publication group needs a nonempty identity and at least one chunk.";
			return result;
		}

		Transaction flattened;
		flattened.id = group.groupId;
		flattened.origin = group.chunks.front().origin;
		flattened.originName = group.chunks.front().originName;
		flattened.mode = TransactionMode::PreflightOnly;

		for (std::size_t chunkIndex = 0U; chunkIndex < orderedChunks.size(); ++chunkIndex)
		{
			const Transaction& chunk = *orderedChunks[chunkIndex];
			if (chunk.id.empty() || !transactionIds.insert(chunk.id).second
				|| chunk.canceled || chunk.writeSet.operations.empty()
				|| LogicalWriteCount(chunk) > chunk.budget.maxWriteCount)
			{
				result.status = TransactionStatus::Rejected;
				result.aggregateResult.status = TransactionStatus::Rejected;
				result.message = "A publication chunk has an invalid identity, payload, cancellation state, or write budget.";
				for (TransactionPublicationChunkReceipt& current : result.chunkReceipts)
				{
					current.status = TransactionStatus::Rejected;
				}
				return result;
			}

			const auto mergeExpectedGeneration = [&](std::uint64_t& aggregate, std::uint64_t expected) {
				if (expected == 0U) return true;
				if (aggregate == 0U) aggregate = expected;
				return aggregate == expected;
			};
			if (!mergeExpectedGeneration(flattened.readSet.sceneGeneration, chunk.readSet.sceneGeneration)
				|| !mergeExpectedGeneration(flattened.readSet.sceneRevision, chunk.readSet.sceneRevision))
			{
				result.status = TransactionStatus::Rejected;
				result.aggregateResult.status = TransactionStatus::Rejected;
				result.message = "Publication chunks were prepared from different scene or hierarchy generations.";
				for (TransactionPublicationChunkReceipt& current : result.chunkReceipts)
				{
					current.status = TransactionStatus::Rejected;
				}
				return result;
			}

			for (const TransactionWriteOperation& operation : chunk.writeSet.operations)
			{
				if (operation.kind != TransactionWriteKind::UpdateTransformBatch) continue;
				for (const TransactionTransformUpdate& update : operation.transformUpdates)
				{
					if (!transformTargets.insert(update.objectId).second)
					{
						result.status = TransactionStatus::Rejected;
						result.aggregateResult.status = TransactionStatus::Rejected;
						result.message = "A transform target appears in more than one publication chunk.";
						for (TransactionPublicationChunkReceipt& current : result.chunkReceipts)
						{
							current.status = TransactionStatus::Rejected;
						}
						return result;
					}
				}
			}

			flattened.readSet.objects.insert(flattened.readSet.objects.end(), chunk.readSet.objects.begin(), chunk.readSet.objects.end());
			flattened.readSet.componentValues.insert(flattened.readSet.componentValues.end(), chunk.readSet.componentValues.begin(), chunk.readSet.componentValues.end());
			flattened.writeSet.operations.insert(flattened.writeSet.operations.end(), chunk.writeSet.operations.begin(), chunk.writeSet.operations.end());
		}
		flattened.budget.maxWriteCount = totalWrites;
		flattened.budget.maxConflictCount = 128U;
		result.aggregateResult = PreflightTransaction(objects, flattened);
		result.status = result.aggregateResult.status;
		result.preflightAccepted = result.status == TransactionStatus::PreflightAccepted;
		result.rejectedWriteCount = result.status == TransactionStatus::PreflightAccepted ? 0U : totalWrites;
		for (TransactionPublicationChunkReceipt& receipt : result.chunkReceipts)
		{
			receipt.status = result.status;
		}
		result.message = result.status == TransactionStatus::PreflightAccepted
			? "Every publication chunk passed one tick-wide preflight."
			: "Tick-wide publication preflight rejected the complete group.";
		return result;
	}

	TransactionPublicationGroupResult CommitTransactionPublicationGroup(ObjectManager& objects, const TransactionPublicationGroup& group)
	{
		TransactionPublicationGroupResult result = PreflightTransactionPublicationGroup(objects, group);
		if (result.status != TransactionStatus::PreflightAccepted)
		{
			return result;
		}

		// Rebuild the same flattened transaction at the protected boundary. No live
		// write occurs between this revalidation and CommitTransaction's own preflight.
		Transaction flattened;
		flattened.id = group.groupId;
		flattened.origin = group.chunks.front().origin;
		flattened.originName = group.chunks.front().originName;
		flattened.mode = TransactionMode::Commit;
		std::size_t totalWrites = 0U;
		std::vector<const Transaction*> orderedChunks;
		orderedChunks.reserve(group.chunks.size());
		for (const Transaction& chunk : group.chunks)
		{
			orderedChunks.push_back(&chunk);
		}
		std::sort(orderedChunks.begin(), orderedChunks.end(), [](const Transaction* left, const Transaction* right) {
			return left->id < right->id;
		});
		for (const Transaction* chunkPointer : orderedChunks)
		{
			const Transaction& chunk = *chunkPointer;
			if (flattened.readSet.sceneGeneration == 0U) flattened.readSet.sceneGeneration = chunk.readSet.sceneGeneration;
			if (flattened.readSet.sceneRevision == 0U) flattened.readSet.sceneRevision = chunk.readSet.sceneRevision;
			totalWrites += LogicalWriteCount(chunk);
			flattened.readSet.objects.insert(flattened.readSet.objects.end(), chunk.readSet.objects.begin(), chunk.readSet.objects.end());
			flattened.readSet.componentValues.insert(flattened.readSet.componentValues.end(), chunk.readSet.componentValues.begin(), chunk.readSet.componentValues.end());
			flattened.writeSet.operations.insert(flattened.writeSet.operations.end(), chunk.writeSet.operations.begin(), chunk.writeSet.operations.end());
		}
		flattened.budget.maxWriteCount = totalWrites;
		flattened.budget.maxConflictCount = 128U;
		// Allocate the success text before the aggregate can become observable.
		result.message = "Every publication chunk committed as one atomic group.";
		try { result.aggregateResult = CommitTransaction(objects, flattened); }
		catch (const TransactionPublicationFailure& failure) {
			result.aggregateResult = failure.committedResult;
			result.status = TransactionStatus::Committed;
			result.appliedWriteCount = result.aggregateResult.appliedWriteCount;
			result.rejectedWriteCount = 0U;
			for (auto& receipt : result.chunkReceipts) receipt.status = TransactionStatus::Committed;
			throw TransactionGroupPublicationFailure(std::move(result), failure.what());
		}
		result.status = result.aggregateResult.status;
		result.appliedWriteCount = result.aggregateResult.appliedWriteCount;
		result.rejectedWriteCount = result.aggregateResult.rejectedWriteCount;
		for (TransactionPublicationChunkReceipt& receipt : result.chunkReceipts)
		{
			receipt.status = result.status;
		}
		if (result.status != TransactionStatus::Committed) result.message = "The complete publication group was rejected without partial visibility.";
		return result;
	}

		bool ApplyTransactionInverseDeltas(ObjectManager& objects, const std::vector<TransactionInverseDelta>& inverseDeltas)
	{
		// History is a new transaction, not an exception-recovery mechanism.
		// Strict preparation validates the complete reversed batch before any
		// side effects, and the native journal supplies atomic failure recovery.
		Transaction replay;
		replay.id = "inverse-" + TerraEngine::ToHexString(TerraEngine::GenerateUUID());
		replay.origin = TransactionOrigin::Editor;
		replay.writeSet.operations.reserve(inverseDeltas.size());
		for (auto delta = inverseDeltas.rbegin(); delta != inverseDeltas.rend(); ++delta) {
			TransactionWriteOperation operation = delta->operation;
			if (delta->restoresSerializedObject) {
				operation.kind = TransactionWriteKind::RestoreObjectSnapshot;
				operation.serializedObject = delta->serializedObject;
			}
			if (delta->restoresSerializedComponent) operation.serializedComponent = delta->serializedComponent;
			if (operation.kind != TransactionWriteKind::ChangeSimulationFrame) replay.writeSet.operations.push_back(std::move(operation));
		}
		return CommitTransaction(objects, replay).status == TransactionStatus::Committed;
	}

	void AccumulateTransactionDiagnostics(TransactionDiagnostics& diagnostics, const Transaction& transaction, const TransactionResult& result)
	{
		++diagnostics.submittedCount;
		diagnostics.largestSubmittedBatchSize = std::max(diagnostics.largestSubmittedBatchSize, LogicalWriteCount(transaction));
		switch (result.status)
		{
		case TransactionStatus::Committed:
			++diagnostics.committedCount;
			diagnostics.largestCommittedBatchSize = std::max(diagnostics.largestCommittedBatchSize, result.appliedWriteCount);
			break;
		case TransactionStatus::Rejected:
		case TransactionStatus::PreflightRejected:
			++diagnostics.rejectedCount;
			break;
		case TransactionStatus::Conflicted:
			++diagnostics.conflictCount;
			break;
		case TransactionStatus::Canceled:
			++diagnostics.canceledCount;
			break;
		case TransactionStatus::Expired:
			++diagnostics.expiredCount;
			break;
		default:
			break;
		}
		const std::uint64_t validationSamples = std::max<std::uint64_t>(1, diagnostics.submittedCount);
		diagnostics.averageValidationCostNs = ((diagnostics.averageValidationCostNs * (validationSamples - 1)) + result.validationCostNs) / validationSamples;
		diagnostics.averageCommitCostNs = ((diagnostics.averageCommitCostNs * (validationSamples - 1)) + result.commitCostNs) / validationSamples;
		// Diagnostics retain receipt metadata for inspection, not executable undo
		// payloads. A physics transform publication can carry thousands of inverse
		// poses, so copying those vectors into each of the 64 history entries would
		// turn a bounded receipt list into a large recurring allocation hot path.
		// The caller still receives the complete TransactionResult for rollback and
		// editor undo; only this diagnostic copy discards heavyweight payloads.
		TransactionResult diagnosticResult = result;
		diagnosticResult.inverseDeltas.clear();
		diagnosticResult.createdObjects.clear();
		diagnosticResult.acceptedAnimationPublications.clear();
		diagnostics.recentResults.push_back(std::move(diagnosticResult));
		if (diagnostics.recentResults.size() > 64)
		{
			diagnostics.recentResults.erase(diagnostics.recentResults.begin());
		}
	}

	TransactionDiagnostics MergeTransactionDiagnostics(const TransactionDiagnostics& left, const TransactionDiagnostics& right)
	{
		TransactionDiagnostics merged = left;
		merged.submittedCount += right.submittedCount;
		merged.committedCount += right.committedCount;
		merged.rejectedCount += right.rejectedCount;
		merged.conflictCount += right.conflictCount;
		merged.canceledCount += right.canceledCount;
		merged.expiredCount += right.expiredCount;
		merged.largestSubmittedBatchSize = std::max(left.largestSubmittedBatchSize, right.largestSubmittedBatchSize);
		merged.largestCommittedBatchSize = std::max(left.largestCommittedBatchSize, right.largestCommittedBatchSize);
		merged.recentResults.insert(merged.recentResults.end(), right.recentResults.begin(), right.recentResults.end());
		while (merged.recentResults.size() > 64)
		{
			merged.recentResults.erase(merged.recentResults.begin());
		}
		return merged;
	}

	nlohmann::json SerializeSpatialTransaction(const Transaction& transaction)
	{
		nlohmann::json operations = nlohmann::json::array();
		for (const TransactionWriteOperation& operation : transaction.writeSet.operations)
		{
			if (operation.kind != TransactionWriteKind::SetWorldTransform && operation.kind != TransactionWriteKind::TranslateWorld && operation.kind != TransactionWriteKind::ChangeSimulationFrame) continue;
			nlohmann::json encoded{{"target", TerraEngine::ToHexString(operation.target.objectId)}};
			if (operation.kind == TransactionWriteKind::SetWorldTransform)
			{
				encoded["kind"] = "setWorldPose";
				encoded["position"] = Serializer::SerializeWorldPosition(operation.worldPose.position);
				encoded["rotation"] = {operation.worldPose.rotation.w, operation.worldPose.rotation.x, operation.worldPose.rotation.y, operation.worldPose.rotation.z};
				encoded["scale"] = {operation.worldPose.scale.x, operation.worldPose.scale.y, operation.worldPose.scale.z};
			}
			else if (operation.kind == TransactionWriteKind::TranslateWorld)
			{
				encoded["kind"] = "translateWorld";
				encoded["delta"] = {{"cell", {{"x", std::to_string(operation.worldDelta.cellDelta.x)}, {"y", std::to_string(operation.worldDelta.cellDelta.y)}, {"z", std::to_string(operation.worldDelta.cellDelta.z)}}}, {"offsetMetres", {operation.worldDelta.offsetMetres.x, operation.worldDelta.offsetMetres.y, operation.worldDelta.offsetMetres.z}}};
			}
			else { encoded["kind"] = "changeSimulationFrame"; encoded["sourceGeneration"] = operation.sourceSimulationFrameGeneration; encoded["destinationGeneration"] = operation.destinationSimulationFrameGeneration; }
			operations.push_back(std::move(encoded));
		}
		return {{"format", kTerraSpatialTransactionFormat}, {"id", transaction.id}, {"operations", std::move(operations)}};
	}

	std::optional<Transaction> LowerSpatialTransaction(const nlohmann::json& document, std::string* outError)
	{
		auto fail = [outError](std::string reason) -> std::optional<Transaction> { if (outError) *outError = std::move(reason); return std::nullopt; };
		if (!document.is_object() || document.value("format", std::string{}) != kTerraSpatialTransactionFormat || !document.contains("id") || !document["id"].is_string() || !document.contains("operations") || !document["operations"].is_array()) return fail("transaction format must be TerraSpatialTransactionV1 with id and operations");
		Transaction result; result.id = document["id"].get<std::string>(); result.origin = TransactionOrigin::ManagedCallback;
		for (const nlohmann::json& encoded : document["operations"])
		{
			if (!encoded.is_object() || !encoded.contains("kind") || !encoded["kind"].is_string() || !encoded.contains("target") || !encoded["target"].is_string()) return fail("spatial operation is missing kind or target");
			const auto target = TerraEngine::ParseUUID(encoded["target"].get<std::string>()); if (!target) return fail("spatial operation target is not a UUID");
			TransactionWriteOperation operation; operation.target = ExistingObject(*target); const std::string kind = encoded["kind"].get<std::string>();
			if (kind == "setWorldPose")
			{
				std::string positionError; const auto position = encoded.contains("position") ? Serializer::DeserializeWorldPosition(encoded["position"], &positionError) : std::nullopt; if (!position) return fail("setWorldPose: " + positionError);
				if (!encoded.contains("rotation") || !encoded["rotation"].is_array() || encoded["rotation"].size() != 4U || !encoded.contains("scale") || !encoded["scale"].is_array() || encoded["scale"].size() != 3U) return fail("setWorldPose requires rotation and scale arrays");
				operation.kind = TransactionWriteKind::SetWorldTransform; operation.worldPose.position = *position;
				for (std::size_t index = 0U; index < 4U; ++index) { if (!encoded["rotation"][index].is_number()) return fail("setWorldPose rotation must be numeric"); }
				for (std::size_t index = 0U; index < 3U; ++index) { if (!encoded["scale"][index].is_number()) return fail("setWorldPose scale must be numeric"); operation.worldPose.scale[static_cast<glm::length_t>(index)] = encoded["scale"][index].get<float>(); }
				operation.worldPose.rotation = glm::quat(encoded["rotation"][0].get<float>(), encoded["rotation"][1].get<float>(), encoded["rotation"][2].get<float>(), encoded["rotation"][3].get<float>());
			}
			else if (kind == "translateWorld")
			{
				std::string deltaError; const auto deltaPosition = encoded.contains("delta") ? Serializer::DeserializeWorldPosition(encoded["delta"], &deltaError) : std::nullopt; if (!deltaPosition) return fail("translateWorld: " + deltaError);
				operation.kind = TransactionWriteKind::TranslateWorld; operation.worldDelta.cellDelta = deltaPosition->cell; operation.worldDelta.offsetMetres = deltaPosition->offsetMetres;
			}
			else if (kind == "changeSimulationFrame")
			{
				if (!encoded.contains("sourceGeneration") || !encoded["sourceGeneration"].is_number_unsigned() || !encoded.contains("destinationGeneration") || !encoded["destinationGeneration"].is_number_unsigned()) return fail("changeSimulationFrame requires unsigned generations");
				operation.kind = TransactionWriteKind::ChangeSimulationFrame; operation.sourceSimulationFrameGeneration = encoded["sourceGeneration"].get<std::uint64_t>(); operation.destinationSimulationFrameGeneration = encoded["destinationGeneration"].get<std::uint64_t>();
			}
			else if (kind == "updateAudioSourceSettingsBatch" || kind == "UpdateAudioSourceSettingsBatch")
				return fail("Audio source settings batches are native-only and cannot be lowered from JSON.");
			else return fail("unsupported unbounded spatial operation");
			result.writeSet.operations.push_back(std::move(operation));
		}
		return result;
	}
}
