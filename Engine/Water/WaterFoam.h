// Detached foam state. The geometry owner supplies an exact finite-grid wet mask
// and transfer gates; this module never infers wetness from appearance textures.
#pragma once
#include "Water/WaterTypes.h"
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <array>
#include <memory>
#include <span>
#include <vector>

namespace TerraEngine::Water
{
	inline constexpr std::size_t kMaximumFoamCells = 262144u;
	inline constexpr std::size_t kMaximumFoamDeposits = 4096u;
	enum class FoamReason : std::uint8_t { None, InvalidInput, InvalidMask, StaleIdentity, InvalidTime, Saturated, DuplicateEvent };
	enum class FoamDepositKind : std::uint8_t { Crest, Interaction };
	struct FoamWetMask
	{
		WaterBodyIdentity body{};
		std::uint64_t revision = 0u;
		Scene::WorldPosition origin{}; // Lower-left grid corner, immutable authority.
		std::uint32_t width = 0u, height = 0u;
		double spacingMetres = 0.1;
		std::vector<std::uint8_t> wet;
		// Both arrays have width*height entries. Entry i opens the edge to i+1
		// or i+width. Last-column/right and last-row/up entries MUST be zero.
		// Geometry must close a gate whenever that whole transfer corridor is dry
		// or crosses a cutout, even when both endpoint cells are otherwise wet.
		std::vector<std::uint8_t> rightOpen, upOpen;
		std::vector<double> attenuation; // Formation multiplier, [0,1], applied on deposits.
		// Empty means legacy unity. This optical multiplier also suppresses
		// advected foam without changing density, wetness or transport clocks.
		std::vector<double> presentationAttenuation;
	};
	struct FoamField
	{
		std::shared_ptr<const FoamWetMask> domain;
		WaterTime time{};
		std::vector<double> crest, interaction; // Separate bounded coverage densities.
	};
	struct FoamPublication
	{
		std::shared_ptr<const FoamField> current, previous;
		std::vector<std::uint8_t> currentCoverage, previousCoverage;
	};
	struct FoamDeposit
	{
		std::uint64_t sourceTick = 0u, sequence = 0u;
		std::uint32_t cell = 0u;
		FoamDepositKind kind = FoamDepositKind::Crest;
		double amount = 0.0;
	};
	struct FoamSettings
	{
		double decayPerSecond = 0.5;
		double retirementThreshold = 1e-8;
		double maximumElapsedSeconds = 0.25;
		std::uint32_t maximumSubsteps = 64u;
	};
	template<class T> struct FoamResult
	{
		FoamReason reason = FoamReason::None;
		std::shared_ptr<const T> value;
		[[nodiscard]] bool Succeeded() const noexcept { return reason == FoamReason::None && bool(value); }
	};
	// Copies and validates the domain, so retaining this field never borrows a
	// mutable authoring mask. No renderer resources are created here.
	[[nodiscard]] TERRAENGINE_API FoamResult<FoamField> CreateWaterFoamField(const FoamWetMask&,WaterTime);
	// An empty current span is the explicit zero-flow case. Moving water
	// supplies one validated velocity per cell of the retained grid.
	[[nodiscard]] TERRAENGINE_API FoamResult<FoamPublication> AdvanceWaterFoam(std::shared_ptr<const FoamField>,
		const WaterBodyIdentity& expectedBody,std::uint64_t expectedMaskRevision,WaterTime target,
		std::span<const glm::dvec2> currentMetresPerSecond,std::span<const FoamDeposit>,const FoamSettings& = {});
	struct FoamCoverageSample
	{
		FoamReason reason=FoamReason::None;
		bool inDomain=false,wet=false;
		double coverage=0;
	};
	// Constant-time cell lookup over an already validated immutable field.
	// Keeps source formation and destination presentation weights separate.
	[[nodiscard]] TERRAENGINE_API FoamCoverageSample SampleWaterFoamCoverage(
		const FoamField&,const Scene::WorldPosition&) noexcept;
	// Call-local lookup over a retained immutable field. Its owner must outlive
	// this object; it never borrows mutable authoring data or caches across frames.
	class WaterFoamCoverageLookup
	{
	public:
		TERRAENGINE_API WaterFoamCoverageLookup(const FoamField&, const Scene::WorldPosition& shaderReference) noexcept;
		[[nodiscard]] TERRAENGINE_API FoamCoverageSample Sample(const glm::vec3& shaderLocalPosition) const noexcept;
		// Use connected ambient coverage for visible surface foam. Interaction
		// density is preserved even when it originates in a single cell.
		[[nodiscard]] TERRAENGINE_API FoamCoverageSample SampleForSurface(const glm::vec3& shaderLocalPosition) const noexcept;
	private:
		[[nodiscard]] FoamCoverageSample SampleLocal(const glm::vec3&, bool connectedCrests) const noexcept;
		const FoamField* field;
		Scene::WorldPosition reference, normalizedReference, normalizedMask;
		std::array<long double,3> cellOffsets{};
		bool ready = false;
	};
	// Disable/delete retains old coverage for temporal rejection but publishes no
	// new foam. The later owner retires the returned packet at its real borrowers.
	[[nodiscard]] TERRAENGINE_API FoamResult<FoamPublication> RetireWaterFoam(std::shared_ptr<const FoamField>);
}
