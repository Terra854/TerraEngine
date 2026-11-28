// Project-session preview intent is prepared from copied inputs. Only Capture
// consumes a matching native completion; UI admission never changes Game state.
#include "GraphicsSettings/GameViewGraphicsSettings.h"
#include "GraphicsSettings/GraphicsSettingsCatalog.h"
#include "GraphicsSettings/PostProcessColorSettings.h"
#include "GraphicsSettings/PostProcessEffectSettings.h"
#include "Frame/RenderFrameState.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <list>
#include <unordered_map>

namespace TerraEngine::Renderer::GraphicsSettings
{
	namespace
	{
		struct GameViewDeferredWork { GraphicsRequestId id; GameViewGraphicsRequest request; };
		bool SamePhysicalContext(const GameViewGraphicsContext& a, const GameViewGraphicsContext& b)
		{
			return a.projectGeneration == b.projectGeneration && a.lifecycle == b.lifecycle && a.target == b.target
				&& a.outputWidth == b.outputWidth && a.outputHeight == b.outputHeight
				&& bool(a.base) == bool(b.base);
		}
		bool SameContext(const GameViewGraphicsContext& a, const GameViewGraphicsContext& b)
		{
			if(!SamePhysicalContext(a, b) || a.descriptors != b.descriptors) return false;
			if(a.base == b.base) return true;
			const auto& left = *a.base; const auto& right = *b.base;
			// Re-publishing equivalent immutable values does not replace a native
			// context. Preserve accepted provenance and resource qualification too:
			// a new managed intent or changed capability catalog must still rebase.
			return left.target == right.target && left.lifecycle == right.lifecycle
				&& left.values == right.values && left.preset == right.preset
				&& left.internalWidth == right.internalWidth && left.internalHeight == right.internalHeight
				&& left.outputWidth == right.outputWidth && left.outputHeight == right.outputHeight
				&& left.sampleCount == right.sampleCount && left.postProcessResourceGeneration == right.postProcessResourceGeneration
				&& left.customPostProcessStages == right.customPostProcessStages && left.acceptedIntent == right.acceptedIntent;
		}

		bool HasCamera(const GameViewGraphicsContext& c)
		{
			return c.projectGeneration != 0 && c.projectGeneration == c.lifecycle.projectGeneration
				&& c.target && c.target->scope == GraphicsScope::Camera && c.target->camera
				&& c.target->camera->cameraId != TerraEngine::EMPTY_UUID && c.target->view
				&& c.target->view->lifetimeGeneration != 0 && c.target->view->viewType == RenderViewType::Game
				&& c.target->view->outputKind == RenderOutputKind::GameView && c.base && c.descriptors
				&& c.base->lifecycle == c.lifecycle && c.outputWidth != 0 && c.outputHeight != 0
				&& (c.base->target.scope == GraphicsScope::Game || c.base->target == *c.target);
		}
		bool PreviewField(const GraphicsSettingDescriptor& d)
		{
			// VRS is a per-view override here; its legacy persisted startup
			// descriptor never authorizes a global renderer/startup mutation.
			return d.id == GraphicsSettingId::VariableRateShading || ((d.cameraScope || IsGraphicsAASetting(d.id))
				&& (d.activation == GraphicsActivation::Live || d.activation == GraphicsActivation::Rebuild));
		}
		bool Contains(std::span<const GraphicsSettingValue> fields, GraphicsSettingId id)
		{
			return std::any_of(fields.begin(), fields.end(), [id](const auto& f) { return f.id == id; });
		}
		std::shared_ptr<const std::vector<GraphicsSettingDescriptor>> PreviewDescriptors(
			const std::shared_ptr<const std::vector<GraphicsSettingDescriptor>>& source)
		{
			// Adapt one immutable catalog copy without changing persisted/managed
			// startup metadata. Native qualification still owns whether On works.
			auto catalog = std::make_shared<std::vector<GraphicsSettingDescriptor>>();
			if(source) *catalog = *source;
			for(auto& field : *catalog)
				if(field.id == GraphicsSettingId::VariableRateShading)
				{
					if(!field.available) field.options = {false};
					else if(std::find(field.options.begin(), field.options.end(), GraphicsValue{false}) == field.options.end()) field.options.push_back(false);
					field.available = field.cameraScope = true; field.activation = GraphicsActivation::Rebuild;
				}
			return catalog;
		}
		void SetField(std::vector<GraphicsSettingValue>& fields, const GraphicsSettingValue& field)
		{
			const auto found = std::find_if(fields.begin(), fields.end(), [&](const auto& f) { return f.id == field.id; });
			if(found == fields.end()) fields.push_back(field); else *found = field;
		}
		GraphicsRequestReason ValidatePreviewValue(const GraphicsSettingDescriptor& d, const GraphicsValue& value)
		{
			if(!PreviewField(d)) return GraphicsRequestReason::InvalidScope;
			if(value.index() != static_cast<std::size_t>(d.valueKind)) return GraphicsRequestReason::InvalidValue;
			if(const auto* scalar = std::get_if<float>(&value); scalar && !std::isfinite(*scalar)) return GraphicsRequestReason::InvalidValue;
			const bool range = std::visit([&](const auto& typed) {
				using T = std::decay_t<decltype(typed)>;
				if constexpr(std::is_arithmetic_v<T>)
					return (!d.minimum || (std::holds_alternative<T>(*d.minimum) && typed >= std::get<T>(*d.minimum)))
						&& (!d.maximum || (std::holds_alternative<T>(*d.maximum) && typed <= std::get<T>(*d.maximum)));
				else return !d.minimum && !d.maximum;
			}, value);
			if(!range) return GraphicsRequestReason::InvalidValue;
			// Unqualified temporal implementations must still admit the native Off
			// tuple. These exact neutral values require no temporal feature owner.
			const bool neutral = (d.id == GraphicsSettingId::InternalResolutionScale && value == GraphicsValue{1.0f})
				|| (d.id == GraphicsSettingId::UpscalingSharpness && value == GraphicsValue{0.0f})
				|| (d.id == GraphicsSettingId::UpscalingMode && value == GraphicsValue{std::uint32_t{0}})
				|| (d.id == GraphicsSettingId::VariableRateShading && value == GraphicsValue{false});
			if(!d.available && !neutral) return d.unavailableReason == GraphicsRequestReason::None
				? GraphicsRequestReason::Unsupported : d.unavailableReason;
			if(!d.options.empty() && std::find(d.options.begin(), d.options.end(), value) == d.options.end())
				return GraphicsRequestReason::Unsupported;
			return GraphicsRequestReason::None;
		}
		GraphicsRequestReason ValidateTuple(std::span<const GraphicsSettingValue> values)
		{
			GraphicsAAConfiguration aa;
			if(const auto reason = ResolveGraphicsAAConfiguration(values, aa); reason != GraphicsRequestReason::None) return reason;
			if(const auto reason = ValidatePostProcessEffectValues(values); reason != GraphicsRequestReason::None) return reason;
			const auto color = ResolvePostProcessColorSettings(values);
			return color.minEV > color.maxEV ? GraphicsRequestReason::InvalidValue : GraphicsRequestReason::None;
		}
		void RefreshSources(GameViewGraphicsSettingsState& state, const std::vector<GameViewGraphicsFieldSource>& prior)
		{
			state.sources.clear();
			if(!state.effective) return;
			for(const auto& field : state.effective->values)
			{
				GameViewGraphicsFieldSource source{field.id};
				if(const auto old = std::find_if(prior.begin(), prior.end(), [&](const auto& row) { return row.id == field.id; });
					old != prior.end() && old->intent
					&& old->intent->lifecycle.projectGeneration == state.projectGeneration
					&& state.target && old->resolvedCamera == state.target->camera
					&& (old->intent->target.scope == GraphicsScope::Game || (state.target && old->intent->target.camera == state.target->camera)))
					source = *old;
				source.source = Contains(state.overrides, field.id) ? GameViewGraphicsSource::EditorPreview : source.inheritedSource;
				if(source.source == GameViewGraphicsSource::EditorPreview) source.clearReason = GameViewGraphicsClearReason::None;
				state.sources.push_back(std::move(source));
			}
		}
	}

	struct GameViewGraphicsSettingsOwner::Impl
	{
		using Work = GameViewDeferredWork;
		static_assert(std::is_nothrow_move_assignable_v<std::optional<Work>>);
		GameViewGraphicsContext context;
		std::shared_ptr<const GameViewGraphicsSettingsState> state = std::make_shared<GameViewGraphicsSettingsState>();
		std::list<Work> queue;
		std::unordered_map<GraphicsRequestId, GraphicsRequestReceipt> receipts;
		std::optional<GameViewGraphicsCandidate> pending;
		// Keep the admitted operation, not a diff reconstructed from a prepared
		// image. Reset and Follow retain their meaning when a base is refreshed.
		std::optional<Work> pendingWork;
		std::optional<GameViewGraphicsCompletion> completion;
		std::uint64_t nextId = 1, nextCandidate = 1, nextProjectionRevision = 1;
		bool needsProjection = true;
		// Sources survive physical requalification without asserting that an old
		// image is active. Project replacement clears this diagnostic intent.
		std::vector<GameViewGraphicsFieldSource> retainedSources;

		GraphicsRequestReason RequestReason(const GameViewGraphicsRequest& r) const
		{
			if(r.projectGeneration != context.projectGeneration || r.lifecycle != context.lifecycle || r.target != context.target)
				return GraphicsRequestReason::StaleLifetime;
			if(r.expectedRevision != state->revision) return GraphicsRequestReason::StaleRevision;
			if(!HasCamera(context)) return GraphicsRequestReason::TargetUnavailable;
			return GraphicsRequestReason::None;
		}
		void Fail(GraphicsRequestId id, GraphicsRequestReason reason, std::string detail, GraphicsRequestState terminal = GraphicsRequestState::Rejected)
		{
			if(!id) return;
			auto& receipt = receipts.at(id);
			receipt.state = terminal; receipt.reason = reason; receipt.detail = std::move(detail);
		}
	};

	struct GameViewManagedReconciliation::Prepared
	{
		const void* owner = nullptr;
		std::shared_ptr<const GameViewGraphicsSettingsState> baseline;
		GameViewGraphicsContext baselineContext;
		std::list<GameViewDeferredWork> queue;
		std::vector<std::pair<GraphicsRequestId, GraphicsRequestReceipt>> receiptUpdates;
		std::vector<GameViewGraphicsFieldSource> retainedSources;
		std::uint64_t nextProjectionRevision = 0;
		GraphicsRequestId admissionCutoff = 0;
		GameViewGraphicsContext publicationContext;
		std::shared_ptr<const GraphicsAcceptedIntent> intent;
		std::shared_ptr<const GameViewGraphicsSettingsState> publicationState;
		std::shared_ptr<const GraphicsSettingsSnapshot> publicationSnapshot;
		bool qualified = false, consumed = false;
	};

	GameViewGraphicsSettingsOwner::GameViewGraphicsSettingsOwner() : impl(std::make_unique<Impl>()) {}
	GameViewGraphicsSettingsOwner::~GameViewGraphicsSettingsOwner() = default;
	std::shared_ptr<const GameViewGraphicsSettingsState> GameViewGraphicsSettingsOwner::Read() const { return impl->state; }
	std::optional<GraphicsRequestReceipt> GameViewGraphicsSettingsOwner::ReadReceipt(GraphicsRequestId id) const
	{
		const auto found = impl->receipts.find(id);
		return found == impl->receipts.end() ? std::nullopt : std::optional(found->second);
	}

	GraphicsRequestReceipt GameViewGraphicsSettingsOwner::Enqueue(GameViewGraphicsRequest request)
	{
		GraphicsRequestReceipt receipt;
		receipt.requestId = receipt.sequence = impl->nextId++;
		receipt.activation = GraphicsActivation::Rebuild;
		receipt.requestedRevision = request.expectedRevision + 1;
		receipt.reason = impl->RequestReason(request);
		if(request.resetAll && (!request.patches.empty() || !request.followSettings.empty())) receipt.reason = GraphicsRequestReason::InvalidValue;
		if(!request.resetAll && request.patches.empty() && request.followSettings.empty()) receipt.reason = GraphicsRequestReason::InvalidValue;
		for(const auto& field : request.patches) receipt.affectedSettings.push_back(field.id);
		receipt.affectedSettings.insert(receipt.affectedSettings.end(), request.followSettings.begin(), request.followSettings.end());
		if(request.resetAll) for(const auto& field : impl->state->overrides) receipt.affectedSettings.push_back(field.id);
		receipt.state = receipt.reason == GraphicsRequestReason::None ? GraphicsRequestState::Accepted : GraphicsRequestState::Rejected;
		auto state = std::make_shared<GameViewGraphicsSettingsState>(*impl->state);
		state->lastReceipt = receipt;
		if(receipt.state == GraphicsRequestState::Accepted) { state->pendingRequestId = receipt.requestId; state->status = GameViewGraphicsStatus::Pending; }
		impl->receipts.emplace(receipt.requestId, receipt);
		try { if(receipt.state == GraphicsRequestState::Accepted) impl->queue.push_back({receipt.requestId, std::move(request)}); }
		catch(...) { impl->receipts.erase(receipt.requestId); throw; }
		impl->state = std::move(state);
		return receipt;
	}

	void GameViewGraphicsSettingsOwner::Capture(const GameViewGraphicsContext& context)
	{
		const bool changed = !SameContext(impl->context, context);
		if(!changed && !impl->completion) { impl->context = context; return; }
		auto state = std::make_shared<GameViewGraphicsSettingsState>(*impl->state);
		if(changed)
		{
			const bool physicalChange = !SamePhysicalContext(impl->context, context);
			if(state->projectGeneration != context.projectGeneration)
			{
				state = std::make_shared<GameViewGraphicsSettingsState>();
				state->projectGeneration = context.projectGeneration;
				impl->retainedSources.clear();
			}
			std::list<GameViewDeferredWork> retry;
			if(impl->pending && impl->pending->requestId)
			{
				if(physicalChange)
				{
					impl->Fail(impl->pending->requestId, GraphicsRequestReason::StaleLifetime, "The exact preview context was replaced.", GraphicsRequestState::Cancelled);
					state->lastReceipt = impl->receipts.at(impl->pending->requestId);
				}
				else if(impl->pendingWork)
				{
					// Allocate the retry before releasing the old candidate. Its old
					// completion is discarded; the original UI recipe must qualify
					// again against the new base/catalog for this same physical owner.
					retry.push_back(*impl->pendingWork);
					retry.front().request.expectedRevision = state->revision;
				}
			}
			impl->queue.splice(impl->queue.begin(), retry);
			impl->pending.reset(); impl->pendingWork.reset(); impl->completion.reset(); impl->needsProjection = true;
			if(physicalChange)
			{
				// Camera loss must settle old UI intent even while no new native
				// candidate can run. Session overrides themselves remain retained.
				for(const auto& work : impl->queue)
				{
					impl->Fail(work.id, GraphicsRequestReason::StaleLifetime, {}, GraphicsRequestState::Cancelled);
					state->lastReceipt = impl->receipts.at(work.id);
				}
				impl->queue.clear();
			}
			state->lifecycle = context.lifecycle; state->target = context.target;
			if(context.descriptors != impl->context.descriptors || !state->descriptors)
			{
				state->descriptors = PreviewDescriptors(context.descriptors);
			}
			if(physicalChange)
			{
				state->effective.reset(); state->sources.clear(); state->qualifiedBackendGeneration = 0;
			}
			// A new base revision or capability catalog does not retire an already
			// usable image for the exact same physical destination.
			state->requested = state->effective; state->pendingRequestId = 0;
			state->status = HasCamera(context) ? GameViewGraphicsStatus::Pending : GameViewGraphicsStatus::WaitingForCamera;
		}
		else if(impl->pending && impl->completion)
		{
			const auto& candidate = *impl->pending;
			const auto& completion = *impl->completion;
			const bool ready = completion.succeeded && completion.qualifiedBackendGeneration != 0
				&& completion.qualifiedBackendGeneration == context.lifecycle.backendResourceGeneration && completion.frameId != 0;
			std::optional<GraphicsRequestReceipt> receipt;
			if(candidate.requestId) receipt = impl->receipts.at(candidate.requestId);
			if(ready)
			{
				auto settings = std::make_shared<GraphicsSettingsSnapshot>(*candidate.snapshot);
				settings->publishedFrameId = completion.frameId;
				settings->postProcessResourceGeneration = completion.qualifiedBackendGeneration;
				state->overrides = candidate.overrides;
				state->effective = state->requested = std::move(settings);
				state->qualifiedBackendGeneration = completion.qualifiedBackendGeneration;
				if(candidate.requestId) ++state->revision;
				RefreshSources(*state, impl->retainedSources);
				state->status = GameViewGraphicsStatus::Ready;
				if(receipt) { receipt->state = GraphicsRequestState::Applied; receipt->reason = GraphicsRequestReason::None;
					receipt->effectiveRevision = state->revision; receipt->appliedFrameId = completion.frameId; }
			}
			else
			{
				state->requested = state->effective; state->status = GameViewGraphicsStatus::Rejected;
				if(receipt) { receipt->state = GraphicsRequestState::Rejected;
					receipt->reason = completion.reason == GraphicsRequestReason::None ? GraphicsRequestReason::PreparationFailed : completion.reason;
					receipt->detail = completion.detail; }
			}
			state->pendingRequestId = 0;
			if(receipt) state->lastReceipt = *receipt;
			auto retainedSources = ready ? state->sources : impl->retainedSources;
			// Every allocation above precedes the nonthrowing accepted-owner swap.
			if(receipt) impl->receipts.at(candidate.requestId) = std::move(*receipt);
			impl->retainedSources.swap(retainedSources);
			impl->pending.reset(); impl->pendingWork.reset(); impl->completion.reset(); impl->needsProjection = false;
		}
		impl->context = context;
		impl->state = std::move(state);
	}

	std::optional<GameViewGraphicsCandidate> GameViewGraphicsSettingsOwner::Prepare()
	{
		if(impl->pending || !HasCamera(impl->context)) return std::nullopt;
		while(impl->needsProjection || !impl->queue.empty())
		{
			const GraphicsRequestId id = impl->queue.empty() ? 0 : impl->queue.front().id;
			std::shared_ptr<GameViewGraphicsSettingsState> rejectedState;
			std::optional<GraphicsRequestReceipt> rejectedReceipt;
			try
			{
				// Reserve a complete rejection publication before consuming intent.
				// If even this copy cannot allocate, leave the head accepted/queued
				// and retry at a later boundary instead of spinning under pressure.
				rejectedState = std::make_shared<GameViewGraphicsSettingsState>(*impl->state);
				rejectedState->requested = rejectedState->effective;
				rejectedState->status = GameViewGraphicsStatus::Rejected;
				rejectedState->pendingRequestId = 0;
				if(id)
				{
					rejectedReceipt = impl->receipts.at(id);
					rejectedReceipt->state = GraphicsRequestState::Rejected;
					rejectedReceipt->reason = GraphicsRequestReason::PreparationFailed;
					rejectedReceipt->detail.clear();
					rejectedState->lastReceipt = *rejectedReceipt;
				}
			}
			catch(...) { return std::nullopt; }
			try
			{
				auto overrides = impl->state->overrides;
				std::optional<GameViewDeferredWork> workRecipe;
				GraphicsRequestReason reason = GraphicsRequestReason::None;
				if(!impl->queue.empty())
				{
					workRecipe.emplace(std::move(impl->queue.front())); impl->queue.pop_front();
					const auto& work = *workRecipe;
					reason = impl->RequestReason(work.request);
					std::vector<GraphicsSettingId> seen;
					const auto validate = [&](GraphicsSettingId field, const GraphicsValue* value) {
						if(reason != GraphicsRequestReason::None) return;
						if(std::find(seen.begin(), seen.end(), field) != seen.end()) { reason = GraphicsRequestReason::InvalidSetting; return; }
						seen.push_back(field);
						const auto* descriptor = FindGraphicsSetting(*impl->context.descriptors, field);
						if(!descriptor) reason = GraphicsRequestReason::InvalidSetting;
						else if(!PreviewField(*descriptor)) reason = GraphicsRequestReason::InvalidScope;
						else if(value) reason = ValidatePreviewValue(*descriptor, *value);
					};
					for(const auto& field : work.request.patches) validate(field.id, &field.value);
					for(const auto field : work.request.followSettings) validate(field, nullptr);
					if(work.request.resetAll) overrides.clear();
					for(const auto field : work.request.followSettings) std::erase_if(overrides, [field](const auto& value) { return value.id == field; });
					for(const auto& field : work.request.patches) SetField(overrides, field);
				}
				auto settings = std::make_shared<GraphicsSettingsSnapshot>(*impl->context.base);
				for(const auto& field : overrides)
				{
					const auto* descriptor = FindGraphicsSetting(*impl->context.descriptors, field.id);
					if(reason == GraphicsRequestReason::None) reason = descriptor
						? ValidatePreviewValue(*descriptor, field.value) : GraphicsRequestReason::InvalidSetting;
					SetField(settings->values, field);
				}
				GraphicsAAConfiguration aa;
				if(reason == GraphicsRequestReason::None) reason = ResolveGraphicsAAConfiguration(settings->values, aa);
				if(reason == GraphicsRequestReason::None) reason = ValidatePostProcessEffectValues(settings->values);
				const auto color = ResolvePostProcessColorSettings(settings->values);
				if(reason == GraphicsRequestReason::None && color.minEV > color.maxEV) reason = GraphicsRequestReason::InvalidValue;
				if(reason != GraphicsRequestReason::None)
				{
					impl->Fail(id, reason, "The complete preview tuple is invalid or unavailable.");
					if(!id) impl->needsProjection = false;
					auto state = std::make_shared<GameViewGraphicsSettingsState>(*impl->state);
					state->status = GameViewGraphicsStatus::Rejected; state->pendingRequestId = 0;
					if(id) state->lastReceipt = impl->receipts.at(id);
					impl->state = std::move(state);
					continue;
				}
				settings->target = *impl->context.target; settings->lifecycle = impl->context.lifecycle;
				settings->revision = impl->nextProjectionRevision++; settings->publishedFrameId = 0;
				settings->postProcessResourceGeneration = 0;
				// A Game command accepted while no consumer existed intentionally has
				// no certificate. Retain its provenance so the returning view can use
				// this automatic projection only after real native qualification.
				if(!impl->context.base->acceptedIntent || impl->context.base->postProcessResourceGeneration != 0
					|| impl->context.base->acceptedIntent->provenance.origin != GraphicsRequestOrigin::ManagedGameplay)
					settings->acceptedIntent.reset();
				settings->outputWidth = impl->context.outputWidth; settings->outputHeight = impl->context.outputHeight;
				settings->internalWidth = ResolveGraphicsAAInternalDimension(settings->outputWidth, aa);
				settings->internalHeight = ResolveGraphicsAAInternalDimension(settings->outputHeight, aa); settings->sampleCount = aa.sampleCount;
				GameViewGraphicsCandidate candidate{impl->nextCandidate++, id, impl->state->revision, impl->context, std::move(overrides), std::move(settings)};
				std::optional<GameViewGraphicsCandidate> result(candidate);
				auto state = std::make_shared<GameViewGraphicsSettingsState>(*impl->state);
				state->requested = candidate.snapshot; state->pendingRequestId = id; state->status = GameViewGraphicsStatus::Pending;
				if(id) { auto& receipt = impl->receipts.at(id); receipt.state = GraphicsRequestState::PendingRebuild; state->lastReceipt = receipt; }
				impl->pending.emplace(std::move(candidate)); impl->pendingWork = std::move(workRecipe); impl->state = std::move(state);
				return result;
			}
			catch(...)
			{
				// Preparation has no accepted candidate yet. These reserved moves
				// require no allocation and keep UI status and receipt coherent while
				// retaining the last usable settings, sparse overrides and sources.
				static_assert(std::is_nothrow_move_assignable_v<GraphicsRequestReceipt>);
				if(id && !impl->queue.empty() && impl->queue.front().id == id) impl->queue.pop_front();
				if(rejectedReceipt) impl->receipts.at(id) = std::move(*rejectedReceipt);
				impl->state = std::move(rejectedState);
				if(!id) impl->needsProjection = false;
			}
		}
		return std::nullopt;
	}

	GameViewGraphicsContext GameViewGraphicsSettingsOwner::CurrentContext() const { return impl->context; }

	GameViewManagedReconciliationResult GameViewGraphicsSettingsOwner::StageManaged(const GameViewManagedReconciliationInput& input) const
	{
		GameViewManagedReconciliationResult result;
		if(!input.intent || input.intent->provenance.origin != GraphicsRequestOrigin::ManagedGameplay || !HasCamera(impl->context)) return result;
		if(input.intent->target.scope == GraphicsScope::Camera && input.intent->target.camera != impl->context.target->camera) return result;
		if(input.intent->target.scope != GraphicsScope::Game && input.intent->target.scope != GraphicsScope::Camera) return result;
		if(input.intent->requestId == 0 || input.intent->sequence == 0)
			return {{}, GraphicsRequestReason::InvalidValue, "A managed participant requires an identified canonical command."};
		if(input.intent->target.scope == GraphicsScope::Game && (input.intent->target.camera || input.intent->target.view))
			return {{}, GraphicsRequestReason::InvalidScope, "A Game command cannot carry a camera/view owner."};
		if(!HasCamera(input.context) || !SamePhysicalContext(input.context, impl->context) || input.intent->lifecycle != impl->context.lifecycle)
			return {{}, GraphicsRequestReason::StaleLifetime, "The managed preview participant no longer owns this exact displayed view."};
		try
		{
			std::vector<GraphicsSettingId> affected;
			const auto& footprint = input.intent->affectedSettings;
			// Camera writes own the exact component. Game writes affect only the
			// inherited IDs explicitly resolved by the protected parent producer.
			const auto fields = input.intent->target.scope == GraphicsScope::Camera
				? std::span<const GraphicsSettingId>(footprint) : std::span<const GraphicsSettingId>(input.affectedInheritedSettings);
			for(const auto id : fields)
			{
				if(id == GraphicsSettingId::Invalid || std::find(footprint.begin(), footprint.end(), id) == footprint.end()
					|| std::find(affected.begin(), affected.end(), id) != affected.end())
					return {{}, GraphicsRequestReason::InvalidSetting, "The authoritative inherited footprint is invalid or duplicated."};
				affected.push_back(id);
			}
			if(affected.empty() && impl->state->overrides.empty()) return result;
			auto candidate = std::make_shared<GameViewManagedReconciliation>();
			candidate->context = input.context; candidate->intent = input.intent;
			auto overrides = impl->state->overrides;
			std::erase_if(overrides, [&](const auto& field) {
				if(std::find(affected.begin(), affected.end(), field.id) == affected.end()) return false;
				candidate->clearedFields.push_back({field.id, GameViewGraphicsClearReason::ManagedWrite}); return true;
			});
			const auto merged = [&](const std::vector<GraphicsSettingValue>& sparse) {
				auto values = input.context.base->values;
				for(const auto& field : sparse) SetField(values, field);
				return values;
			};
			using Id = GraphicsSettingId;
			const std::array<std::vector<Id>, 3> groups{{
				{Id::AntiAliasingMode, Id::UpscalingMode, Id::InternalResolutionScale, Id::UpscalingSharpness, Id::VariableRateShading},
				{Id::AutoExposureMinEV, Id::AutoExposureMaxEV}, {Id::LensDirtEnabled, Id::LensDirtIntensity, Id::LensDirtTexture}}};
			const auto groupValid = [&](std::size_t index, const std::vector<GraphicsSettingValue>& sparse) {
				const auto values = merged(sparse);
				if(index == 0) { GraphicsAAConfiguration aa; return ResolveGraphicsAAConfiguration(values, aa) == GraphicsRequestReason::None; }
				if(index == 1) { const auto color = ResolvePostProcessColorSettings(values); return color.minEV <= color.maxEV; }
				return ValidatePostProcessEffectValues(values) == GraphicsRequestReason::None;
			};
			for(std::size_t group = 0; group < groups.size(); ++group)
			{
				const auto& ids = groups[group];
				if(std::none_of(affected.begin(), affected.end(), [&](Id id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); })
					|| groupValid(group, overrides)) continue;
				std::vector<Id> removable;
				for(const auto id : ids) if(Contains(overrides, id)) removable.push_back(id);
				std::sort(removable.begin(), removable.end());
				bool resolved = false;
				// At most five coupled controls: exhaust only this affected group,
				// preferring the fewest removals and stable ID order. Compatible
				// overrides outside that group are never sacrificed to make it pass.
				for(unsigned count = 1; count <= removable.size() && !resolved; ++count)
					for(unsigned mask = 1; mask < (1u << removable.size()); ++mask)
					{
						if(static_cast<unsigned>(std::popcount(mask)) != count) continue;
						auto trial = overrides;
						std::erase_if(trial, [&](const auto& field) {
							for(std::size_t i = 0; i < removable.size(); ++i) if((mask & (1u << i)) && field.id == removable[i]) return true;
							return false;
						});
						if(!groupValid(group, trial)) continue;
						for(std::size_t i = 0; i < removable.size(); ++i) if(mask & (1u << i))
							candidate->clearedFields.push_back({removable[i], GameViewGraphicsClearReason::IncompatibleCoupledOverride});
						overrides = std::move(trial); resolved = true; break;
					}
				if(!resolved) return {{}, GraphicsRequestReason::Unsupported, "The proposed inherited tuple cannot be resolved by clearing affected preview overrides."};
			}
			for(const auto& field : overrides)
			{
				const auto* descriptor = FindGraphicsSetting(*input.context.descriptors, field.id);
				const auto reason = descriptor ? ValidatePreviewValue(*descriptor, field.value) : GraphicsRequestReason::InvalidSetting;
				if(reason != GraphicsRequestReason::None) return {{}, reason, "A surviving preview override is unavailable in the proposed view."};
			}
			auto settings = std::make_shared<GraphicsSettingsSnapshot>(*input.context.base);
			settings->values = merged(overrides);
			if(const auto reason = ValidateTuple(settings->values); reason != GraphicsRequestReason::None)
				return {{}, reason, "The complete reconciled preview is invalid."};
			GraphicsAAConfiguration aa; ResolveGraphicsAAConfiguration(settings->values, aa);
			settings->target = *input.context.target; settings->lifecycle = input.context.lifecycle;
			settings->revision = impl->nextProjectionRevision; settings->publishedFrameId = 0;
			settings->postProcessResourceGeneration = 0; settings->acceptedIntent = input.intent;
			settings->outputWidth = input.context.outputWidth; settings->outputHeight = input.context.outputHeight;
			settings->internalWidth = ResolveGraphicsAAInternalDimension(settings->outputWidth, aa);
			settings->internalHeight = ResolveGraphicsAAInternalDimension(settings->outputHeight, aa); settings->sampleCount = aa.sampleCount;
			auto state = std::make_shared<GameViewGraphicsSettingsState>(*impl->state);
			if(input.context.descriptors != impl->context.descriptors) state->descriptors = PreviewDescriptors(input.context.descriptors);
			state->overrides = std::move(overrides); ++state->revision;
			state->effective = state->requested = settings; state->status = GameViewGraphicsStatus::Pending;
			state->qualifiedBackendGeneration = 0; state->pendingRequestId = 0;
			RefreshSources(*state, impl->retainedSources);
			for(auto& source : state->sources)
			{
				if(std::find(affected.begin(), affected.end(), source.id) != affected.end())
				{
					source.source = source.inheritedSource = GameViewGraphicsSource::ManagedGameplay;
					source.intent = input.intent; source.clearReason = GameViewGraphicsClearReason::ManagedWrite;
					source.resolvedCamera = input.context.target->camera;
				}
				if(const auto clear = std::find_if(candidate->clearedFields.begin(), candidate->clearedFields.end(), [&](const auto& row) { return row.id == source.id; });
					clear != candidate->clearedFields.end()) { source.clearReason = clear->reason; source.intent = input.intent;
						source.resolvedCamera = input.context.target->camera; }
			}
			auto prepared = std::make_shared<GameViewManagedReconciliation::Prepared>();
			prepared->owner = impl.get(); prepared->baseline = impl->state; prepared->baselineContext = impl->context;
			prepared->admissionCutoff = impl->nextId;
			prepared->nextProjectionRevision = impl->nextProjectionRevision + 1; prepared->retainedSources = state->sources;
			std::vector<Id> superseded = affected;
			for(const auto& clear : candidate->clearedFields)
				if(std::find(superseded.begin(), superseded.end(), clear.id) == superseded.end()) superseded.push_back(clear.id);
			const auto retain = [&](GameViewDeferredWork work) {
				const auto& receipt = impl->receipts.at(work.id);
				const bool overlap = work.request.resetAll || std::any_of(receipt.affectedSettings.begin(), receipt.affectedSettings.end(),
					[&](Id id) { return std::find(superseded.begin(), superseded.end(), id) != superseded.end(); });
				auto proposedReceipt = receipt;
				if(overlap)
				{
					proposedReceipt.state = GraphicsRequestState::Cancelled; proposedReceipt.reason = GraphicsRequestReason::ConflictingRequest;
					proposedReceipt.detail = "An accepted managed write superseded this older preview edit.";
				}
				else
				{
					// Disjoint edits keep their receipt and intent, but must prepare
					// again from the new complete base rather than replay old pixels.
					work.request.expectedRevision = state->revision;
					proposedReceipt.state = GraphicsRequestState::Accepted;
					proposedReceipt.requestedRevision = state->revision + 1;
					prepared->queue.push_back(std::move(work));
				}
				if(!state->lastReceipt || state->lastReceipt->requestId <= proposedReceipt.requestId) state->lastReceipt = proposedReceipt;
				prepared->receiptUpdates.emplace_back(proposedReceipt.requestId, std::move(proposedReceipt));
			};
			if(impl->pending && impl->pending->requestId && impl->pendingWork)
				retain(*impl->pendingWork);

			for(const auto& work : impl->queue) retain(work);
			prepared->publicationContext = input.context; prepared->intent = input.intent;
			prepared->publicationState = state; prepared->publicationSnapshot = settings;
			candidate->snapshot = std::move(settings); candidate->state = std::move(state); candidate->prepared = std::move(prepared);
			result.candidate = std::move(candidate); return result;
		}
		catch(...) { return {{}, GraphicsRequestReason::PreparationFailed, {}}; }
	}

	bool GameViewGraphicsSettingsOwner::CanCommitManaged(const std::shared_ptr<const GameViewManagedReconciliation>& candidate) const noexcept
	{
		if(!candidate || !candidate->prepared) return false;
		const auto& prepared = *candidate->prepared;
		for(const auto& update : prepared.receiptUpdates)
		{
			const auto current = impl->receipts.find(update.first);
			if(current == impl->receipts.end() || current->second.state == GraphicsRequestState::Applied
				|| current->second.state == GraphicsRequestState::Rejected || current->second.state == GraphicsRequestState::Cancelled) return false;
		}
		return prepared.owner == impl.get() && !prepared.consumed && prepared.baseline
			&& prepared.baseline->revision == impl->state->revision && prepared.baseline->projectGeneration == impl->state->projectGeneration
			&& SameContext(prepared.baselineContext, impl->context) && SamePhysicalContext(candidate->context, impl->context)
			&& candidate->state == prepared.publicationState && candidate->snapshot == prepared.publicationSnapshot
			&& candidate->intent == prepared.intent && candidate->context.base == prepared.publicationContext.base
			&& SameContext(candidate->context, prepared.publicationContext) && candidate->context.frameId == prepared.publicationContext.frameId
			&& candidate->state && candidate->state->revision == impl->state->revision + 1;
	}

	GameViewManagedReconciliationResult GameViewGraphicsSettingsOwner::QualifyManaged(
		const std::shared_ptr<const GameViewManagedReconciliation>& candidate, std::uint64_t generation, std::uint64_t frameId) const
	{
		if(!CanCommitManaged(candidate)) return {{}, GraphicsRequestReason::StaleRevision, "The preview changed before joint qualification."};
		if(generation == 0 || generation != candidate->context.lifecycle.backendResourceGeneration || frameId == 0 || frameId < candidate->context.frameId)
			return {{}, GraphicsRequestReason::StaleLifetime, "Joint qualification does not match the exact native generation/frame."};
		try
		{
			auto qualified = std::make_shared<GameViewManagedReconciliation>(*candidate);
			qualified->prepared = std::make_shared<GameViewManagedReconciliation::Prepared>(*candidate->prepared);
			qualified->prepared->qualified = true;
			auto settings = std::make_shared<GraphicsSettingsSnapshot>(*candidate->snapshot);
			settings->publishedFrameId = frameId; settings->postProcessResourceGeneration = generation;
			auto state = std::make_shared<GameViewGraphicsSettingsState>(*candidate->state);
			state->effective = state->requested = settings; state->qualifiedBackendGeneration = generation; state->status = GameViewGraphicsStatus::Ready;
			qualified->snapshot = std::move(settings); qualified->state = std::move(state); qualified->context.frameId = frameId;
			qualified->prepared->publicationContext = qualified->context;
			qualified->prepared->publicationState = qualified->state; qualified->prepared->publicationSnapshot = qualified->snapshot;
			return {std::move(qualified), GraphicsRequestReason::None, {}};
		}
		catch(...) { return {{}, GraphicsRequestReason::PreparationFailed, {}}; }
	}

	bool GameViewGraphicsSettingsOwner::CommitManaged(const std::shared_ptr<const GameViewManagedReconciliation>& candidate) noexcept
	{
		if(!CanCommitManaged(candidate) || !candidate->prepared->qualified) return false;
		static_assert(std::is_nothrow_move_assignable_v<GraphicsRequestReceipt>);
		static_assert(std::is_nothrow_copy_assignable_v<GameViewGraphicsContext>);
		auto& prepared = *candidate->prepared;
		// The parent calls this only inside its successful canonical commit,
		// holding the same graphics mutex used for ingress. Every owner and
		// cancellation receipt already exists; none of these swaps allocate.
		for(auto& [id, receipt] : prepared.receiptUpdates)
			impl->receipts.find(id)->second = std::move(receipt);
		// Admission after native staging does not change accepted revision. Keep
		// those new nodes and receipts intact; their old expected revision makes
		// normal Prepare reject them before they can restore a superseded value.
		for(auto it = impl->queue.begin(); it != impl->queue.end();)
			if(it->id < prepared.admissionCutoff) it = impl->queue.erase(it); else ++it;
		prepared.queue.splice(prepared.queue.end(), impl->queue);
		impl->queue.swap(prepared.queue); impl->retainedSources.swap(prepared.retainedSources);
		if(impl->pending && impl->pending->requestId >= prepared.admissionCutoff)
		{
			auto& late = impl->receipts.find(impl->pending->requestId)->second;
			late.state = GraphicsRequestState::Cancelled; late.reason = GraphicsRequestReason::StaleRevision; late.detail.clear();
		}
		impl->state = candidate->state; impl->context = candidate->context;
		impl->pending.reset(); impl->pendingWork.reset(); impl->completion.reset(); impl->needsProjection = false;
		impl->nextProjectionRevision = std::max(impl->nextProjectionRevision, prepared.nextProjectionRevision); prepared.consumed = true;
		return true;
	}

	std::optional<GameViewGraphicsCandidate> GameViewGraphicsSettingsOwner::Pending() const { return impl->pending; }
	void GameViewGraphicsSettingsOwner::Complete(GameViewGraphicsCompletion completion)
	{
		// Late or duplicate completions cannot settle a different context. The
		// immutable canonical pending owner supplies every value at Capture.
		if(impl->pending && impl->pending->candidateId == completion.candidateId && !impl->completion)
			impl->completion.emplace(std::move(completion));
	}
}

std::shared_ptr<const TerraEngine::Renderer::GraphicsSettings::GameViewGraphicsSettingsState>
RenderSystem::ReadGameViewGraphicsSettings() const
{
	std::lock_guard lock(graphicsSettingsState->mutex);
	return graphicsSettingsState->gameView.Read();
}

TerraEngine::Renderer::GraphicsSettings::GraphicsRequestReceipt RenderSystem::QueueGameViewGraphicsSettings(
	TerraEngine::Renderer::GraphicsSettings::GameViewGraphicsRequest request)
{
	std::lock_guard lock(graphicsSettingsState->mutex);
	return graphicsSettingsState->gameView.Enqueue(std::move(request));
}

std::optional<TerraEngine::Renderer::GraphicsSettings::GraphicsRequestReceipt>
RenderSystem::ReadGameViewGraphicsSettingsReceipt(TerraEngine::Renderer::GraphicsSettings::GraphicsRequestId id) const
{
	std::lock_guard lock(graphicsSettingsState->mutex);
	return graphicsSettingsState->gameView.ReadReceipt(id);
}

void RenderSystem::CaptureGameViewGraphicsSettingsAtProtectedBoundary(
	TerraEngine::Renderer::GraphicsSettings::GameViewGraphicsContext context)
{
	std::lock_guard lock(graphicsSettingsState->mutex);
	if(!context.descriptors) context.descriptors = graphicsSettingsState->catalog;
	graphicsSettingsState->gameView.Capture(context);
}

std::optional<TerraEngine::Renderer::GraphicsSettings::GameViewGraphicsCandidate>
RenderSystem::PrepareGameViewGraphicsSettings()
{
	std::lock_guard lock(graphicsSettingsState->mutex);
	return graphicsSettingsState->gameView.Prepare();
}

std::optional<TerraEngine::Renderer::GraphicsSettings::GameViewGraphicsCandidate>
RenderSystem::GetPendingGameViewGraphicsSettingsPreparation() const
{
	std::lock_guard lock(graphicsSettingsState->mutex);
	return graphicsSettingsState->gameView.Pending();
}

void RenderSystem::CompleteGameViewGraphicsSettingsPreparation(
	TerraEngine::Renderer::GraphicsSettings::GameViewGraphicsCompletion completion)
{
	std::lock_guard lock(graphicsSettingsState->mutex);
	graphicsSettingsState->gameView.Complete(std::move(completion));
}
