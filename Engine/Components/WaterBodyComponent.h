// Durable Water Body authoring. Prepared meshes and simulation state are
// published separately, so the scene can copy and roll back this value.
#pragma once

#include "Core/Object/Component.h"
#include "Water/WaterAppearanceSettings.h"
#include "Water/WaterWaveAuthoring.h"
#include "Water/WaterQuality.h"
#include "Water/WaterTypes.h"
#include "Water/WaterOutdoorBoundary.h"

#include <string>
#include <string_view>
#include <type_traits>

struct WaterBodyComponent final : Component<WaterBodyComponent>
{
	static constexpr std::string_view kComponentName = "WaterBodyComponent";
	static constexpr bool kTransactionalAuthoringSafe = true;

	TerraEngine::Water::WaterPreset preset = TerraEngine::Water::WaterPreset::Pool;
	TerraEngine::Water::WaterBoundaryInput boundary;
	// The inactive preset values survive a preset switch and scene reopen.
	TerraEngine::Water::WaterRiverInput river = TerraEngine::Water::MakeDefaultWaterRiverInput();
	std::vector<TerraEngine::Water::WaterRing> oceanExclusions;
	TerraEngine::UUID shoreDepthAsset = TerraEngine::EMPTY_UUID;
	TerraEngine::Water::WaterAppearanceSettings appearance;
	// Missing legacy field stays ambient-still; explicit creation writes preset defaults.
	TerraEngine::Water::WaterAuthoredWaveSettings waves;
	// Missing legacy quality retains native work and original admission ceilings.
	TerraEngine::Water::WaterQualitySettings quality;
	std::int32_t priority = 0;
	// Undisturbed pools stay exactly flat. These enable a local response when
	// an explicit qualified disturbance occurs, without ambient motion.
	bool localDisturbancesEnabled = true;
	bool localDisplacementEnabled = true;

	// Property edits target a detached candidate. The transaction validates
	// related fields together before committing a complete new footprint.
	TERRAENGINE_API void SetPreset(std::uint32_t value);
	[[nodiscard]] std::uint32_t GetPreset() const { return static_cast<std::uint32_t>(preset); }
	void SetWidthMetres(double value) { boundary.poolSizeMetres.x = value; }
	void SetLengthMetres(double value) { boundary.poolSizeMetres.y = value; }
	void SetYawRadians(double value) { boundary.yawRadians = value; }
	void SetWaterlineMetres(double value) { boundary.waterlineMetres = value; }
	void SetBottomDepthMetres(double value) { boundary.bottomDepthMetres = value; }
	[[nodiscard]] double GetWidthMetres() const { return boundary.poolSizeMetres.x; }
	[[nodiscard]] double GetLengthMetres() const { return boundary.poolSizeMetres.y; }
	[[nodiscard]] double GetYawRadians() const { return boundary.yawRadians; }
	[[nodiscard]] double GetWaterlineMetres() const { return boundary.waterlineMetres; }
	[[nodiscard]] double GetBottomDepthMetres() const { return boundary.bottomDepthMetres; }

	// Reflection writes each control to the detached transaction candidate.
	void SetSurfaceColorLinear(glm::vec3 value) { appearance.surfaceColorLinear = value; }
	[[nodiscard]] glm::vec3 GetSurfaceColorLinear() const { return appearance.surfaceColorLinear; }
	void SetSurfaceOpacity(float value) { appearance.surfaceOpacity = value; }
	[[nodiscard]] float GetSurfaceOpacity() const { return appearance.surfaceOpacity; }
	void SetAbsorptionPerMetre(glm::vec3 value) { appearance.absorptionPerMetre = value; }
	[[nodiscard]] glm::vec3 GetAbsorptionPerMetre() const { return appearance.absorptionPerMetre; }
	void SetIndexOfRefraction(float value) { appearance.indexOfRefraction = value; }
	[[nodiscard]] float GetIndexOfRefraction() const { return appearance.indexOfRefraction; }
	void SetSmoothness(float value) { appearance.smoothness = value; }
	[[nodiscard]] float GetSmoothness() const { return appearance.smoothness; }
	void SetReflectionStrength(float value) { appearance.reflectionStrength = value; }
	[[nodiscard]] float GetReflectionStrength() const { return appearance.reflectionStrength; }
	void SetRefractionStrength(float value) { appearance.refractionStrength = value; }
	[[nodiscard]] float GetRefractionStrength() const { return appearance.refractionStrength; }
	void SetCausticsStrength(float value) { appearance.causticsStrength = value; }
	[[nodiscard]] float GetCausticsStrength() const { return appearance.causticsStrength; }
	void SetUnderwaterColorLinear(glm::vec3 value) { appearance.underwaterColorLinear = value; }
	[[nodiscard]] glm::vec3 GetUnderwaterColorLinear() const { return appearance.underwaterColorLinear; }
	void SetVisibilityMetres(float value) { appearance.visibilityMetres = value; }
	[[nodiscard]] float GetVisibilityMetres() const { return appearance.visibilityMetres; }

	// Called once after all ordered property edits, never on an intermediate footprint.
	TERRAENGINE_API static bool ValidateCompleteAuthored(const WaterBodyComponent& candidate, std::string& reason);
	TERRAENGINE_API static bool MatchesAuthoredValues(const WaterBodyComponent& a, const WaterBodyComponent& b) noexcept;
	[[nodiscard]] TERRAENGINE_API bool ValidateAuthoredValues() const;
	TERRAENGINE_API static nlohmann::json SerializeAuthored(const WaterBodyComponent& source);
	TERRAENGINE_API static bool DeserializeAuthored(WaterBodyComponent& destination, const nlohmann::json& source);
	TERRAENGINE_API static void reflect(entt::meta_factory<WaterBodyComponent>& factory);
};

static_assert(std::is_copy_constructible_v<WaterBodyComponent>);
static_assert(std::is_nothrow_move_constructible_v<WaterBodyComponent>);
static_assert(std::is_nothrow_move_assignable_v<WaterBodyComponent>);
static_assert(std::is_nothrow_destructible_v<WaterBodyComponent>);
