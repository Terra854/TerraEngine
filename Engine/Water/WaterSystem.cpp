#include "Components/WaterInteractionComponent.h"
#include "Scripting/WaterBodyManagedHost.h"
#include "Water/WaterNativeContactPublication.h"
#include "Water/WaterSystem.h"
#include "Water/WaterRuntimeOwner.h"
#include "Water/WaterWaveEffectsPublication.h"
#include "Water/WaterActorForceFactory.h"
#include "Physics/PhysicsSystem.h"
#include "Components/WaterBodyComponent.h"
#include "Components/Physics/ColliderSetComponent.h"
#include "Components/Physics/RigidBodyComponent.h"
#include "Core/Object/ObjectManager.h"
#include "Water/WaterBoundary.h"
#include "Water/WaterOutdoorPreparation.h"
#include "Water/WaterShoreDepthAsset.h"
#include "Resource/ResourceManager.h"
#include "Water/WaterPoolBoundary.h"
#include "Water/WaterPoolResourcePreparation.h"
#include "ThreadPool/ThreadPool.h"
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Scripting/ScriptingSystem.h"
#include "Tests/Support/Water/WaterRuntimeReceipts.h"
#include "Tests/Support/Water/WaterInteractionRetirement.h"
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <deque>
#include <cstdlib>
#include <limits>
#include <stdexcept>

namespace TerraEngine::Water
{
	namespace
	{
		constexpr std::size_t kChunks = 4, kBodyLimit = 2048;
		// Foam and the optional crest ribbons are omitted from live Water.
		// Waves and contact geometry are prepared by separate owners. Use the
		// same policy for scheduling and preparation so dormant effects cost no jobs.
		constexpr WaveEffectsSettings kRuntimeWaveEffects{.enabled = false};
		constexpr std::size_t kMaximumPreviewRequests = 128;
		constexpr std::size_t kMaximumActivePoolFields = 16;
		constexpr double kPreviewStep = 1.0 / 60.0;
		constexpr std::array<const char*, kChunks> kPrepared{
			"WaterPrepared0", "WaterPrepared1", "WaterPrepared2", "WaterPrepared3"};
		struct CapturedBody
		{
			WaterBodyIdentity identity;
			std::uint64_t componentGeneration = 0;
			Scene::WorldPose pose;
			std::shared_ptr<const WaterBodyComponent> authored;
			std::optional<WaterShoreDepthRequest> shoreDepth;
				std::shared_ptr<const WaterPreparedBody> retained;
			const WaterBodyDisturbanceState* previousDisturbance = nullptr;
			std::optional<WaterRippleImpulse> pendingImpulse;
			std::shared_ptr<const WaterPoolPreparedResources> preparedRippleResources;
			std::uint64_t previewRequest = 0;
		};

		struct CapturedSource
		{
			std::shared_ptr<const WaterSourceRecipe> recipe;
		};

		struct PoolContactWarmup
		{
			std::shared_ptr<const WaterPreparedBody> body;
			// Empty records a bounded failed preparation for this exact body.
			std::shared_ptr<const WaterPoolPreparedResources> resources;
		};

		bool CanAllocateLocalPool(const CapturedBody& body)
		{
			return body.authored->preset == WaterPreset::Pool && body.authored->localDisturbancesEnabled;
		}

		WaterPoolDisturbanceControls SourcePoolControls(const WaterBodyComponent& authored)
		{
			WaterPoolDisturbanceControls controls;
			controls.applySurfaceDisplacement = authored.localDisplacementEnabled;
			controls.meshSettings.maximumTriangles = authored.quality.localDisturbanceTriangleBudget;
			return controls;
		}

		bool CurrentSource(const CapturedSource& captured, ObjectManager& objects)
		{
			const auto& recipe = *captured.recipe;
			const auto object = objects.getObject(recipe.source.objectId);
			return object && objects.GetSceneGeneration() == recipe.source.scene
				&& objects.getObjectLifetimeGeneration(*object) == recipe.source.objectGeneration
				&& objects.getObjectComponentGeneration(*object) == recipe.source.componentGeneration
				&& objects.GetObjectTransformRevision(*object) == recipe.outlet.transformRevision
				&& objects.isObjectActiveInHierarchy(*object)
				&& objects.getRegistry().try_get<WaterSourceComponent>(object->EntityId());
		}

#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		bool SourceLifetimeWitnessRequested() noexcept
		{
			const auto* enabled = std::getenv("TERRAENGINE_WATER_SOURCE_LIFETIME_WITNESS");
			const auto* native = std::getenv("TERRAENGINE_WATER_NATIVE_ACCEPTANCE");
			return enabled && std::string_view(enabled) == "1" && native && std::string_view(native) == "1";
		}
		bool SealSourceLifetimeRows(WaterSourceLifetimeWitness& witness) noexcept
		{
			if (witness.status != WaterSourceLifetimeStatus::Complete) { witness.complete = false; witness.rows.clear(); return false; }
			if (!witness.sceneGeneration || !witness.waterEpoch || !witness.captureSequence)
				witness.status = WaterSourceLifetimeStatus::InvalidSource;
			if (witness.rows.size() > kMaximumWaterSourceLifetimeRows)
			{
				witness.status = WaterSourceLifetimeStatus::CapacityExceeded;
				witness.complete = false; witness.rows.clear(); return false;
			}
			std::sort(witness.rows.begin(), witness.rows.end(), [](const auto& a, const auto& b) { return a.objectId < b.objectId; });
			for (std::size_t i = 0; i < witness.rows.size(); ++i)
			{
				const auto& row = witness.rows[i];
				if (row.objectId == EMPTY_UUID || row.sceneGeneration != witness.sceneGeneration || !row.objectGeneration
					|| !row.componentGeneration || !row.transformRevision || !std::isfinite(row.volumeFlowCubicMetresPerSecond)
					|| row.volumeFlowCubicMetresPerSecond < 0 || (i && witness.rows[i - 1].objectId == row.objectId))
					witness.status = WaterSourceLifetimeStatus::InvalidSource;
			}
			witness.complete = witness.status == WaterSourceLifetimeStatus::Complete;
			if (!witness.complete) witness.rows.clear(); // Never publish an apparently complete partial registry.
			return witness.complete;
		}
		std::shared_ptr<const WaterSourceLifetimeWitness> PrepareSourceLifetimeWitnessProtected(
			const std::shared_ptr<WaterSourceLifetimeWitness>& captured, std::shared_ptr<const WaterSurfaceState> water,
			ObjectManager& objects) noexcept
		{
			if (!captured || !water) return {};
			try
			{
				auto witness = std::make_shared<WaterSourceLifetimeWitness>(*captured);
				witness->water = std::move(water);
				bool current = witness->water->publicationRevision && std::isfinite(witness->water->time.seconds) && witness->water->time.seconds >= 0
					&& witness->water->sceneGeneration == witness->sceneGeneration && witness->water->time.epoch == witness->waterEpoch
					&& objects.GetSceneGeneration() == witness->sceneGeneration
					&& objects.GetComponentMutationRevision() == witness->componentMutationRevision
					&& objects.GetComponentValueMutationRevision(WaterSourceComponent::kComponentName) == witness->sourceValueMutationRevision
					&& objects.GetRuntimeActiveMembershipRevision() == witness->membershipRevision;
				for (const auto& row : witness->rows)
				{
					const auto object = objects.getObject(row.objectId);
					const auto* source = object ? objects.getRegistry().try_get<WaterSourceComponent>(object->EntityId()) : nullptr;
					current = current && source && objects.getObjectLifetimeGeneration(*object) == row.objectGeneration
						&& objects.getObjectComponentGeneration(*object) == row.componentGeneration
						&& objects.GetObjectTransformRevision(*object) == row.transformRevision
						&& objects.isObjectActiveInHierarchy(*object) == row.activeInHierarchy
						&& source->enabled == row.enabled && source->volumeFlowCubicMetresPerSecond == row.volumeFlowCubicMetresPerSecond;
				}
				if (!current) { witness->status = WaterSourceLifetimeStatus::StaleInput; witness->complete = false; witness->rows.clear(); }
				return witness;
			}
			catch (...) { return {}; } // Observer allocation/query failure cannot reject ordinary Water.
		}
#endif
		struct PreviewRequest
		{
			std::uint64_t id = 0;
			WaterPreviewImpulse impulse;
			std::shared_ptr<const WaterPoolPreparedResources> resources;
		};
		bool Current(const CapturedBody& captured, ObjectManager& objects)
		{
			const auto object = objects.getObject(captured.identity.objectId);
			if (!object || objects.GetSceneGeneration() != captured.identity.sceneGeneration ||
				objects.getObjectLifetimeGeneration(*object) != captured.identity.objectGeneration ||
				objects.getObjectComponentGeneration(*object) != captured.componentGeneration ||
				objects.GetObjectTransformRevision(*object) != captured.pose.transformRevision ||
				!objects.isObjectActiveInHierarchy(*object))
				return false;
			const auto* component = objects.getRegistry().try_get<WaterBodyComponent>(object->EntityId());
			if (!component || !component->active)
				return false;
			if (component->shoreDepthAsset == EMPTY_UUID)
				return true;
			// Reimport, delete and project replacement invalidate only a copied
			// candidate, never a sealed renderer or gameplay lease.
			return captured.shoreDepth && ResourceManager::Instance().CaptureWaterShoreDepth(component->shoreDepthAsset) == captured.shoreDepth;
		}
		struct RuntimeEpochToken { std::atomic<bool> valid{true}; };
		class RuntimeOwnerValidity final : public WaterPhysicsInputValidity
		{
		public:
			std::shared_ptr<RuntimeEpochToken> token;
			WaterPhysicsGuard guard;
			std::uint64_t membership=0,components=0,values=0;
			std::vector<CapturedBody> bodies;
			std::vector<CapturedSource> sources;
			std::uint64_t sourceValues = 0;
			std::shared_ptr<const WaterSurfaceState> retainedBase;
			std::shared_ptr<const WaterActorAuthoringCapture> actors;
			std::optional<WaterPhysicsGuard> ReadCurrentGuard() const noexcept override
			{
				try {
					if(!token||!token->valid.load(std::memory_order_acquire))return {};
					auto& objects=ObjectManager::instance();
					if(objects.GetSceneGeneration()!=guard.sceneGeneration||objects.GetRuntimeActiveMembershipRevision()!=membership
						||objects.GetComponentMutationRevision()!=components
						||objects.GetComponentValueMutationRevision(WaterBodyComponent::kComponentName)!=values
						||objects.GetComponentValueMutationRevision(WaterSourceComponent::kComponentName)!=sourceValues
						||!std::all_of(bodies.begin(),bodies.end(),[&](const auto& body){return Current(body,objects);})
						||!std::all_of(sources.begin(),sources.end(),[&](const auto& source){return CurrentSource(source,objects);}))return {};
					if(actors&&!IsWaterActorAuthoringCurrent(*actors,objects))return {};
					return guard;
				} catch(...) { return {}; } // busy/error cannot authorize a provider step
			}
		};
	} // namespace
	struct WaterSystem::State
	{
		std::mutex publicationMutex;
		mutable std::mutex previewMutex;
		std::deque<PreviewRequest> previewPending;
		std::array<WaterPreviewImpulseReceipt, kMaximumPreviewRequests> previewReceipts{};
		std::size_t receiptCursor = 0;
		std::uint64_t nextPreviewRequest = 1;
		std::unique_ptr<WaterPoolResourcePreparation> ripplePreparation;
		std::unique_ptr<WaterPoolResourcePreparation> sourceRipplePreparation;
		std::vector<std::shared_ptr<const WaterPoolPreparedResources>> sourceResources;
		std::vector<CapturedSource> capturedSources;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		std::shared_ptr<WaterSourceLifetimeWitness> capturedSourceLifetimes;
		std::uint64_t sourceLifetimeCaptureSequence = 0;
#endif
		std::shared_ptr<const WaterSourceFrameState> stagedSources;
		std::shared_ptr<const WaveEffectsPublication> stagedEffects;
		std::uint64_t sourceValues = 0;
		WaterRuntimeOwnerStage runtimeStage;
		std::shared_ptr<const WaterActorAuthoringCapture> actorCapture;
		std::shared_ptr<const std::vector<WaterNativeContactRecipe>> contactRecipes;
		WaterActorPreparedInputs actorInputs;
		std::shared_ptr<RuntimeEpochToken> runtimeToken;
		std::uint64_t runtimeInputGeneration=0,runtimeAuthoredGeneration=0;
		WaterTime baseTime;
		std::array<WaterTime, 8> previewSteps{};
		std::size_t previewStepCount = 0;
		std::array<std::vector<WaterBodyDisturbanceState>, kChunks> disturbances;
		std::array<std::vector<WaterPreviewImpulseReceipt>, kChunks> preparedReceipts;
		std::array<std::vector<PoolContactWarmup>, kChunks> preparedContactResources;
		std::vector<PoolContactWarmup> contactWarmups;
		WaterPublication publication;
		bool runtimePublicationAvailable = false; // guarded by publicationMutex
		std::atomic<bool> runtimeEpochRevoked{false};
		WaterPublication capturedPublication;
		WaterSystemDiagnostics diagnostics;
		WaterSystemDiagnostics pendingDiagnostics;
		WaterPublicationStatus candidateStatus = WaterPublicationStatus::AwaitingCapture;
		std::atomic<bool> initialized{false};
		std::atomic<bool> runtimePhysicsEnabled{false};
		bool captureValid = false, preparedValid = false;
		bool hasClockContext = false;
		WaterClockMode mode = WaterClockMode::Runtime;
		std::uint64_t scene = 0, epoch = 0, revision = 0, membership = 0, components = 0, values = 0;
		// These exact durable copies align with the sorted published body vector.
		// They are private preparation data, not part of the renderer publication.
		std::vector<std::shared_ptr<const WaterBodyComponent>> publishedAuthored, stagedAuthored;
		std::uint64_t publishedValues = 0;
		double previewRemainder = 0;
		WaterTime nextTime;
		std::vector<CapturedBody> captured;
		std::array<std::vector<std::shared_ptr<const WaterPreparedBody>>, kChunks> prepared;
		std::array<bool, kChunks> valid{};
		std::array<std::size_t, kChunks> reused{};
		std::array<WaterPublicationStatus, kChunks> reasons{};
		std::shared_ptr<const WaterSurfaceState> staged;
	};
	WaterSystem::WaterSystem() : state(std::make_unique<State>())
	{
	}
	WaterSystem::~WaterSystem() = default;
	WaterSystem& WaterSystem::Instance()
	{
		static WaterSystem system;
		return system;
	}
	std::string WaterSystem::SystemName()
	{
		return "WaterSystem";
	}
	void WaterSystem::Initialize()
	{
		state->ripplePreparation = std::make_unique<WaterPoolResourcePreparation>(ThreadPool::instance());
		state->initialized.store(true, std::memory_order_release);
	}
	void WaterSystem::Shutdown()
	{
		// Scheduler jobs have joined before system teardown. Retained reader roots
		// survive releasing this owner's publication; no worker accesses live ECS.
		state->initialized.store(false, std::memory_order_release);
		state->runtimePhysicsEnabled.store(false,std::memory_order_release);
		if(state->runtimeToken) {
			state->runtimeToken->valid.store(false,std::memory_order_release);
			(void)Physics::PhysicsSystem::Instance().SetWaterPhysicsInput({});
		}
		state->runtimeToken.reset();state->runtimeStage={};state->actorCapture.reset();state->actorInputs={};state->contactRecipes.reset();
		state->ripplePreparation.reset();
		state->sourceRipplePreparation.reset();
		state->sourceResources.clear();
		state->contactWarmups.clear();
		state->capturedSources.clear();
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		state->capturedSourceLifetimes.reset();
#endif
		state->stagedSources.reset();
		{
			std::lock_guard lock(state->previewMutex);
			state->previewPending.clear();
			state->previewReceipts = {};
			state->receiptCursor = 0;
		}
		for (auto& rows : state->disturbances) rows.clear();
		for (auto& rows : state->preparedContactResources) rows.clear();
		state->staged.reset();
		state->capturedPublication = {};
		state->hasClockContext = false;
		state->captured.clear();
		state->publishedAuthored.clear();
		state->publishedValues = 0;
		for (auto& chunk : state->prepared)
			chunk.clear();
		{
			std::lock_guard lock(state->publicationMutex);
			state->publication = {};
			state->runtimePublicationAvailable = false;
		}
		state->scene = 0;
		state->previewRemainder = 0;
		requestedClock.store(WaterClockMode::Runtime, std::memory_order_release);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		// Teardown is an actual discard, not a fabricated protected rejection.
		TestSupport::WaterInteractionRetirement::Finish(this, AcquirePublication(), WaterPublicationStatus::StaleInput, true);
#endif
	}
	void WaterSystem::EnableRuntimePhysics(bool enabled) noexcept
	{
		state->runtimePhysicsEnabled.store(enabled,std::memory_order_release);
	}
	void WaterSystem::SetClockMode(WaterClockMode mode) noexcept
	{
		requestedClock.store(mode, std::memory_order_release);
	}
	std::uint64_t WaterSystem::QueuePreviewImpulse(WaterPreviewImpulse impulse)
	{
		if (requestedClock.load(std::memory_order_acquire) != WaterClockMode::EditPreview ||
			impulse.body.objectId == EMPTY_UUID || impulse.body.sceneGeneration == 0 ||
			impulse.body.objectGeneration == 0 || impulse.body.authoredRevision == 0 ||
			impulse.componentGeneration == 0 || impulse.epoch == 0 ||
			!std::isfinite(impulse.radiusMetres) || impulse.radiusMetres <= 0 ||
			impulse.radiusMetres > kMaximumWaterBoundaryCoordinateMetres ||
			!std::isfinite(impulse.velocityMetresPerSecond) ||
			std::abs(impulse.velocityMetresPerSecond) > WaterRippleSettings{}.maximumVelocityMetresPerSecond ||
			impulse.velocityMetresPerSecond == 0.0)
			return 0;
		const auto position = Scene::NormalizeWorldPosition(impulse.position);
		if (!position.Succeeded()) return 0;
		impulse.position = position.position;
		std::lock_guard lock(state->previewMutex);
		if (!state->initialized.load(std::memory_order_acquire) ||
			state->previewPending.size() >= kMaximumPreviewRequests || state->nextPreviewRequest == 0)
			return 0;
		const auto id = state->nextPreviewRequest++;
		state->previewPending.push_back({id, std::move(impulse)});
		return id;
	}

	std::optional<WaterPreviewImpulseReceipt> WaterSystem::ReadPreviewImpulse(std::uint64_t requestId) const
	{
		if (requestId == 0) return std::nullopt;
		std::lock_guard lock(state->previewMutex);
		for (const auto& pending : state->previewPending)
			if (pending.id == requestId) return WaterPreviewImpulseReceipt{requestId};
		for (const auto& receipt : state->previewReceipts)
			if (receipt.requestId == requestId) return receipt;
		return std::nullopt;
	}

	WaterPublication WaterSystem::AcquirePublication() const noexcept
	{
		std::lock_guard lock(state->publicationMutex);
		return state->publication;
	}
	std::shared_ptr<const WaterSurfaceState> WaterSystem::AcquireRuntimePublication() const noexcept
	{
		const std::lock_guard lock(state->publicationMutex);
		return state->runtimePublicationAvailable && requestedClock.load(std::memory_order_acquire) == WaterClockMode::Runtime
			? state->publication.current : nullptr;
	}

	void WaterSystem::RevokeRuntimePublication() noexcept
	{
		ManagedBody::RevokeRuntimeBodyImpulsesProtected();
		const std::lock_guard lock(state->publicationMutex);
		state->runtimePublicationAvailable = false;
		state->runtimeEpochRevoked.store(true, std::memory_order_release);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		state->publication.sourceLifetimes.reset();
#endif
	}

	void WaterSystem::RevalidateRuntimeScene(std::uint64_t sceneGeneration) noexcept
	{
		const std::lock_guard lock(state->publicationMutex);
		if (state->publication.current && state->publication.current->sceneGeneration != sceneGeneration)
		{
			state->runtimePublicationAvailable = false;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			state->publication.sourceLifetimes.reset();
#endif
		}
	}

	WaterSystemDiagnostics WaterSystem::AcquireDiagnostics() const noexcept
	{
		std::lock_guard lock(state->publicationMutex);
		return state->diagnostics;
	}
	std::shared_ptr<const WaterActorPublication> WaterSystem::AcquireActorPublication() const noexcept
	{
		std::lock_guard lock(state->publicationMutex);return state->publication.actors;
	}
	void WaterSystem::CaptureProtected(float deltaTime)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		// An installed retirement case holds immutable work without stalling jobs.
		if (TestSupport::WaterInteractionRetirement::Holding(this)) return;
#endif
		// Revoke last frame before any new copied work. A stale worker/root can
		// never become the input for this frame's actual provider requests.
		if(state->runtimeToken) {
			state->runtimeToken->valid.store(false,std::memory_order_release);
			// Keep the native coordinator across ordinary runtime frames. Its old
			// guard is revoked, but its accepted no-rewind owner remains intact.
			if(!state->runtimePhysicsEnabled.load(std::memory_order_acquire)
				||requestedClock.load(std::memory_order_acquire)!=WaterClockMode::Runtime)
				(void)Physics::PhysicsSystem::Instance().SetWaterPhysicsInput({});
		}
		state->runtimeToken.reset();state->runtimeStage={};
		state->stagedEffects.reset();
		state->actorCapture.reset();
		state->actorInputs={};
		state->staged.reset();
		state->stagedSources.reset();
		state->capturedSources.clear();
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		state->capturedSourceLifetimes.reset();
		if (SourceLifetimeWitnessRequested())
		{
			// Revoke only current observer authority during a new capture. Old
			// sealed frame copies remain immutable; a rejected capture has no fresh lease.
			{ std::lock_guard lock(state->publicationMutex); state->publication.sourceLifetimes.reset(); }
			try
			{
				state->capturedSourceLifetimes = std::make_shared<WaterSourceLifetimeWitness>();
				auto& witness = *state->capturedSourceLifetimes;
				witness.rows.reserve(kMaximumWaterSourceLifetimeRows);
				if (state->sourceLifetimeCaptureSequence != std::numeric_limits<std::uint64_t>::max())
					witness.captureSequence = ++state->sourceLifetimeCaptureSequence;
				else witness.status = WaterSourceLifetimeStatus::CapacityExceeded;
			}
			catch (...) { state->capturedSourceLifetimes.reset(); }
		}
#endif
		state->captureValid = false;
		state->preparedValid = false;
		state->pendingDiagnostics = {};
		state->candidateStatus = WaterPublicationStatus::AwaitingCapture;
		ObjectManager& objects = ObjectManager::instance();
		const auto mode = requestedClock.load(std::memory_order_acquire);
		const auto scene = objects.GetSceneGeneration();
		state->capturedPublication = AcquirePublication();
		const bool revokeRuntime = state->runtimeEpochRevoked.exchange(false, std::memory_order_acq_rel);
		if (revokeRuntime || !state->hasClockContext || scene != state->scene || mode != state->mode)
		{
			// Capture stages the new epoch only. No public owner changes until
			// WaterPublication after Physics. Readers reject old scene provenance.
			state->scene = scene;
			state->mode = mode;
			++state->epoch;
			state->sourceResources.clear();
			state->contactWarmups.clear();
			if (state->sourceRipplePreparation) state->sourceRipplePreparation->RetainOnly({});
			state->previewRemainder = 0;
			state->hasClockContext = true;
		}
		const auto& current = state->capturedPublication.current;
		const bool compatible =
			current && current->sceneGeneration == scene && current->time.epoch == state->epoch;
		state->nextTime = compatible ? current->time : WaterTime{state->epoch, 0, 0.0};
		state->baseTime = state->nextTime;
		state->previewStepCount = 0;
		if (mode == WaterClockMode::EditPreview && std::isfinite(deltaTime) && deltaTime > 0)
		{
			// At most eight preview steps per frame; discard only excess wall time,
			// never manufacture runtime provider ticks or use a per-camera clock.
			state->previewRemainder = std::min(state->previewRemainder + double(deltaTime), 8 * kPreviewStep);
			const auto ticks = static_cast<std::uint64_t>(state->previewRemainder / kPreviewStep);
			state->nextTime.tick += ticks;
			state->previewRemainder -= ticks * kPreviewStep;
			state->nextTime.seconds = double(state->nextTime.tick) * kPreviewStep;
		}
		for (std::uint64_t tick = state->baseTime.tick; tick < state->nextTime.tick;)
		{
			++tick;
			state->previewSteps[state->previewStepCount++] = {state->epoch, tick, double(tick) * kPreviewStep};
		}
		state->captured.clear();
		state->values = objects.GetComponentValueMutationRevision(WaterBodyComponent::kComponentName);
		state->components = objects.GetComponentMutationRevision();
		bool valid = true;
		objects.forEachObjectWithComponentsIncludingInactive<WaterBodyComponent>(
			[&](Object object, const WaterBodyComponent& component)
			{
				// Disabled authoring remains visible in diagnostics, but contributes no
				// prepared geometry. Its previous active geometry retires atomically.
				if (!component.active || !objects.isObjectActiveInHierarchy(object))
				{
					++state->pendingDiagnostics.disabledBodies;
					return;
				}
				if (state->captured.size() >= kBodyLimit)
				{
					valid = false;
					state->candidateStatus = WaterPublicationStatus::CapacityExceeded;
					return;
				}
				auto pose = objects.GetCanonicalWorldPose(object);
				if (!pose)
				{
					valid = false;
					state->candidateStatus = WaterPublicationStatus::InvalidPose;
					return;
				}
				// Scene activation restores pose values and assigns the object's
				// mutation revision separately. Stamp only this detached copy.
				pose->transformRevision = objects.GetObjectTransformRevision(object);
				CapturedBody captured;
				captured.identity = {objects.getUUID(object), scene, objects.getObjectLifetimeGeneration(object), state->values};
				captured.componentGeneration = objects.getObjectComponentGeneration(object);
				captured.pose = *pose;
				if (component.shoreDepthAsset != EMPTY_UUID)
				{
					captured.shoreDepth = ResourceManager::Instance().CaptureWaterShoreDepth(component.shoreDepthAsset);
					if (!captured.shoreDepth)
					{
						valid = false;
						state->candidateStatus = WaterPublicationStatus::InvalidBoundary;
						return;
					}
				}
				if (compatible && state->publishedAuthored.size() == current->bodies.size())
				{
					const auto previous = std::lower_bound(current->bodies.begin(), current->bodies.end(),
						captured.identity.objectId, [](const auto& body, const UUID& id) { return body->identity.objectId < id; });
					if (previous != current->bodies.end() && (*previous)->identity.objectId == captured.identity.objectId
						&& (*previous)->identity.objectGeneration == captured.identity.objectGeneration
						&& (*previous)->componentGeneration == captured.componentGeneration)
					{
						const auto& authored = state->publishedAuthored[previous - current->bodies.begin()];
						if (state->publishedValues == state->values || WaterBodyComponent::MatchesAuthoredValues(*authored, component))
						{
							// An edit on a different Water body is an authoritative
							// scene change, but leaves this body's wave and geometry owners valid.
							captured.identity.authoredRevision = (*previous)->identity.authoredRevision;
							captured.authored = authored;
							if ((*previous)->transformRevision == captured.pose.transformRevision)
							{
								const auto& retainedResources = (*previous)->resources;
								const bool depthMatches = !captured.shoreDepth
									? retainedResources.empty()
									: std::find(retainedResources.begin(), retainedResources.end(),
										WaterResourceIdentity{captured.shoreDepth->assetId, captured.shoreDepth->generation}) != retainedResources.end();
								if (depthMatches)
									captured.retained = *previous;
							}
						}
					}
				}
				if (!captured.authored)
					captured.authored = std::make_shared<const WaterBodyComponent>(component);
				state->captured.push_back(std::move(captured));
			});
		state->sourceValues = objects.GetComponentValueMutationRevision(WaterSourceComponent::kComponentName);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		static_assert(kMaximumWaterSourceLifetimeRows == WaterSourceRuntime::kMaximumSources);
		if (auto& witness = state->capturedSourceLifetimes)
		{
			witness->sceneGeneration = scene; witness->waterEpoch = state->epoch;
			witness->componentMutationRevision = state->components;
			witness->sourceValueMutationRevision = state->sourceValues;
			if (witness->captureSequence && mode == WaterClockMode::Runtime && state->runtimePhysicsEnabled.load(std::memory_order_acquire))
				witness->status = WaterSourceLifetimeStatus::Complete;
		}
#endif
		if (mode == WaterClockMode::Runtime && state->runtimePhysicsEnabled.load(std::memory_order_acquire))
		{
			bool sourceCapacityExceeded = false;
			objects.forEachObjectWithComponentsIncludingInactive<WaterSourceComponent>(
				[&](Object object, const WaterSourceComponent& component)
				{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
					if (auto& witness = state->capturedSourceLifetimes; witness && witness->status == WaterSourceLifetimeStatus::Complete)
					{
						// Capture attached component identity BEFORE inactive/disabled,
						// invalid recipe, or drained-parcel elision in the normal path.
						if (witness->rows.size() == kMaximumWaterSourceLifetimeRows)
							witness->status = WaterSourceLifetimeStatus::CapacityExceeded;
						else witness->rows.push_back({objects.getUUID(object), scene, objects.getObjectLifetimeGeneration(object),
							objects.getObjectComponentGeneration(object), objects.GetObjectTransformRevision(object),
							objects.isObjectActiveInHierarchy(object), component.enabled, component.volumeFlowCubicMetresPerSecond});
					}
#endif
					if (!objects.isObjectActiveInHierarchy(object))
						return;
					// A physically attached outlet needs its exact provider pose
					// and self-exclusion handle. Keep this route for authored
					// Transform outlets until provider attachment is admitted.
					auto& registry = objects.getRegistry();
					if (registry.try_get<RigidBodyComponent>(object.EntityId())
						|| registry.try_get<ColliderSetComponent>(object.EntityId()))
						return;
					auto pose = objects.GetCanonicalWorldPose(object);
					if (!pose)
						return;
					pose->transformRevision = objects.GetObjectTransformRevision(object);
					const SourceTraversal::SourceKey key{objects.getUUID(object), scene,
						objects.getObjectLifetimeGeneration(object), objects.getObjectComponentGeneration(object)};
					auto recipe = PrepareWaterSourceRecipe(component, *pose, key, std::max<std::uint64_t>(state->sourceValues, 1));
					if (!recipe) return;
					if (!recipe->enabled || recipe->flowCubicMetresPerSecond == 0.0)
					{
						// A disabled source still has authored C# state. Keep
						// its native work only while exact prior parcels drain
						// or the last impact is awaiting its next Water tick.
						const auto& prior = state->capturedPublication.sources;
						if (!compatible || !prior || prior->water != current
							|| std::none_of(prior->rows.begin(), prior->rows.end(), [&](const auto& row) {
								return row.source == key && ((!row.impacts.empty())
									|| (row.state && !row.state->parcels.empty()));
							}))
							return;
					}
					if (state->capturedSources.size() == WaterSourceRuntime::kMaximumSources)
					{
						sourceCapacityExceeded = true;
						return;
					}
					state->capturedSources.push_back({std::move(recipe)});
				});
			// Independent optional source admission leaves ordinary Water and
			// Physics intact. Never admit a partial set with registry-order bias.
			if (sourceCapacityExceeded) state->capturedSources.clear();
			std::sort(state->capturedSources.begin(), state->capturedSources.end(),
				[](const auto& a, const auto& b) { return a.recipe->source.objectId < b.recipe->source.objectId; });
		}
		state->membership = objects.GetRuntimeActiveMembershipRevision();
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		if (auto& witness = state->capturedSourceLifetimes)
		{
			witness->membershipRevision = state->membership;
			(void)SealSourceLifetimeRows(*witness);
		}
#endif
		std::sort(state->captured.begin(), state->captured.end(),
			[](const auto& a, const auto& b) { return a.identity.objectId < b.identity.objectId; });
		if (compatible && !current->disturbances.empty())
		{
			for (auto& captured : state->captured)
			{
				if (!captured.retained) continue;
				const auto previous = std::lower_bound(current->disturbances.begin(), current->disturbances.end(),
					captured.identity.objectId, [](const auto& row, const UUID& id) { return row.identity.objectId < id; });
				if (previous != current->disturbances.end() && previous->identity == captured.identity
					&& previous->componentGeneration == captured.componentGeneration
					&& previous->transformRevision == captured.pose.transformRevision)
					captured.previousDisturbance = &*previous;
			}
		}
		if(valid&&!state->captured.empty()&&state->runtimePhysicsEnabled.load(std::memory_order_acquire)&&mode==WaterClockMode::Runtime)
			state->actorCapture=std::make_shared<const WaterActorAuthoringCapture>(CaptureWaterActorAuthoring(objects));
		if (valid) CapturePreviewImpulses();
		state->pendingDiagnostics.activeBodies = state->captured.size();
		state->reused.fill(0);
		state->reasons.fill(WaterPublicationStatus::AwaitingCapture);
		state->valid.fill(false);
		state->captureValid = valid;
	}
	void WaterSystem::CapturePreviewImpulses()
	{
		auto& preparation = *state->ripplePreparation;
		preparation.Poll();
		std::vector<WaterPoolResourceKey> needed;
		std::lock_guard lock(state->previewMutex);
		auto activeFields = static_cast<std::size_t>(std::count_if(state->captured.begin(),
			state->captured.end(), [](const auto& row) { return row.previousDisturbance != nullptr; }));
		const auto finish = [&](std::uint64_t id, WaterPreviewImpulseStatus status) {
			state->previewReceipts[state->receiptCursor++ % kMaximumPreviewRequests] = {id, status};
		};
		for (auto request = state->previewPending.begin(); request != state->previewPending.end();)
		{
			const auto& impulse = request->impulse;
			auto body = std::lower_bound(state->captured.begin(), state->captured.end(), impulse.body.objectId,
				[](const auto& row, const UUID& id) { return row.identity.objectId < id; });
			if (state->mode != WaterClockMode::EditPreview || impulse.epoch != state->epoch
				|| body == state->captured.end() || body->identity != impulse.body
				|| body->componentGeneration != impulse.componentGeneration
				|| body->pose.transformRevision != impulse.transformRevision)
			{
				finish(request->id, WaterPreviewImpulseStatus::Stale);
				request = state->previewPending.erase(request);
				continue;
			}
			// A first request waits for the prepared body after a normal
			// publication. Avoid asking a worker to read live boundary state.
			if (!body->retained || body->previewRequest)
			{
				++request;
				continue;
			}
			if (body->authored->preset != WaterPreset::Pool || !body->authored->localDisturbancesEnabled)
			{
				finish(request->id, WaterPreviewImpulseStatus::Invalid);
				request = state->previewPending.erase(request);
				continue;
			}
			const auto footprint = ClassifyWaterFootprint(*body->retained->boundary, impulse.position);
			if (!footprint.Succeeded() || !footprint.wet)
			{
				finish(request->id, footprint.Succeeded() ? WaterPreviewImpulseStatus::Dry : WaterPreviewImpulseStatus::Invalid);
				request = state->previewPending.erase(request);
				continue;
			}
			if (!body->previousDisturbance && !request->resources)
			{
				if (activeFields >= kMaximumActivePoolFields)
				{
					++request;
					continue;
				}
				WaterPoolResourceKey key{*body->retained, {}, state->epoch};
				key.controls.applySurfaceDisplacement = body->authored->localDisplacementEnabled;
				// Resource keys include the actual local tessellation budget.
				key.controls.meshSettings.maximumTriangles = body->authored->quality.localDisturbanceTriangleBudget;
				const auto status = preparation.Request(key);
				if (status.status == WaterPoolPreparationStatus::Ready && state->previewStepCount != 0)
					request->resources = preparation.TakeReady(key).resources;
				else if (status.status == WaterPoolPreparationStatus::Failed
					|| status.status == WaterPoolPreparationStatus::InvalidKey
					|| status.status == WaterPoolPreparationStatus::ExecutorUnavailable)
				{
					finish(request->id, WaterPreviewImpulseStatus::PreparationFailed);
					request = state->previewPending.erase(request);
					continue;
				}
				if (!request->resources)
				{
										needed.push_back(std::move(key));
					++request;
					continue;
				}
			}
			if (state->previewStepCount)
			{
				// Use the first actual future step. Prewarm does not publish
				// or backdate a simulation tick while the grid is missing.
				const auto tick = state->previewSteps[0].tick;
				body->previewRequest = request->id;
				body->preparedRippleResources = request->resources;
				body->pendingImpulse = WaterRippleImpulse{body->identity, body->identity.objectId,
					request->id, state->epoch, tick, impulse.position, impulse.radiusMetres, impulse.velocityMetresPerSecond};
				activeFields += !body->previousDisturbance;
			}
			++request;
		}
		preparation.RetainOnly(needed);
	}

	void WaterSystem::PrepareRange(std::size_t chunk)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		// An installed retirement case holds immutable work without stalling jobs.
		if (TestSupport::WaterInteractionRetirement::Holding(this)) return;
#endif
		auto& output = state->prepared[chunk];
		output.clear();
		auto& fields = state->disturbances[chunk];
		fields.clear();
		auto& receipts = state->preparedReceipts[chunk];
		receipts.clear();
		auto& contactResources = state->preparedContactResources[chunk];
		contactResources.clear();
		if (!state->captureValid)
			return;
		const auto begin = state->captured.size() * chunk / kChunks,
				   end = state->captured.size() * (chunk + 1) / kChunks;
		const bool prepareContactGrid = state->actorCapture && std::ranges::any_of(state->actorCapture->rows, [](const auto& actor) {
			return actor.reason == WaterActorRowReason::Ready && actor.authored && actor.authored->surfaceContactEnabled;
		});
		std::size_t contactPoolRank = prepareContactGrid
			? static_cast<std::size_t>(std::count_if(state->captured.begin(), state->captured.begin() + begin, CanAllocateLocalPool)) : 0;
		for (auto index = begin; index < end; ++index)
		{
			const auto& source = state->captured[index];
			const bool warmPool = prepareContactGrid && CanAllocateLocalPool(source) && contactPoolRank++ < kMaximumActivePoolFields;
			const auto prepareContactWarmup = [&](const std::shared_ptr<const WaterPreparedBody>& body) {
				if (!warmPool) return;
				const auto cached = std::ranges::find_if(state->contactWarmups, [&](const auto& candidate) { return candidate.body == body; });
				if (cached != state->contactWarmups.end())
				{
					contactResources.push_back(*cached);
					return;
				}
				PoolContactWarmup warmup{body, {}};
				try
				{
					const auto controls = std::make_shared<const WaterPoolDisturbanceControls>(SourcePoolControls(*source.authored));
					warmup.resources = PrepareWaterPoolResources(*body, controls).resources;
				}
				catch (...)
				{
					// Optional effects cannot reject otherwise valid geometry.
				}
				contactResources.push_back(std::move(warmup));
			};
			if (source.retained)
			{
				// The actor can first appear after the Pool boundary was accepted.
				prepareContactWarmup(source.retained);
				output.push_back(source.retained);
				++state->reused[chunk];
				if (source.previousDisturbance || source.pendingImpulse)
				{
					// A display frame with no Water step or command must retain the
					// exact accepted field AND adaptive mesh owners. Re-running the
					// remesher at the same time makes a new wrapper, breaks exact base
					// identity, and otherwise drops native contact history/next-slot
					// authority even though no physical value changed.
					const auto* previous = source.previousDisturbance;
					if (previous && state->previewStepCount == 0 && !source.pendingImpulse && !source.previewRequest
						&& previous->controls && *previous->controls == SourcePoolControls(*source.authored)
						&& previous->identity == source.retained->identity
						&& previous->componentGeneration == source.retained->componentGeneration
						&& previous->transformRevision == source.retained->transformRevision
						&& previous->frame && previous->frame->grid
						&& previous->frame->grid->identity == source.retained->identity
						&& previous->frame->grid->boundary == source.retained->boundary
						&& previous->frame->grid->settings == previous->controls->settings
						&& previous->simulationEnabled == previous->controls->simulationEnabled
						&& previous->applySurfaceDisplacement == previous->controls->applySurfaceDisplacement
						&& previous->frame->time.epoch == state->baseTime.epoch
						&& previous->frame->time.tick == state->baseTime.tick
						&& previous->frame->time.seconds == state->baseTime.seconds
						&& state->nextTime.epoch == state->baseTime.epoch
						&& state->nextTime.tick == state->baseTime.tick
						&& state->nextTime.seconds == state->baseTime.seconds
						&& (!source.preparedRippleResources || source.preparedRippleResources == previous->preparedResources)
						&& (!previous->applySurfaceDisplacement || MatchesWaterPoolPreparedMesh(*previous)))
					{
						fields.push_back(*previous);
						continue;
					}
					const auto controls = source.previousDisturbance ? source.previousDisturbance->controls
						: source.preparedRippleResources->controls;
					const auto impulses = source.pendingImpulse ? std::span<const WaterRippleImpulse>(&*source.pendingImpulse, 1)
						: std::span<const WaterRippleImpulse>{};
					const auto steps = std::span(state->previewSteps.data(), state->previewStepCount);
					auto result = PrepareWaterPoolBodyDisturbance(*source.retained, source.previousDisturbance,
						state->baseTime, steps, controls, impulses, source.preparedRippleResources);
					if (source.previewRequest && result.reason != WaterRippleReason::None)
					{
						// A rejected event must not stop time for an already
						// valid prior field. Retry that step without new input.
						receipts.push_back({source.previewRequest, WaterPreviewImpulseStatus::Invalid});
						if (source.previousDisturbance)
							result = PrepareWaterPoolBodyDisturbance(*source.retained,
								source.previousDisturbance, state->baseTime, steps, controls, {});
						else continue;
					}
					else if (source.previewRequest)
					{
						receipts.push_back({source.previewRequest,
							result.missedImpulses ? WaterPreviewImpulseStatus::Dry : WaterPreviewImpulseStatus::Applied,
							state->previewSteps[0]});
					}
					if (result.reason != WaterRippleReason::None)
					{
						state->reasons[chunk] = WaterPublicationStatus::InvalidBoundary;
						return;
					}
					if (result.state.frame && !result.state.frame->tiles.empty())
						fields.push_back(std::move(result.state));
				}
				continue;
			}
			auto input = source.authored->boundary;
			const auto up = source.pose.rotation * glm::vec3(0, 1, 0);
			const auto forward = source.pose.rotation * glm::vec3(0, 0, 1);
			// Initial still-water authoring supports a horizontal unit-scale
			// owner. Reject tilted/invalid transforms rather than silently flattening.
			if (!std::isfinite(up.x) || !std::isfinite(up.y) || !std::isfinite(up.z) ||
				glm::length(up - glm::vec3(0, 1, 0)) > 0.00001f || !std::isfinite(forward.x) ||
				!std::isfinite(forward.z) || !std::isfinite(source.pose.scale.x) ||
				!std::isfinite(source.pose.scale.y) || !std::isfinite(source.pose.scale.z) ||
				glm::length(source.pose.scale - glm::vec3(1)) > 0.00001f)
			{
				state->reasons[chunk] = WaterPublicationStatus::UnsupportedTransform;
				return;
			}
			input.yawRadians += std::atan2(double(forward.x), double(forward.z));
			WaterPreparedBody metadata;
			metadata.identity = source.identity;
			metadata.componentGeneration = source.componentGeneration;
			metadata.transformRevision = source.pose.transformRevision;
			metadata.priority = source.authored->priority;
			metadata.appearance = source.authored->appearance;
			metadata.quality = source.authored->quality;
			if (source.authored->preset == WaterPreset::Pool)
			{
				const auto result = PreparePoolBoundary(input, source.pose.position).geometry;
				if (!result.Succeeded())
				{
					state->reasons[chunk] = WaterPublicationStatus::InvalidBoundary;
					return;
				}
				metadata.boundary = result.boundary;
				const auto body = std::make_shared<const WaterPreparedBody>(std::move(metadata));
				prepareContactWarmup(body);
				output.push_back(body);
				continue;
			}
			// This worker reads the exact copied authored values. River triangles
			// retain their elevation and the Ocean owns its unbounded dry rings.
			const WaterOutdoorAuthoredInput authored{source.authored->preset, std::move(input),
				source.authored->river, source.authored->oceanExclusions, source.authored->shoreDepthAsset, source.authored->waves};
			std::shared_ptr<const WaterShoreDepthInput> depth;
			if (source.shoreDepth)
			{
				// Only a worker opens copied native depth input. A pending or
				// malformed resource never mutates the published scene.
				const auto loaded = LoadWaterShoreDepthAsset(*source.shoreDepth);
				if (loaded.status != WaterShoreDepthAssetStatus::Decoded || !loaded.input)
				{
					state->reasons[chunk] = WaterPublicationStatus::InvalidDepthAsset;
					return;
				}
				depth = loaded.input;
				metadata.resources.push_back(depth->identity);
			}
			const auto result = PrepareWaterOutdoorBody(metadata, authored, source.pose.position, std::move(depth));
			if (!result.Succeeded())
			{
				// Commit will retain the prior scene publication if any worker
				// rejects, so the inspector can explain an unapplied budget edit.
				switch (result.reason)
				{
				case WaterOutdoorReason::WaveBudgetExceeded:
					state->reasons[chunk] = WaterPublicationStatus::WaveBudgetExceeded;
					break;
				case WaterOutdoorReason::DepthRejected:
				case WaterOutdoorReason::DepthResourceMismatch:
					state->reasons[chunk] = WaterPublicationStatus::InvalidDepthAsset;
					break;
				default:
					state->reasons[chunk] = WaterPublicationStatus::InvalidBoundary;
					break;
				}
				return;
			}
			output.push_back(result.body);
		}
		state->valid[chunk] = true;
	}
	void WaterSystem::CommitPreparedProtected()
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		// An installed retirement case holds immutable work without stalling jobs.
		if (TestSupport::WaterInteractionRetirement::Holding(this)) return;
#endif
		ObjectManager& objects = ObjectManager::instance();
		if (!state->captureValid)
			return;
		for (std::size_t chunk = 0; chunk < kChunks; ++chunk)
		{
			if (!state->valid[chunk])
			{
				state->candidateStatus = state->reasons[chunk];
				return;
			}
			state->pendingDiagnostics.reusedBodies += state->reused[chunk];
		}
		state->pendingDiagnostics.preparedBodies =
			state->captured.size() - state->pendingDiagnostics.reusedBodies;
		if (!state->captureValid || objects.GetSceneGeneration() != state->scene ||
			requestedClock.load(std::memory_order_acquire) != state->mode ||
			objects.GetRuntimeActiveMembershipRevision() != state->membership ||
			objects.GetComponentMutationRevision() != state->components ||
			objects.GetComponentValueMutationRevision(WaterBodyComponent::kComponentName) != state->values ||
			!std::all_of(state->valid.begin(), state->valid.end(), [](bool valid) { return valid; }) ||
			!std::all_of(state->captured.begin(), state->captured.end(),
				[&](const auto& body) { return Current(body, objects); }))
		{
			state->candidateStatus = WaterPublicationStatus::StaleInput;
			return;
		}
		const auto& current = state->capturedPublication.current;
		if (state->captured.empty() && state->capturedSources.empty() && !state->capturedPublication.sources
			&& current && current->bodies.empty() &&
			current->sceneGeneration == state->scene && current->time.epoch == state->epoch)
		{
			// Proven empty capture plus unchanged source generations needs no
			// surface allocation. A formerly wet or cross-epoch owner still retires.
			state->candidateStatus = WaterPublicationStatus::UnchangedDry;
			return;
		}
		auto next = std::make_shared<WaterSurfaceState>();
		next->sceneGeneration = state->scene;
		// Preview executes these exact fixed steps. Reserve increasing owner
		// revisions for the intermediate analytical outdoor roots when needed.
		const auto revisionCount = std::max<std::uint64_t>(1, state->previewStepCount);
		if (state->revision > std::numeric_limits<std::uint64_t>::max() - revisionCount)
		{
			state->candidateStatus = WaterPublicationStatus::CapacityExceeded;
			return;
		}
		next->publicationRevision = state->revision + revisionCount;
		next->time = state->nextTime;
		next->authoredValueMutationRevision = state->values;
		state->stagedAuthored.clear();
		state->stagedAuthored.reserve(state->captured.size());
		for (const auto& row : state->captured)
			state->stagedAuthored.push_back(row.authored);
		for (const auto& chunk : state->prepared)
			next->bodies.insert(next->bodies.end(), chunk.begin(), chunk.end());
		for (const auto& chunk : state->disturbances)
			next->disturbances.insert(next->disturbances.end(), chunk.begin(), chunk.end());
		state->staged = std::move(next);
		if (state->mode == WaterClockMode::EditPreview && state->previewStepCount == 0)
			state->staged = SelectWaterRuntimeBase(state->staged, state->capturedPublication);
		state->preparedValid = true;
		if(state->runtimePhysicsEnabled.load(std::memory_order_acquire)&&state->mode==WaterClockMode::Runtime)
			StageRuntimePhysicsProtected();
	}
	void WaterSystem::StageRuntimePhysicsProtected()
	{
		// This is still WaterPrepare, before PhysicsPrepare issues plans. The
		// copied kernel never queries this WaterSystem or live ECS under Physics.
		const auto base=SelectWaterRuntimeBase(state->staged,state->capturedPublication);
		if(state->runtimeInputGeneration==std::numeric_limits<std::uint64_t>::max()
			||state->runtimeAuthoredGeneration==std::numeric_limits<std::uint64_t>::max()) {
			state->preparedValid=false;state->candidateStatus=WaterPublicationStatus::CapacityExceeded;return;
		}
		if(!state->runtimeAuthoredGeneration||base!=state->capturedPublication.current)++state->runtimeAuthoredGeneration;
		const auto generation=++state->runtimeInputGeneration;
		ManagedBody::RuntimeBodyPublicationGuard managedGuard{generation};
		const WaterPhysicsGuard guard{state->scene,state->epoch,state->runtimeAuthoredGeneration,generation};
		auto validity=std::make_shared<RuntimeOwnerValidity>();
		validity->token=state->runtimeToken=std::make_shared<RuntimeEpochToken>();
		validity->guard=guard;validity->membership=state->membership;validity->components=state->components;validity->values=state->values;
		validity->bodies=state->captured;validity->retainedBase=state->capturedPublication.current;
		validity->sourceValues = state->sourceValues;
		validity->sources = state->capturedSources;
		const auto clocks = Physics::PhysicsSystem::Instance().CaptureWaterPhysicsBindings(base->time.tick);
		// Copy independent source rows, then join them to actual current provider
		// handles. These are force intents, never continuous-contact/C# receipts.
		std::vector<WaterActorIdentity> queries;
		if(state->actorCapture)for(const auto& actor:state->actorCapture->rows)if(actor.reason==WaterActorRowReason::Ready)queries.push_back(actor.identity);
		const auto providers=Physics::PhysicsSystem::Instance().CaptureWaterActorProviders(queries);
		if(state->actorCapture)state->actorInputs=PrepareWaterActorInputs(*state->actorCapture,providers,*base,{8,32,256,2048});
		// Only admitted rows can authorize a native force. Unsupported/pending
		// rows remain explicit diagnostics and never gain an approximate fallback.
		if(!state->actorInputs.bodies.empty())validity->actors=state->actorCapture;

		// Force and contact opt-ins are independent. A Dynamic actor can have
		// genuinely certified contacts while receiving buoyancy/drag; excluding
		// forceIntent would leave its next-tick contact without a prepared grid.
		// Prewarm alone admits no contact: the existing exact provider/source
		// receipt and Pool resource guards still decide whether an impulse applies.
		const bool needsContactPrewarm=std::any_of(state->actorInputs.rows.begin(),state->actorInputs.rows.end(),[](const auto& row){
			const auto motion=row.providerCapture.body.motionType;
			return row.reason==WaterActorRowReason::Ready&&row.contactIntent
				&&(motion==Physics::PhysicsMotionType::Kinematic||motion==Physics::PhysicsMotionType::Dynamic);});
		// Preserve eager grids across frames where authored contacts exist but
		// the provider has not admitted their actor yet. Only matching resources
		// are carried into the protected Physics input below.
		state->contactWarmups.clear();
		for (const auto& chunk : state->preparedContactResources)
			state->contactWarmups.insert(state->contactWarmups.end(), chunk.begin(), chunk.end());
		WaterRuntimeSourcePreparation sources;
		const auto primary = std::find_if(clocks.begin(), clocks.end(),
			[](const auto& clock) { return clock.frame.frameId == Physics::kPrimaryPhysicsFrameId; });
		if (primary != clocks.end() && (!state->capturedSources.empty()||needsContactPrewarm))
		{
			std::vector<WaterSourceFrameRecipe> recipes;
			recipes.reserve(state->capturedSources.size());
			for (const auto& source : state->capturedSources)
				recipes.push_back({source.recipe, primary->frame});
			if(!recipes.empty())sources.batch = std::make_shared<WaterSourceRuntime>(recipes, state->capturedPublication.sources);

			// Only active or draining sources justify pool prewarm. The
			// independent bounded executor never waits inside the provider.
			const bool needsRipple = needsContactPrewarm || std::any_of(recipes.begin(), recipes.end(),
				[](const auto& source) { return source.recipe->enabled && source.recipe->flowCubicMetresPerSecond > 0; })
				|| (sources.batch&&std::any_of(sources.batch->ReadRows().begin(), sources.batch->ReadRows().end(),
					[](const auto& source) { return (source.state && !source.state->parcels.empty()) || !source.impacts.empty(); }));
			if (needsRipple)
			{
				if (!state->sourceRipplePreparation)
					state->sourceRipplePreparation = std::make_unique<WaterPoolResourcePreparation>(ThreadPool::instance());
				auto& preparation = *state->sourceRipplePreparation;
				preparation.Poll();
				std::vector<WaterPoolResourceKey> needed;
				std::size_t receiverCount=0;
				for (std::size_t index = 0; index < base->bodies.size(); ++index)
				{
					const auto& body = *base->bodies[index];
					const auto& authored = *state->stagedAuthored[index];
					if (authored.preset != WaterPreset::Pool || !authored.localDisturbancesEnabled
						|| receiverCount == kMaximumActivePoolFields)
						continue;
					++receiverCount;
					WaterPoolResourceKey key{body, SourcePoolControls(authored), state->epoch};
					// Contact footprints smaller than a cell deposit conservatively
					// onto this same grid. The whole pool keeps its authored cost.
					const auto old = std::find_if(state->sourceResources.begin(), state->sourceResources.end(),
						[&](const auto& resource) { return resource&&resource->identity == body.identity
							&& resource->componentGeneration == body.componentGeneration&&resource->transformRevision == body.transformRevision
							&&resource->grid&&resource->grid->boundary == body.boundary&&resource->controls; });
					if (old != state->sourceResources.end() && *(*old)->controls == key.controls)
					{
						sources.resources.push_back(*old);
						continue;
					}
					const auto warmed = std::ranges::find_if(state->contactWarmups, [&](const auto& entry) {
						return entry.body == base->bodies[index] && entry.resources && *entry.resources->controls == key.controls;
					});
					if (warmed != state->contactWarmups.end())
					{
						sources.resources.push_back(warmed->resources);
						continue;
					}
					if (preparation.Request(key).status == WaterPoolPreparationStatus::Ready)
					{
						auto resource = preparation.TakeReady(key).resources;
						if (resource)
						{
							sources.resources.push_back(std::move(resource));
							continue;
						}
					}
					needed.push_back(std::move(key));
				}
				preparation.RetainOnly(needed);
			}
		}
		if (sources.resources.empty() && !sources.batch && !needsContactPrewarm && state->sourceRipplePreparation)
			state->sourceRipplePreparation->RetainOnly({});
		state->sourceResources = sources.resources;
		const auto managedImpulses = ManagedBody::CollectRuntimeBodyImpulsesProtected(base, sources.resources, generation);
		WaterRuntimeContactPreparation contacts;
		contacts.resources=state->sourceResources;
		if (state->actorCapture)
			contacts.recipes = std::make_shared<const std::vector<WaterNativeContactRecipe>>(
				CaptureWaterNativeContactRecipes(*state->actorCapture, state->actorInputs.bodies));
		state->contactRecipes = contacts.recipes;
		{
			std::lock_guard lock(state->publicationMutex);
			if (state->publication.actors) contacts.prior = state->publication.actors->contacts;
		}
		state->runtimeStage = PrepareWaterRuntimeOwner(base, state->capturedPublication, guard, clocks,
			state->actorInputs.bodies, managedImpulses, validity, generation, {8,32,256,2048},
			std::move(sources), state->actorInputs.factory, std::move(contacts));
		if(state->runtimeStage.reason!=WaterRuntimeOwnerReason::None&&state->runtimeStage.reason!=WaterRuntimeOwnerReason::Dry
			&&state->runtimeStage.reason!=WaterRuntimeOwnerReason::Frozen) {
			state->preparedValid=false;state->candidateStatus=WaterPublicationStatus::StaleInput;return;
		}
		if(!Physics::PhysicsSystem::Instance().SetWaterPhysicsInput(state->runtimeStage.input)) {
			state->preparedValid=false;state->candidateStatus=WaterPublicationStatus::StaleInput;
		}
		managedGuard.finished=state->preparedValid;
	}
	void WaterSystem::PrepareWaveEffects()
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		// An installed retirement case holds immutable work without stalling jobs.
		if (TestSupport::WaterInteractionRetirement::Holding(this)) return;
#endif
		if (!state->preparedValid || !state->staged)
			return;
		const auto& settings = kRuntimeWaveEffects;
		auto prior = state->capturedPublication.effects;
		const bool contactFoamPossible = state->contactRecipes && !state->contactRecipes->empty()
			&& std::ranges::any_of(state->staged->bodies, [&](const auto& body) { return body && AllowsWaterInteractionFoam(*body, settings); });
		if (!contactFoamPossible && !HasWaveEffectsDemand(*state->staged, prior.get(), settings))
			return;

		try
		{
			auto predecessor = state->capturedPublication.current;
			auto latest = state->staged;
			const auto retainedContacts = contactFoamPossible && state->capturedPublication.actors
				? state->capturedPublication.actors->contacts : nullptr;
			std::shared_ptr<const WaterNativeContactPublication> completedContacts;
			const auto advance = [&](const std::shared_ptr<const WaterSurfaceState>& current)
			{
				// Optional appearance cannot adopt a stale logical root.
				if (prior && prior->currentWater != predecessor) prior.reset();
				WaveEffectsInteractionInput interaction;
				if (contactFoamPossible && predecessor)
				{
					// The first slot takes the previous frame's accepted contact owner.
					// Catch-up slots can take earlier completions in this exact joined
					// provider output. The source adapter matches their retained roots.
					interaction.contacts = retainedContacts && retainedContacts->surface == predecessor
						? retainedContacts : completedContacts;
					interaction.recipes = *state->contactRecipes;
				}
				const auto result = PrepareWaveEffectsPublication(current, predecessor, prior, settings, interaction);
				predecessor = current;
				prior = result.candidate;
			};
			if (state->runtimeStage.authoringBase)
			{
				const auto physics = Physics::PhysicsSystem::Instance().ReadWaterPhysicsOutput();
				const auto adoption = PrepareWaterRuntimeAdoption(state->runtimeStage, physics, state->runtimeStage.guard);
				latest = adoption.publication.current;
				if (!latest) return;
				if (adoption.reason == WaterRuntimeOwnerReason::None)
				{
					if (contactFoamPossible && physics && physics->contacts && physics->contacts->surface == latest
						&& physics->contacts->guard == state->runtimeStage.guard && physics->contacts->inputGeneration == physics->inputGeneration
						&& physics->contacts->schedule == physics->schedule && physics->contacts->completed == physics->completed)
						completedContacts = physics->contacts;
					predecessor = state->runtimeStage.authoringBase;
					if (state->runtimeStage.kernel)
						for (const auto& step : state->runtimeStage.kernel->PreparedRoots())
							advance(step);
				}
				else if (adoption.reason != WaterRuntimeOwnerReason::PendingPhysics
					&& adoption.reason != WaterRuntimeOwnerReason::Frozen)
					return;
			}
			else if (predecessor && state->previewStepCount > 1
				&& predecessor->sceneGeneration == latest->sceneGeneration && predecessor->time.epoch == latest->time.epoch
				&& predecessor->bodies == latest->bodies && predecessor->disturbances.empty() && latest->disturbances.empty())
			{
				// In a purely analytical outdoor preview all properties except
				// the clock remain immutable through these actual prepared steps.
				// Pool fields cannot use this path because their state is evolved.
				for (std::size_t index = 0; index + 1 < state->previewStepCount; ++index)
				{
					auto step = std::make_shared<WaterSurfaceState>(*latest);
					step->time = state->previewSteps[index];
					step->publicationRevision = predecessor->publicationRevision + 1;
					advance(step);
				}
			}

			if (latest != predecessor)
			{
				if (predecessor && (predecessor->sceneGeneration != latest->sceneGeneration
					|| predecessor->time.epoch != latest->time.epoch || predecessor->time.tick == std::numeric_limits<std::uint64_t>::max()
					|| predecessor->time.tick + 1 != latest->time.tick))
					predecessor.reset();
				advance(latest);
			}
			if (prior && prior->currentWater == latest)
				state->stagedEffects = std::move(prior);
		}
		catch (...)
		{
			// Optional foam and crest preparation can be unavailable without
			// dropping the independently prepared surface or its Physics tick.
		}
	}

	void WaterSystem::PublishProtected()
	{
		std::optional<WaterRuntimeOwnerAdoption> managedAdoption;
		// Physics may have changed a water owner. Revalidate at the final boundary
		// too; failure leaves the complete prior generation visible, never a subset.
		ObjectManager& objects = ObjectManager::instance();
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		if (state->preparedValid && state->staged && state->mode == WaterClockMode::Runtime && TestSupport::WaterInteractionRetirement::Enabled())
		{
			const TestSupport::WaterInteractionRetirement::Candidate candidate{this, AcquirePublication(), state->staged,
				state->runtimeStage.input, Physics::PhysicsSystem::Instance().ReadWaterPhysicsOutput(), state->actorCapture};
			if (!TestSupport::WaterInteractionRetirement::BeforePublication(candidate)) return;
		}
		// Construct before publication locks, so destruction observes the final
		// protected result after those locks have been released on every return.
		TestSupport::WaterInteractionRetirement::PublicationObserver retirementObserver{this, [this] {
			TestSupport::WaterInteractionRetirement::Finish(this, AcquirePublication(), AcquireDiagnostics().status);
		}};
#endif
		ManagedBody::RuntimeBodyPublicationGuard managedGuard{state->runtimeInputGeneration};
		if (!state->preparedValid || !state->staged)
		{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			const auto dryWitness = state->candidateStatus == WaterPublicationStatus::UnchangedDry
				? PrepareSourceLifetimeWitnessProtected(state->capturedSourceLifetimes, state->capturedPublication.current, objects) : nullptr;
#endif
			std::lock_guard lock(state->publicationMutex);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			if (dryWitness && state->publication.current == dryWitness->water) state->publication.sourceLifetimes = dryWitness;
#endif
			state->pendingDiagnostics.status = state->candidateStatus;
			state->diagnostics = state->pendingDiagnostics;
			return;
		}
		// Rejoin the live provider after the actual AfterPhysics flush. A world
		// restart or external post-flush teleport must retain the old complete
		// owner pair, including when adoption would otherwise say PendingPhysics.
		const bool actorProvidersCurrent = Physics::PhysicsSystem::Instance().AreWaterActorProvidersCurrent(state->actorInputs.rows);
		if (!actorProvidersCurrent || (!state->actorInputs.bodies.empty()&&state->actorCapture&&!IsWaterActorAuthoringCurrent(*state->actorCapture,objects))||objects.GetSceneGeneration() != state->scene ||
			requestedClock.load(std::memory_order_acquire) != state->mode ||
			objects.GetComponentMutationRevision() != state->components ||
			objects.GetComponentValueMutationRevision(WaterBodyComponent::kComponentName) != state->values ||
			objects.GetRuntimeActiveMembershipRevision() != state->membership ||
			objects.GetComponentValueMutationRevision(WaterSourceComponent::kComponentName) != state->sourceValues ||
			!std::all_of(state->capturedSources.begin(), state->capturedSources.end(),
				[&](const auto& source) { return CurrentSource(source, objects); }) ||
			!std::all_of(state->captured.begin(), state->captured.end(),
				[&](const auto& body) { return Current(body, objects); }))
		{
			// A discarded provider output cannot supply its old clock on recovery.
			// The next capture binds a fresh epoch to actual replacement clocks.
			if (!actorProvidersCurrent) state->hasClockContext = false;
			if(state->runtimeStage.input) {
				const auto output=Physics::PhysicsSystem::Instance().ReadWaterPhysicsOutput();
				if(output&&output->inputGeneration==state->runtimeStage.input->inputGeneration&&output->actualProviderSteps!=0)
					state->hasClockContext=false; // completed Physics cannot be replayed against the rejected pose
			}
			std::lock_guard lock(state->publicationMutex);
			state->pendingDiagnostics.status = WaterPublicationStatus::StaleInput;
			state->diagnostics = state->pendingDiagnostics;
			return;
		}
		std::shared_ptr<WaterActorPublication> actorPublication;
		if(state->runtimeStage.authoringBase)
		{
			const auto output=Physics::PhysicsSystem::Instance().ReadWaterPhysicsOutput();
			try {
			const auto& adoption=managedAdoption.emplace(PrepareWaterRuntimeAdoption(state->runtimeStage,output,state->runtimeStage.guard));
			if(adoption.reason!=WaterRuntimeOwnerReason::None&&adoption.reason!=WaterRuntimeOwnerReason::Dry
				&&adoption.reason!=WaterRuntimeOwnerReason::Frozen&&adoption.reason!=WaterRuntimeOwnerReason::PendingPhysics) {
				// Real Physics cannot be rolled back. A failed consumed scope must
				// begin a new Water epoch, never relabel old waves with a later tick.
				if(adoption.requiresNewEpoch||(output&&state->runtimeStage.input&&output->inputGeneration==state->runtimeStage.input->inputGeneration&&output->actualProviderSteps!=0))state->hasClockContext=false;
				std::lock_guard lock(state->publicationMutex);state->pendingDiagnostics.status=WaterPublicationStatus::StaleInput;
				state->diagnostics=state->pendingDiagnostics;return;
			}
			state->staged=adoption.publication.current;
			state->stagedSources=adoption.publication.sources;
			if (!state->actorInputs.rows.empty())
			{
				actorPublication=std::make_shared<WaterActorPublication>();actorPublication->time=state->staged->time;
				actorPublication->surfaceRevision=state->staged->publicationRevision;actorPublication->inputGeneration=state->runtimeStage.input?state->runtimeStage.input->inputGeneration:0;
				actorPublication->rows=state->actorInputs.rows;
				actorPublication->contactImpulses=adoption.contactReceipts;
				// The Physics worker prepares the candidate. At this protected
				// boundary only the exact adopted root may expose its contacts.
				actorPublication->contactsUnavailable = output && output->contactsUnavailable;
				if (adoption.reason == WaterRuntimeOwnerReason::None && output && output->contacts
					&& output->contacts->surface == state->staged
					&& output->contacts->inputGeneration == output->inputGeneration
					&& output->contacts->guard == state->runtimeStage.guard
					&& output->contacts->schedule == output->schedule && output->contacts->completed == output->completed)
				{
					actorPublication->contacts = output->contacts;
					actorPublication->continuousContactsAccepted = output->contacts->observedQualifiedSteps;
				}
				else
				{
					std::lock_guard lock(state->publicationMutex);
					if (state->publication.actors && state->publication.actors->contacts && state->contactRecipes
						&& state->publication.actors->contacts->surface == state->staged
						&& state->publication.actors->contacts->rows.size() == state->contactRecipes->size()
						&& std::equal(state->contactRecipes->begin(), state->contactRecipes->end(),
							state->publication.actors->contacts->rows.begin(),
							[](const auto& recipe, const auto& row) { return recipe == row.recipe; }))
						actorPublication->contacts = state->publication.actors->contacts;
				}
				if(adoption.reason==WaterRuntimeOwnerReason::None&&output) {
					actorPublication->completedProvider=output;actorPublication->actualForceTerms=output->actualWaterForceTerms;
					if(state->actorInputs.factory)for(const auto& completed:output->completed) {
						const auto root=state->runtimeStage.kernel->PreparedRoot(completed->token.waterTime);
						if(!root)throw std::logic_error("Accepted actor completion has no exact retained Water root.");
						const auto copied=state->actorInputs.factory->CopyPostInputs({completed->token,root},*completed);
						actorPublication->postInputs.insert(actorPublication->postInputs.end(),copied.begin(),copied.end());
					}
				}
				if (actorPublication->contacts)
					actorPublication->contactInputGeneration = actorPublication->contacts->inputGeneration;
			}
			} catch(...) {
				// All report allocations precede either visible owner. Preserve the
				// complete old pair; consumed Physics must never be replayed.
				if(output&&output->actualProviderSteps!=0)state->hasClockContext=false;
				std::lock_guard lock(state->publicationMutex);state->pendingDiagnostics.status=WaterPublicationStatus::StaleInput;
				state->diagnostics=state->pendingDiagnostics;return;
			}
		}
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		// Bind observer metadata only AFTER actual provider adoption chose the
		// root, and before its protected swap. No renderer performs live ECS reads.
		const auto sourceLifetimes = PrepareSourceLifetimeWitnessProtected(state->capturedSourceLifetimes, state->staged, objects);
#endif
		std::unique_lock lock(state->publicationMutex);
		const auto& current = state->publication.current;
		const bool compatible =
			current && current->sceneGeneration == state->scene && current->time.epoch == state->epoch;
		// A paused frame or a frame shorter than one Physics step can retain
		// the exact current owner. Preserve its last distinct predecessor so
		// render validation never sees the same revision in both positions.
		if (state->staged != current)
			state->publication.previous = compatible ? current : nullptr;
		state->publication.current = std::move(state->staged);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		state->publication.sourceLifetimes = sourceLifetimes;
#endif
		state->runtimePublicationAvailable = state->mode == WaterClockMode::Runtime;
		state->publication.sources = std::move(state->stagedSources);
		state->publication.effects = state->stagedEffects
			&& MatchesWaveEffectsPublication(*state->stagedEffects, state->publication)
			? std::move(state->stagedEffects) : nullptr;
		state->publication.actors=std::move(actorPublication);
		state->publishedAuthored.swap(state->stagedAuthored);
		// Completion owns no allocations and uses the exact newly committed root.
		if(managedAdoption)ManagedBody::FinishRuntimeBodyImpulsesProtected(managedGuard.generation,*managedAdoption,state->publication);
		managedGuard.finished=true;
		{
			std::lock_guard commandLock(state->previewMutex);
			for (const auto& chunk : state->preparedReceipts)
				for (auto receipt : chunk)
				{
					const auto request = std::find_if(state->previewPending.begin(), state->previewPending.end(),
						[&](const auto& entry) { return entry.id == receipt.requestId; });
					if (request == state->previewPending.end()) continue;
					receipt.publicationRevision = state->publication.current->publicationRevision;
					// The fixed ring cannot allocate after the retained state is visible.
					state->previewReceipts[state->receiptCursor++ % kMaximumPreviewRequests] = receipt;
					state->previewPending.erase(request);
				}
		}
		state->publishedValues = state->values;
		state->pendingDiagnostics.status = WaterPublicationStatus::Published;
		state->diagnostics = state->pendingDiagnostics;
		state->revision=state->publication.current->publicationRevision;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		if ((state->publication.sources || state->publication.actors)
			&& TestSupport::WaterNativeTrace::OutputRoot())
		{
			// Preserve the exact tuple from this protected swap. The Testing
			// collector serializes only after releasing the reader mutex.
			const auto accepted = state->publication;
			const auto acceptedActors = state->publication.actors;
			lock.unlock();
			const auto engineFrame = ScriptingSystem::Instance().GetRuntimeTimeSnapshot().frameCount;
			TestSupport::WaterRuntimeReceipts::ObserveAcceptedCpu(accepted, acceptedActors, engineFrame);
		}
#endif
	}
	void WaterSystem::Update(float deltaTime)
	{
		if (!state->initialized)
			return;
		CaptureProtected(deltaTime);
		for (std::size_t chunk = 0; chunk < kChunks; ++chunk)
			PrepareRange(chunk);
		CommitPreparedProtected();
		PrepareWaveEffects();
		PublishProtected();
	}
	Scheduling::SystemDeclaration WaterSystem::SchedulerDeclaration()
	{
		Scheduling::SystemDeclaration d;
		d.name = SystemName();
		d.phase = "WaterPrepare";
		// Whole-system before Physics would also order the final WaterPublication
		// callback before Physics and form a cycle. The two phase ranks express
		// these distinct boundaries; only the initial scripting dependency is global.
		d.after = {"ScriptingSystem"};
		d.reads = {"ObjectManager", "SceneGraph", "Resources", "WaterCapture", "WaterPrepared0", "WaterPrepared1",
			"WaterPrepared2", "WaterPrepared3", "PhysicsPublishedSnapshots", kWaterPhysicsOutputResource,"PhysicsWorld",Scheduling::kResourcePhysicsFrameRegistry,"WaterPreviewRequests", "WaterBodyAuthoringSnapshots", "WaterBodyImpulseRequests"};
		d.writes = {"WaterCapture", "WaterPrepared0", "WaterPrepared1", "WaterPrepared2", "WaterPrepared3",
			"WaterAcceptedInput",kWaterPhysicsInputResource,kWaterPhysicsValidatedResource,kWaterPhysicsOutputResource,"WaterPublication", "WaterRuntimeReadAccess", "WaterPreparedEffects", "WaterPreviewReceipts", "WaterBodyImpulseReceipts"};
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		if (TestSupport::WaterInteractionRetirement::Enabled())
		{
			// Testing mutations run only at the same protected boundary as normal
			// validation; declare their real scene/provider write ownership too.
			d.writes.insert(d.writes.end(), {"ObjectManager", "SceneGraph", "PhysicsWorld",
				Scheduling::kResourcePhysicsFrameRegistry});
		}
#endif
		d.mainThread = false;
		d.requiresFlushedSceneMutations = true;
		d.hardBoundary = true;
		d.phaseKind = Scheduling::WorkerSystemPhaseKind::WorkerPrepare;
		d.boundaryClassification = Scheduling::HardBoundaryClassification::PartiallyWorkerSafe;
		d.safeSubwork = "Prepare copied water boundaries and first-contact Pool grids in disjoint bounded ranges.";
		d.protectedCommit = "Capture live component/pose generations, revalidate complete candidates, then "
							"publish retained immutable state after Physics.";
		d.protectedReason = "Scene membership and publication ownership require protected visibility.";
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		if (SourceLifetimeWitnessRequested()) d.protectedCommit += " Capture/revalidate bounded source lifetimes and bind the Testing witness to the adopted Water root.";
#endif
		d.profilingLabel = "Water";
		d.omitWhenNoFrameWorkloads = true;
		d.usesDefaultMetadata = false;
		return d;
	}
	std::vector<Scheduling::FrameWorkloadDeclaration> WaterSystem::DeclareFrameWorkloads(float deltaTime)
	{
		using namespace Scheduling;
		if (!state->initialized)
			return {};
		std::vector<FrameWorkloadDeclaration> work;
		auto capture = MakeProtectedCommitPhase("WaterCapture", SystemName(),
			{"ObjectManager", "SceneGraph", "Resources", "WaterPublication", "WaterPreviewRequests"},
			{"WaterCapture",kWaterPhysicsInputResource,kWaterPhysicsValidatedResource,kWaterPhysicsOutputResource, "WaterPreviewReceipts"},
			"Copy authored water, outlets and poses, and poll private preparation without waiting.", "WaterCapture");
		capture.phase = "WaterPrepare";
		capture.stableDescriptorId = "WaterSystem/WaterPrepare/Capture";
		capture.work = [this, deltaTime](JobGraphContext&) { CaptureProtected(deltaTime); };
		work.push_back(std::move(capture));
		for (std::size_t chunk = 0; chunk < kChunks; ++chunk)
		{
			auto prepare = MakeWorkerPreparePhase("WaterPrepare" + std::to_string(chunk), SystemName(),
				{"WaterCapture"}, {kPrepared[chunk]}, "WaterPrepare");
			prepare.phase = "WaterPrepare";
			prepare.stableDescriptorId = "WaterSystem/WaterPrepare/Prepare" + std::to_string(chunk);
			prepare.explicitDependencies = {"WaterSystem/WaterPrepare/Capture"};
			prepare.estimatedWorkItemCount = 1;
			prepare.work = [this, chunk](JobGraphContext&) { PrepareRange(chunk); };
			work.push_back(std::move(prepare));
		}
		auto commit = MakeProtectedCommitPhase("WaterCandidateCommit", SystemName(),
			{"WaterCapture", "WaterPrepared0", "WaterPrepared1", "WaterPrepared2", "WaterPrepared3",
				"ObjectManager", "Resources", "PhysicsPublishedSnapshots",Scheduling::kResourcePhysicsFrameRegistry,"PhysicsWorld", "WaterBodyAuthoringSnapshots", "WaterBodyImpulseRequests"},
			{"WaterAcceptedInput",kWaterPhysicsInputResource,kWaterPhysicsValidatedResource,kWaterPhysicsOutputResource, "WaterBodyImpulseReceipts"}, "Recheck exact captured scene and body generations.",
			"WaterCandidateCommit");
		commit.phase = "WaterPrepare";
		commit.stableDescriptorId = "WaterSystem/WaterPrepare/Commit";
		for (std::size_t chunk = 0; chunk < kChunks; ++chunk)
			commit.explicitDependencies.push_back("WaterSystem/WaterPrepare/Prepare" + std::to_string(chunk));
		commit.work = [this](JobGraphContext&) { CommitPreparedProtected(); };
		work.push_back(std::move(commit));
		auto publish = MakeProtectedCommitPhase("WaterPublish", SystemName(),
			{"WaterAcceptedInput",kWaterPhysicsOutputResource, "PhysicsPublishedSnapshots", "ObjectManager", "Resources", "PhysicsWorld", Scheduling::kResourcePhysicsFrameRegistry},
			{"WaterPublication", "WaterRuntimeReadAccess", "WaterPreviewReceipts", "WaterBodyImpulseReceipts"},
			"Publish only complete current generation after Physics owns its outputs.", "WaterPublish");
		const auto retained = AcquirePublication();
		const auto& waveSettings = kRuntimeWaveEffects;
		if (retained.current && (HasWaveEffectsDemand(*retained.current, retained.effects.get(), waveSettings)
			|| std::ranges::any_of(retained.current->bodies, [&](const auto& body) { return body && AllowsWaterInteractionFoam(*body, waveSettings); })))
		{
			// A finite calm owner can receive its first interaction during this
			// Physics batch. Dormant owners still allocate no field on the worker.
			auto prepare = MakeWorkerPreparePhase("WaterWaveEffects", SystemName(),
				{"WaterAcceptedInput", "WaterPublication", kWaterPhysicsOutputResource}, {"WaterPreparedEffects"}, "WaterWaveEffects");
			prepare.phase = "WaterPublication";
			prepare.stableDescriptorId = "WaterSystem/WaterPublication/WaveEffects";
			prepare.explicitDependencies = {"WaterSystem/WaterPrepare/Commit"};
			prepare.work = [this](JobGraphContext&) { PrepareWaveEffects(); };
			work.push_back(std::move(prepare));
			publish.reads.push_back("WaterPreparedEffects");
			publish.explicitDependencies.push_back("WaterSystem/WaterPublication/WaveEffects");
		}
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		if (TestSupport::WaterInteractionRetirement::Enabled())
			publish.writes.insert(publish.writes.end(), {"ObjectManager", "SceneGraph", "PhysicsWorld",
				Scheduling::kResourcePhysicsFrameRegistry, kWaterPhysicsInputResource, kWaterPhysicsValidatedResource, kWaterPhysicsOutputResource});
#endif
		publish.phase = "WaterPublication";
		publish.stableDescriptorId = "WaterSystem/WaterPublication/Publish";
		publish.explicitDependencies.push_back("WaterSystem/WaterPrepare/Commit");
		publish.work = [this](JobGraphContext&) { PublishProtected(); };
		work.push_back(std::move(publish));
		return work;
	}
} // namespace TerraEngine::Water
