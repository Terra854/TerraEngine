// Installed, opt-in CPU retirement witness. Set existing native acceptance=1,
// TERRAENGINE_WATER_RETIREMENT_ROOT to a fresh absolute owned directory, and
// TERRAENGINE_WATER_RETIREMENT_RUN_NONCE to lowercase 32-hex. The driver atomically
// writes arm.json/release.json using the versioned fields below. One case runs
// per process; an unreleased hold expires after 30 seconds without a pass.
// It holds only immutable copied owners; workers never wait for a driver,
// read files, or access live ECS. Normal non-Testing builds include no hooks.
#pragma once
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Tests/Support/Water/WaterRuntimeReceipts.h"
#include "Water/WaterSystem.h"
#include "Scene/TransactionalMutation.h"
#include "Core/Object/ObjectManager.h"
#include "Physics/PhysicsSystem.h"
#include "Components/WaterBodyComponent.h"
#include "Components/WaterInteractionComponent.h"
#include <atomic>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>

namespace TerraEngine::TestSupport::WaterInteractionRetirement
{
	using Json = nlohmann::json;
	using namespace Water;
	// One disposable process owns one case. Pointer values are identifiers only;
	// the shared owners below, not a pointer address reconstructed from JSON,
	// retain the genuine completed candidate until observation ends.
	struct Candidate
	{
		const void* system = nullptr;
		WaterPublication before;
		std::shared_ptr<const WaterSurfaceState> staged;
		std::shared_ptr<const WaterPhysicsRuntimeInput> input;
		std::shared_ptr<const WaterPhysicsRuntimeOutput> output;
		std::shared_ptr<const WaterActorAuthoringCapture> actors;
	};
	struct Session
	{
		std::atomic<const void*> heldSystem{nullptr};
		std::filesystem::path root;
		std::string nonce, candidateId;
		Json arm, held, mutation = Json::object();
		Candidate candidate;
		std::chrono::steady_clock::time_point heldAt;
		bool configured = false, finished = false, released = false;
	};
	inline Session& Current() { static Session session; return session; }
	inline bool HexId(std::string_view text)
	{
		return text.size() == 32 && std::all_of(text.begin(), text.end(), [](char c) {
			return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
	}
	inline std::string U(std::uint64_t value) { return std::to_string(value); }
	inline std::string Pointer(const void* pointer) { return U(reinterpret_cast<std::uintptr_t>(pointer)); }
	inline UUID Id(const std::string& text)
	{
		UUID result{};
		if (!HexId(text)) throw std::runtime_error("Expected a lowercase 32-hex UUID.");
		for (std::size_t index = 0; index < 16; ++index)
		{
			unsigned byte = 0;
			const auto first = text.data() + index * 2;
			if (std::from_chars(first, first + 2, byte, 16).ec != std::errc{})
				throw std::runtime_error("Invalid UUID byte.");
			result[index] = static_cast<std::uint8_t>(byte);
		}
		return result;
	}
	inline std::uint64_t Number(const Json& row, const char* name)
	{
		const auto text = row.at(name).get<std::string>();
		std::uint64_t result = 0;
		const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
		if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
			throw std::runtime_error("Expected an unsigned decimal string.");
		return result;
	}
	inline Json Read(const std::filesystem::path& file)
	{
		if (!std::filesystem::is_regular_file(file) || std::filesystem::file_size(file) > 16384)
			return {};
		std::ifstream stream(file, std::ios::binary);
		return Json::parse(stream, nullptr, false);
	}
	// A fresh destination is never overwritten. Atomic rename means a driver
	// cannot mistake a partial JSON write for a completed native observation.
	inline bool Write(const std::filesystem::path& file, const Json& row)
	{
		if (std::filesystem::exists(file)) return false;
		auto temporary = file; temporary += ".tmp";
		{
			std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
			stream << row.dump(2); stream.flush();
			if (!stream) return false;
		}
		std::filesystem::rename(temporary, file);
		return true;
	}
	inline bool Enabled() noexcept
	{
		const auto* root = std::getenv("TERRAENGINE_WATER_RETIREMENT_ROOT");
		return WaterNativeTrace::Enabled() && root && *root;
	}
	inline bool Holding(const void* system) noexcept
	{
		return Current().heldSystem.load(std::memory_order_acquire) == system;
	}
	inline Json ObjectIdentity(ObjectManager& objects, const UUID& id)
	{
		Json row{{"objectId", WaterRuntimeReceipts::Detail::Id(id)}, {"sceneGeneration", U(objects.GetSceneGeneration())}};
		const auto object = objects.getObject(id);
		row["present"] = bool(object);
		if (!object) return row;
		row["objectGeneration"] = U(objects.getObjectLifetimeGeneration(*object));
		row["componentGeneration"] = U(objects.getObjectComponentGeneration(*object));
		row["transformRevision"] = U(objects.GetObjectTransformRevision(*object));
		if (const auto pose = objects.GetResolvedWorldPose(*object))
			row["position"] = WaterRuntimeReceipts::Detail::Position(pose->position);
		const auto* interaction = objects.getRegistry().try_get<WaterInteractionComponent>(object->EntityId());
		row["hasInteractionComponent"] = interaction != nullptr;
		if (interaction)
		{
			row["surfaceContactEnabled"] = interaction->surfaceContactEnabled;
			row["physicsForcesEnabled"] = interaction->physicsForcesEnabled;
		}
		row["hasWaterComponent"] = objects.getRegistry().all_of<WaterBodyComponent>(object->EntityId());
		return row;
	}
	inline bool MatchesObject(const Json& actual, const Json& arm, bool water)
	{
		return actual.at("present").get<bool>()
			&& Number(actual, "sceneGeneration") == Number(arm, "expectedSceneGeneration")
			&& Number(actual, "objectGeneration") == Number(arm, water ? "expectedWaterObjectGeneration" : "expectedSourceObjectGeneration")
			&& Number(actual, "componentGeneration") == Number(arm, water ? "expectedWaterComponentGeneration" : "expectedSourceComponentGeneration")
			&& (!water || Number(actual, "transformRevision") == Number(arm, "expectedWaterTransformRevision"));
	}
	inline Json Owners(ObjectManager& objects, const Json& arm)
	{
		return {{"source", ObjectIdentity(objects, Id(arm.at("sourceObjectId").get<std::string>()))},
			{"water", ObjectIdentity(objects, Id(arm.at("waterObjectId").get<std::string>()))},
			{"world", WaterRuntimeReceipts::Detail::World(Physics::PhysicsSystem::Instance().WorldHandle())}};
	}
	inline Json OtherActors(ObjectManager& objects, const Candidate& candidate, const Json& arm)
	{
		Json rows = Json::array();
		if (candidate.actors)
			for (const auto& actor : candidate.actors->rows)
				if (actor.identity.objectId != Id(arm.at("sourceObjectId").get<std::string>()))
					rows.push_back(ObjectIdentity(objects, actor.identity.objectId));
		return rows;
	}
	// Selecting a candidate requires a real completed provider trajectory and
	// exact authoring tokens, not just a nonempty directory or pending command.
	inline bool Qualifies(const Candidate& candidate, const Json& arm, ObjectManager& objects)
	{
		if (!candidate.before.current || !candidate.staged || !candidate.input || !candidate.output || !candidate.actors
			|| candidate.output->status != WaterPhysicsRuntimeStatus::Completed
			|| candidate.output->decision != WaterPhysicsDecision::Accepted || !candidate.output->actualProviderSteps
			|| candidate.output->inputGeneration != candidate.input->inputGeneration
			|| candidate.output->guard != candidate.input->guard || !candidate.output->publication.current
			|| !candidate.output->contacts || candidate.output->contacts->completed != candidate.output->completed
			|| candidate.output->contacts->inputGeneration != candidate.input->inputGeneration
			|| candidate.input->guard.waterEpoch != Number(arm, "expectedWaterEpoch")) return false;
		const auto source = Id(arm.at("sourceObjectId").get<std::string>());
		const auto water = Id(arm.at("waterObjectId").get<std::string>());
		if (!MatchesObject(ObjectIdentity(objects, source), arm, false) || !MatchesObject(ObjectIdentity(objects, water), arm, true)
			|| !IsWaterActorAuthoringCurrent(*candidate.actors, objects)) return false;
		const auto& bodies = candidate.output->publication.current->bodies;
		if (!std::ranges::any_of(bodies, [&](const auto& body) {
			return body && body->identity.objectId == water
				&& body->identity.sceneGeneration == Number(arm, "expectedSceneGeneration")
				&& body->identity.objectGeneration == Number(arm, "expectedWaterObjectGeneration")
				&& body->componentGeneration == Number(arm, "expectedWaterComponentGeneration")
				&& body->transformRevision == Number(arm, "expectedWaterTransformRevision"); })) return false;
		return std::ranges::any_of(candidate.output->contacts->rows, [&](const auto& row) {
			return row.recipe.source.objectId == source && HasWaterNativeContactAuthority(row)
				&& row.recipe.source.objectGeneration == Number(arm, "expectedSourceObjectGeneration")
				&& row.recipe.source.componentGeneration == Number(arm, "expectedSourceComponentGeneration")
				&& WaterNativeContactProviderTick(row) >= Number(arm, "minimumProviderTick")
				&& std::ranges::any_of(candidate.output->completed, [&](const auto& step) {
					return step && MatchesWaterNativeContactCompletion(row, *step); }); });
	}
	inline bool ReleaseMatches(const Json& release, const Session& session)
	{
		return release.is_object() && release.value("schema", "") == "water-interaction-retirement-release-v1"
			&& release.value("runNonce", "") == session.nonce
			&& release.value("requestId", "") == session.arm.at("requestId").get<std::string>()
			&& release.value("caseId", "") == session.arm.at("caseId").get<std::string>()
			&& (release.value("candidateId", "") == session.candidateId
				|| (session.arm.value("mode", "") == "NativeInline" && release.value("candidateId", "") == "first-matching-generation"));
	}
	inline Json Mutate(ObjectManager& objects, const Json& arm)
	{
		const auto name = arm.at("caseId").get<std::string>();
		const auto source = Id(arm.at("sourceObjectId").get<std::string>());
		const auto water = Id(arm.at("waterObjectId").get<std::string>());
		const auto oldSource = ObjectIdentity(objects, source);
		if (name == "retire-provider")
		{
			auto& physics = Physics::PhysicsSystem::Instance();
			const auto settings = physics.ConfiguredSettings();
			const auto oldWorld = physics.WorldHandle();
			const bool stopped = physics.StopWorld();
			const bool started = stopped && physics.StartWorld(settings);
			return {{"operation", "PhysicsWorldRestart"}, {"stopped", stopped}, {"started", started},
				{"committed", started && physics.WorldHandle() != oldWorld},
				{"oldWorld", WaterRuntimeReceipts::Detail::World(oldWorld)},
				{"newWorld", WaterRuntimeReceipts::Detail::World(physics.WorldHandle())},
				{"replacementBodyVerified", false}};
		}
		Scene::TransactionalMutationBuilder builder("water-retirement-" + arm.at("requestId").get<std::string>(),
			Scene::TransactionOrigin::Test, "InstalledWaterRetirement");
		builder.ObserveScene(objects).ObserveObject(objects, source).ObserveObject(objects, water);
		if (name == "retire-interactor") builder.DeleteObject(source);
		else if (name == "retire-water") builder.RemoveComponent(water, std::string(WaterBodyComponent::kComponentName));
		else if (name == "disable-contact") builder.UpdateComponentProperty(source,
			std::string(WaterInteractionComponent::kComponentName), "surfaceContactEnabled", false);
		else if (name == "teleport-reset")
		{
			Scene::WorldDelta delta; delta.offsetMetres.y = 5.0;
			builder.TranslateWorld(objects, source, delta);
		}
		else return {{"committed", false}, {"operation", "Unsupported"}};
		const auto result = Scene::CommitTransaction(objects, builder.Build());
		Json report{{"operation", name}, {"transactionId", result.transactionId},
			{"transactionStatus", std::string(Scene::ToString(result.status))},
			{"appliedWriteCount", result.appliedWriteCount}, {"committed", result.MutatedScene()},
			{"inverseApplied", false}};
		if (result.MutatedScene() && (name == "retire-interactor" || name == "retire-water"))
			report["inverseApplied"] = !result.inverseDeltas.empty()
				&& Scene::ApplyTransactionInverseDeltas(objects, result.inverseDeltas);
		if (name == "retire-interactor" && report.value("inverseApplied", false))
		{
			// A restored object can legitimately start its attachment counter at
			// the same number as the retired object. Retire this actual restored
			// attachment too, using its real inverse, so the fixture independently
			// exercises both lifetime tokens without weakening production identity.
			const auto restored = ObjectIdentity(objects, source);
			if (restored.at("componentGeneration") == oldSource.at("componentGeneration"))
			{
				const auto object = objects.getObject(source);
				const auto* component = object ? objects.getRegistry().try_get<WaterInteractionComponent>(object->EntityId()) : nullptr;
				const auto authored = component ? std::make_shared<const WaterInteractionComponent>(*component) : nullptr;
				Scene::TransactionalMutationBuilder reattach("water-retirement-reattach-" + arm.at("requestId").get<std::string>(),
					Scene::TransactionOrigin::Test, "InstalledWaterRetirement");
				reattach.ObserveScene(objects).ObserveObject(objects, source)
					.RemoveComponent(source, std::string(WaterInteractionComponent::kComponentName));
				const auto detached = Scene::CommitTransaction(objects, reattach.Build());
				const bool restoredAttachment = detached.MutatedScene() && !detached.inverseDeltas.empty()
					&& Scene::ApplyTransactionInverseDeltas(objects, detached.inverseDeltas);
				report["interactionReattachTransactionStatus"] = std::string(Scene::ToString(detached.status));
				report["interactionReattachInverseApplied"] = restoredAttachment;
				const auto replacement = objects.getObject(source);
				const auto* current = replacement ? objects.getRegistry().try_get<WaterInteractionComponent>(replacement->EntityId()) : nullptr;
				report["sameInteractionAuthoring"] = authored && current
					&& WaterInteractionComponent::MatchesAuthoredValues(*authored, *current);
			}
		}
		return report;
	}
	// Called only at the genuine protected publication boundary. A false return
	// holds this system's candidate, without blocking any worker or other system.
	inline bool BeforePublication(const Candidate& candidate) noexcept
	{
		if (!Enabled()) return true;
		auto& session = Current();
		if (session.finished) return true;
		try
		{
			auto& objects = ObjectManager::instance();
			if (!session.configured)
			{
				const auto* nonce = std::getenv("TERRAENGINE_WATER_RETIREMENT_RUN_NONCE");
				if (!nonce || !HexId(nonce)) return true;
				const std::filesystem::path root(std::getenv("TERRAENGINE_WATER_RETIREMENT_ROOT"));
				if (!root.is_absolute() || !std::filesystem::is_directory(root)) return true;
				const auto arm = Read(root / "arm.json");
				if (!arm.is_object() || arm.value("schema", "") != "water-interaction-retirement-arm-v1"
					|| arm.value("runNonce", "") != nonce || !HexId(arm.value("requestId", ""))) return true;
				const auto name = arm.value("caseId", "");
				if (name != "retire-interactor" && name != "retire-water" && name != "retire-scene"
					&& name != "retire-provider" && name != "disable-contact" && name != "teleport-reset") return true;
				if (arm.value("mode", "") != (name == "retire-scene" ? "ExternalHold" : "NativeInline")) return true;
				if (std::filesystem::exists(root / "held.json") || std::filesystem::exists(root / "receipt.json")) return true;
				if (!Qualifies(candidate, arm, objects)) return true;
				session.root = root; session.nonce = nonce; session.arm = arm; session.candidate = candidate;
				session.heldAt = std::chrono::steady_clock::now();
				session.candidateId = U(candidate.input->inputGeneration) + "-" + Pointer(candidate.output.get());
				Json proofs = Json::array();
				for (const auto& row : candidate.output->contacts->rows)
					if (row.recipe.source.objectId == Id(arm.at("sourceObjectId").get<std::string>()) && HasWaterNativeContactAuthority(row))
						proofs.push_back(row.dynamicTrajectory ? WaterRuntimeReceipts::Detail::ContactProof(*row.dynamicTrajectory)
							: WaterRuntimeReceipts::Detail::ContactProof(*row.trajectory));
				session.held = {{"schema", "water-interaction-retirement-held-v1"}, {"runNonce", session.nonce},
					{"requestId", arm.at("requestId")}, {"caseId", name}, {"candidateId", session.candidateId}, {"arm", arm},
					{"before", Owners(objects, arm)}, {"unaffectedActorsBefore", OtherActors(objects, candidate, arm)},
					{"inputGeneration", U(candidate.input->inputGeneration)},
					{"guard", WaterRuntimeReceipts::Detail::Guard(candidate.input->guard)},
					{"actualProviderSteps", U(candidate.output->actualProviderSteps)}, {"providerProofs", std::move(proofs)},
					{"candidateSurface", Pointer(candidate.output->publication.current.get())},
					{"beforeSurface", Pointer(candidate.before.current.get())}, {"beforeActors", Pointer(candidate.before.actors.get())},
					{"workerOutput", Pointer(candidate.output.get())}};
				if (!Write(root / "held.json", session.held)) { session.finished = true; return true; }
				session.configured = true;
				session.heldSystem.store(candidate.system, std::memory_order_release);
			}
			if (session.candidate.system != candidate.system) return true;
			if (session.released) return true;
			if (std::chrono::steady_clock::now() - session.heldAt > std::chrono::seconds(30))
			{
				// A missing driver cannot freeze Water indefinitely. The unchanged
				// ordinary publication path resumes, with an unavailable case result.
				session.mutation = {{"operation", "HoldTimeout"}, {"committed", false}};
				session.released = true;
				return true;
			}
			const auto release = Read(session.root / "release.json");
			if (!ReleaseMatches(release, session)) return false;
			if (session.arm.value("mode", "") == "NativeInline")
			{
				if (!Qualifies(session.candidate, session.arm, objects)
					|| Physics::PhysicsSystem::Instance().ReadWaterPhysicsOutput() != session.candidate.output)
				{
					session.mutation = {{"operation", "OriginalCandidateScopeRetired"}, {"committed", false}};
					session.released = true;
					return true;
				}
				// All normal guards below this hook still run. No state flag or
				// provider output is modified merely to manufacture a rejection.
				session.mutation = Mutate(objects, session.arm);
			}
			else session.mutation = {{"operation", "ExternalSceneTransition"},
				{"committed", objects.GetSceneGeneration() != Number(session.arm, "expectedSceneGeneration")}};
			session.released = true;
			return true;
		}
		catch (...)
		{
			// IO or malformed driver evidence cannot authorize mutation. Release
			// the hold but leave no passing receipt, so the driver fails closed.
			session.finished = true; session.heldSystem.store(nullptr, std::memory_order_release);
			session.candidate = {};
			return true;
		}
	}
	inline void Finish(const void* system, const WaterPublication& actual, WaterPublicationStatus status,
		bool shutdown = false) noexcept
	{
		auto& session = Current();
		if (session.finished || !session.configured || session.candidate.system != system || (!session.released && !shutdown)) return;
		try
		{
			const auto output = Physics::PhysicsSystem::Instance().ReadWaterPhysicsOutput();
			const bool adopted = actual.current == session.candidate.output->publication.current;
			const bool retained = actual.current == session.candidate.before.current && actual.actors == session.candidate.before.actors;
			const bool outputCurrent = output == session.candidate.output;
			const bool stale = status == WaterPublicationStatus::StaleInput;
			const bool providerDiscard = session.arm.value("caseId", "") == "retire-provider" && !outputCurrent && !adopted;
			const bool lifecycleDiscard = shutdown && !actual.current && !actual.actors;
			const auto replacement = Owners(ObjectManager::instance(), session.arm);
			const auto& before = session.held.at("before");
			const auto name = session.arm.value("caseId", "");
			bool mutationVerified = session.mutation.value("committed", false);
			if (name == "retire-interactor")
				mutationVerified = mutationVerified && session.mutation.value("inverseApplied", false)
					&& replacement.at("source").value("present", false)
					&& replacement.at("source").value("hasInteractionComponent", false)
					&& (!session.mutation.contains("interactionReattachInverseApplied")
						|| (session.mutation.value("interactionReattachInverseApplied", false)
							&& session.mutation.value("sameInteractionAuthoring", false)))
					&& replacement.at("source").at("objectGeneration") != before.at("source").at("objectGeneration")
					&& replacement.at("source").at("componentGeneration") != before.at("source").at("componentGeneration");
			else if (name == "retire-water")
				mutationVerified = mutationVerified && session.mutation.value("inverseApplied", false)
					&& replacement.at("water").value("hasWaterComponent", false)
					&& replacement.at("water").at("objectGeneration") == before.at("water").at("objectGeneration")
					&& replacement.at("water").at("componentGeneration") != before.at("water").at("componentGeneration");
			else if (name == "disable-contact")
				mutationVerified = mutationVerified && !replacement.at("source").value("surfaceContactEnabled", true)
					&& replacement.at("source").at("physicsForcesEnabled") == before.at("source").at("physicsForcesEnabled");
			else if (name == "teleport-reset")
				mutationVerified = mutationVerified && replacement.at("source").at("position") != before.at("source").at("position")
					&& replacement.at("source").at("transformRevision") != before.at("source").at("transformRevision");
			else if (name == "retire-scene")
				mutationVerified = mutationVerified && replacement.at("source").at("sceneGeneration") != before.at("source").at("sceneGeneration");
			else if (name == "retire-provider")
				mutationVerified = mutationVerified && replacement.at("world").at("id") == before.at("world").at("id")
					&& replacement.at("world").at("generation") != before.at("world").at("generation");
			std::string outcome = adopted && mutationVerified ? "StaleCandidateAdopted" : shutdown ? "DiscardedByShutdown"
				: stale ? "ProtectedStaleInputRejection" : providerDiscard ? "ProviderOutputDiscarded" : "CandidateUnavailable";
			Json receipt = session.held;
			receipt["schema"] = "water-interaction-retirement-receipt-v1";
			receipt["status"] = adopted && mutationVerified ? "Failed"
				: lifecycleDiscard || (mutationVerified && (stale || providerDiscard) && retained) ? "Observed" : "Unverified";
			receipt["outcome"] = outcome; receipt["mutation"] = session.mutation;
			receipt["mutationVerified"] = mutationVerified;
			receipt["lifecycleDiscardObserved"] = lifecycleDiscard;
			receipt["replacement"] = replacement;
			receipt["unaffectedActorsAfter"] = OtherActors(ObjectManager::instance(), session.candidate, session.arm);
			receipt["unaffectedActorsUnchanged"] = receipt.at("unaffectedActorsAfter") == session.held.at("unaffectedActorsBefore");
			receipt["diagnosticStatus"] = std::uint8_t(status);
			receipt["publication"] = {{"surfaceUnchanged", actual.current == session.candidate.before.current},
				{"actorsUnchanged", actual.actors == session.candidate.before.actors}, {"originalCandidateAdopted", adopted},
				{"originalWorkerOutputStillCurrent", outputCurrent}, {"actualSurface", Pointer(actual.current.get())},
				{"actualActors", Pointer(actual.actors.get())}, {"actualWorkerOutput", Pointer(output.get())}};
			receipt["nativeRenderVerified"] = false; receipt["postReleaseForcesVerified"] = false;
			(void)Write(session.root / "receipt.json", receipt);
		}
		catch (...) { /* Missing receipt is unavailable, never a passing case. */ }
		session.finished = true; session.heldSystem.store(nullptr, std::memory_order_release);
		session.candidate = {}; // release only after the immutable receipt was copied
	}
	struct PublicationObserver
	{
		const void* system;
		std::function<void()> observe;
		~PublicationObserver() { if (Current().released && !Current().finished) observe(); }
	};
}
#endif
