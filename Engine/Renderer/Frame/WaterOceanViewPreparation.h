// CPU experiment: canonical Ocean topology, conservative shoreline subtraction
// and finite native-mesh ABI. No Vulkan call or native submission is implied.
#pragma once
#include "Renderer/Frame/WaterViewPreparation.h"
#include "Renderer/RHI/Vulkan/WaterShaderAbi.h"
#include "Water/WaterOutdoorPreparation.h"
namespace TerraEngine::Renderer
{
	struct OceanGeometryReuseKey;
	// The frame-scoped origin stamp changes even when its canonical position
	// does not. Geometry reuse checks the exact coordinate space instead.
	[[nodiscard]] bool CanReuseOceanGeometryReference(const RenderReferenceFrame& current,
		const RenderReferenceFrame& previous) noexcept;
	struct OceanViewSourceAxes
	{
		Scene::WorldPosition origin{};
		glm::dvec2 axisU{1,0},axisV{0,1}; // Copied actual world-XZ source basis.
	};
	struct OceanCanonicalDryRegion
	{
		Water::WaterBodyIdentity sourceIdentity{};
		std::uint64_t componentGeneration=0,transformRevision=0;
		std::shared_ptr<const Water::WaterPreparedBoundary> region;
	};
	struct OceanViewLimits
	{
		std::uint32_t maximumVertices=131072,maximumTriangles=262144;
		std::uint64_t maximumClipPairs=4000000,maximumVerificationPairs=16000000;
	};
	struct OceanViewRequest
	{
		std::shared_ptr<const Water::WaterSurfaceState> state;
		std::uint32_t bodyIndex=0;
		RenderReferenceFrame reference;
		Scene::WorldPosition camera{};
		glm::uvec2 outputExtent{};
		double requiredRadiusMetres=0;
		Water::WaterOceanTopologySettings topology;
		OceanViewSourceAxes sourceAxes;
		// These are explicit captured dry regions, not inferred from arbitrary
		// neighboring bodies. Region triangulation preserves its own cutouts.
		std::vector<OceanCanonicalDryRegion> inlandDryRegions;
		OceanViewLimits limits;
	};
	struct OceanViewDraw
	{
		std::uint32_t patchIndex=0,firstTriangle=0,triangleCount=0;
		Scene::WorldPosition boundsMinimum{},boundsMaximum{};
	};
	struct alignas(16) OceanDryRegionGpu
	{
		std::array<std::int32_t,2> viewMinusSourceCell{};
		std::uint32_t firstRing=0,ringCount=0;
		std::array<double,2> viewOriginOffset{},sourceOriginOffset{};
	};
	struct alignas(16) OceanDryRingGpu {std::uint32_t firstVertex=0,vertexCount=0,role=0,reserved=0;};
	static_assert(sizeof(OceanDryRegionGpu)==48&&sizeof(OceanDryRingGpu)==16&&sizeof(glm::dvec2)==16);
	// The extra focus may be refused without sacrificing the original horizon.
	struct OceanPreparedView
	{
		bool visibleRefinementBudgetLimited=false;
		// True only when this call reused a verified exact-key geometry packet.
		// State/time and reference-frame provenance are always rebound below.
		bool geometryReused=false;
		std::shared_ptr<const OceanGeometryReuseKey> geometryReuseKey;
		std::shared_ptr<const Water::WaterSurfaceState> state;
		std::shared_ptr<const Water::WaterPreparedBody> body;
		std::uint32_t bodyIndex=0;
		RenderReferenceFrame reference;
		OceanViewSourceAxes sourceAxes;
		std::vector<OceanCanonicalDryRegion> inlandDryRegions;
		std::shared_ptr<const Water::WaterOceanTopology> topology;
		Scene::WorldPosition geometryOrigin{};
		glm::vec3 localGeometryOrigin{};
		// Canonical values stay authoritative. Relative float positions below
		// use the actual WaterVertexGpu48/body-origin-add arithmetic for checks.
		std::vector<Scene::WorldPosition> canonicalVertices;
		// Analytic static wave weights follow the certified geometry across
		// camera frames. Each recording still supplies its own logical time.
		std::shared_ptr<const Water::WaterWaveSpatialBasis> waveBasis;
		std::vector<Vulkan::WaterDraft::WaterVertexGpu> vertices;
		std::vector<Vulkan::WaterDraft::WaterTriangleGpu> triangles;
		std::vector<OceanViewDraw> draws;
		// Optional reflected FP64 coverage refinement packet. Contents are real
		// copied canonical rings, not proof of enabled device features or binding.
		std::vector<OceanDryRegionGpu> dryRegions;
		std::vector<OceanDryRingGpu> dryRings;
		std::vector<glm::dvec2> dryVertices;
		double conservativeShoreGuardMetres=0;
		double maximumConservativeShoreOcclusionMetres=0;
		std::uint64_t clipPairs=0,verificationPairs=0;
	};
	enum class OceanViewReason : std::uint8_t
	{
		None,InvalidInput,StaleOwner,InvalidAxes,TopologyRejected,WorldCoordinateFailure,
		UnsafeLocalRange,InputBudget,NumericallyAmbiguous,UnsafeRasterCoverage
	};
	struct OceanViewResult
	{
		OceanViewReason reason=OceanViewReason::None;
		Water::WaterOceanReason topologyReason=Water::WaterOceanReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		std::shared_ptr<const OceanPreparedView> view;
		[[nodiscard]] bool Succeeded() const noexcept { return reason==OceanViewReason::None&&bool(view); }
	};
	// Density follows an actual visible wet mean-sea intersection. An invalid,
	// parallel, behind-camera or dry center ray leaves the base camera LOD alone.
	[[nodiscard]] std::optional<Scene::WorldPosition> PrepareOceanVisibleRefinementFocus(
		const Water::WaterPreparedOceanBoundary&,const RenderReferenceFrame&,const glm::mat4&);
	struct OceanViewReach
	{
		OceanViewReason reason=OceanViewReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		bool surfaceInView=false;
		double requiredRadiusMetres=0;
	};
	// Derive finite reach from the actual inverse view-projection and sea slab,
	// including a one-pixel raster-jitter guard. No guessed physical horizon.
	[[nodiscard]] OceanViewReach PrepareOceanViewReach(const Water::WaterPreparedOceanBoundary&,
		const RenderReferenceFrame&,const glm::mat4& viewProjection,const Scene::WorldPosition& camera,
		glm::uvec2 outputExtent,double maximumDisplacementMetres);
	[[nodiscard]] OceanViewResult PrepareOceanView(const OceanViewRequest&);
	// The caller supplies a retained immutable prior view; there is no global
	// cache or frame-owner chain. A mismatch runs the ordinary full preparation.
	[[nodiscard]] OceanViewResult PrepareOceanView(const OceanViewRequest&,
		const std::shared_ptr<const OceanPreparedView>& previous);
	// Borrow the certified, already displaced native vertices for this exact
	// Water step. An empty span leaves the ordinary upload evaluation in charge.
	[[nodiscard]] std::span<const Vulkan::WaterDraft::WaterVertexGpu>
	ReadOceanDisplacedWaveVertices(const OceanPreparedView&) noexcept;
	// Keep worker packing and the upload fallback on the same float casts and
	// addition order so changing the preparation path preserves native bytes.
	inline void ApplyOceanWaveSample(Vulkan::WaterDraft::WaterVertexGpu& vertex, const Water::WaveSample& sample) noexcept
	{
		vertex.currentPosition[1] += static_cast<float>(sample.heightMetres);
		vertex.currentSurface = {static_cast<float>(sample.heightGradient.x), static_cast<float>(sample.heightGradient.y),
			static_cast<float>(sample.verticalVelocityMetresPerSecond), 1.0f};
	}
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	// Diagnostics may inspect the exact retained inputs, never reconstruct a
	// requested camera/reach from the finished topology's coverage estimate.
	[[nodiscard]] const OceanViewRequest* ReadOceanPreparedViewRequest(const OceanPreparedView&) noexcept;
#endif
	// Pure compatibility only. The native accepted ledger must separately
	// prove submission/frame/view/backend/target/epoch before using prior data.
	[[nodiscard]] bool SameOceanTopologyForPrior(const OceanPreparedView&,const OceanPreparedView&) noexcept;
	struct OceanVertexHistory
	{
		// Two geometry owners, not prior packets: no unbounded frame chain.
		std::shared_ptr<const OceanPreparedView> current,previous;
	};
	// Call only after the existing native ledger's submission/backend/target
	// proof. This helper verifies CPU geometry, frame and previous-origin joins;
	// it cannot certify queue acceptance on its own.
	[[nodiscard]] std::optional<OceanVertexHistory> PrepareOceanVertexHistory(
		std::shared_ptr<const OceanPreparedView> current,std::shared_ptr<const OceanPreparedView> previousAccepted,
		std::uint64_t expectedPreviousFrame,const Scene::WorldPosition& actualPreviousReference);
	[[nodiscard]] Vulkan::WaterDraft::WaterVertexGpu ReadOceanHistoryVertex(const OceanVertexHistory&,
		std::uint32_t vertexIndex) noexcept;
}
