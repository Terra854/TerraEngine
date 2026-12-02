// Detached Pool draw topology. Physical grid resolution and simulation owners
// remain unchanged; only provably flat tiles use fewer render triangles.
#pragma once
#include "Water/WaterDisturbance.h"
namespace TerraEngine::Water
{
	enum class WaterDisturbanceMeshReason : std::uint8_t
	{ None,InvalidGrid,InvalidFrame,UnsupportedDomain,InputBudget,StencilFailure,WorldCoordinateFailure };
	struct WaterDisturbanceMeshCacheLimits
	{
		std::size_t maximumBytes=128u*1024u*1024u;
	};
	struct WaterDisturbanceMeshTile
	{
		// Grid-plane bounds, including partial edge tiles and padded dry cells.
		std::uint32_t x0=0,x1=0,z0=0,z1=0,centerVertex=~std::uint32_t{0};
		bool empty=true,fullyWet=false;
		std::vector<std::uint32_t> perimeter;
		std::vector<std::array<std::uint32_t,3>> detailedTriangles;
	};
	struct WaterDisturbanceMeshCache
	{
		std::shared_ptr<const WaterRippleGrid> grid;
		WaterRippleMeshSettings frameLimits;
		// The unchanged exact legacy mesh is retained whenever it already fits.
		std::shared_ptr<const WaterRippleMesh> fullMesh;
		// Adaptive vertices have immutable doubled grid-coordinate provenance.
		// Shared corners/edge samples therefore have one identity without welding.
		std::vector<WaterRippleMeshVertex> vertices;
		std::vector<std::uint64_t> vertexKeys;
		std::vector<WaterDisturbanceMeshTile> tiles;
		std::size_t ownedBytes=0;
	};
	struct WaterDisturbanceMeshCacheResult
	{
		WaterDisturbanceMeshReason reason=WaterDisturbanceMeshReason::InvalidGrid;
		std::shared_ptr<const WaterDisturbanceMeshCache> cache;
	};
	struct WaterDisturbanceMeshFrameResult
	{
		WaterDisturbanceMeshReason reason=WaterDisturbanceMeshReason::InvalidFrame;
		std::shared_ptr<const WaterDisturbanceMeshCache> cache;
		std::shared_ptr<const WaterRippleFrame> current,previous;
		std::shared_ptr<const WaterRippleMesh> mesh;
		std::vector<std::uint64_t> vertexKeys;
		std::size_t detailedTileCount=0;
		bool usedFullMesh=false;
	};
	// Worker-only immutable preparation. Full meshes retain existing behavior;
	// budget failures may use exact grid-aligned orthogonal outer/cutout rings.
	// No authored contour is snapped or omitted to fit this supported domain.
	[[nodiscard]] TERRAENGINE_API WaterDisturbanceMeshCacheResult PrepareWaterDisturbanceMeshCache(
		std::shared_ptr<const WaterRippleGrid>,const WaterRippleMeshSettings& limits = {},
		WaterDisturbanceMeshCacheLimits={});
	// previous is the actual accepted rendered sampler owner supplied by caller.
	// This function proves grid/time compatibility, not submit/fence acceptance.
	// A rejected complete mesh leaves all input/cache/field owners unchanged.
	[[nodiscard]] TERRAENGINE_API WaterDisturbanceMeshFrameResult PrepareWaterDisturbanceMeshFrame(
		std::shared_ptr<const WaterDisturbanceMeshCache>,std::shared_ptr<const WaterRippleFrame> current,
		std::shared_ptr<const WaterRippleFrame> previous={},
		const WaterDisturbanceMeshFrameResult* reuse=nullptr);
}
