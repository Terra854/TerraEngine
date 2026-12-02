// Authored opt-in for Water contacts and forces. Provider handles stay runtime-owned.
#pragma once
#include "Core/Object/Component.h"
#include "Physics/PhysicsTypes.h"
#include <vector>

struct WaterInteractionComponent final : Component<WaterInteractionComponent>
{
	static constexpr std::string_view kComponentName = "WaterInteractionComponent";
	static constexpr bool kTransactionalAuthoringSafe = true;
	// Bound sample count and local coordinates before Physics copies the settings.
	static constexpr std::size_t kMaximumSamplePoints = 256;
	static constexpr double kMaximumLocalCoordinateMetres = 1000000.0;
	bool surfaceContactEnabled = false;
	bool physicsForcesEnabled = false;
	std::vector<glm::dvec3> samplePointsMetres{{0.0, 0.0, 0.0}};
	TERRAENGINE_API static bool ValidateCompleteAuthored(const WaterInteractionComponent&, std::string& reason);
	TERRAENGINE_API bool ValidateAuthoredValues() const;
	// Exact durable comparison enables native expected-authored read rows.
	TERRAENGINE_API static bool MatchesAuthoredValues(const WaterInteractionComponent&,const WaterInteractionComponent&) noexcept;
	TERRAENGINE_API static nlohmann::json SerializeAuthored(const WaterInteractionComponent&);
	TERRAENGINE_API static bool DeserializeAuthored(WaterInteractionComponent&, const nlohmann::json&);
	TERRAENGINE_API static void reflect(entt::meta_factory<WaterInteractionComponent>&);
};
static_assert(std::is_nothrow_move_assignable_v<WaterInteractionComponent>);

namespace TerraEngine::Water
{
	// Caller resolves these copied authorities at the protected Physics command
	// boundary. The helper is not proof the body is still alive inside Jolt.
	struct InteractionProviderKey
	{
		UUID objectId{};
		std::uint64_t sceneGeneration=0, objectGeneration=0, rigidComponentGeneration=0, interactionGeneration=0;
		Physics::PhysicsWorldHandle world;
		Physics::PhysicsFrameHandle frame;
		Physics::PhysicsBodyHandle body;
		bool operator==(const InteractionProviderKey&) const = default;
	};
	enum class InteractionAdmission { Disabled, ContactOnly, ForcesQualified, InvalidAuthoring, StaleProvider, UnsupportedMotion };
	InteractionAdmission CheckInteractionProvider(const WaterInteractionComponent&, const InteractionProviderKey& captured,
		const InteractionProviderKey& protectedCurrent, bool actualDynamicBody) noexcept;
}
