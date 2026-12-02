// Test-only file protocol for the real installed Game View popup. It queues
// ordinary native requests and records actual UI reads; it cannot publish state.
#include "EditorPrecedenceBridge.h"
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
#include "GraphicsFixtureFileRead.h"
#include "Core/Logger/Logger.h"
#include "Utilities/AtomicFileWrite.h"
#include "Renderer/RenderTypes.h"
#include "Renderer/Graph/RenderFramePublication.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <deque>
#include <cmath>
#include <stdexcept>
#include <type_traits>

namespace TerraEngine::TestSupport::EditorPrecedence
{
	namespace
	{
		using Json = nlohmann::json;
		bool Token(std::string_view value)
		{
			return !value.empty() && value.size() <= 128 && std::all_of(value.begin(), value.end(), [](unsigned char c) {
				return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
			});
		}
		std::optional<std::uint64_t> Number(const Json& value)
		{
			if(value.is_number_unsigned()) return value.get<std::uint64_t>();
			if(value.is_number_integer()) { const auto n = value.get<std::int64_t>(); if(n >= 0) return static_cast<std::uint64_t>(n); }
			if(!value.is_string()) return {};
			const auto& s = value.get_ref<const std::string&>(); std::uint64_t n = 0;
			const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), n);
			return error == std::errc{} && end == s.data() + s.size() && !s.empty() ? std::optional(n) : std::nullopt;
		}
		Json Value(const GraphicsValue& value)
		{
			return std::visit([](const auto& v) -> Json {
				using T = std::decay_t<decltype(v)>;
				if constexpr(std::is_same_v<T, UUID>) return ToHexString(v);
				else if constexpr(std::is_same_v<T, std::uint64_t>) return std::to_string(v);
				else return v;
			}, value);
		}
		Json Lifecycle(const GraphicsLifecycleStamp& life)
		{
			return {{"projectGeneration", std::to_string(life.projectGeneration)}, {"playSessionGeneration", std::to_string(life.playSessionGeneration)},
				{"rendererSessionGeneration", std::to_string(life.rendererSessionGeneration)}, {"backendResourceGeneration", std::to_string(life.backendResourceGeneration)}};
		}
		Json Target(const GraphicsTarget& target)
		{
			Json result{{"scope", static_cast<unsigned>(target.scope)}, {"camera", nullptr}, {"view", nullptr}};
			if(target.camera) { const auto& c = *target.camera; result["camera"] = {{"cameraId", ToHexString(c.cameraId)},
				{"sceneGeneration", std::to_string(c.sceneGeneration)}, {"objectLifetimeGeneration", std::to_string(c.objectLifetimeGeneration)},
				{"componentGeneration", std::to_string(c.componentGeneration)}, {"bindingGeneration", std::to_string(c.bindingGeneration)}}; }
			if(target.view) { const auto& v = *target.view; result["view"] = {{"viewType", static_cast<unsigned>(v.viewType)},
				{"outputKind", static_cast<unsigned>(v.outputKind)}, {"outputId", v.outputId}, {"lifetimeGeneration", std::to_string(v.lifetimeGeneration)}}; }
			return result;
		}
		const GraphicsValue* Field(const GraphicsSettingsSnapshot& state, GraphicsSettingId id)
		{
			for(const auto& row : state.values) if(row.id == id) return &row.value;
			return nullptr;
		}
		const char* RequestState(GraphicsRequestState state)
		{
			switch(state) {
			case GraphicsRequestState::Submitted: return "Submitted"; case GraphicsRequestState::Accepted: return "Accepted";
			case GraphicsRequestState::PendingRebuild: return "PendingRebuild"; case GraphicsRequestState::RestartRequired: return "RestartRequired";
			case GraphicsRequestState::ScheduledRestart: return "ScheduledRestart"; case GraphicsRequestState::Applied: return "Applied";
			case GraphicsRequestState::Rejected: return "Rejected"; case GraphicsRequestState::Cancelled: return "Cancelled";
			} return "Unknown";
		}
		const char* Reason(GraphicsRequestReason reason)
		{
			switch(reason) {
			case GraphicsRequestReason::None: return "None"; case GraphicsRequestReason::InvalidSetting: return "InvalidSetting";
			case GraphicsRequestReason::InvalidValue: return "InvalidValue"; case GraphicsRequestReason::Unsupported: return "Unsupported";
			case GraphicsRequestReason::InvalidScope: return "InvalidScope"; case GraphicsRequestReason::StaleLifetime: return "StaleLifetime";
			case GraphicsRequestReason::StaleRevision: return "StaleRevision"; case GraphicsRequestReason::TargetUnavailable: return "TargetUnavailable";
			case GraphicsRequestReason::AmbiguousView: return "AmbiguousView"; case GraphicsRequestReason::PreparationFailed: return "PreparationFailed";
			case GraphicsRequestReason::StorageFailed: return "StorageFailed"; case GraphicsRequestReason::ConflictingRequest: return "ConflictingRequest";
			case GraphicsRequestReason::InterruptedStartup: return "InterruptedStartup"; case GraphicsRequestReason::ExplicitCancellation: return "ExplicitCancellation";
			case GraphicsRequestReason::RestartRequired: return "RestartRequired"; case GraphicsRequestReason::RequestCapacityExceeded: return "RequestCapacityExceeded";
			} return "Unknown";
		}
		const char* Clear(GameViewGraphicsClearReason reason)
		{
			return reason == GameViewGraphicsClearReason::ManagedWrite ? "ManagedWrite"
				: reason == GameViewGraphicsClearReason::IncompatibleCoupledOverride ? "IncompatibleCoupledOverride" : "None";
		}
		Json Snapshot(const std::shared_ptr<const GraphicsSettingsSnapshot>& state)
		{
			if(!state) return nullptr;
			Json result{{"revision", std::to_string(state->revision)}, {"frameId", std::to_string(state->publishedFrameId)},
				{"project", std::to_string(state->lifecycle.projectGeneration)}, {"play", std::to_string(state->lifecycle.playSessionGeneration)},
				{"renderer", std::to_string(state->lifecycle.rendererSessionGeneration)}, {"backend", std::to_string(state->lifecycle.backendResourceGeneration)},
				{"target", Target(state->target)}, {"internalExtent", {state->internalWidth, state->internalHeight}}, {"outputExtent", {state->outputWidth, state->outputHeight}}};
			for(const auto [name, id] : {std::pair{"aaMode", GraphicsSettingId::AntiAliasingMode}, {"upscalingMode", GraphicsSettingId::UpscalingMode},
				{"internalScale", GraphicsSettingId::InternalResolutionScale}, {"sharpness", GraphicsSettingId::UpscalingSharpness}, {"vrsEnabled", GraphicsSettingId::VariableRateShading}})
				result[name] = Field(*state, id) ? Value(*Field(*state, id)) : Json(nullptr);
			result["values"] = Json::array();
			for(const auto& field : state->values) result["values"].push_back({{"id", static_cast<unsigned>(field.id)}, {"value", Value(field.value)}});
			return result;
		}
		const char* Source(GameViewGraphicsSource source)
		{
			return source == GameViewGraphicsSource::EditorPreview ? "EditorPreview" : source == GameViewGraphicsSource::ManagedGameplay ? "ManagedGameplay" : "Game";
		}
		Json Preview(const std::shared_ptr<const GameViewGraphicsSettingsState>& state)
		{
			if(!state) return {{"exists", false}};
			Json overrides = Json::array(), sources = Json::array();
			for(const auto& row : state->overrides) overrides.push_back({{"id", static_cast<unsigned>(row.id)}, {"value", Value(row.value)}});
			for(const auto& row : state->sources) sources.push_back({{"id", static_cast<unsigned>(row.id)}, {"source", Source(row.source)},
				{"reason", Reason(row.reason)}, {"reasonCode", static_cast<unsigned>(row.reason)}, {"clearReason", Clear(row.clearReason)},
				{"requestId", row.intent ? std::to_string(row.intent->requestId) : "0"}});
			const auto status = state->status == GameViewGraphicsStatus::WaitingForCamera ? "WaitingForCamera"
				: state->status == GameViewGraphicsStatus::Pending ? "Pending" : state->status == GameViewGraphicsStatus::Rejected ? "Rejected" : "Ready";
			return {{"exists", true}, {"revision", std::to_string(state->revision)}, {"status", status}, {"statusCode", static_cast<unsigned>(state->status)},
				{"target", state->target ? Target(*state->target) : Json(nullptr)}, {"lifecycle", Lifecycle(state->lifecycle)},
				{"overrides", overrides}, {"sources", sources}, {"effective", Snapshot(state->effective)}, {"requested", Snapshot(state->requested)},
				{"qualifiedBackendGeneration", std::to_string(state->qualifiedBackendGeneration)}};
		}
		Json Receipt(const GraphicsRequestReceipt& r)
		{
			return {{"requestId", std::to_string(r.requestId)}, {"state", RequestState(r.state)}, {"stateCode", static_cast<unsigned>(r.state)},
				{"reason", Reason(r.reason)}, {"reasonCode", static_cast<unsigned>(r.reason)},
				{"effectiveRevision", std::to_string(r.effectiveRevision)}, {"appliedFrameId", std::to_string(r.appliedFrameId)},
				{"affectedSettings", r.affectedSettings}, {"detail", r.detail}};
		}
		Json SealedPublication(const PanelObservationContext& context, const std::shared_ptr<const GraphicsSettingsSnapshot>& expected)
		{
			if(!context.sealedPublication || !context.sealedPublication->publication || !expected) return nullptr;
			const auto& proof = *context.sealedPublication;
			const auto& root = *proof.publication;
			if(proof.publicationIndex >= root.presentationInputs.size()) return nullptr;
			const auto& view = root.presentationInputs[proof.publicationIndex];
			if(view.graphicsSettings != expected || expected->lifecycle.rendererSessionGeneration != root.rendererSessionGeneration
				|| expected->lifecycle.backendResourceGeneration != root.backendResourceGeneration) return nullptr;
			Json bodies = Json::array();
			if(root.waterPublication.current)
				for(const auto& patch : view.waterPatches)
				{
					if(patch.bodyIndex >= root.waterPublication.current->bodies.size()) return nullptr;
					const auto& body = root.waterPublication.current->bodies[patch.bodyIndex];
					if(!body) return nullptr;
					bodies.push_back({{"bodyIndex", patch.bodyIndex}, {"objectId", ToHexString(body->identity.objectId)},
						{"sceneGeneration", std::to_string(body->identity.sceneGeneration)}, {"objectGeneration", std::to_string(body->identity.objectGeneration)},
						{"componentGeneration", std::to_string(body->componentGeneration)}, {"authoredRevision", std::to_string(body->identity.authoredRevision)},
						{"transformRevision", std::to_string(body->transformRevision)}});
				}
			const auto water = [](const auto& state)->Json { return state ? Json{{"sceneGeneration", std::to_string(state->sceneGeneration)},
				{"revision", std::to_string(state->publicationRevision)}, {"epoch", std::to_string(state->time.epoch)}, {"tick", std::to_string(state->time.tick)}} : Json(nullptr); };
			return {{"proofScope", "SealedCpuPublication"}, {"frameId", std::to_string(root.frameId)}, {"publicationIndex", proof.publicationIndex},
				{"renderer", std::to_string(root.rendererSessionGeneration)}, {"backend", std::to_string(root.backendResourceGeneration)},
				{"referenceViewId", std::to_string(view.referenceFrame.viewId)}, {"target", Target({GraphicsScope::Camera, view.graphicsCamera, view.graphicsView})},
				{"settingsRevision", std::to_string(expected->revision)}, {"settingsSnapshotFrameId", std::to_string(expected->publishedFrameId)},
				{"lifecycle", Lifecycle(expected->lifecycle)}, {"internalExtent", {expected->internalWidth, expected->internalHeight}},
				{"outputExtent", {expected->outputWidth, expected->outputHeight}}, {"waterDemand", view.RequiresWaterStaging()}, {"waterBodies", std::move(bodies)},
				{"waterCurrent", water(root.waterPublication.current)}, {"producerPreviousWater", water(root.waterPublication.previous)},
				{"queueSubmission", nullptr}, {"gpuCompletion", nullptr}};
		}
		bool SameAcceptedSettings(const std::shared_ptr<const GraphicsSettingsSnapshot>& a, const std::shared_ptr<const GraphicsSettingsSnapshot>& b)
		{
			return a && b && a->lifecycle == b->lifecycle && a->target == b->target && a->revision == b->revision
				&& a->values == b->values && a->sampleCount == b->sampleCount && a->internalWidth == b->internalWidth
				&& a->internalHeight == b->internalHeight && a->outputWidth == b->outputWidth && a->outputHeight == b->outputHeight
				&& a->postProcessResourceGeneration == b->postProcessResourceGeneration;
		}
		bool NoCameraReadModel(const Json& command, const std::shared_ptr<const GameViewGraphicsSettingsState>& state,
			const std::shared_ptr<const GraphicsSettingsSnapshot>& game)
		{
			// These two cases observe the result of ordinary managed Object.Active
			// transactions. They prove no rendering or camera operator action here.
			const auto id = command.value("caseId", "");
			return command.value("action", "") == "baselineObserve" && (id == "camera-suspend" || id == "managed-without-preview-camera")
				&& state && state->status == GameViewGraphicsStatus::WaitingForCamera && !state->target && !state->effective
				&& state->qualifiedBackendGeneration == 0 && game && game->lifecycle == state->lifecycle;
		}
		std::optional<Json> Read(const std::filesystem::path& root, const char* name, std::uintmax_t maximum)
		{
			const auto path = root / name; std::error_code error;
			if(!std::filesystem::is_regular_file(path, error) || std::filesystem::file_size(path, error) > maximum || error
				|| std::filesystem::weakly_canonical(path, error).parent_path() != root || error) return {};
			const auto bytes = ReadGraphicsFixtureFile(path, maximum);
			if(!bytes) return {};
			auto json = Json::parse(*bytes, nullptr, false); return json.is_object() ? std::optional(std::move(json)) : std::nullopt;
		}
	}

	struct Bridge::Impl
	{
		std::filesystem::path root;
		std::string run, boot;
		Json command, before, panel{{"exists", false}, {"open", false}};
		struct FirstUpdate { Json record; std::shared_ptr<const GraphicsSettingsSnapshot> owner; };
		std::deque<FirstUpdate> firstUpdates;
		std::deque<Json> pendingUpdates;
		std::shared_ptr<const GraphicsSettingsSnapshot> lastAcceptedGame;
		std::shared_ptr<const GameViewGraphicsSettingsState> lastAcceptedPreview;
		std::uint64_t lastCommand = 0;
		std::uint64_t lastObservationError = 0;
		std::uint64_t authorizedProject = 0;
		Json authorizedTarget;
		GraphicsRequestId previewId = 0, managedId = 0;
		bool submitted = false;
		std::string failure;
	};
	Bridge::Bridge() : impl(std::make_unique<Impl>()) {}
	Bridge::~Bridge() = default;
	std::shared_ptr<Bridge> Bridge::FromEnvironment()
	{
		const auto* root = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_ROOT");
		const auto* run = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_RUN_NONCE");
		const auto* host = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_HOST_TYPE");
		if(!root || !run || !host || std::string_view(host) != "EditorGameView" || !Token(run)) return {};
		std::error_code error; const std::filesystem::path supplied(root);
		if(!supplied.is_absolute() || !std::filesystem::is_directory(supplied, error) || error) return {};
		auto bridge = std::shared_ptr<Bridge>(new Bridge()); bridge->impl->root = std::filesystem::weakly_canonical(supplied, error);
		if(error) return {};
		bridge->impl->run = run;
		TERRAENGINE_LOG(LogLevel::Debug, "Game View precedence observer attached for run " << bridge->impl->run);
		return bridge;
	}

	Control Bridge::Poll(const std::shared_ptr<const GameViewGraphicsSettingsState>& state,
		const std::shared_ptr<const GraphicsSettingsSnapshot>& game, bool popupOpen)
	{
		try
		{
			if(impl->command.is_null())
			{
				const auto observation = Read(impl->root, "precedence-observation.json", 1024u * 1024u);
				const auto command = Read(impl->root, "precedence-command.json", 64u * 1024u);
				// The rejected-image baseline is captured by the normal output owner,
				// not a popup action. Leave its command available to that observer.
				if(observation && observation->value("phase", "") == "BeforeRejectedImage") return {};
				if(!observation || !command || observation->value("schemaVersion", 0) != 1 || command->value("schemaVersion", 0) != 1
					|| observation->value("fixtureId", "") != "game-view-graphics-precedence-v1"
					|| command->value("fixtureId", "") != "game-view-graphics-precedence-command-v1"
					|| observation->value("runNonce", "") != impl->run || command->value("runNonce", "") != impl->run
					|| observation->value("hostType", "") != "EditorGameView" || command->value("hostType", "") != "EditorGameView") return {};
				const auto boot = observation->value("bootId", "");
				if(!Token(boot) || command->value("bootId", "") != boot || (!impl->boot.empty() && impl->boot != boot)) return {};
				const auto id = command->contains("commandId") ? Number(command->at("commandId")) : std::nullopt;
				if(!id || !*id || *id <= impl->lastCommand || !command->at("commandId").is_string()
					|| command->at("commandId").get<std::string>() != std::to_string(*id)
					|| !observation->contains("commandId") || Number(observation->at("commandId")) != id
					|| observation->value("caseId", "") != command->value("caseId", "")) return {};
				// Restoring object activity only starts camera registration.
				// Require the rebound view to finish native qualification before
				// checking the independently supplied managed camera identities.
				if(command->value("caseId", "") == "camera-restore"
					&& (!state || state->status != GameViewGraphicsStatus::Ready || !state->target || !state->effective)) return {};
				impl->boot = boot; impl->lastCommand = *id; impl->command = *command;
				TERRAENGINE_LOG(LogLevel::Debug, "Game View precedence observer accepted command " << *id << " for " << command->value("caseId", ""));
				impl->before = {{"game", Snapshot(game)}, {"preview", Preview(state)}, {"panel", impl->panel}};
				impl->previewId = impl->managedId = 0; impl->submitted = false; impl->failure.clear();
				if(command->contains("managedRequest") && command->at("managedRequest").is_object()
					&& command->at("managedRequest").contains("requestId")) impl->managedId = Number(command->at("managedRequest").at("requestId")).value_or(0);
				const auto action = command->value("action", "");
				if(action != "baselineObserve" && action != "panelOpen" && action != "displayedCameraSuspend" && action != "displayedCameraRestore")
				{
					if(!state || !command->contains("expectedPreviewRevision") || Number(command->at("expectedPreviewRevision")) != std::optional(state->revision)
						|| !command->contains("expectedLifecycle") || command->at("expectedLifecycle") != Lifecycle(state->lifecycle)
						|| !command->contains("expectedTarget") || !state->target || command->at("expectedTarget") != Target(*state->target))
						impl->failure = "The CTA expected revision/lifecycle/exact target no longer matches the real preview owner.";
				}
				else if(action == "baselineObserve" || action == "panelOpen")
				{
					bool authorized = NoCameraReadModel(*command, state, game) && impl->authorizedProject == state->projectGeneration
						&& !impl->authorizedTarget.is_null();
					if(state && state->target && state->target->camera && command->contains("cameraTargets") && command->at("cameraTargets").is_array())
						for(const auto& target : command->at("cameraTargets"))
							if(target.is_object() && target.value("scope", 0u) == 1u && target.contains("camera") && target["camera"] == Target(*state->target)["camera"]
								&& (!target.contains("view") || target["view"].is_null() || target["view"] == Target(*state->target)["view"])) authorized = true;
					if(authorized && state && state->target)
					{
						impl->authorizedProject = state->projectGeneration;
						impl->authorizedTarget = Target(*state->target);
					}
					if(!authorized) impl->failure = "The real displayed camera is not one of the independently observed managed camera targets.";
				}
			}
			if(!impl->failure.empty() || impl->submitted) return {};
			const auto action = impl->command.value("action", "");
			if(action == "displayedCameraSuspend" || action == "displayedCameraRestore") return {Action::Unsupported, {}};
			if(action == "panelClose") return {Action::Close, {}};
			if(action == "panelOpen" || (action == "baselineObserve" && !impl->panel.value("exists", false))) return {Action::Open, {}};
			if(action == "baselineObserve") return {};
			if(action != "previewPatch") { impl->failure = "The CTA action is unsupported."; return {}; }
			// A previous accepted edit can schedule an automatic native target
			// refresh. Wait for the actual popup controls to unlock. The retained
			// action can proceed only with the same revision, lifecycle and camera.
			if(!state || !state->target || Number(impl->command.at("expectedPreviewRevision")) != std::optional(state->revision)
				|| impl->command.at("expectedLifecycle") != Lifecycle(state->lifecycle)
				|| impl->command.at("expectedTarget") != Target(*state->target))
			{
				impl->failure = "The preview owner changed before the CTA controls became available.";
				return {};
			}
			if(state->status == GameViewGraphicsStatus::Pending) return {};
			if(!popupOpen) return {Action::Open, {}};
			Control control{Action::Patch, {}};
			if(!state || !state->descriptors || !impl->command.contains("values") || !impl->command["values"].is_array()
				|| impl->command["values"].empty() || impl->command["values"].size() > 128) throw std::runtime_error("Invalid bounded CTA values.");
			for(const auto& row : impl->command["values"])
			{
				const auto id = static_cast<GraphicsSettingId>(row.at("id").get<std::uint32_t>());
				const auto descriptor = std::find_if(state->descriptors->begin(), state->descriptors->end(), [id](const auto& d) { return d.id == id; });
				if(descriptor == state->descriptors->end()) throw std::runtime_error("The CTA field is absent from the real copied catalog.");
				const auto& v = row.at("value"); GraphicsValue value;
				switch(descriptor->valueKind)
				{
				case GraphicsValueKind::Boolean: if(!v.is_boolean()) throw std::runtime_error("CTA expected Boolean."); value = v.get<bool>(); break;
				case GraphicsValueKind::Unsigned32: { const auto n = Number(v); if(!n || *n > UINT32_MAX) throw std::runtime_error("CTA expected UInt32."); value = static_cast<std::uint32_t>(*n); break; }
				case GraphicsValueKind::Unsigned64: { const auto n = Number(v); if(!n) throw std::runtime_error("CTA expected UInt64."); value = *n; break; }
				case GraphicsValueKind::Scalar: if(!v.is_number() || !std::isfinite(v.get<float>())) throw std::runtime_error("CTA expected finite scalar."); value = v.get<float>(); break;
				default: throw std::runtime_error("This CTA does not implement string/asset authoring controls.");
				}
				control.patches.push_back({id, std::move(value)});
			}
			return control;
		}
		catch(const std::exception& e) { if(!impl->command.is_null()) impl->failure = e.what(); return {}; }
	}
	void Bridge::Submitted(const GraphicsRequestReceipt& receipt) { impl->previewId = receipt.requestId; impl->submitted = true; }
	void Bridge::Rejected(std::string detail) { impl->failure = std::move(detail); impl->submitted = true; }
	GraphicsRequestId Bridge::PreviewReceiptId() const { return impl->previewId; }
	GraphicsRequestId Bridge::ManagedReceiptId() const { return impl->managedId; }

	void Bridge::Observe(const std::shared_ptr<const GameViewGraphicsSettingsState>& state,
		const std::shared_ptr<const GraphicsSettingsSnapshot>& game, bool backendAvailable, bool drawn, bool open,
		std::uint64_t serial, bool first, std::vector<PanelField> fields, const std::optional<GraphicsRequestReceipt>& previewReceipt,
		const std::optional<GraphicsRequestReceipt>& managedReceipt, const PanelObservationContext& context)
	{
		try
		{
			if(drawn)
			{
				Json rows = Json::array();
				for(const auto& f : fields) rows.push_back({{"id", static_cast<unsigned>(f.id)}, {"effective", f.effective ? Value(*f.effective) : Json(nullptr)},
					{"requested", f.requested ? Value(*f.requested) : Json(nullptr)}, {"overrideValue", f.overrideValue ? Value(*f.overrideValue) : Json(nullptr)},
					{"source", Source(f.source)}, {"reason", Reason(f.reason)}, {"reasonCode", static_cast<unsigned>(f.reason)}, {"clearReason", Clear(f.clearReason)}});
				impl->panel = {{"exists", true}, {"open", open}, {"updateSerial", std::to_string(serial)},
					{"previewRevision", state ? std::to_string(state->revision) : "0"}, {"gameRevision", game ? std::to_string(game->revision) : "0"},
					{"firstAfterPublication", first}, {"fields", std::move(rows)}};
				if(first && state && state->effective) { impl->firstUpdates.push_back({Json{{"effectiveRevision", std::to_string(state->effective->revision)},
					{"target", state->target ? Target(*state->target) : Json(nullptr)}, {"panel", impl->panel}}, state->effective}); if(impl->firstUpdates.size() > 256) impl->firstUpdates.pop_front(); }
			}
			else { impl->panel["open"] = open; impl->panel["firstAfterPublication"] = false; }
			// The first panel serial remains immutable. A later UI update can add
			// an exact retained CPU consumption owner for the same settings pointer;
			// neither a nearby frame nor matching numeric revisions suffice.
			const Json sealed = SealedPublication(context, state ? state->effective : nullptr);
			if(!sealed.is_null())
			{
				impl->panel["sealedPublication"] = sealed;
				for(auto& first : impl->firstUpdates)
					if(state && first.owner == state->effective && first.record["target"] == (state->target ? Target(*state->target) : Json(nullptr))
						&& !first.record["panel"].contains("sealedPublication")) first.record["panel"]["sealedPublication"] = sealed;
			}
			Json scene = {{"proofScope", "RetainedAcceptedSettings"}, {"available", bool(context.sceneEffective && context.sceneView && context.sceneLifecycle && context.sceneRevision)},
				{"effective", Snapshot(context.sceneEffective)}, {"target", context.sceneView ? Target({GraphicsScope::Camera, {}, context.sceneView}) : Json(nullptr)},
				{"localRevision", context.sceneRevision ? Json(std::to_string(*context.sceneRevision)) : Json(nullptr)},
				{"lifecycle", context.sceneLifecycle ? Lifecycle(*context.sceneLifecycle) : Json(nullptr)}, {"currentDisplay", nullptr}};
			impl->panel["sceneSettings"] = scene;
			const bool pendingManaged = context.pendingSettings && context.pendingReceipt && context.pendingIntent
				&& context.pendingIntent->provenance.origin == GraphicsRequestOrigin::ManagedGameplay
				&& context.pendingReceipt->requestId == context.pendingIntent->requestId
				&& context.pendingReceipt->state != GraphicsRequestState::Applied && context.pendingReceipt->state != GraphicsRequestState::Rejected
				&& context.pendingReceipt->state != GraphicsRequestState::Cancelled && context.pendingReceipt->state != GraphicsRequestState::RestartRequired;
			if(drawn && pendingManaged && state && state->effective && game)
			{
				const bool reference = impl->lastAcceptedGame && impl->lastAcceptedPreview && context.pendingIntent->target.scope == GraphicsScope::Game
					&& impl->lastAcceptedGame->revision == context.pendingBaseRevision && impl->lastAcceptedGame->lifecycle == context.pendingIntent->lifecycle;
				const bool preserved = reference && SameAcceptedSettings(impl->lastAcceptedGame, game)
					&& SameAcceptedSettings(impl->lastAcceptedPreview->effective, state->effective)
					&& Preview(impl->lastAcceptedPreview)["overrides"] == Preview(state)["overrides"]
					&& Preview(impl->lastAcceptedPreview)["sources"] == Preview(state)["sources"];
				impl->pendingUpdates.push_back({{"proofScope", "ActualPendingPanelSample"}, {"requestId", std::to_string(context.pendingReceipt->requestId)},
					{"receipt", Receipt(*context.pendingReceipt)}, {"baseRevision", std::to_string(context.pendingBaseRevision)},
					{"panelUpdateSerial", std::to_string(serial)}, {"referenceAvailable", reference}, {"acceptedValuesPreserved", reference ? Json(preserved) : Json(nullptr)},
					{"game", Snapshot(game)}, {"preview", Preview(state)}, {"candidate", Snapshot(context.pendingSettings)}, {"sceneSettings", scene}, {"sealedPublication", sealed}});
				if(impl->pendingUpdates.size() > 16) impl->pendingUpdates.pop_front();
			}
			else if(drawn && game && state && state->effective && state->status != GameViewGraphicsStatus::Pending)
			{ impl->lastAcceptedGame = game; impl->lastAcceptedPreview = state; }
			if(impl->command.is_null()) return;
			const auto action = impl->command.value("action", "");
			bool ready = !impl->failure.empty() || action == "displayedCameraSuspend" || action == "displayedCameraRestore";
			if(action == "previewPatch") ready = ready || (previewReceipt && previewReceipt->requestId == impl->previewId
				&& (previewReceipt->state == GraphicsRequestState::Applied || previewReceipt->state == GraphicsRequestState::Rejected || previewReceipt->state == GraphicsRequestState::Cancelled)
				&& (previewReceipt->state != GraphicsRequestState::Applied || (drawn && state && state->effective && state->effective->publishedFrameId >= previewReceipt->appliedFrameId)));
			else if(action == "panelClose") ready = ready || !open;
			else if(action == "baselineObserve") ready = ready || (impl->panel.value("exists", false) && (open ? drawn : !drawn));
			else if(action == "panelOpen") ready = ready || (drawn && open);
			if(!ready) return;
			const bool managedAvailable = impl->managedId == 0 || (managedReceipt && managedReceipt->requestId == impl->managedId);
			if(managedAvailable && managedReceipt && managedReceipt->state != GraphicsRequestState::Applied
				&& managedReceipt->state != GraphicsRequestState::Rejected && managedReceipt->state != GraphicsRequestState::Cancelled
				&& managedReceipt->state != GraphicsRequestState::RestartRequired) return;
			// An Applied receipt can precede the renderer's next sealed frame.
			// Keep the command pending until its exact effective owner is consumed;
			// the retained first panel serial is enriched without being re-labelled.
			if(managedReceipt && managedReceipt->state == GraphicsRequestState::Applied && state && state->effective && sealed.is_null()) return;
			const bool unsupported = action == "displayedCameraSuspend" || action == "displayedCameraRestore";
			const bool waitingObserved = !backendAvailable && NoCameraReadModel(impl->command, state, game)
				&& impl->authorizedProject == state->projectGeneration && !impl->authorizedTarget.is_null();
			const auto status = unsupported || (!backendAvailable && !waitingObserved) || !managedAvailable ? "Unverified" : !impl->failure.empty() ? "Rejected" : "Observed";
			Json panel = impl->panel;
			if(state && state->effective) for(auto it = impl->firstUpdates.rbegin(); it != impl->firstUpdates.rend(); ++it)
				if(it->owner == state->effective && it->record["target"] == (state->target ? Target(*state->target) : Json(nullptr)))
				{ panel["firstPublicationUpdate"] = it->record["panel"]; break; }
			Json evidence{{"schemaVersion", 1}, {"fixtureId", "game-view-graphics-precedence-evidence-v1"}, {"runNonce", impl->run}, {"bootId", impl->boot},
				{"hostType", "EditorGameView"}, {"commandId", impl->command["commandId"]}, {"caseId", impl->command.value("caseId", "")},
				{"action", action}, {"backendAvailable", backendAvailable}, {"status", status},
				{"evidenceKind", waitingObserved ? "NoCameraReadModel" : "GameViewReadModel"}, {"noCameraReadModelObserved", waitingObserved},
				{"managedReceiptAvailable", managedAvailable},
				{"unverifiedReason", unsupported ? "No production camera operator path" : !backendAvailable && !waitingObserved ? "No qualified real backend view" : !managedAvailable ? "Canonical managed receipt unavailable" : ""},
				{"commandDisposition", unsupported ? "No production camera operator path is exposed by this bridge." : !impl->failure.empty() ? impl->failure
					: waitingObserved ? "Real WaitingForCamera read model only; no rendered frame is claimed." : "Real popup/native owner observation"},
				{"before", impl->before}, {"after", {{"game", Snapshot(game)}, {"preview", Preview(state)}, {"panel", panel}}}};
			evidence["pendingPanelObservations"] = Json::array();
			if(managedReceipt) for(const auto& row : impl->pendingUpdates)
				if(row["requestId"] == std::to_string(managedReceipt->requestId)) evidence["pendingPanelObservations"].push_back(row);
			evidence["pendingObservationScope"] = "Bounded actual UI samples only; absent/truncated samples do not prove the whole pending interval";
			evidence["sceneSettings"] = scene;
			if(previewReceipt) evidence["previewReceipt"] = Receipt(*previewReceipt);
			if(managedReceipt) evidence["managedReceipt"] = Receipt(*managedReceipt);
			if(waitingObserved) evidence["priorDisplayedTargetAuthorization"] = impl->authorizedTarget;
			const auto path = impl->root / ("precedence-evidence-" + std::to_string(impl->lastCommand) + ".json");
			Utilities::AtomicFileWriteTransaction transaction(path);
			if(!transaction.Commit(evidence.dump(2)).committed) throw std::runtime_error("Native evidence checkpoint could not be published.");
			impl->command = nullptr;
		}
		catch(const std::exception& error)
		{
			// An observer failure never substitutes an acknowledgement. Log once
			// per owned command so a failed join has a concrete diagnostic.
			if(impl->lastObservationError != impl->lastCommand)
			{
				impl->lastObservationError = impl->lastCommand;
				TERRAENGINE_LOG(LogLevel::Warning, "Game View precedence observation pending: " << error.what());
			}
		}
		catch(...) { /* Failed evidence I/O does not affect the editor UI. */ }
	}
}
#endif
