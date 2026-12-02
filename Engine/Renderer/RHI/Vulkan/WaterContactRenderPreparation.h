// Optical-only immutable contact effects. Observed never means solver Applied.
#pragma once
#include "VulkanWaterEffects.h"
#include "Water/WaterActorForceFactory.h"
#include "Water/WaterNativeContactPublication.h"
namespace TerraEngine::Renderer::Vulkan
{
	enum class WaterContactVisualKind : std::uint32_t {Wake,SplashEntry,SplashExit,SplashUnclassified};
	enum class WaterContactVisualReason : std::uint8_t {Ready,Empty,Invalid,Stale,Capacity,HistoryUnavailable};
	struct WaterContactVisualKey
	{
		Water::ContactDraft::SourceKey source;
		Water::WaterBodyIdentity body;
		Physics::PhysicsWorldHandle world;
		Physics::PhysicsFrameHandle frame;
		std::uint64_t epoch=0,providerTick=0,sequence=0;
		bool operator==(const WaterContactVisualKey&) const = default;
		bool operator<(const WaterContactVisualKey&) const;
	};
	struct WaterContactVisualEvent
	{
		WaterContactVisualKey key;
		std::shared_ptr<const Water::WaterActorPublication> actorOwner;
		std::shared_ptr<const Water::WaterInteractionContactFrame> contactOwner;
		std::shared_ptr<const Water::WaterPhysicsStepCompletion> completionOwner;
		std::shared_ptr<const Water::WaterPreparedBody> body;
		Water::WaterInteractionMark mark;
		WaterContactVisualKind kind=WaterContactVisualKind::SplashUnclassified;
		glm::dvec3 normal{0,1,0},relativeFluidVelocity{0};
		double normalSpeed=0,providerDeltaSeconds=0;
		bool crossingKindVerified=false;
	};
	struct WaterContactVisualSettings
	{
		bool enabled=true;
		double wakeLifetimeSeconds=.4,splashLifetimeSeconds=.5;
		double maximumRadiusMetres=.08,maximumLengthMetres=.4,maximumRiseMetres=.25;
		std::uint32_t maximumEvents=2048;
	};
	struct WaterContactVisualState
	{
		std::shared_ptr<const Water::WaterSurfaceState> water;
		std::vector<std::shared_ptr<const WaterContactVisualEvent>> events;
		std::uint32_t unverifiedMarks=0;
	};
	struct WaterContactVisualResult
	{
		WaterContactVisualReason reason=WaterContactVisualReason::Invalid;
		std::shared_ptr<const WaterContactVisualState> state,lastValid;
	};
	// Detached advance on a supplied real Water clock. Keeps optical tails after
	// source stop/removal, but rejects changed scene/epoch/body geometry. No ECS.
	[[nodiscard]] WaterContactVisualResult PrepareWaterContactVisualState(std::shared_ptr<const Water::WaterSurfaceState>,
		std::shared_ptr<const Water::WaterActorPublication>,std::shared_ptr<const WaterContactVisualState>,const WaterContactVisualSettings& = {});
	struct WaterContactEffectUpload
	{
		std::shared_ptr<const WaterContactVisualState> observations;
		Scene::WorldPosition reference;
		WaterFrameToken token;
		WaterEffectViewGpu view{};
		std::vector<WaterEffectSegmentGpu> segments;
		std::vector<std::shared_ptr<const WaterContactVisualEvent>> rows;
		std::uint32_t wetClippedWakes=0;
		bool historyReuseAllowed=false; // No previous native geometry/masks yet.
	};
	struct WaterContactEffectRequest
	{
		std::shared_ptr<const WaterContactVisualState> state;
		std::shared_ptr<const Water::WaterSurfaceState> expectedWater; // Actual sealed frame root.
		Scene::WorldPosition reference;
		WaterFrameToken token;
		WaterEffectViewGpu view{};
		WaterContactVisualSettings settings;
		WaterDraft::Float4 colorOpacity{.80f,.83f,.85f,.7f};
		bool historyReuseRequested=false;
	};
	struct WaterContactEffectResult
	{
		WaterContactVisualReason reason=WaterContactVisualReason::Invalid;
		std::shared_ptr<const WaterContactEffectUpload> upload;
	};
	[[nodiscard]] WaterContactEffectResult PrepareWaterContactEffectUpload(const WaterContactEffectRequest&);
	struct WaterContactCapsuleGeometry {std::array<glm::dvec3,34> positions,normals;std::array<std::array<std::uint32_t,3>,64> triangles;};
	// CPU counterpart of the dedicated mesh shader; metric geometry validation only.
	[[nodiscard]] std::optional<WaterContactCapsuleGeometry> BuildWaterContactCapsule(const WaterEffectSegmentGpu&);
}
