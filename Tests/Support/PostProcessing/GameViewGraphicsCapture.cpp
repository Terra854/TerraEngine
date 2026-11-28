#include "GameViewGraphicsNativeEvidence.h"
#include "GameViewGraphicsFixtureControls.h"
#include "GameViewRateWitnessGpu.h"
#include "GameViewTemporalReplayCoordinator.h"
#include "GameViewHudRateWitness.h"
#include "Renderer/RHI/Vulkan/VulkanPostProcessPasses.h"
#include "RuntimePrecedenceEvidence.h"
#include "Renderer/RenderSystem.h"
#include "Renderer/RHI/Vulkan/VulkanContextImpl.h"
#include "Renderer/RHI/Vulkan/VulkanPostProcessMsaa.h"
#include "Renderer/RHI/Vulkan/VulkanPostProcessMotionTargets.h"
#include "Renderer/VirtualGeometry/Geometry/VirtualGeometryPackedVertex.h"
#include "GraphicsFixtureFileRead.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace TerraEngine::TestSupport
{
	struct GameViewGraphicsCaptureState
	{
		struct Pending
		{
			// A Game replay pauses after one accepted writer. A later real UI
			// submit can prove display of that same image while it stays frozen.
			struct ReplayDisplay
			{
				FrameColorPixels color;
				std::optional<FrameColorPixels> motion;
				VkFence fence = VK_NULL_HANDLE;
				std::uint32_t frameSlot = 0;
			};
			GameViewNativeEvidenceJob job;
			std::shared_ptr<FrameColorReadback> readback;
			FrameColorRecording recording;
			FrameColorSubmission submission;
			std::shared_ptr<const GameViewPerformanceRecording> performance;
			std::shared_ptr<GameViewRateWitnessGpu> witness;
			std::optional<RateWitnessRecording> witnessRecording;
			nlohmann::json rateMaskProof;
			std::shared_ptr<GameViewRateWitnessGpu> sensitiveWitness;
			std::optional<RateWitnessRecording> sensitiveRecording;
			std::optional<RenderItemRecord> sensitiveDraw;
			std::shared_ptr<const Material> sensitiveMaterial;
			std::shared_ptr<const Mesh> sensitiveMesh;
			nlohmann::json sensitiveMaskProof;
			// HUD uses a separate native histogram and ordinary UI pipeline. Both
			// it and the optional processed-source copy share this exact command.
			std::shared_ptr<GameViewHudRateWitness> hudWitness;
			std::optional<RateWitnessRecording> hudRecording;
			std::shared_ptr<FrameColorReadback> hudBeforeReadback;
			std::optional<FrameColorRecording> hudBeforeRecording;
			std::optional<RuntimePrecedenceFrame> precedence;
			std::optional<PrecedenceImageJob> precedenceImage;
			std::shared_ptr<const GameViewTemporalReplayFrame> replay;
			std::shared_ptr<const Renderer::Vulkan::MotionRasterTargets> replayMotionTarget;
			std::shared_ptr<FrameColorReadback> replayMotionReadback;
			std::optional<FrameColorRecording> replayMotionRecording;
			std::optional<ReplayDisplay> replayDisplay;
			bool replayAccepted = false;
			VkCommandBuffer precedenceCommand = VK_NULL_HANDLE;
			VkImageView editorImageView = VK_NULL_HANDLE;
			std::uint64_t editorUiSubmission = 0;
			std::uint32_t frameSlot = 0;
			bool acceptedUnfenced = false;
			bool editorSampleRecorded = false;
		};
		std::unique_ptr<GameViewGraphicsNativeEvidence> evidence;
		std::unique_ptr<RuntimePrecedenceEvidence> precedence;
		std::unique_ptr<PrecedenceImageEvidence> precedenceImages;
		std::shared_ptr<const std::vector<std::uint32_t>> witnessShader;
		GameViewNativeDeviceFacts device;
		std::optional<Pending> pending;
		std::uint64_t nextSubmission = 1;
		bool baselinePublished = false;
		std::chrono::steady_clock::time_point nextPoll{};
		std::string lastCaptureIssue;
		std::string lastWitnessIssue;
		std::string witnessAwaitCase;
		std::chrono::steady_clock::time_point witnessAwaitStart{};

		// A render/readback miss stays observable without logging the same
		// diagnostic on every frame of a bounded managed checkpoint.
		void ReportIssue(std::string issue)
		{
			if (issue.empty() || lastCaptureIssue == issue) return;
			lastCaptureIssue = std::move(issue);
			TERRAENGINE_LOG(LogLevel::Debug, "Game View matrix capture: " << lastCaptureIssue);
		}

		void ReportWitnessIssue(std::string issue)
		{
			if (issue == lastWitnessIssue) return;
			lastWitnessIssue = std::move(issue);
			TERRAENGINE_LOG(LogLevel::Debug, "Game View rate witness: " << lastWitnessIssue);
		}
	};

	namespace
	{
		// Keep the actual VRS attachment active in the cost run, but use the
		// ordinary fragment shader so observer atomics cannot bias the timing.
		bool IsGameViewPerformanceOnly() noexcept
		{
			const auto* value = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_PERFORMANCE_ONLY");
			return value && std::string_view(value) == "1";
		}

		// Decode the actual fixed-detail quad named by the accepted draw.
		// This is independent of the raster results and the frozen mask bytes.
		std::optional<std::array<glm::vec3, 4>> ReadRateWitnessQuad(const Mesh& mesh, const RenderItemRecord& draw)
		{
			if (draw.selectedVirtualLod != 0) return {};
			// A direct mesh draw does not fill the virtual route's range. If the
			// cooked asset has exactly one meshlet it identifies the same quad.
			const bool wholeQuad = draw.virtualMeshletCount == 0 && mesh.meshletRecords.size() == 1;
			const auto offset = wholeQuad ? 0u : draw.virtualMeshletOffset;
			if ((!wholeQuad && draw.virtualMeshletCount != 1) || offset >= mesh.meshletRecords.size()) return {};
			const auto& record = mesh.meshletRecords[offset];
			if (record.vertexCount != 4 || record.primitiveIndexCount != 6
				|| record.vertexOffset > mesh.meshletVertexRemapDecoded.size()
				|| mesh.meshletVertexRemapDecoded.size() - record.vertexOffset < 4) return {};
			std::array<glm::vec3, 4> vertices;
			const auto& transform = mesh.runtimeLayout.quantization;
			for (std::size_t index = 0; index < vertices.size(); ++index)
			{
				const auto vertexIndex = mesh.meshletVertexRemapDecoded[record.vertexOffset + index];
				TerraEngine::VirtualGeometryPackedVertex packed{};
				if (vertexIndex >= mesh.meshletVertexData.size() / sizeof(packed)) return {};
				std::memcpy(&packed, mesh.meshletVertexData.data() + std::size_t(vertexIndex) * sizeof(packed), sizeof(packed));
				const auto decoded = TerraEngine::DecodeVirtualGeometryPackedPosition(packed);
				glm::vec4 local(0.0f, 0.0f, 0.0f, 1.0f);
				for (unsigned axis = 0; axis < 3; ++axis)
					local[axis] = decoded[axis] * transform.positionScale[axis] + transform.positionOffset[axis];
				const auto world = draw.modelMatrix * local;
				if (!std::isfinite(world.x) || !std::isfinite(world.y) || !std::isfinite(world.z)) return {};
				vertices[index] = glm::vec3(world);
			}
			return vertices;
		}

		// Corroborate the independently pinned slanted panel from the actual
		// draw's cooked vertex stream. The tolerance only covers its UNORM16
		// position quantization, which is smaller than the mask's erosion.
		nlohmann::json ReadFrozenRatePanel(const RenderItemRecord& draw)
		{
			const auto mesh = ResourceManager::Instance().AcquireMeshSnapshot(draw.meshId);
			const auto cooked = mesh ? ReadRateWitnessQuad(*mesh, draw) : std::nullopt;
			if (!cooked) return {};
			constexpr std::array expected{
				std::array{-140.0f, 220.0f, -4.0f}, std::array{80.0f, -220.0f, -4.0f},
				std::array{380.0f, -220.0f, -4.0f}, std::array{380.0f, 220.0f, -4.0f}
			};
			auto vertices = nlohmann::json::array();
			std::array<bool, 4> matched{};
			for (const auto& world : *cooked)
			{
				bool found = false;
				for (std::size_t corner = 0; corner < expected.size(); ++corner)
				{
					const auto& target = expected[corner];
					if (matched[corner] || !(std::abs(world.x - target[0]) < 0.04f
						&& std::abs(world.y - target[1]) < 0.04f && std::abs(world.z - target[2]) < 0.001f)) continue;
					matched[corner] = found = true;
					break;
				}
				if (!found) return {};
				vertices.push_back({world.x, world.y, world.z});
			}
			return {{"meshId", TerraEngine::ToHexString(draw.meshId)}, {"meshGeneration", std::to_string(mesh->publicationGeneration)},
				{"objectId", TerraEngine::ToHexString(draw.objectId)}, {"worldVerticesFloat32", std::move(vertices)}};
		}

		// The constant-alpha MASK material is a separate static qualification
		// recipe. These exact cooked vertices identify its background without
		// trusting an object/mesh name or an image produced by VRS.
		nlohmann::json ReadSensitiveRateBackground(const RenderItemRecord& draw, const Material& material)
		{
			const auto defaults = ResourceManager::Instance().GetDefaultShaderCollectionID();
			const auto tasks = ResourceManager::Instance().GetDefaultTaskShaderCollectionID();
			if (draw.modelMatrix != glm::mat4(1.0f) || draw.animationBinding.HasCpuDeformation() || draw.HasCompleteGpuAnimation()
				|| material.header.alphaMode != static_cast<std::uint32_t>(AlphaMode::Mask)
				|| material.header.baseColorFactor[3] != 1.0f || material.header.alphaCutoff != 0.5f
				|| material.header.textureCount || !material.textures.empty() || !material.floats.empty()
				|| (material.header.flags & static_cast<std::uint32_t>(MaterialFlags::TerrainLayerBlend))
				|| (material.header.shaderCollectionId != TerraEngine::EMPTY_UUID && material.header.shaderCollectionId != defaults && material.header.shaderCollectionId != tasks)) return {};
			for (unsigned channel = 0; channel < 3; ++channel)
				if (material.header.baseColorFactor[channel] != 0.0f || !std::isfinite(material.header.emissiveFactor[channel]) || std::abs(material.header.emissiveFactor[channel] - 0.04f) > 1e-7f) return {};
			const auto mesh = ResourceManager::Instance().AcquireMeshSnapshot(draw.meshId);
			const auto cooked = mesh ? ReadRateWitnessQuad(*mesh, draw) : std::nullopt;
			if (!cooked) return {};
			constexpr std::array expected{glm::vec3(-1024,-1024,-8), glm::vec3(1024,-1024,-8), glm::vec3(1024,1024,-8), glm::vec3(-1024,1024,-8)};
			std::array<bool, 4> matched{}; auto vertices = nlohmann::json::array();
			for (const auto& vertex : *cooked)
			{
				bool found = false;
				for (std::size_t index = 0; index < expected.size(); ++index)
					if (!matched[index] && glm::all(glm::lessThan(glm::abs(vertex - expected[index]), glm::vec3(0.04f)))) { matched[index] = found = true; break; }
				if (!found) return {};
				vertices.push_back({vertex.x, vertex.y, vertex.z});
			}
			return {{"meshId", TerraEngine::ToHexString(draw.meshId)}, {"meshGeneration", std::to_string(mesh->publicationGeneration)},
				{"objectId", TerraEngine::ToHexString(draw.objectId)}, {"materialId", TerraEngine::ToHexString(draw.materialId)},
				{"materialGeneration", std::to_string(material.publicationGeneration)}, {"alphaMode", "Mask"}, {"constantAlpha", 1.0f},
				{"alphaCutoff", 0.5f}, {"textureCount", 0}, {"worldVerticesFloat32", std::move(vertices)}};
		}

		// Explicit empty foreground region in frozen output coordinates. A whole
		// internal cell must fit before the largest fragment footprint is eroded.
		std::vector<std::uint32_t> MakeSensitiveRateMask(std::uint32_t width, std::uint32_t height)
		{
			const auto layout = GameViewRateWitness::MakeLayout(width, height); if (!layout) return {};
			std::vector<std::uint32_t> mask(layout->maskWordCount);
			for (std::uint32_t y = 0; y < height; ++y) for (std::uint32_t x = 0; x < width; ++x)
				if (std::uint64_t(x)*640u >= std::uint64_t(16u)*width && std::uint64_t(x+1u)*640u <= std::uint64_t(40u)*width
					&& std::uint64_t(y)*360u >= std::uint64_t(48u)*height && std::uint64_t(y+1u)*360u <= std::uint64_t(312u)*height)
				{
					const auto bit = std::uint64_t(y)*width+x; mask[bit/32u] |= 1u << (bit%32u);
				}
			return mask;
		}

		// Reject any independently selected mask pixel that a real nearer
		// draw might cover. The actual cooked deformation envelope includes
		// poses that need not be sampled at the static witness checkpoint.
		nlohmann::json VerifyRateMaskOccluder(const RenderItemRecord& draw, std::span<const std::uint32_t> mask,
			std::uint32_t width, std::uint32_t height, std::string& reason)
		{
			const auto mesh = ResourceManager::Instance().AcquireMeshSnapshot(draw.meshId);
			const auto cooked = mesh ? ReadRateWitnessQuad(*mesh, draw) : std::nullopt;
			if (!cooked)
			{
				reason = "foreground mesh " + TerraEngine::ToHexString(draw.meshId)
					+ " could not prove its cooked quad (LOD " + std::to_string(draw.selectedVirtualLod)
					+ ", selected meshlets " + std::to_string(draw.virtualMeshletCount)
					+ ", cooked meshlets " + std::to_string(mesh ? mesh->meshletRecords.size() : 0u) + ")";
				return {};
			}
			// Meshlet spheres are deliberately conservative for culling. Their
			// Z bounds would make the large flat background appear to occlude
			// its foreground, even though every actual vertex is behind it.
			glm::vec3 minimum = cooked->front(), maximum = cooked->front();
			for (const auto& vertex : *cooked)
			{
				minimum = (glm::min)(minimum, vertex);
				maximum = (glm::max)(maximum, vertex);
			}
			if (mesh->hasDeformablePayload)
			{
				const auto& bounds = mesh->deformableMetadata;
				minimum = (glm::min)(minimum, glm::vec3(bounds.deformationBoundsMin[0], bounds.deformationBoundsMin[1], bounds.deformationBoundsMin[2]));
				maximum = (glm::max)(maximum, glm::vec3(bounds.deformationBoundsMax[0], bounds.deformationBoundsMax[1], bounds.deformationBoundsMax[2]));
			}
			for (int axis = 0; axis < 3; ++axis)
				if (!std::isfinite(minimum[axis]) || !std::isfinite(maximum[axis]) || minimum[axis] > maximum[axis])
				{
					reason = "foreground mesh has an invalid cooked position envelope";
					return {};
				}
			if (maximum.z >= -4.001f)
			{
				// One output pixel covers fixed jitter and cooked bounds rounding.
				const auto clipPixel = [](float coordinate, float output, std::uint32_t raster) {
					return static_cast<std::uint32_t>(std::clamp(coordinate / output, 0.0f, 1.0f) * raster);
				};
				const auto x0 = clipPixel(minimum.x + 319.0f, 640.0f, width);
				const auto x1 = clipPixel(maximum.x + 322.0f, 640.0f, width);
				const auto y0 = clipPixel(179.0f - maximum.y, 360.0f, height);
				const auto y1 = clipPixel(182.0f - minimum.y, 360.0f, height);
				for (auto y = y0; y < y1; ++y)
					for (auto x = x0; x < x1; ++x)
					{
						const auto bit = std::size_t(y) * width + x;
						if (mask[bit / 32] & (1u << (bit % 32)))
						{
							reason = "foreground mesh " + TerraEngine::ToHexString(draw.meshId)
								+ " overlaps the independent mask at " + std::to_string(x) + "," + std::to_string(y);
							return {};
						}
					}
			}
			return {{"meshId", TerraEngine::ToHexString(draw.meshId)}, {"objectId", TerraEngine::ToHexString(draw.objectId)},
				{"minimum", {minimum.x, minimum.y, minimum.z}}, {"maximum", {maximum.x, maximum.y, maximum.z}}};
		}
	}
}

std::shared_ptr<TerraEngine::TestSupport::GameViewRateWitnessGpu> VulkanContext::Impl::PrepareGameViewGraphicsRateWitness(
	const std::shared_ptr<const TerraEngine::Renderer::RenderFramePublication>& publication,
	const RecordedGraphicsView& recorded, std::uint32_t statsSlot, std::uint64_t rateImageGeneration)
{
	using namespace TerraEngine::Renderer;
	using namespace TerraEngine::TestSupport;
	if (!gameViewRateWitnessDeviceEnabled || IsGameViewPerformanceOnly() || !gameViewGraphicsCapture || !gameViewGraphicsCapture->evidence
		|| !gameViewGraphicsCapture->baselinePublished
		|| gameViewGraphicsCapture->pending || !recorded.rateInputFrame || !recorded.actualRateAttachment) return {};
	try
	{
		std::string reason;
		auto& state = *gameViewGraphicsCapture;
		auto job = state.evidence->ResolveNextMatchingJob(publication, recorded, RenderSystem::Instance().GetGraphicsSettingsSnapshot(), reason);
		if (!job) return {};
		const auto missing = [&](std::string_view what) -> std::shared_ptr<GameViewRateWitnessGpu> {
			state.ReportWitnessIssue(job->caseId + ": " + std::string(what));
			return {};
		};
		if (!GetGameViewGraphicsWitnessShader()) return missing("installed witness shader is unavailable");
		// An independently derived mask must be pinned before a native result.
		// Do not infer a favorable crop from the current rate map or image.
		const auto* environment = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_ROOT");
		if (!environment) return missing("fixture run root is unavailable");
		const auto root = std::filesystem::canonical(environment);
		const auto scopePath = std::filesystem::canonical(root / ("matrix-rate-scope-" + job->caseId + ".json"));
		if (scopePath.parent_path() != root || !std::filesystem::is_regular_file(scopePath)) return missing("scope path is invalid");
		const auto bytes = ReadGraphicsFixtureFile(scopePath, 1024u * 1024u);
		if (!bytes) return missing("bounded scope read failed");
		const auto maskScope = nlohmann::json::parse(*bytes);
		if (maskScope.at("schemaVersion") != 1 || maskScope.at("fixtureId") != "game-view-rate-mask-v1"
			|| maskScope.at("runNonce") != job->runNonce || maskScope.at("bootId") != job->bootId
			|| maskScope.at("caseId") != job->caseId || maskScope.at("hostManifestSha256") != job->hostManifestSha256) return missing("scope identity differs");
		const auto width = recorded.internalWidth;
		const auto height = recorded.internalHeight;
		if (maskScope.at("rasterExtent") != nlohmann::json::array({width, height})
			|| maskScope.at("outputExtent") != nlohmann::json::array({recorded.width, recorded.height})
			|| maskScope.at("cameraPositionTicks") != nlohmann::json::array({0, 0, 0})) return missing("scope extents or camera position differ");
		const auto& view = publication->presentationInputs[recorded.publicationIndex];
		const auto expectedProjection = GameViewGraphicsMatrixProjection();
		const auto pinnedProjection = maskScope.at("projectionFloat32").get<std::array<float, 16>>();
		if (view.referenceFrame.canonicalOrigin != TerraEngine::Scene::WorldPosition{} || view.cameraLocalPosition != glm::vec3(0.0f)
			|| view.viewMatrix != glm::mat4(1.0f) || view.projectionMatrix != expectedProjection) return missing("native camera origin, view or projection differs");
		for (int column = 0; column < 4; ++column)
			for (int row = 0; row < 4; ++row)
				if (!(std::abs(pinnedProjection[column * 4 + row] - view.projectionMatrix[column][row]) < 1e-9f)) return missing("pinned projection differs");
		const auto eligible = TerraEngine::ParseUUID(maskScope.at("objectId").get<std::string>());
		if (!eligible || *eligible == TerraEngine::EMPTY_UUID) return {};
		auto header = GameViewRateWitness::MakeLayout(width, height);
		if (!header) return {};
		const auto mask = maskScope.at("maskWords").get<std::vector<std::uint32_t>>();
		const auto maskDigest = maskScope.at("maskSha256").get<std::string>();
		if (mask.size() != header->maskWordCount || !GameViewGraphicsNativeEvidence::MatchesRateMaskDigest(mask, maskDigest)) return missing("scope mask digest or word count differs");
		const auto resolve = MakeRenderViewCommandResolver(*publication, recorded.publicationIndex);
		auto expectedIds = maskScope.at("sceneMeshObjectIds").get<std::vector<std::string>>();
		std::sort(expectedIds.begin(), expectedIds.end());
		if (expectedIds.size() != 4 || resolve.Count() != 4 || std::adjacent_find(expectedIds.begin(), expectedIds.end()) != expectedIds.end()) return missing("native draw set is not the exact four fixture meshes");
		std::vector<std::string> actualIds;
		nlohmann::json panelProof, sensitiveBackgroundProof;
		std::optional<RenderItemRecord> sensitiveDraw;
		std::shared_ptr<const Material> sensitiveMaterial;
		std::shared_ptr<const Mesh> sensitiveMesh;
		auto occlusionProof = nlohmann::json::array();
		for (std::size_t index = 0; index < resolve.Count(); ++index)
		{
			RenderItemRecord draw;
			if (!resolve.Resolve(index, draw)) return {};
			const auto material = ResourceManager::Instance().AcquireMaterialSnapshot(draw.materialId);
			// A genuine MASK is admitted only for the exact opt-in alpha-one
			// background. Every other fixture draw retains its opaque contract.
			if (!material || draw.modelMatrix != glm::mat4(1.0f)) return missing("a fixture draw has incompatible material or placement");
			if (material->header.alphaMode != static_cast<std::uint32_t>(AlphaMode::Opaque))
			{
				const auto proof = ReadSensitiveRateBackground(draw, *material);
				if (!job->sensitiveRateWitnessFixture || proof.is_null() || sensitiveDraw || draw.objectId == *eligible) return missing("nonopaque draw is not the exact sensitive qualification background");
				sensitiveDraw = draw; sensitiveMaterial = material;
				sensitiveMesh = ResourceManager::Instance().AcquireMeshSnapshot(draw.meshId); sensitiveBackgroundProof = proof;
			}
			actualIds.push_back(TerraEngine::ToHexString(draw.objectId));
			if (draw.objectId == *eligible)
			{
				if (header->expectedIdentityIndex && header->expectedIdentityIndex != draw.conventionalVisibilityIdentityIndex) return {};
				panelProof = ReadFrozenRatePanel(draw);
				header->expectedIdentityIndex = draw.conventionalVisibilityIdentityIndex;
			}
			else
			{
				auto bounds = VerifyRateMaskOccluder(draw, mask, width, height, reason);
				if (bounds.is_null()) return missing(reason);
				occlusionProof.push_back(std::move(bounds));
			}
		}
		std::sort(actualIds.begin(), actualIds.end());
		if (!header->expectedIdentityIndex || panelProof.is_null() || actualIds != expectedIds) return missing("the actual panel, geometry, or draw identity differs");
		const auto request = std::stoull(job->requestId);
		header->requestNonceLow = static_cast<std::uint32_t>(request);
		header->requestNonceHigh = static_cast<std::uint32_t>(request >> 32u);
		header->frameIdLow = static_cast<std::uint32_t>(publication->frameId);
		header->frameIdHigh = static_cast<std::uint32_t>(publication->frameId >> 32u);
		header->expectedStatsSlot = statsSlot;
		header->rasterSamples = recorded.rasterSampleCount;
		header->allowedRateMask = recorded.rateCodeMask;
		RateWitnessIdentity identity{view.graphicsSettings->lifecycle, *view.graphicsView, publication->frameId,
			view.graphicsSettings->revision, recorded.rasterTargetGeneration, rateImageGeneration, recorded.rateInputFrame,
			recorded.publicationIndex, {width, height}};
		// Bind only centers whose largest legal coarse footprint lies inside
		// the independently pinned mask. The shader can check one bounded bit.
		const auto centers = GameViewRateWitness::EligibleFragmentCenters(mask, width, height);
		if (std::none_of(centers.begin(), centers.end(), [](auto word) { return word != 0; }))
			return missing("scope has no complete legal fragment footprint");
		auto witness = GameViewRateWitnessGpu::Create(physicalDevice, device, allocator, *header, centers, identity, reason);
		if (!witness) return missing(reason);
		GameViewGraphicsCaptureState::Pending candidate;
		candidate.job = std::move(*job);
		candidate.frameSlot = currentFrame;
		candidate.witness = witness;
		candidate.rateMaskProof = {{"path", scopePath.filename().string()}, {"maskSha256", maskDigest},
			{"scope", "Static world panel with conservative swept foreground exclusions"},
			{"observedCenterMaskErosionRasterPixels", GameViewRateWitness::kMaximumFragmentRadius},
			{"panel", std::move(panelProof)}, {"occluderBounds", std::move(occlusionProof)},
			{"sceneMeshObjectIds", std::move(actualIds)}, {"projectionFloat32", pinnedProjection}};
		if (sensitiveDraw && sensitiveMaterial && sensitiveMesh)
		{
			const auto sensitiveMask = MakeSensitiveRateMask(width, height);
			auto boundsProof = nlohmann::json::array(); bool unoccluded = true;
			for (std::size_t index = 0; index < resolve.Count(); ++index)
			{
				RenderItemRecord draw;
				if (!resolve.Resolve(index, draw)) { unoccluded = false; break; }
				if (draw.objectId == sensitiveDraw->objectId) continue;
				auto bounds = VerifyRateMaskOccluder(draw, sensitiveMask, width, height, reason);
				if (bounds.is_null()) { unoccluded = false; break; }
				boundsProof.push_back(std::move(bounds));
			}
			const auto sensitiveCenters = GameViewRateWitness::EligibleFragmentCenters(sensitiveMask, width, height);
			if (unoccluded && std::any_of(sensitiveCenters.begin(), sensitiveCenters.end(), [](auto word) { return word != 0u; }))
			{
				auto sensitiveHeader = *header;
				sensitiveHeader.expectedIdentityIndex = sensitiveDraw->conventionalVisibilityIdentityIndex; sensitiveHeader.allowedRateMask = 1u;
				candidate.sensitiveWitness = GameViewRateWitnessGpu::Create(physicalDevice, device, allocator, sensitiveHeader, sensitiveCenters, identity, reason);
				if (candidate.sensitiveWitness)
				{
					candidate.sensitiveDraw = sensitiveDraw; candidate.sensitiveMaterial = std::move(sensitiveMaterial); candidate.sensitiveMesh = std::move(sensitiveMesh);
					candidate.sensitiveMaskProof = {{"fixedOutputBounds", {16,48,40,312}}, {"sourceMaskWords", sensitiveMask},
						{"observedCenterMaskErosionRasterPixels", GameViewRateWitness::kMaximumFragmentRadius},
						{"background", std::move(sensitiveBackgroundProof)}, {"foregroundBounds", std::move(boundsProof)}};
				}
			}
			if (!candidate.sensitiveWitness) state.ReportWitnessIssue(job ? "Sensitive background mask/native allocation could not qualify: " + reason : reason);
		}
		state.pending.emplace(std::move(candidate));
		return witness;
	}
	catch (const std::exception& error) { gameViewGraphicsCapture->ReportWitnessIssue(error.what()); return {}; }
	catch (...) { return {}; }
}

std::shared_ptr<const std::vector<std::uint32_t>> VulkanContext::Impl::GetGameViewGraphicsWitnessShader()
{
	if (!gameViewGraphicsCapture) return {};
	auto& shader = gameViewGraphicsCapture->witnessShader;
	if (!shader)
	{
		auto& resources = ResourceManager::Instance();
		const auto bytes = resources.ReadFileBytes(resources.ResolveEngineAssetPath("Shaders/PostProcess/GameViewRateWitness.frag.spv"));
		if (bytes.size() < 5 * sizeof(std::uint32_t) || bytes.size() % sizeof(std::uint32_t)) return {};
		auto words = std::make_shared<std::vector<std::uint32_t>>(bytes.size() / sizeof(std::uint32_t));
		std::memcpy(words->data(), bytes.data(), bytes.size());
		if (words->front() != 0x07230203u) return {};
		shader = std::move(words);
	}
	return shader;
}

bool VulkanContext::Impl::BeginGameViewGraphicsRateWitness(VkCommandBuffer command,
	const std::shared_ptr<TerraEngine::TestSupport::GameViewRateWitnessGpu>& witness) noexcept
{
	if (!gameViewGraphicsCapture || !gameViewGraphicsCapture->pending) return false;
	auto& pending = *gameViewGraphicsCapture->pending;
	if (pending.witness != witness) return false;
	std::string reason;
	pending.witnessRecording = witness->RecordBegin(command, reason);
	if (!pending.witnessRecording) { gameViewGraphicsCapture->pending.reset(); return false; }
	if (pending.sensitiveWitness)
	{
		pending.sensitiveRecording = pending.sensitiveWitness->RecordBegin(command, reason);
		if (!pending.sensitiveRecording) gameViewGraphicsCapture->ReportWitnessIssue(reason);
	}
	return true;
}

VkDescriptorSet VulkanContext::Impl::ResolveGameViewGraphicsRateWitnessDescriptor(const RenderItemRecord& draw, const Material* material) const noexcept
{
	if (!gameViewGraphicsCapture || !gameViewGraphicsCapture->pending) return VK_NULL_HANDLE;
	const auto& pending = *gameViewGraphicsCapture->pending;
	const auto coarse = pending.witness ? pending.witness->DescriptorSet() : VK_NULL_HANDLE;
	if (!pending.sensitiveWitness || !pending.sensitiveRecording || !pending.sensitiveDraw
		|| material != pending.sensitiveMaterial.get()) return coarse;
	const auto& expected = *pending.sensitiveDraw;
	const auto mesh = meshCache.find(draw.meshId);
	const auto uploaded = materialSourceOwners.find(draw.materialId);
	// The owner that actually reached the GPU must match the independently
	// corroborated immutable fixture, including reload/upload fallback cases.
	if (draw.objectId != expected.objectId || draw.objectLifetimeGeneration != expected.objectLifetimeGeneration
		|| draw.meshId != expected.meshId || draw.materialId != expected.materialId
		|| draw.modelMatrix != expected.modelMatrix || draw.selectedVirtualLod != expected.selectedVirtualLod
		|| draw.virtualMeshletOffset != expected.virtualMeshletOffset || draw.virtualMeshletCount != expected.virtualMeshletCount
		|| draw.conventionalVisibilityIdentityIndex != expected.conventionalVisibilityIdentityIndex
		|| mesh == meshCache.end() || mesh->second.sourceOwner != pending.sensitiveMesh
		|| uploaded == materialSourceOwners.end() || uploaded->second != pending.sensitiveMaterial) return coarse;
	return pending.sensitiveWitness->DescriptorSet();
}

bool VulkanContext::Impl::EndGameViewGraphicsRateWitness() noexcept
{
	if (!gameViewGraphicsCapture || !gameViewGraphicsCapture->pending) return false;
	auto& pending = *gameViewGraphicsCapture->pending;
	std::string reason;
	const bool coarseEnded = pending.witnessRecording && pending.witness->RecordEnd(*pending.witnessRecording, reason);
	const bool sensitiveEnded = !pending.sensitiveRecording || pending.sensitiveWitness->RecordEnd(*pending.sensitiveRecording, reason);
	return coarseEnded && sensitiveEnded;
}

std::shared_ptr<TerraEngine::TestSupport::GameViewHudRateWitness> VulkanContext::Impl::PrepareGameViewGraphicsHudWitness(
	VkCommandBuffer command, const std::shared_ptr<const TerraEngine::Renderer::RenderFramePublication>& publication,
	std::uint32_t publicationIndex, const TerraEngine::Renderer::Vulkan::PostProcessPassResources& passes,
	VkExtent2D extent, std::uint64_t presentationGeneration,
	const TerraEngine::Renderer::Vulkan::PostProcessTargetImage& processed, std::uint64_t processingGeneration)
{
	using namespace TerraEngine::TestSupport;
	using namespace TerraEngine::Renderer;
	if (!gameViewRateWitnessDeviceEnabled || IsGameViewPerformanceOnly() || !gameViewGraphicsCapture
		|| !gameViewGraphicsCapture->pending || !publication || publicationIndex >= publication->presentationInputs.size()) return {};
	auto& pending = *gameViewGraphicsCapture->pending;
	if (pending.job.publication != publication || pending.job.recorded.publicationIndex != publicationIndex
		|| !pending.witnessRecording || pending.witnessRecording->command != command || pending.hudWitness) return {};
	try
	{
		const auto& view = publication->presentationInputs[publicationIndex];
		if (!view.graphicsSettings || !view.graphicsView || !presentationGeneration || !processingGeneration
			|| !passes.overlayPass || !globalDescriptorSetLayout || !uiMeshInputLayout) return {};
		auto header = GameViewRateWitness::MakeLayout(extent.width, extent.height);
		const auto mask = MakeGameViewHudRateMask(extent);
		if (!header || mask.empty()) return {};
		// This is a UI marker token, not a forged scene object identity. The UI
		// shader observes the independent pixel mask; scene IDs remain separate.
		header->expectedIdentityIndex = 1u;
		header->allowedRateMask = 1u;
		header->rasterSamples = 1u;
		header->requestNonceLow = pending.witness->Header().requestNonceLow;
		header->requestNonceHigh = pending.witness->Header().requestNonceHigh;
		header->frameIdLow = static_cast<std::uint32_t>(publication->frameId);
		header->frameIdHigh = static_cast<std::uint32_t>(publication->frameId >> 32u);
		RateWitnessIdentity identity{view.graphicsSettings->lifecycle, *view.graphicsView, publication->frameId,
			view.graphicsSettings->revision, presentationGeneration, 0u, 0u, publicationIndex, extent};
		std::string reason;
		auto histogram = GameViewRateWitnessGpu::Create(physicalDevice, device, allocator, *header, mask, identity, reason);
		if (!histogram) { gameViewGraphicsCapture->ReportWitnessIssue(reason); return {}; }
		auto& resources = ResourceManager::Instance();
		const auto load = [&](const char* path) {
			const auto bytes = resources.ReadFileBytes(resources.ResolveEngineAssetPath(path));
			std::vector<std::uint32_t> words;
			if (bytes.size() >= 20u && bytes.size() % 4u == 0u) { words.resize(bytes.size() / 4u); std::memcpy(words.data(), bytes.data(), bytes.size()); }
			return words;
		};
		const auto mesh = load("Shaders/UI/UI_Overlay.mesh.spv");
		const auto fragment = load("Shaders/PostProcess/GameViewHudRateWitness.frag.spv");
		GameViewHudRateWitnessCreateInfo info;
		info.device = device; info.renderPass = passes.overlayPass; info.colorAttachmentCount = passes.overlayColorAttachmentCount;
		info.globalLayout = globalDescriptorSetLayout; info.uiStreamLayout = uiMeshInputLayout; info.histogram = histogram;
		info.outputExtent = extent; info.rateObservationEnabled = gameViewRateWitnessDeviceEnabled;
		info.meshShader = mesh; info.fragmentShader = fragment;
		auto pipeline = GameViewHudRateWitness::Create(info, reason);
		if (!pipeline) { gameViewGraphicsCapture->ReportWitnessIssue(reason); return {}; }
		const auto recording = histogram->RecordBegin(command, reason);
		if (!recording) { gameViewGraphicsCapture->ReportWitnessIssue(reason); return {}; }
		pending.hudWitness = pipeline; pending.hudRecording = recording;
		// Supporting pre-composite source, explicitly NOT a no-HUD capture of the
		// same normal target. The final normal composited copy remains authoritative.
		if (processed.extent.width == extent.width && processed.extent.height == extent.height
			&& processed.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
		{
			FrameColorSource source;
			source.image = processed.image; source.format = processed.format; source.extent = processed.extent; source.usage = processed.usage;
			source.encoding = RenderCaptureColorEncoding::Linear;
			source.state = {processed.layout, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
			source.identity = {view.output.kind == RenderOutputKind::MainRuntimeView ? NormalCameraOutput::MainRuntime : NormalCameraOutput::EditorGameView,
				view.graphicsSettings->lifecycle, *view.graphicsView, publication->frameId, view.graphicsSettings->revision,
				processingGeneration, publicationIndex, RenderCaptureImageStage::Processed};
			auto before = FrameColorReadback::Create(physicalDevice, device, allocator, source, reason);
			if (before) if (auto copy = before->Record(command, reason)) { pending.hudBeforeReadback = std::move(before); pending.hudBeforeRecording = std::move(copy); }
		}
		return pipeline;
	}
	catch (const std::exception& error) { gameViewGraphicsCapture->ReportWitnessIssue(error.what()); return {}; }
	catch (...) { return {}; }
}

bool VulkanContext::Impl::EndGameViewGraphicsHudWitness() noexcept
{
	if (!gameViewGraphicsCapture || !gameViewGraphicsCapture->pending) return false;
	auto& pending = *gameViewGraphicsCapture->pending;
	std::string reason;
	return pending.hudWitness && pending.hudRecording
		&& pending.hudWitness->Histogram()->RecordEnd(*pending.hudRecording, reason);
}

void VulkanContext::Impl::RecordGameViewGraphicsCapture(VulkanContext& receiver, VkCommandBuffer command,
	const std::shared_ptr<const TerraEngine::Renderer::RenderFramePublication>& publication,
	const RecordedGraphicsView& recorded, VkImage image, VkFormat format, VkImageUsageFlags usage, VkImageLayout layout,
	std::shared_ptr<const TerraEngine::TestSupport::GameViewPerformanceRecording> performance,
	std::shared_ptr<const TerraEngine::Renderer::Vulkan::MotionRasterTargets> motion)
{
	using namespace TerraEngine::Renderer;
	using namespace TerraEngine::TestSupport;
	if (!publication || !image || recorded.publicationIndex >= publication->presentationInputs.size()) return;
	const auto& view = publication->presentationInputs[recorded.publicationIndex];
	const bool runtime = view.output.kind == RenderOutputKind::MainRuntimeView;
	if (!runtime && view.output.kind != RenderOutputKind::GameView) return;
	const bool replayRequested = IsGameViewGraphicsReplayEnabled();
	const auto reservedReplay = replayRequested ? ReadReservedGameViewGraphicsReplayPermit(publication->frameId,recorded.publicationIndex) : nullptr;
	// Multiple cameras can share the editor image. Only its last planned
	// producer is eligible in the matrix. Replay reserves one actual writer and
	// blocks later normal Game commands until another permit is armed.
	if (!reservedReplay)
		for (std::size_t i = recorded.publicationIndex + 1u; i < publication->presentationInputs.size(); ++i)
			if (publication->presentationInputs[i].output.kind == view.output.kind) return;
	const auto* environment = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_ROOT");
	const bool matrixRequested = environment && *environment;
	const auto* precedenceEnvironment = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_ROOT");
	const bool precedenceRequested = precedenceEnvironment && *precedenceEnvironment;
	if (!matrixRequested && !precedenceRequested && !reservedReplay) return;
	// A subsequently accepted normal render consumes its permit even if staging
	// or file collection fails. Retrying that sample would advance history twice.
	if (reservedReplay)
		gameViewReplaySubmission = {command,publication->frameId,recorded.publicationIndex};
	try
	{
		std::string reason;
		// Record both validation consumers from the same normal composited target.
		// The exact source identity follows the staging copy through queue completion.
		const auto recordReadback = [&](GameViewGraphicsCaptureState::Pending& pending)
		{
			if (!view.graphicsSettings || !view.graphicsView || !(usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
			{
				reason = "Normal output has no camera settings, view identity or transferable image.";
				return false;
			}
			FrameColorSource source;
			source.image = image;
			source.format = format;
			source.extent = {recorded.width, recorded.height};
			source.usage = usage;
			source.encoding = format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_B8G8R8A8_SRGB
				? RenderCaptureColorEncoding::Srgb : RenderCaptureColorEncoding::Linear;
			source.state = {layout, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
			source.identity = {runtime ? NormalCameraOutput::MainRuntime : NormalCameraOutput::EditorGameView,
				view.graphicsSettings->lifecycle, *view.graphicsView, publication->frameId, view.graphicsSettings->revision,
				recorded.presentationTargetGeneration, recorded.publicationIndex, RenderCaptureImageStage::Composited};
			auto readback = FrameColorReadback::Create(physicalDevice, device, allocator, source, reason);
			if (!readback) return false;
			auto recording = readback->Record(command, reason);
			if (!recording) return false;
			pending.readback = std::move(readback);
			pending.recording = std::move(*recording);
			if (!runtime) pending.editorImageView = gameView.view;
			pending.frameSlot = currentFrame;
			return true;
		};
		if (reservedReplay)
		{
			const auto replay = ReadGameViewTemporalReplayFrame(publication->frameId,recorded.publicationIndex);
			if (!replay) return;
			if (!gameViewGraphicsCapture) gameViewGraphicsCapture = std::make_shared<GameViewGraphicsCaptureState>();
			auto& state = *gameViewGraphicsCapture;
			if (state.pending) return;
			auto& pending = state.pending.emplace();
			pending.replay = replay;
			pending.job.publication = publication;
			pending.job.recorded = recorded;
			pending.job.caseId = replay->step.caseId;
			pending.precedenceCommand = command;
			pending.frameSlot = currentFrame;
			if (!recordReadback(pending)) { state.ReportIssue(reason); return; }
			state.ReportIssue("The replay's ordinary Game image was recorded for readback.");
			const auto& stages = replay->step.captureStages;
			if (std::find(stages.begin(),stages.end(),"motion-validity") == stages.end()) return;
			if (!motion || !recorded.recordedMotionDrawCount || !recorded.temporalRecordingId)
			{ state.ReportIssue("Requested motion validity has no recorded normal-view motion attachment."); return; }
			// Copy the actual single-sample total-motion surface the temporal pass
			// used. At 4x this is the explicitly resolved sample-zero result.
			const auto& image = motion->totalMotion;
			FrameColorSource source;
			source.image = image.image;
			source.format = image.format;
			source.extent = image.extent;
			source.usage = image.usage;
			source.rawMotion = true;
			source.identity = pending.recording.source.identity;
			source.identity.targetGeneration = recorded.rasterTargetGeneration;
			source.identity.imageStage = RenderCaptureImageStage::Processed;
			source.state = {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT};
			pending.replayMotionTarget = std::move(motion);
			pending.replayMotionReadback = FrameColorReadback::Create(physicalDevice,device,allocator,source,reason);
			if (pending.replayMotionReadback) pending.replayMotionRecording = pending.replayMotionReadback->Record(command,reason);
			if (!pending.replayMotionRecording) state.ReportIssue(reason);
			return;
		}
		// Only the ordinary standalone frame may prove export isolation. Keep
		// the immutable settings and receipt with the recorded command until its fence settles.
		if (precedenceRequested)
		{
			if (!gameViewGraphicsCapture)
			{
				auto next = std::make_shared<GameViewGraphicsCaptureState>();
				next->precedenceImages = PrecedenceImageEvidence::OpenFromEnvironment(reason);
				if (runtime) next->precedence = RuntimePrecedenceEvidence::OpenFromEnvironment(reason);
				if (!next->precedenceImages && !next->precedence) return;
				gameViewGraphicsCapture = std::move(next);
			}
			auto& state = *gameViewGraphicsCapture;
			const auto now = std::chrono::steady_clock::now();
			if (state.pending || now < state.nextPoll) return;
			state.nextPoll = now + std::chrono::milliseconds(50);
			auto& renderSystem = RenderSystem::Instance();
			auto canonicalGame = renderSystem.GetGraphicsSettingsSnapshot();
			// The editor also proves rejection pixels. Accept its image job before
			// the runtime-only snapshot recorder and give the normal copy its own fence.
			if (state.precedenceImages)
			{
				if (auto job = state.precedenceImages->ResolveNextMatchingJob(publication, recorded, canonicalGame, reason))
				{
					GameViewGraphicsCaptureState::Pending candidate;
					candidate.precedenceImage = std::move(job);
					if (recordReadback(candidate))
					{
						state.pending.emplace(std::move(candidate));
						return;
					}
					state.ReportIssue(candidate.precedenceImage->caseId + ": " + reason);
				}
			}
			if (!runtime || !state.precedence) return;
			RuntimePrecedenceFrame frame;
			frame.publication = publication;
			frame.recorded = recorded;
			frame.canonicalGame = std::move(canonicalGame);
			if (auto requested = state.precedence->PendingManagedRequestId(reason))
				frame.managedReceipt = renderSystem.GetGraphicsSettingsReceipt(*requested);
			frame.editorMode = editorMode;
			auto& pending = state.pending.emplace();
			pending.precedence = std::move(frame);
			pending.precedenceCommand = command;
			pending.frameSlot = currentFrame;
			return;
		}
		if (!gameViewGraphicsCapture)
		{
			auto opened = GameViewGraphicsNativeEvidence::OpenFromEnvironment(reason);
			if (!opened) return;
			auto next = std::make_shared<GameViewGraphicsCaptureState>();
			next->evidence = std::move(opened);
			VkPhysicalDeviceProperties properties{};
			vkGetPhysicalDeviceProperties(physicalDevice, &properties);
			next->device.adapter = properties.deviceName;
			next->device.driver = properties.driverVersion;
			next->device.api = properties.apiVersion;
			next->device.validationRequested = validationLayersRequested;
			next->device.validationEnabled = validationLayersEnabled;
			next->device.targetFormats = {
				{"presentationFormat", static_cast<std::uint32_t>(format)}, {"presentationUsage", usage},
				{"hdrCameraFormat", static_cast<std::uint32_t>(offscreenColorFormat)},
				{"depthFormat", static_cast<std::uint32_t>(FindDepthFormat())}
			};
			gameViewGraphicsCapture = std::move(next);
		}
		auto& state = *gameViewGraphicsCapture;
		if (!state.evidence) return;
		const auto now = std::chrono::steady_clock::now();
		const bool matchingWitness = state.pending && state.pending->job.publication == publication
			&& state.pending->job.recorded.publicationIndex == recorded.publicationIndex
			&& state.pending->witnessRecording && state.pending->witnessRecording->command == command;
		if (!matchingWitness && (state.pending || now < state.nextPoll)) return;
		state.nextPoll = now + std::chrono::milliseconds(50);
		state.device.renderer = renderSessionGeneration;
		state.device.backend = backendResourceGeneration;
		state.device.validationErrors = emptyFrameValidationErrors.load(std::memory_order_relaxed);
		if (!state.baselinePublished)
		{
			auto capabilities = receiver.ReadGraphicsCatalogCapabilities(runtime);
			capabilities.spatialAAModeMask = receiver.ReadSpatialAAModeMask({recorded.width, recorded.height});
			state.baselinePublished = state.evidence->PublishBaseline(capabilities, state.device, reason);
			return;
		}
		auto job = matchingWitness ? std::optional(state.pending->job) : state.evidence->ResolveNextMatchingJob(
			publication, recorded, RenderSystem::Instance().GetGraphicsSettingsSnapshot(), reason);
		if (!job) { state.ReportIssue(std::move(reason)); return; }
		if (recorded.actualRateAttachment && gameViewRateWitnessDeviceEnabled && !IsGameViewPerformanceOnly() && !matchingWitness)
		{
			// The first real rate frame may have only a newly seeded 1x1 map.
			// Give the actual previous color and fresh fixture draws a bounded
			// opportunity to qualify before retaining ordinary image evidence.
			if (state.witnessAwaitCase != job->caseId)
			{
				state.witnessAwaitCase = job->caseId;
				state.witnessAwaitStart = now;
			}
			if (now - state.witnessAwaitStart < std::chrono::milliseconds(150)) return;
		}
		GameViewGraphicsCaptureState::Pending candidate;
		auto& pending = matchingWitness ? *state.pending : candidate;
		pending.job = std::move(*job);
		pending.job.recorded = recorded;
		// Keep experimental measurements out of the production view DTO.
		pending.performance = std::move(performance);
		if (!recordReadback(pending))
			state.ReportIssue(pending.job.caseId + ": " + reason);
		else if (!matchingWitness) state.pending.emplace(std::move(candidate));
	}
	catch (...)
	{
		// The validation host reports absent native evidence. An evidence IO
		// failure must never disturb the production frame that it observes.
	}
}

void VulkanContext::ObserveGameViewGraphicsEditorSample(void* imageView, std::uint64_t generation) noexcept
{
	// PresentEditor owns deviceStateMutex and the queue boundary while
	// inspecting ImGui draw data. No camera writer can overtake this join.
	if (!impl || !impl->gameViewGraphicsCapture || !impl->gameViewGraphicsCapture->pending) return;
	auto& pending = *impl->gameViewGraphicsCapture->pending;
	const bool awaitingSample = pending.replayDisplay ? !pending.replayDisplay->fence
		: !pending.submission.fence && pending.frameSlot == impl->currentFrame;
	if (!awaitingSample || !pending.readback || !pending.acceptedUnfenced || !pending.editorImageView
		|| reinterpret_cast<void*>(pending.editorImageView) != imageView
		|| pending.recording.source.identity.targetGeneration != generation
		|| pending.recording.source.identity.frameId != impl->gameView.colorFrameId
		|| impl->gameView.view != pending.editorImageView || impl->gameView.generation != generation) return;
	pending.editorSampleRecorded = true;
}

void VulkanContext::Impl::AcceptGameViewGraphicsEditorSample(std::uint32_t frameSlot, std::uint64_t uiSubmitSerial) noexcept
{
	if (!gameViewGraphicsCapture || !gameViewGraphicsCapture->pending) return;
	auto& pending = *gameViewGraphicsCapture->pending;
	if (pending.replayDisplay)
	{
		auto& display = *pending.replayDisplay;
		if (display.fence) return;
		if (!uiSubmitSerial) pending.editorSampleRecorded = false;
		else if (pending.editorSampleRecorded && frameSlot < inFlightFences.size())
		{
			pending.editorUiSubmission = uiSubmitSerial;
			display.frameSlot = frameSlot;
			display.fence = inFlightFences[frameSlot];
		}
		return;
	}
	if (pending.frameSlot != frameSlot || pending.submission.fence) return;
	// A fresh UI attempt has to prove its own sample, even if an earlier
	// attempt used this same frame slot and failed to reach the queue.
	if (!uiSubmitSerial) pending.editorSampleRecorded = false;
	else if (pending.editorSampleRecorded) pending.editorUiSubmission = uiSubmitSerial;
}

void VulkanContext::Impl::SubmitGameViewGraphicsCapture(std::span<const VkCommandBuffer> commands,
	std::uint32_t frameSlot, VkFence fence) noexcept
{
	const auto replayCommand = gameViewReplaySubmission.command;
	const bool acceptsReplay = replayCommand && std::find(commands.begin(), commands.end(), replayCommand) != commands.end();
	const bool replayAccepted = acceptsReplay && TerraEngine::TestSupport::AcceptGameViewGraphicsReplayFrame(
		gameViewReplaySubmission.frameId,gameViewReplaySubmission.publicationIndex);
	if (acceptsReplay) gameViewReplaySubmission = {};
	if (!gameViewGraphicsCapture || !gameViewGraphicsCapture->pending) return;
	auto& state = *gameViewGraphicsCapture;
	auto& pending = *state.pending;
	if (pending.frameSlot != frameSlot || pending.submission.fence) return;
	const auto command = (pending.precedence || pending.replay) ? pending.precedenceCommand
		: (pending.witnessRecording ? pending.witnessRecording->command : pending.recording.command);
	if (!command) return;
	if (pending.replay && command == replayCommand) pending.replayAccepted |= replayAccepted;
	pending.acceptedUnfenced |= std::find(commands.begin(), commands.end(), command) != commands.end();
	if (!fence || !pending.acceptedUnfenced) return;
	// Editor views can submit before the editor's own fence-bearing command.
	// Only that later native fence proves completion on the same queue.
	const auto epoch = state.nextSubmission++;
	TerraEngine::TestSupport::FrameColorSubmission submitted{command, fence, epoch, epoch, frameSlot};
	std::string reason;
	if (pending.readback) pending.readback->MarkSubmitted(pending.recording, submitted, reason);
	if (pending.replayMotionRecording) pending.replayMotionReadback->MarkSubmitted(*pending.replayMotionRecording, submitted, reason);
	if (pending.witnessRecording)
		pending.witness->MarkSubmitted(*pending.witnessRecording, {command, fence, epoch, epoch, frameSlot}, reason);
	if (pending.sensitiveWitness && pending.sensitiveRecording)
		pending.sensitiveWitness->MarkSubmitted(*pending.sensitiveRecording, {command, fence, epoch, epoch, frameSlot}, reason);
	if (pending.hudWitness && pending.hudRecording)
		pending.hudWitness->Histogram()->MarkSubmitted(*pending.hudRecording, {command, fence, epoch, epoch, frameSlot}, reason);
	if (pending.hudBeforeReadback && pending.hudBeforeRecording)
		pending.hudBeforeReadback->MarkSubmitted(*pending.hudBeforeRecording, submitted, reason);
	pending.submission = submitted;
}

void VulkanContext::Impl::DiscardGameViewGraphicsCapture(std::span<const VkCommandBuffer> commands) noexcept
{
	if (gameViewReplaySubmission.command && std::find(commands.begin(), commands.end(), gameViewReplaySubmission.command) != commands.end())
	{
		TerraEngine::TestSupport::DiscardGameViewGraphicsReplayFrame(gameViewReplaySubmission.frameId,gameViewReplaySubmission.publicationIndex);
		gameViewReplaySubmission = {};
	}
	if (!gameViewGraphicsCapture || !gameViewGraphicsCapture->pending) return;
	const auto& pending = *gameViewGraphicsCapture->pending;
	const auto command = (pending.precedence || pending.replay) ? pending.precedenceCommand
		: (pending.witnessRecording ? pending.witnessRecording->command : pending.recording.command);
	if (!pending.acceptedUnfenced && std::find(commands.begin(), commands.end(), command) != commands.end())
		gameViewGraphicsCapture->pending.reset();
}

void VulkanContext::Impl::CompleteGameViewGraphicsCapture(std::uint32_t frameSlot, VkFence fence) noexcept
{
	using namespace TerraEngine::TestSupport;
	if (!gameViewGraphicsCapture || !gameViewGraphicsCapture->pending) return;
	auto& state = *gameViewGraphicsCapture;
	auto& pending = *state.pending;
	std::string reason;
	const auto finishReplay = [&](const FrameColorPixels& color, const FrameColorPixels* motion) {
		GameViewTemporalReplayCompleted completed;
		completed.publication = pending.job.publication;
		completed.recorded = pending.job.recorded;
		completed.editorUiSubmission = pending.editorUiSubmission;
		completed.captures.push_back(&color);
		if (motion) completed.captures.push_back(motion);
		if (!PublishGameViewTemporalReplayFrame(*pending.replay,completed,reason)) state.ReportIssue(reason);
	};
	if (pending.replayDisplay)
	{
		const auto& display = *pending.replayDisplay;
		if (!display.fence || display.fence != fence || display.frameSlot != frameSlot || vkGetFenceStatus(device, fence) != VK_SUCCESS) return;
		try
		{
			if (emptyFrameValidationErrors.load(std::memory_order_relaxed) == 0u)
				finishReplay(display.color, display.motion ? &*display.motion : nullptr);
			else state.ReportIssue("Vulkan validation reported an error before the replay's exact editor sample completed.");
		}
		catch (...) {}
		state.pending.reset();
		return;
	}
	if (pending.submission.fence != fence || pending.submission.frameSlot != frameSlot || vkGetFenceStatus(device, fence) != VK_SUCCESS) return;
	if (pending.precedence)
	{
		auto& frame = *pending.precedence;
		frame.submittedFrameId = frame.publication->frameId;
		frame.commandSerial = frame.submitSerial = frame.completionSerial = pending.submission.submitSerial;
		state.precedence->ObserveFrame(frame, reason);
		state.pending.reset();
		return;
	}
	FrameColorPixels pixels, hudBeforePixels;
	try
	{
		GameViewNativeObservation observed;
		observed.device = state.device;
		observed.device.validationErrors = emptyFrameValidationErrors.load(std::memory_order_relaxed);
		if (pending.readback && pending.readback->ReadCompleted(pending.submission, VK_SUCCESS, pixels, reason)) observed.pixels = &pixels;
		else if (pending.readback)
			state.ReportIssue((pending.precedenceImage ? pending.precedenceImage->caseId : pending.job.caseId) + ": " + reason);
		if (observed.pixels && pending.editorUiSubmission)
		{
			// This exact fence follows the successful UI draw submit, which
			// waited for the same Game image writer and readback above.
			const auto& identity = pixels.recording.source.identity;
			observed.display = GameViewNativeDisplay{identity, identity.targetGeneration,
				identity.frameId, pending.editorUiSubmission, pending.editorUiSubmission};
		}
		observed.completionSerial = pending.submission.submitSerial;
		observed.commandSerial = pending.recording.recordingId ? pending.recording.recordingId
			: (pending.witnessRecording ? pending.witnessRecording->recordingId : 0u);
		if (pending.replay)
		{
			// Completion can publish only the admitted camera's exact color and
			// optional motion copies, and only after actual GUI sampling in Editor.
			if (pending.replayAccepted && observed.pixels && observed.device.validationErrors == 0u)
			{
				FrameColorPixels motion;
				const bool hasMotion = pending.replayMotionRecording
					&& pending.replayMotionReadback->ReadCompleted(pending.submission,VK_SUCCESS,motion,reason);
				if (editorMode && !pending.editorUiSubmission)
				{
					// Keep the completed GPU bytes and wait for a fresh ImGui draw of
					// their exact image. The replay permit prevents another Game writer.
					auto& display = pending.replayDisplay.emplace();
					display.color = std::move(pixels);
					if (hasMotion) display.motion.emplace(std::move(motion));
					pending.editorSampleRecorded = false;
					state.ReportIssue("Replay color complete. Waiting for the exact editor image to be sampled.");
					return;
				}
				finishReplay(*observed.pixels, hasMotion ? &motion : nullptr);
			}
			else
			{
				// A signaled fence proves completion, while the reservation and image
				// copy each have their own receipt. Report which proof was missing.
				if (!pending.replayAccepted) state.ReportIssue("The replay color fence completed without an accepted camera permit.");
				else if (!observed.pixels) state.ReportIssue("The replay color fence completed without readable pixels: " + reason);
				else if (observed.device.validationErrors) state.ReportIssue("The replay color fence completed with "
					+ std::to_string(*observed.device.validationErrors) + " Vulkan validation errors.");
				else state.ReportIssue("The replay color fence completed without a Vulkan validation error count.");
			}
			state.pending.reset();
			return;
		}
		if (pending.precedenceImage)
		{
			const PrecedenceImageObservation image{observed.pixels, pending.submission.submitSerial,
				*observed.commandSerial, observed.display, editorMode};
			if (!state.precedenceImages->SubmitObservation(*pending.precedenceImage, image, reason))
				state.ReportIssue(pending.precedenceImage->caseId + ": " + reason);
			state.pending.reset();
			return;
		}
		// The image copy and the borrowed timestamp pair share the accepted
		// command. Read timestamps only after its actual queue fence settles.
		if (observed.pixels && pending.performance)
			observed.performance = ReadMatchedGameViewGpuTiming(pending.performance, device,
				gpuTimestampQueryPool, gpuTimestampQueryPoolGeneration, renderSessionGeneration,
				backendResourceGeneration, pending.submission);
		if (pending.job.recorded.antiAliasingMode || pending.job.recorded.upscalingMode || pending.job.recorded.actualRateAttachment)
			observed.processingTargetGeneration = pending.job.recorded.rasterTargetGeneration;
		if (pending.witnessRecording)
		{
			const auto& submitted = pending.submission;
			RateWitnessResult native;
			if (pending.witness->ReadCompleted({submitted.command, submitted.fence, submitted.fenceEpoch,
				submitted.submitSerial, submitted.frameSlot}, VK_SUCCESS, native, reason))
			{
				const auto& id = native.identity;
				GameViewNativeWitness witness;
				witness.frameId = id.frameId;
				witness.settingsRevision = id.settingsRevision;
				witness.renderer = id.lifecycle.rendererSessionGeneration;
				witness.backend = id.lifecycle.backendResourceGeneration;
				witness.viewLifetime = id.view.lifetimeGeneration;
				witness.view = id.view;
				witness.targetGeneration = id.targetGeneration;
				witness.commandSerial = *observed.commandSerial;
				witness.submitSerial = witness.completionSerial = submitted.submitSerial;
				witness.observedEligibleFragments = native.counters.eligibleInvocations;
				witness.observedCoarseFragments = native.counters.coarseInvocations;
				witness.artifact = {{"rateInvocations", native.counters.rateInvocations},
					{"allowedCodeMask", native.header.allowedRateMask}, {"validation", static_cast<std::uint32_t>(native.validation)},
					{"rateInputFrameId", std::to_string(id.inputColorFrameId)}, {"maskWords", pending.witness->EligibleMask()},
					{"independentMask", pending.rateMaskProof}};
				if (pending.sensitiveWitness && pending.sensitiveRecording)
				{
					RateWitnessResult sensitive;
					if (pending.sensitiveWitness->ReadCompleted({submitted.command, submitted.fence, submitted.fenceEpoch,
						submitted.submitSerial, submitted.frameSlot}, VK_SUCCESS, sensitive, reason))
					{
						const auto& sid = sensitive.identity;
						const bool sameOwner = sid.lifecycle == id.lifecycle && sid.view == id.view && sid.frameId == id.frameId
							&& sid.settingsRevision == id.settingsRevision && sid.targetGeneration == id.targetGeneration
							&& sid.publicationIndex == id.publicationIndex && sensitive.submission == native.submission;
						const bool positiveFine = sameOwner && sensitive.validation == GameViewRateWitness::HistogramValidation::ConsistentFine
							&& sensitive.counters.eligibleInvocations > 0u && sensitive.counters.coarseInvocations == 0u && sensitive.counters.invalidRateInvocations == 0u;
						// Only real positive completed fine counts populate the hard
						// sensitive fields. Failed/empty histograms remain explicit here.
						if (positiveFine)
						{
							witness.observedSensitiveFragments = sensitive.counters.eligibleInvocations;
							witness.observedSensitiveCoarseFragments = sensitive.counters.coarseInvocations;
						}
						witness.artifact["sensitive"] = {{"sameCompletedOwner", sameOwner}, {"positiveFine", positiveFine},
							{"eligibleInvocations", sensitive.counters.eligibleInvocations}, {"coarseInvocations", sensitive.counters.coarseInvocations},
							{"invalidRateInvocations", sensitive.counters.invalidRateInvocations}, {"rateInvocations", sensitive.counters.rateInvocations},
							{"validation", static_cast<std::uint32_t>(sensitive.validation)}, {"histogramRecordingId", std::to_string(sensitive.recordingId)},
							{"maskWords", pending.sensitiveWitness->EligibleMask()}, {"independentMask", pending.sensitiveMaskProof}};
					}
					else state.ReportWitnessIssue(pending.job.caseId + ": Sensitive " + reason);
				}
				observed.witness = std::move(witness);
			}
			else state.ReportWitnessIssue(pending.job.caseId + ": " + reason);
		}
		if (pending.hudWitness && pending.hudRecording)
		{
			const auto& submitted = pending.submission;
			RateWitnessResult native;
			if (pending.hudWitness->Histogram()->ReadCompleted({submitted.command, submitted.fence, submitted.fenceEpoch,
				submitted.submitSerial, submitted.frameSlot}, VK_SUCCESS, native, reason))
			{
				const auto& id = native.identity;
				GameViewNativeWitness witness;
				witness.frameId = id.frameId; witness.settingsRevision = id.settingsRevision;
				witness.renderer = id.lifecycle.rendererSessionGeneration; witness.backend = id.lifecycle.backendResourceGeneration;
				witness.viewLifetime = id.view.lifetimeGeneration; witness.view = id.view; witness.targetGeneration = id.targetGeneration;
				witness.commandSerial = *observed.commandSerial; witness.submitSerial = witness.completionSerial = submitted.submitSerial;
				witness.observedEligibleFragments = native.counters.eligibleInvocations;
				witness.observedCoarseFragments = native.counters.coarseInvocations;
				witness.artifact = {{"method", "Actual UI mesh shader surface plus FragmentShadingRateKHR and bounded SSBO atomics"},
					{"rateInvocations", native.counters.rateInvocations}, {"invalidRateInvocations", native.counters.invalidRateInvocations},
					{"validation", static_cast<std::uint32_t>(native.validation)}, {"allowedCodeMask", native.header.allowedRateMask},
					{"samples", native.header.rasterSamples}, {"extent", {native.header.rasterWidth, native.header.rasterHeight}},
					{"histogramRecordingId", std::to_string(native.recordingId)}, {"maskWords", pending.hudWitness->Histogram()->EligibleMask()},
					{"fixedMarkerBounds", {8,8,24,24}}, {"uiMarkerToken", 1}, {"independentSceneObjectIdentity", false}};
				observed.hudWitness = std::move(witness);
			}
			else state.ReportWitnessIssue(pending.job.caseId + ": HUD " + reason);
			if (pending.hudBeforeReadback && pending.hudBeforeRecording
				&& pending.hudBeforeReadback->ReadCompleted(submitted, VK_SUCCESS, hudBeforePixels, reason))
				observed.hudBeforePixels = &hudBeforePixels;
		}
		if (pending.job.recorded.rasterSampleCount == 4u)
		{
			observed.colorResolveMode = "Hardware";
			observed.depthResolveMode = "SampleZero";
			observed.identityResolveMode = "SampleZero";
			if (pending.job.recorded.sampleZeroMotion) observed.motionDepthSample = 0u;
		}
		if (!state.evidence->SubmitObservation(pending.job, observed, reason))
			state.ReportIssue(pending.job.caseId + ": " + reason);
	}
	catch (...) {}
	state.pending.reset();
}
