#include "Renderer/RHI/Vulkan/WaterContactRenderPreparation.h"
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
#include "Tests/Support/Water/WaterNativeTrace.h"
#include "Tests/Support/Water/WaterFineRateScope.h"
#include "Tests/Support/Water/WaterEdgeProbeHooks.h"
#include "Tests/Support/Water/WaterCapturePermit.h"
#include "Tests/Support/Water/WaterEventCoverage.h"
#include "Tests/Support/Water/WaterTemporalBoundaryPair.h"
#include "Water/WaterActorForceFactory.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cfloat>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace TerraEngine::TestSupport
{
	namespace WaterEventCoverage
	{
		struct AnchoredCapture
		{
			AnchorSelection selection;
			std::shared_ptr<AnchoredRecording> recording;
			std::shared_ptr<const nlohmann::json> pose;
			std::optional<WaterCapture::Selection> permit;
			std::uint32_t ordinal = 0;
			bool settled = false, permitAccepted = false;
		};
	}

	struct GameViewGraphicsCaptureState
	{
		struct WaterOutputKey
		{
			Renderer::GraphicsSettings::GraphicsLifecycleStamp lifecycle;
			Renderer::GraphicsSettings::GraphicsViewIdentity view;
			std::uint64_t targetGeneration = 0;
			std::uint64_t revision = 0;
			std::uint64_t managedRequest = 0;
			bool operator==(const WaterOutputKey&) const = default;
		};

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
			std::shared_ptr<WaterEventCoverage::Recording> waterEventCoverage;
			std::string waterEventCoverageReason;
			std::uint64_t waterEventTargetGeneration=0;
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
			std::shared_ptr<const Renderer::Vulkan::MotionRasterTargets> motionTarget;
			std::shared_ptr<FrameColorReadback> motionReadback;
			std::optional<FrameColorRecording> motionRecording;
			std::optional<ReplayDisplay> replayDisplay;
			bool replayAccepted = false;
			VkCommandBuffer precedenceCommand = VK_NULL_HANDLE;
			VkImageView editorImageView = VK_NULL_HANDLE;
			std::uint64_t editorUiSubmission = 0;
			std::uint32_t frameSlot = 0;
			bool waterOutput = false;
			std::optional<WaterOutputKey> waterOutputKey;
			std::optional<WaterCapture::Selection> waterPermit;
			bool waterPermitAccepted = false;
			nlohmann::json waterCaptureProof;
			std::uint64_t waterRecordedQpc = 0;
			std::optional<RenderItemRecord> waterCoarseDraw;
			std::shared_ptr<const Mesh> waterCoarseMesh;
			std::shared_ptr<const Material> waterCoarseMaterial;
			bool waterCoarseOwnerMatched = true;
			std::array<std::uint8_t, 16> waterDeviceUuid{};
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
		std::optional<WaterOutputKey> lastWaterOutput;
		std::unique_ptr<WaterCapture::Reader> waterPermitReader;
		bool waterPermitInitialized = false;
		std::shared_ptr<const WaterCapture::Permit> waterBoundaryBurstPermit;
		std::uint64_t waterBoundaryBurstSettingsRevision = 0;
		// Only an accepted native HDR command advances this diagnostic chain.
		// Each in-flight slot separately owns its masks and actual covering fence.
		struct AnchoredWaterChain
		{
			static constexpr std::size_t requiredFrames = 3;
			WaterEventCoverage::AnchorSelection selection;
			std::array<std::shared_ptr<const nlohmann::json>, requiredFrames> recoveryPoses;
			std::array<std::uint32_t, requiredFrames> settledCounts{};
			// A crest is only provisional until this exact HDR command is accepted.
			WaterEventCoverage::AnchorSelection pendingCrest;
			std::uint64_t pendingCrestFrame = 0;
			std::uint64_t lastRecoveryFrame = 0;
			std::size_t recoveryCount = 0;
		};
		AnchoredWaterChain anchoredWater;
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
		// The same immutable publication used by the color command supplies scope,
		// camera and Water phase. Input wake marks are not GPU draw evidence.
		std::optional<WaterCapture::Candidate> WaterCaptureCandidate(
			const TerraEngine::Renderer::RenderFramePublication& publication,
			const TerraEngine::Renderer::RenderViewPresentationInput& view)
		{
			if(!view.graphicsSettings || !view.graphicsView || !view.graphicsCamera || !publication.waterPublication.current) return {};
			const auto& l=view.graphicsSettings->lifecycle; const auto& camera=*view.graphicsCamera; const auto& v=*view.graphicsView;
			const auto& water=*publication.waterPublication.current; WaterCapture::Candidate c;
			c.project=l.projectGeneration; c.play=l.playSessionGeneration; c.renderer=l.rendererSessionGeneration; c.backend=l.backendResourceGeneration;
			c.scene=camera.sceneGeneration; c.cameraId=TerraEngine::ToHexString(camera.cameraId); c.objectGeneration=camera.objectLifetimeGeneration;
			c.componentGeneration=camera.componentGeneration; c.bindingGeneration=camera.bindingGeneration; c.viewType=std::uint32_t(v.viewType);
			c.outputKind=std::uint32_t(v.outputKind); c.outputId=v.outputId; c.viewLifetime=v.lifetimeGeneration; c.referenceViewId=view.referenceFrame.viewId;
			c.frame=publication.frameId; c.settingsRevision=view.graphicsSettings->revision; c.waterEpoch=water.time.epoch;
			c.waterTick=water.time.tick; c.waterRevision=water.publicationRevision;
			if(water.sceneGeneration!=c.scene) return {};
			if(publication.waterContactVisual && publication.waterContactVisual->water==publication.waterPublication.current)
				for(const auto& event:publication.waterContactVisual->events)
					if(event && event->kind==TerraEngine::Renderer::Vulkan::WaterContactVisualKind::Wake)
					{ const auto id=TerraEngine::ToHexString(event->key.source.objectId);
						if(std::find(c.currentWakeSources.begin(),c.currentWakeSources.end(),id)==c.currentWakeSources.end()) c.currentWakeSources.push_back(id); }
			return c;
		}
		std::uint64_t CaptureQpc() noexcept
		{
#ifdef _WIN32
			LARGE_INTEGER value{}; return QueryPerformanceCounter(&value) && value.QuadPart>0 ? std::uint64_t(value.QuadPart) : 0;
#else
			return 0;
#endif
		}
		std::uint64_t CaptureQpcFrequency() noexcept
		{
#ifdef _WIN32
			LARGE_INTEGER value{}; return QueryPerformanceFrequency(&value) && value.QuadPart>0 ? std::uint64_t(value.QuadPart) : 0;
#else
			return 0;
#endif
		}
		nlohmann::json WaterCaptureProof(const WaterCapture::Candidate& candidate,
			const TerraEngine::Renderer::RenderViewPresentationInput& view, const VulkanContext::RecordedGraphicsView& recorded)
		{
			nlohmann::json projection=nlohmann::json::array(), matrix=nlohmann::json::array();
			for(int column=0;column<4;++column) for(int row=0;row<4;++row) { projection.push_back(view.projectionMatrix[column][row]); matrix.push_back(view.viewMatrix[column][row]); }
			const auto& origin=view.referenceFrame.canonicalOrigin;
			return {{"scope",WaterCapture::Scope(candidate)},{"currentWakeInputSources",candidate.currentWakeSources},
				{"cameraLocal",{view.cameraLocalPosition.x,view.cameraLocalPosition.y,view.cameraLocalPosition.z}},
				{"referenceCell",{origin.cell.x,origin.cell.y,origin.cell.z}},{"referenceOffsetMetres",{origin.offsetMetres.x,origin.offsetMetres.y,origin.offsetMetres.z}},
				{"viewMatrixColumnMajor",std::move(matrix)},{"projectionMatrixColumnMajor",std::move(projection)},
				{"samples",recorded.rasterSampleCount},{"internalExtent",{recorded.internalWidth,recorded.internalHeight}},
				{"outputExtent",{recorded.width,recorded.height}},{"aaMode",recorded.antiAliasingMode},{"upscalingMode",recorded.upscalingMode},
				{"temporalRecordingId",std::to_string(recorded.temporalRecordingId)},{"temporalPreviousFrameId",std::to_string(recorded.temporalPreviousFrameId)},
				{"temporalJitterPhase",recorded.temporalJitterPhase}};
		}

		std::optional<UUID> AnchoredWaterSource()
		{
			static const auto source = []() -> std::optional<UUID> {
				const auto* value = std::getenv("TERRAENGINE_WATER_TEMPORAL_ANCHOR_SOURCE_ID");
				return value && *value ? ParseUUID(value) : std::nullopt;
			}();
			return source;
		}

		std::optional<WaterEventCoverage::CrestTarget> AnchoredWaterCrest()
		{
			static const auto target = []() -> std::optional<WaterEventCoverage::CrestTarget> {
				// body UUID, signed ordinal and three alongshore values in metres.
				const auto* value = std::getenv("TERRAENGINE_WATER_TEMPORAL_CREST_TARGET");
				if (!value) return {};
				std::string_view input(value);
				const auto comma = input.find(',');
				if (comma == input.npos) return {};
				const auto id = ParseUUID(input.substr(0, comma));
				if (!id) return {};
				input.remove_prefix(comma + 1);
				WaterEventCoverage::CrestTarget result{*id};
				const auto read = [&](auto& field, bool last = false) {
					const auto split = input.find(',');
					if ((split == input.npos) != last) return false;
					const auto part = input.substr(0, split);
					const auto parsed = std::from_chars(part.data(), part.data() + part.size(), field);
					if (parsed.ec != std::errc{} || parsed.ptr != part.data() + part.size()) return false;
					input.remove_prefix(last ? part.size() : split + 1);
					return true;
				};
				if (!read(result.ordinal) || !read(result.alongshore) || !read(result.minimum) || !read(result.maximum, true) ||
					!std::isfinite(result.alongshore) || !std::isfinite(result.minimum) || !std::isfinite(result.maximum) ||
					result.minimum >= result.maximum || result.alongshore < result.minimum || result.alongshore > result.maximum) return {};
				return result;
			}();
			return target;
		}

		nlohmann::json AnchoredWaterPose(const Renderer::Vulkan::WaterHistoryPlan& plan)
		{
			const auto& id = plan.identity;
			const auto& current = *id.currentHistory;
			const auto& view = current.publication->presentationInputs.at(current.presentationIndex);
			const auto& water = *current.publication->waterPublication.current;
			const auto& reference = id.currentReference;
			const auto& lifecycle = current.scope.lifecycle;
			Renderer::GraphicsSettings::GraphicsAAConfiguration graphics;
			if (!view.graphicsSettings || Renderer::GraphicsSettings::ResolveGraphicsAAConfiguration(view.graphicsSettings->values, graphics) !=
				Renderer::GraphicsSettings::GraphicsRequestReason::None) return nullptr;
			const auto matrix = [](const auto& value) {
				std::array<float, 16> flat{};
				for (std::size_t column = 0; column < 4; ++column)
					for (std::size_t row = 0; row < 4; ++row) flat[column * 4 + row] = value[column][row];
				return flat;
			};
			return {{"referenceCell", {reference.cell.x, reference.cell.y, reference.cell.z}},
				{"referenceOffsetMetres", {reference.offsetMetres.x, reference.offsetMetres.y, reference.offsetMetres.z}},
				{"viewMatrixColumnMajor", matrix(view.viewMatrix)}, {"projectionMatrixColumnMajor", matrix(view.projectionMatrix)},
				{"renderer", std::to_string(lifecycle.rendererSessionGeneration)},
				{"backend", std::to_string(lifecycle.backendResourceGeneration)}, {"scene", std::to_string(water.sceneGeneration)},
				{"view", std::to_string(id.nativeViewId)}, {"target", std::to_string(id.nativeTargetGeneration)},
				{"settingsRevision", std::to_string(view.graphicsSettings->revision)}, {"waterEpoch", std::to_string(water.time.epoch)},
				{"samples", id.samples}, {"aaMode", std::uint32_t(graphics.antiAliasing)}, {"upscalingMode", std::uint32_t(graphics.upscaling)},
				{"internalExtent", {id.currentView.extents[0], id.currentView.extents[1]}},
				{"outputExtent", {id.currentView.extents[2], id.currentView.extents[3]}},
				{"jitterPhase", current.jitterPhase}, {"currentJitterUV", {id.currentView.jitterUV[0], id.currentView.jitterUV[1]}}};
		}

		std::optional<std::size_t> NextSettledAnchorPose(const GameViewGraphicsCaptureState::AnchoredWaterChain& chain,
			const nlohmann::json& pose)
		{
			if (chain.recoveryCount != chain.requiredFrames || pose.is_null()) return std::nullopt;
			for (std::size_t i = 0; i < chain.requiredFrames; ++i)
				if (chain.settledCounts[i] < chain.requiredFrames && chain.recoveryPoses[i] && *chain.recoveryPoses[i] == pose) return i;
			return std::nullopt;
		}

		std::optional<WaterTemporal::CurrentSourceLease> AnchoredSourceLease(const Renderer::RenderFramePublication& publication,
			const WaterTemporal::EventAnchor& anchor)
		{
			const auto& water = publication.waterPublication;
			if (!water.current) return std::nullopt;
			if (const auto* event = std::get_if<WaterTemporal::StreamEventKey>(&anchor.Data().event))
			{
				// A live renderer effect is not object lifetime authority after an
				// emitter drains. Use the protected same-Water-root witness.
				const auto& witness = water.sourceLifetimes;
				if (!witness || !witness->complete || witness->status != Water::WaterSourceLifetimeStatus::Complete ||
					witness->water != water.current || witness->sceneGeneration != water.current->sceneGeneration ||
					witness->waterEpoch != water.current->time.epoch || !witness->captureSequence) return std::nullopt;
				for (const auto& row : witness->rows)
					if (row.objectId == event->source.objectId && row.activeInHierarchy)
						return WaterTemporal::CurrentSourceLease{row.objectId, row.sceneGeneration, row.objectGeneration, row.componentGeneration};
				return std::nullopt;
			}
			const auto& event = std::get<WaterTemporal::ContactEventKey>(anchor.Data().event);
			const auto& actors = water.actors;
			if (!actors || actors->surfaceRevision != water.current->publicationRevision ||
				actors->time.epoch != water.current->time.epoch || actors->time.tick != water.current->time.tick) return std::nullopt;
			for (const auto& row : actors->rows)
				if (row.identity.objectId == event.native.source.objectId)
					return WaterTemporal::CurrentSourceLease{row.identity.objectId, row.identity.sceneGeneration,
						row.identity.objectGeneration, row.identity.interactionGeneration};
			return std::nullopt;
		}
		// Keep the actual VRS attachment active in the cost run, but use the
		// ordinary fragment shader so observer atomics cannot bias the timing.
		bool IsGameViewPerformanceOnly() noexcept
		{
			const auto* value = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_PERFORMANCE_ONLY");
			return value && std::string_view(value) == "1";
		}

		// Independent inputs for the original Water fixture. The supplied object
		// UUID is an admission guard, never a label attached to an arbitrary draw.
		bool WaterCoarseRequested() noexcept
		{
			const auto* id = std::getenv("TERRAENGINE_WATER_COARSE_OBJECT_ID");
			const auto* root = std::getenv("TERRAENGINE_WATER_COMBINED_ROOT");
			const auto* nonce = std::getenv("TERRAENGINE_WATER_COMBINED_RUN_NONCE");
			const auto* host = std::getenv("TERRAENGINE_WATER_COMBINED_HOST_TYPE");
			const auto* matrix = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_ROOT");
			const auto* precedence = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_ROOT");
			return WaterNativeTrace::OutputRoot() && id && std::string_view(id) == "bc000000000000000000000000000004"
				&& root && *root && nonce && *nonce && host
				&& (std::string_view(host) == "EditorGameView" || std::string_view(host) == "ExportedRuntime")
				&& !(matrix && *matrix) && !(precedence && *precedence) && !IsGameViewGraphicsReplayEnabled();
		}

		// Decode only the selected ordinary fixed-detail owner stream. No name,
		// GPU image or simplified/page proxy is accepted as geometry evidence.
		std::vector<glm::vec3> ReadWaterCoarseVertices(const Mesh& mesh, const RenderItemRecord& draw)
		{
			if (draw.selectedVirtualLod || draw.animationBinding.HasCpuDeformation() || draw.HasCompleteGpuAnimation()
				|| mesh.hasDeformablePayload || draw.geometryRoute != Renderer::GeometryRoute::DirectMeshlet) return {};
			const auto count = mesh.meshletVertexData.size()/sizeof(TerraEngine::VirtualGeometryPackedVertex);
			if (!count || count > 4096 || mesh.meshletVertexData.size()%sizeof(TerraEngine::VirtualGeometryPackedVertex)) return {};
			std::vector<glm::vec3> output; output.reserve(count);
			const auto& q = mesh.runtimeLayout.quantization;
			for (std::size_t i=0;i<count;++i)
			{
				TerraEngine::VirtualGeometryPackedVertex packed{};
				std::memcpy(&packed,mesh.meshletVertexData.data()+i*sizeof(packed),sizeof(packed));
				const auto value=TerraEngine::DecodeVirtualGeometryPackedPosition(packed);
				glm::vec4 local(0,0,0,1);
				for (unsigned axis=0;axis<3;++axis) local[axis]=value[axis]*q.positionScale[axis]+q.positionOffset[axis];
				const auto world=draw.modelMatrix*local;
				if (!std::isfinite(world.x)||!std::isfinite(world.y)||!std::isfinite(world.z)||world.w!=1.0f) return {};
				output.emplace_back(world);
			}
			return output;
		}

		// The eligible interior is strictly inside the known front face. Confirm
		// that actual cooked triangles cover its entire original rectangular face.
		bool WaterCoarseBackground(const Mesh& mesh,const RenderItemRecord& draw,const std::vector<glm::vec3>& vertices)
		{
			if (draw.modelMatrix!=glm::mat4(1) || vertices.empty()) return false;
			glm::vec3 minimum(FLT_MAX),maximum(-FLT_MAX);
			for(const auto& v:vertices)
			{
				minimum=(glm::min)(minimum,v);maximum=(glm::max)(maximum,v);
				if ((std::abs(std::abs(v.x)-6.0f)>.002f) || (std::abs(v.y)>.002f&&std::abs(v.y-5.0f)>.002f)
					|| (std::abs(v.z+4.3f)>.002f&&std::abs(v.z+4.5f)>.002f)) return false;
			}
			if (glm::any(glm::greaterThan(glm::abs(minimum-glm::vec3(-6,0,-4.5f)),glm::vec3(.002f)))
				||glm::any(glm::greaterThan(glm::abs(maximum-glm::vec3(6,5,-4.3f)),glm::vec3(.002f)))) return false;
			const auto first=draw.virtualMeshletCount?draw.virtualMeshletOffset:0u;
			const auto count=draw.virtualMeshletCount?draw.virtualMeshletCount:static_cast<std::uint32_t>(mesh.meshletRecords.size());
			if (!count || first>mesh.meshletRecords.size() || count>mesh.meshletRecords.size()-first) return false;
			std::uint32_t faceTriangles=0; double faceArea=0; std::uint32_t cornerMask=0;
			std::array<std::uint32_t,2> faceMasks{};
			for(std::size_t r=first;r<first+count;++r)
			{
				const auto& record=mesh.meshletRecords[r];
				if(record.primitiveIndexCount%3 || record.primitiveIndexOffset>mesh.meshletPrimitiveIndexData.size()
					||record.primitiveIndexCount>mesh.meshletPrimitiveIndexData.size()-record.primitiveIndexOffset
					||record.vertexOffset>mesh.meshletVertexRemapDecoded.size()
					||record.vertexCount>mesh.meshletVertexRemapDecoded.size()-record.vertexOffset) return false;
				for(std::size_t t=0;t<record.primitiveIndexCount;t+=3)
				{
					std::array<glm::vec3,3> triangle;
					for(unsigned c=0;c<3;++c){const auto local=mesh.meshletPrimitiveIndexData[record.primitiveIndexOffset+t+c];
						if(local>=record.vertexCount) return false;
						const auto index=mesh.meshletVertexRemapDecoded[record.vertexOffset+local];if(index>=vertices.size()) return false;triangle[c]=vertices[index];}
					if(std::all_of(triangle.begin(),triangle.end(),[](const auto& v){return std::abs(v.z+4.3f)<.002f;}))
					{
						const double area=std::abs(double(triangle[1].x-triangle[0].x)*(triangle[2].y-triangle[0].y)
							-double(triangle[1].y-triangle[0].y)*(triangle[2].x-triangle[0].x))*.5;
						if(area<29.98||area>30.02) return false;
						if(faceTriangles>=2) return false;
						for(const auto& v:triangle) faceMasks[faceTriangles]|=1u<<((v.x>0?1u:0u)|(v.y>2.5f?2u:0u));
						cornerMask|=faceMasks[faceTriangles];++faceTriangles;faceArea+=area;
					}
				}
			}
			const auto shared=faceMasks[0]&faceMasks[1];
			return faceTriangles==2 && std::abs(faceArea-60)<.04 && cornerMask==15 && (shared==6u||shared==9u);
		}

		std::optional<glm::vec2> WaterCoarseProject(glm::vec3 point,const glm::mat4& vp,std::uint32_t width,std::uint32_t height)
		{
			const auto clip=vp*glm::vec4(point,1);
			if(!std::isfinite(clip.x)||!std::isfinite(clip.y)||!std::isfinite(clip.z)||!std::isfinite(clip.w)
				||clip.w<=1e-5f||clip.z<0||clip.z>clip.w) return {};
			return glm::vec2((clip.x/clip.w*.5f+.5f)*width,(clip.y/clip.w*.5f+.5f)*height);
		}

		// Mask derivation uses only immutable geometry/current matrices, before
		// any VRS result exists. Blocker rectangles are conservative projections.
		std::vector<std::uint32_t> MakeWaterCoarseMask(const std::array<glm::vec2,4>& polygon,
			const std::vector<glm::vec4>& blockers,std::uint32_t width,std::uint32_t height,
			std::uint32_t outputWidth,std::uint32_t outputHeight)
		{
			const auto header=GameViewRateWitness::MakeLayout(width,height);
			if(!header||!outputWidth||!outputHeight||std::uint64_t(width)*height>16777216u) return {};
			std::vector<std::uint32_t> mask(header->maskWordCount);
			const float radius=2.0f*(std::max)(float(width)/outputWidth,float(height)/outputHeight)+1.5f;
			for(std::uint32_t y=0;y<height;++y)for(std::uint32_t x=0;x<width;++x)
			{
				const glm::vec2 point(x+.5f,y+.5f);float sign=0;bool inside=true;
				if(point.x<radius||point.y<radius||point.x>width-radius||point.y>height-radius)continue;
				for(unsigned i=0;i<4;++i)
				{
					const auto a=polygon[i],b=polygon[(i+1)%4],edge=b-a;const float length=glm::length(edge);
					const float cross=edge.x*(point.y-a.y)-edge.y*(point.x-a.x);
					if(length<1e-5f||std::abs(cross)/length<=radius||(sign&&cross*sign<0)){inside=false;break;}sign=cross;
				}
				for(const auto& box:blockers)if(point.x>=box.x-radius&&point.x<=box.z+radius
					&&point.y>=box.y-radius&&point.y<=box.w+radius){inside=false;break;}
				if(inside){const auto bit=std::size_t(y)*width+x;mask[bit/32]|=1u<<(bit%32);}
			}
			return mask;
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
	// The Water lane has its own original perspective scene and cannot enter the
	// archived Matrix admission. Reuse only the native histogram ownership path.
	if (WaterCoarseRequested())
	{
		try
		{
			if(!gameViewRateWitnessDeviceEnabled||IsGameViewPerformanceOnly()||!publication
				||recorded.publicationIndex>=publication->presentationInputs.size()||!recorded.actualRateAttachment
				||!recorded.rateInputFrame||!rateImageGeneration||publication->frameId%30u
				||(recorded.rasterSampleCount!=1u && recorded.rasterSampleCount!=4u)) return {};
			const auto& view=publication->presentationInputs[recorded.publicationIndex];
			const auto* host=std::getenv("TERRAENGINE_WATER_COMBINED_HOST_TYPE");
			const bool runtime=view.output.kind==RenderOutputKind::MainRuntimeView;
			const auto& origin=view.referenceFrame.canonicalOrigin;
			if((!runtime&&view.output.kind!=RenderOutputKind::GameView)||!view.graphicsSettings||!view.graphicsView
				||!view.graphicsView->lifetimeGeneration||!view.graphicsCamera||view.waterPatches.empty()
				||origin.cell.x!=0||origin.cell.y!=0||origin.cell.z!=0
				||runtime!=(std::string_view(host)=="ExportedRuntime")) return {};
			const auto scope=WaterFineRate::ReadCombinedScope(publication->frameId,*view.graphicsSettings);
			if(!scope || !scope->vrsEnabled || scope->sampleCount!=recorded.rasterSampleCount ||
				scope->aaMode!=recorded.antiAliasingMode || scope->upscalingMode!=recorded.upscalingMode ||
				scope->internalWidth!=recorded.internalWidth || scope->internalHeight!=recorded.internalHeight ||
				scope->outputWidth!=recorded.width || scope->outputHeight!=recorded.height) return {};
			for(std::size_t i=recorded.publicationIndex+1;i<publication->presentationInputs.size();++i)
				if(publication->presentationInputs[i].output.kind==view.output.kind) return {};
			if(!gameViewGraphicsCapture) gameViewGraphicsCapture=std::make_shared<GameViewGraphicsCaptureState>();
			auto& state=*gameViewGraphicsCapture;
			// The same bounded cadence as the Water surface witness gives both
			// histograms access to one real view. Retry until the checkpoint moves.
			if(state.pending) return {};
			std::string reason;
			const auto missing=[&](const char* text)->std::shared_ptr<GameViewRateWitnessGpu>{state.ReportWitnessIssue(text);return {};};
			if(!GetGameViewGraphicsWitnessShader())return missing("Water coarse witness installed shader unavailable");
			const auto eligible=TerraEngine::ParseUUID(std::getenv("TERRAENGINE_WATER_COARSE_OBJECT_ID"));
			const auto waterId=TerraEngine::ParseUUID("be000000000000000000000000000001");
			const auto cameraId=TerraEngine::ParseUUID("bd000000000000000000000000000001");
			if(!cameraId||view.graphicsCamera->cameraId!=*cameraId||view.graphicsCamera->sceneGeneration!=publication->sceneGeneration) return {};
			if(!eligible||!waterId) return {};
			const auto width=recorded.internalWidth,height=recorded.internalHeight;
			auto header=GameViewRateWitness::MakeLayout(width,height);if(!header)return {};
			const auto vp=view.projectionMatrix*view.viewMatrix;
			const glm::vec3 originMetres(origin.offsetMetres);
			std::array<glm::vec2,4> polygon;
			constexpr std::array interior{glm::vec3(-5,2,-4.3f),glm::vec3(5,2,-4.3f),glm::vec3(5,4,-4.3f),glm::vec3(-5,4,-4.3f)};
			for(unsigned i=0;i<4;++i){auto pixel=WaterCoarseProject(interior[i]-originMetres,vp,width,height);if(!pixel)return missing("Water coarse interior crosses clip plane");polygon[i]=*pixel;}
			std::vector<glm::vec4> blockers;
			const auto addBlocker=[&](glm::vec3 minimum,glm::vec3 maximum)->bool{
				glm::vec4 box(FLT_MAX,FLT_MAX,-FLT_MAX,-FLT_MAX);
				for(unsigned i=0;i<8;++i){const glm::vec3 v((i&1)?maximum.x:minimum.x,(i&2)?maximum.y:minimum.y,(i&4)?maximum.z:minimum.z);
					auto point=WaterCoarseProject(v,vp,width,height);if(!point)return false;
					box.x=(std::min)(box.x,point->x);box.y=(std::min)(box.y,point->y);box.z=(std::max)(box.z,point->x);box.w=(std::max)(box.w,point->y);}
				blockers.push_back(box);return true;};
			const auto resolve=MakeRenderViewCommandResolver(*publication,recorded.publicationIndex);
			std::optional<RenderItemRecord> eligibleDraw;std::shared_ptr<const Mesh> eligibleMesh;std::shared_ptr<const Material> eligibleMaterial;
			auto drawProof=nlohmann::json::array();
			for(std::size_t i=0;i<resolve.Count();++i)
			{
				RenderItemRecord draw;if(!resolve.Resolve(i,draw))return {};
				auto mesh=ResourceManager::Instance().AcquireMeshSnapshot(draw.meshId);
				auto material=ResourceManager::Instance().AcquireMaterialSnapshot(draw.materialId);
				const auto defaults=ResourceManager::Instance().GetDefaultShaderCollectionID(),tasks=ResourceManager::Instance().GetDefaultTaskShaderCollectionID();
				if(!mesh||!material||!draw.objectLifetimeGeneration||!draw.conventionalVisibilityIdentityIndex
					||material->header.alphaMode!=static_cast<std::uint32_t>(AlphaMode::Opaque)
					||(material->header.flags&static_cast<std::uint32_t>(MaterialFlags::TerrainLayerBlend))
					||(material->header.shaderCollectionId!=TerraEngine::EMPTY_UUID&&material->header.shaderCollectionId!=defaults&&material->header.shaderCollectionId!=tasks))
					return missing("Water coarse scene is not standard static opaque geometry");
				const auto vertices=ReadWaterCoarseVertices(*mesh,draw);if(vertices.empty())return missing("Water coarse exact owner stream is unavailable");
				glm::vec3 minimum(FLT_MAX),maximum(-FLT_MAX);for(const auto& v:vertices){minimum=(glm::min)(minimum,v);maximum=(glm::max)(maximum,v);}
				drawProof.push_back({{"objectId",TerraEngine::ToHexString(draw.objectId)},{"objectLifetime",draw.objectLifetimeGeneration},
					{"meshId",TerraEngine::ToHexString(draw.meshId)},{"meshGeneration",mesh->publicationGeneration},{"materialId",TerraEngine::ToHexString(draw.materialId)},
					{"materialGeneration",material->publicationGeneration},{"identityIndex",draw.conventionalVisibilityIdentityIndex},
					{"minimum",{minimum.x,minimum.y,minimum.z}},{"maximum",{maximum.x,maximum.y,maximum.z}}});
				if(draw.objectId==*eligible){
					// Mask projection uses localized model matrices. Reconstruct
					// authored coordinates only to check the pinned source face.
					auto authoredDraw=draw;
					authoredDraw.modelMatrix[3]+=glm::vec4(originMetres,0.0f);
					auto authoredVertices=vertices;
					for(auto& v:authoredVertices) v+=originMetres;
					if(eligibleDraw||!WaterCoarseBackground(*mesh,authoredDraw,authoredVertices))return missing("Water coarse eligible background cooked face mismatch");
					eligibleDraw=draw;eligibleMesh=mesh;eligibleMaterial=material;header->expectedIdentityIndex=draw.conventionalVisibilityIdentityIndex;}
				else if(!addBlocker(minimum,maximum))return missing("Water coarse blocker crosses clip plane");
			}
			if(!eligibleDraw)return missing("Water coarse eligible object is not selected");
			const auto& water=publication->waterPublication.current;
			if(!water||water->sceneGeneration!=publication->sceneGeneration||view.waterPatches.size()!=1)return missing("Water coarse body scope mismatch");
			const auto& patch=view.waterPatches.front();if(patch.bodyIndex>=water->bodies.size())return {};
			const auto& body=water->bodies[patch.bodyIndex];
			if(!body||!body->enabled||body->identity.objectId!=*waterId||body->identity.sceneGeneration!=water->sceneGeneration||!body->boundary
				||body->boundary->bottomDepthMetres<=0||!body->resources.empty())return missing("Water coarse original body is unavailable");
			const auto& boundary=*body->boundary;
			// This first Water surface is still/planar. Include all body coverage,
			// including holes, as a blocker; never sample Water as opaque eligible.
			if(!addBlocker(patch.localWaterlineOrigin+glm::vec3(boundary.minimumMetres.x,-.01f,boundary.minimumMetres.y),
				patch.localWaterlineOrigin+glm::vec3(boundary.maximumMetres.x,.01f,boundary.maximumMetres.y)))return {};
			const auto mask=MakeWaterCoarseMask(polygon,blockers,width,height,recorded.width,recorded.height);
			const auto centers=GameViewRateWitness::EligibleFragmentCenters(mask,width,height);
			if(std::none_of(centers.begin(),centers.end(),[](auto v){return v!=0;}))return missing("Water coarse independent mask is empty");
			header->requestNonceLow=static_cast<std::uint32_t>(view.graphicsSettings->revision);header->requestNonceHigh=static_cast<std::uint32_t>(view.graphicsSettings->revision>>32);
			header->frameIdLow=static_cast<std::uint32_t>(publication->frameId);header->frameIdHigh=static_cast<std::uint32_t>(publication->frameId>>32);
			header->expectedStatsSlot=statsSlot;header->rasterSamples=recorded.rasterSampleCount;header->allowedRateMask=recorded.rateCodeMask;
			RateWitnessIdentity identity{view.graphicsSettings->lifecycle,*view.graphicsView,publication->frameId,view.graphicsSettings->revision,
				recorded.rasterTargetGeneration,rateImageGeneration,recorded.rateInputFrame,recorded.publicationIndex,{width,height}};
			auto witness=GameViewRateWitnessGpu::Create(physicalDevice,device,allocator,*header,centers,identity,reason);
			if(!witness){state.ReportWitnessIssue(reason);return {};}
			const auto matrix=[](const glm::mat4& m){auto values=nlohmann::json::array();for(unsigned c=0;c<4;++c)for(unsigned r=0;r<4;++r)values.push_back(m[c][r]);return values;};
			GameViewGraphicsCaptureState::Pending candidate;candidate.waterOutput=true;
			candidate.job.publication=publication;candidate.job.recorded=recorded;candidate.frameSlot=currentFrame;candidate.witness=witness;
			candidate.waterCoarseDraw=eligibleDraw;candidate.waterCoarseMesh=eligibleMesh;candidate.waterCoarseMaterial=eligibleMaterial;
			candidate.rateMaskProof={{"runNonce",scope->runNonce},{"hostType",scope->hostType},{"bootId",scope->bootId},
				{"caseId",scope->caseId},{"requestId",scope->managedRequestId},{"hostManifestSha256",scope->manifestSha256},
				{"scope","Original opaque EligibleBackground only; not Water-sensitive proof"},{"draws",std::move(drawProof)},
				{"projectionFloat32",matrix(view.projectionMatrix)},{"viewFloat32",matrix(view.viewMatrix)},
				{"cameraLocalPosition",{view.cameraLocalPosition.x,view.cameraLocalPosition.y,view.cameraLocalPosition.z}},
				{"cameraId",TerraEngine::ToHexString(view.graphicsCamera->cameraId)},{"cameraScene",view.graphicsCamera->sceneGeneration},
				{"cameraObjectGeneration",view.graphicsCamera->objectLifetimeGeneration},{"cameraComponentGeneration",view.graphicsCamera->componentGeneration},{"cameraBindingGeneration",view.graphicsCamera->bindingGeneration},
				{"referenceCell",{view.referenceFrame.canonicalOrigin.cell.x,view.referenceFrame.canonicalOrigin.cell.y,view.referenceFrame.canonicalOrigin.cell.z}},
				{"referenceOffset",{view.referenceFrame.canonicalOrigin.offsetMetres.x,view.referenceFrame.canonicalOrigin.offsetMetres.y,view.referenceFrame.canonicalOrigin.offsetMetres.z}},
				{"waterBody",TerraEngine::ToHexString(body->identity.objectId)},{"waterScene",body->identity.sceneGeneration},
				{"waterObjectGeneration",body->identity.objectGeneration},{"waterComponentGeneration",body->componentGeneration},{"waterAuthoredRevision",body->identity.authoredRevision},
				{"waterPublicationRevision",water->publicationRevision},{"waterEpoch",water->time.epoch},{"waterTick",water->time.tick},
				{"interiorWorldMetres",{{-5,2,-4.3},{5,2,-4.3},{5,4,-4.3},{-5,4,-4.3}}},{"sourceMaskWords",mask},
				{"centerErosionRasterPixels",GameViewRateWitness::kMaximumFragmentRadius},{"sourceMaskErosionOutputPixels",2}};
			state.pending.emplace(std::move(candidate));return witness;
		}
		catch(const std::exception& error){if(gameViewGraphicsCapture)gameViewGraphicsCapture->ReportWitnessIssue(error.what());return {};}
		catch(...){return {};}
	}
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
	if(pending.waterCoarseDraw && draw.objectId==pending.waterCoarseDraw->objectId)
	{
		const auto& expected=*pending.waterCoarseDraw;
		const auto mesh=meshCache.find(draw.meshId), unused=meshCache.end();
		const auto uploaded=materialSourceOwners.find(draw.materialId);
		// Keep a legal bound descriptor even on mismatch, but invalidate this
		// native proof. Such counters must never become eligible source evidence.
		const bool matched=material==pending.waterCoarseMaterial.get() && draw.objectLifetimeGeneration==expected.objectLifetimeGeneration
			&&draw.meshId==expected.meshId&&draw.materialId==expected.materialId&&draw.modelMatrix==expected.modelMatrix
			&&draw.virtualMeshletOffset==expected.virtualMeshletOffset&&draw.virtualMeshletCount==expected.virtualMeshletCount
			&&draw.selectedVirtualLod==expected.selectedVirtualLod&&draw.conventionalVisibilityIdentityIndex==expected.conventionalVisibilityIdentityIndex
			&&mesh!=unused&&mesh->second.sourceOwner==pending.waterCoarseMesh
			&&uploaded!=materialSourceOwners.end()&&uploaded->second==pending.waterCoarseMaterial;
		gameViewGraphicsCapture->pending->waterCoarseOwnerMatched &= matched;
	}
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
	std::shared_ptr<const TerraEngine::Renderer::Vulkan::MotionRasterTargets> motion,
	std::shared_ptr<const TerraEngine::Renderer::Vulkan::WaterHistoryFrame> waterHistory,
	TerraEngine::Renderer::Vulkan::WaterImageState waterHistoryDepth,
	std::uint64_t actualWaterTargetGeneration, bool waterEdgeWitnessRecorded)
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
	// A paired dry control copies the actual normal camera output even when
	// Water staging elides. The readback does not add Water render attachments.
	const auto* dryOutput = std::getenv("TERRAENGINE_WATER_DRY_NATIVE_OUTPUT");
	const bool waterOutput = WaterNativeTrace::OutputRoot()
		&& (view.RequiresWaterStaging() || (dryOutput && std::string_view(dryOutput) == "1"))
		&& !matrixRequested && !precedenceRequested && !reservedReplay;
	if (!matrixRequested && !precedenceRequested && !reservedReplay && !waterOutput) return;
	// A subsequently accepted normal render consumes its permit even if staging
	// or file collection fails. Retrying that sample would advance history twice.
	if (reservedReplay)
		gameViewReplaySubmission = {command,publication->frameId,recorded.publicationIndex};
	try
	{
		std::string reason;
		if (waterOutput && waterHistory && gameViewGraphicsCapture && currentFrame < waterTemporalBoundaryCaptures.size())
		{
			// The HDR slot, rather than the single composited readback, owns this
			// optional recording. Adjacent accepted views can occupy different
			// native slots while an older staging copy waits for its fence.
			auto& slot = waterTemporalBoundaryCaptures[currentFrame];
			const bool endBurst = slot.pair && !slot.anchor && WaterTemporalBoundaryEndBurstEnabled();
			const auto sourceId = endBurst ? AnchoredWaterSource() : std::nullopt;
			const bool crest = endBurst && AnchoredWaterCrest().has_value();
			if ((sourceId.has_value() != crest) && slot.pair->command == command && slot.pair->currentHistory &&
				slot.pair->currentHistory->publication == publication &&
				slot.pair->currentHistory->presentationIndex == recorded.publicationIndex)
			{
				const auto plan = ReadWaterHistoryPlan(*waterHistory);
				auto& state = *gameViewGraphicsCapture;
				auto& chain = state.anchoredWater;
				const auto candidate = WaterCaptureCandidate(*publication, view);
				const auto permit = state.waterPermitReader && candidate ? state.waterPermitReader->Select(*candidate, reason) : std::nullopt;
				if (plan && permit && plan->identity.currentHistory == slot.pair->currentHistory)
				{
					const bool settled = WaterTemporalBoundaryLateTickSelected(publication->waterPublication.current->time.tick);
					auto pose = AnchoredWaterPose(*plan);
					const auto ordinal = settled ? NextSettledAnchorPose(chain, pose) : std::optional{chain.recoveryCount};
					auto selection = chain.selection;
					if (!settled && !selection)
					{
						if (sourceId) selection = WaterEventCoverage::SelectPriorAnchor(*plan, *sourceId, reason);
						else if (chain.pendingCrestFrame == publication->frameId) selection = std::move(chain.pendingCrest);
					}
					if (ordinal && *ordinal < chain.requiredFrames && selection && !pose.is_null())
					{
						const auto lease = selection.anchor ? AnchoredSourceLease(*publication, *selection.anchor) : std::nullopt;
						if (lease || selection.crest)
						{
							// Allocate the retained wrapper before issuing any copies.
							auto retained = std::make_shared<WaterEventCoverage::AnchoredCapture>();
							retained->selection = std::move(selection);
							retained->pose = std::make_shared<const nlohmann::json>(std::move(pose));
							retained->permit = permit;
							retained->ordinal = static_cast<std::uint32_t>(*ordinal);
							retained->settled = settled;
							retained->recording = WaterEventCoverage::RecordAnchored(device, allocator, command, waterHistory,
								waterHistoryDepth, retained->selection, lease ? &*lease : nullptr, settled, reason);
							if (retained->recording) slot.anchor = std::move(retained);
						}
						else reason = "Anchored replay has no exact protected source lifetime.";
					}
					if (!reason.empty())
						WaterNativeTrace::Observe("water-temporal-anchor-unavailable", [&] {
							return nlohmann::json{{"frame", publication->frameId}, {"reason", reason}};
						});
				}
				// The ring owns the moving HDR permit. The singleton color probe
				// cannot consume it on this frame, even if the anchor proof failed.
				return;
			}
		}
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
			if(WaterEventCoverage::Enabled()){
				pending.waterEventTargetGeneration=actualWaterTargetGeneration;
				const auto plan=waterHistory?TerraEngine::Renderer::Vulkan::ReadWaterHistoryPlan(*waterHistory):nullptr;
				if(plan&&plan->identity.currentHistory&&plan->identity.currentHistory->publication==publication
					&&plan->identity.currentHistory->presentationIndex==recorded.publicationIndex
					&&plan->identity.currentHistory->frameId==publication->frameId
					&&plan->identity.currentHistory->recordingId==recorded.temporalRecordingId)
				{
					const auto crest = WaterEventCoverage::LiveCrestRequested() ? AnchoredWaterCrest() : std::nullopt;
					pending.waterEventCoverage = WaterEventCoverage::Record(device, allocator, command, waterHistory,
						waterHistoryDepth, crest ? &*crest : nullptr, pending.waterEventCoverageReason);
				}
				else pending.waterEventCoverageReason="No exact same-color native Water temporal history packet.";
			}
			return true;
		};
		const auto recordMotionReadback = [&](GameViewGraphicsCaptureState::Pending& pending) {
			if (!motion || !pending.readback) return false;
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
			pending.motionTarget = motion;
			pending.motionReadback = FrameColorReadback::Create(physicalDevice,device,allocator,source,reason);
			if (pending.motionReadback) pending.motionRecording = pending.motionReadback->Record(command,reason);
			return pending.motionRecording.has_value();
		};
		if (waterOutput)
		{
			// Use the same normal camera copy and queue/fence ledger as the
			// other installed fixtures, with a separate Water output receipt.
			if (!view.graphicsSettings || !view.graphicsView) return;
			if (!gameViewGraphicsCapture) gameViewGraphicsCapture = std::make_shared<GameViewGraphicsCaptureState>();
			auto& state = *gameViewGraphicsCapture;
			const bool matchingWaterWitness=state.pending&&state.pending->waterOutput&&state.pending->job.publication==publication
				&&state.pending->job.recorded.publicationIndex==recorded.publicationIndex&&state.pending->witnessRecording
				&&state.pending->witnessRecording->command==command;
			// An explicit 4x edge plan waits for an ordinary frame that actually
			// recorded the sample readback. No lookup by a later capture's pixels.
			if (WaterEdge::ProbeRequested() && recorded.rasterSampleCount==4u &&
				!waterEdgeWitnessRecorded && !matchingWaterWitness) return;
			// A same-value C# write still has a distinct accepted owner. A
			// cached startup image cannot satisfy that later request's checkpoint.
			const GameViewGraphicsCaptureState::WaterOutputKey outputKey{view.graphicsSettings->lifecycle,
				*view.graphicsView, recorded.presentationTargetGeneration, view.graphicsSettings->revision,
				WaterFineRate::ReadManagedGraphicsRequest(*view.graphicsSettings)};
			if (state.pending && !matchingWaterWitness) return;
			if(!state.waterPermitInitialized)
			{
				state.waterPermitInitialized=true;
				state.waterPermitReader=WaterCapture::Reader::Open(WaterNativeTrace::OutputRoot(),reason);
				if(!reason.empty()) state.ReportIssue(reason);
			}
			if(!state.waterPermitReader && !matchingWaterWitness && state.lastWaterOutput==outputKey) return;
			const auto actualScope=WaterCaptureCandidate(*publication,view);
			const auto permit=state.waterPermitReader && actualScope ? state.waterPermitReader->Select(*actualScope,reason) : std::nullopt;
			if(!reason.empty()) state.ReportIssue(reason);
			// A permit bypasses only the once-per-settings readback cache. It does
			// not alter settings, accepted history, camera input or Water time.
			if (!matchingWaterWitness && state.lastWaterOutput == outputKey && !permit) return;
			if (permit && WaterTemporalBoundaryEndBurstEnabled())
			{
				// Keep a pre-armed permit unconsumed until the same primary actually
				// recorded its HDR pair. Once-per-settings startup capture is unchanged.
				const auto pair = currentFrame < waterTemporalBoundaryCaptures.size()
					? waterTemporalBoundaryCaptures[currentFrame].pair : nullptr;
				if (!pair || !pair->currentHistory || pair->currentHistory->publication != publication
					|| pair->currentHistory->presentationIndex != recorded.publicationIndex
					|| pair->normal.frameId != publication->frameId || pair->command != command) return;
			}
			const auto deviceFacts = receiver.ReadPhysicalDeviceFacts();
			const auto& lifecycle = view.graphicsSettings->lifecycle;
			if (!deviceFacts || deviceFacts->renderSessionGeneration != lifecycle.rendererSessionGeneration ||
				deviceFacts->backendResourceGeneration != lifecycle.backendResourceGeneration) return;
			// The same primary now acquires normal color readback beside its histogram.
			auto& pending = matchingWaterWitness ? *state.pending : state.pending.emplace();
			pending.waterOutput = true;
			pending.waterOutputKey = outputKey;
			pending.waterDeviceUuid = deviceFacts->deviceUuid;
			pending.job.publication = publication;
			pending.job.recorded = recorded;
			if (!recordReadback(pending))
			{
				state.ReportIssue(reason);
				// Recorded histogram commands retain their allocation until their
				// actual completion even if the later color staging copy fails.
				if (!matchingWaterWitness) state.pending.reset();
				return;
			}
			else
			{
				pending.waterPermit=permit;
				pending.waterRecordedQpc=CaptureQpc();
				if(actualScope) pending.waterCaptureProof=WaterCaptureProof(*actualScope,view,recorded);
			}
			if (pending.readback && matchingWaterWitness && recorded.sampleZeroMotion && !recordMotionReadback(pending))
				state.ReportIssue(reason);
			return;
		}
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
			if (!recordMotionReadback(pending)) state.ReportIssue(reason);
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

bool VulkanContext::Impl::CanArmWaterTemporalBoundaryPair(const TerraEngine::Water::WaterSurfaceState& water,
	const TerraEngine::Renderer::RenderFramePublication& publication,
	const TerraEngine::Renderer::RenderViewPresentationInput& view,
	const TerraEngine::Renderer::Vulkan::WaterHistoryRecordedUse* historyUse) const noexcept
{
	using namespace TerraEngine::TestSupport;
	const auto* enabled = std::getenv("TERRAENGINE_WATER_TEMPORAL_BOUNDARY_PAIR");
	if (!enabled || std::string_view(enabled) != "1" || !WaterNativeTrace::Enabled() || !WaterNativeTrace::OutputRoot()
		|| currentFrame >= waterTemporalBoundaryCaptures.size() || waterTemporalBoundaryCaptures[currentFrame].pair)
		return false;
	if (!WaterTemporalBoundaryTickSelected(water.time.tick)) return false;
	if (WaterTemporalBoundaryFrameSequenceEnabled())
	{
		// History advances per accepted render frame, not per Water tick. Repeated
		// ticks must remain observable, but only beside a real normal-color permit.
		// Select is non-consuming: the existing successful-submit callback alone
		// spends the ordinal. A later recording/copy failure stays unverified.
		if (publication.waterPublication.current.get() != &water || !gameViewGraphicsCapture) return false;
		try
		{
			auto& state = *gameViewGraphicsCapture;
			const auto crest = AnchoredWaterCrest();
			const bool anchored = (AnchoredWaterSource().has_value() != crest.has_value()) && WaterTemporalBoundaryEndBurstEnabled();
			if (state.pending && !anchored) return false;
			std::string reason;
			if (!state.waterPermitInitialized)
			{
				state.waterPermitInitialized = true;
				state.waterPermitReader = WaterCapture::Reader::Open(WaterNativeTrace::OutputRoot(), reason);
			}
			const auto candidate = WaterCaptureCandidate(publication, view);
			const auto selected = state.waterPermitReader && candidate ? state.waterPermitReader->Select(*candidate, reason) : std::nullopt;
			if (!selected) return false;
			if (anchored)
			{
				const auto plan = historyUse && historyUse->owner ? ReadWaterHistoryPlan(*historyUse->owner) : nullptr;
				if (!plan || !plan->identity.currentHistory || !plan->identity.previousHistory ||
					plan->identity.currentHistory->publication.get() != &publication || historyUse->frameId != publication.frameId ||
					plan->identity.currentHistory->recordingId != historyUse->recordingId) return false;
				auto& chain = state.anchoredWater;
				if (WaterTemporalBoundaryLateTickSelected(water.time.tick))
					return plan->effects.empty() && NextSettledAnchorPose(chain, AnchoredWaterPose(*plan)).has_value();
				if (chain.recoveryCount == chain.requiredFrames) return false;
				if (chain.recoveryCount) return plan->identity.previousHistory->frameId == chain.lastRecoveryFrame;
				if (crest)
				{
					chain.pendingCrest = WaterEventCoverage::SelectPriorCrest(historyUse->command, historyUse->owner, *crest, reason);
					chain.pendingCrestFrame = publication.frameId;
					if (!chain.pendingCrest) state.ReportIssue(std::move(reason));
					return bool(chain.pendingCrest);
				}
				return WaterTemporalBoundaryEndTransition(historyUse->currentEffectDraws, historyUse->previousEffectDraws);
			}
			if (WaterTemporalBoundaryEndBurstEnabled() && !WaterTemporalBoundaryLateTickSelected(water.time.tick))
			{
				const bool latched = state.waterBoundaryBurstPermit == selected->permit
					&& state.waterBoundaryBurstSettingsRevision == candidate->settingsRevision;
				if (!latched)
				{
					// Trigger on the exact recorded normal history packet's last prior
					// effect draw, not a guessed provider tick or a managed stop ACK.
					const auto plan = historyUse && historyUse->owner
						? TerraEngine::Renderer::Vulkan::ReadWaterHistoryPlan(*historyUse->owner) : nullptr;
					if (!plan || !plan->identity.currentHistory || !plan->identity.previousHistory
						|| plan->identity.currentHistory->publication.get() != &publication
						|| historyUse->frameId != publication.frameId || !historyUse->recordingId
						|| historyUse->recordingId != plan->identity.currentHistory->recordingId
						|| plan->identity.currentHistory->presentationIndex >= publication.presentationInputs.size()
						|| &publication.presentationInputs[plan->identity.currentHistory->presentationIndex] != &view
						|| !WaterTemporalBoundaryEndTransition(historyUse->currentEffectDraws, historyUse->previousEffectDraws)) return false;
					state.waterBoundaryBurstPermit = selected->permit;
					state.waterBoundaryBurstSettingsRevision = candidate->settingsRevision;
				}
			}
			return true;
		}
		catch (...) { return false; } // Optional diagnostic allocation/file errors cannot abort the normal frame.
	}
	return water.sceneGeneration != waterTemporalBoundaryScene || water.time.epoch != waterTemporalBoundaryEpoch
		|| water.time.tick != waterTemporalBoundaryTick;
}

void VulkanContext::Impl::RetainWaterTemporalBoundaryPair(TerraEngine::Renderer::Vulkan::TemporalPass& pass,
	VkCommandBuffer command) noexcept
{
	if (currentFrame >= waterTemporalBoundaryCaptures.size()) return;
	auto& capture = waterTemporalBoundaryCaptures[currentFrame];
	if (capture.pair) return;
	capture.pair = TerraEngine::Renderer::Vulkan::TakeRecordedTemporalBoundaryPair(pass, command);
	capture.frameSequenceSampling = TerraEngine::TestSupport::WaterTemporalBoundaryFrameSequenceEnabled();
	capture.endBurstSampling = TerraEngine::TestSupport::WaterTemporalBoundaryEndBurstEnabled();
	// Keep a taken comparison alive even if metadata is unexpectedly incomplete.
	// The command still references its private buffers through queue completion.
	if (capture.pair && capture.pair->currentHistory && capture.pair->currentHistory->publication)
	{
		const auto& water = capture.pair->currentHistory->publication->waterPublication.current;
		if (water)
		{
			waterTemporalBoundaryScene = water->sceneGeneration;
			waterTemporalBoundaryEpoch = water->time.epoch;
			waterTemporalBoundaryTick = water->time.tick;
		}
	}
}

void VulkanContext::Impl::CompleteWaterTemporalBoundaryPair(std::uint32_t frameSlot, VkFence fence) noexcept
{
	using namespace TerraEngine::TestSupport;
	using namespace TerraEngine::Renderer::Vulkan;
	if (frameSlot >= waterTemporalBoundaryCaptures.size()) return;
	auto& capture = waterTemporalBoundaryCaptures[frameSlot];
	if (!capture.pair || !fence || capture.fence != fence || vkGetFenceStatus(device, fence) != VK_SUCCESS) return;
	// Drop the private renderer owner only after the fence that covers both copies.
	const auto finished = std::move(capture);
	capture = {};
	try
	{
		const auto& pair = *finished.pair;
		if (emptyFrameValidationErrors.load(std::memory_order_relaxed) || !pair.currentHistory || !pair.currentHistory->publication)
			return;
		const auto& water = pair.currentHistory->publication->waterPublication.current;
		const auto* output = WaterNativeTrace::OutputRoot();
		if (!water || !output || !pair.submission) return;
		const std::filesystem::path root(output);
		if (!root.is_absolute() || !std::filesystem::is_directory(root)) return;
		const FrameColorSubmission submitted{pair.command, fence, finished.submissionSerial, finished.submissionSerial, frameSlot};
		TemporalBoundaryPairPixels pixels;
		std::string reason;
		if (!ReadCompletedTemporalBoundaryPair(pair, submitted, VK_SUCCESS, pixels, reason)) return;
		const auto base = "water-temporal-hdr-" + std::to_string(pair.normal.frameId) + "-" + std::to_string(pair.normal.recordingId);
		const auto normal = base + "-normal.bin", reference = base + "-current-only.bin";
		const auto write = [&](const auto& path, const auto& bytes) {
			if (bytes.empty() || std::filesystem::exists(path)) return false;
			std::ofstream file(path, std::ios::binary);
			file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			file.close();
			return bool(file);
		};
		if (!write(root / normal, pixels.normalHdr) || !write(root / reference, pixels.currentOnlyHdr)) return;
		WaterNativeTrace::Observe("water-temporal-boundary-pair-completed", [&] {
			auto receipt = nlohmann::json{{"proofScope", "SameCommandTemporalBoundaryHDR"}, {"frame", pair.normal.frameId},
				{"samplingMode", finished.frameSequenceSampling ? "PermitAlignedRenderFrames" : "ProviderTickDistinct"},
				{"endBurstEnabled", finished.endBurstSampling},
				{"temporalRecording", pair.normal.recordingId}, {"historyToken", pair.normal.historyToken},
				{"normalPreviousFrame", pair.normalPrevious ? pair.normalPrevious->frameId : 0u},
				{"publicationIndex", pair.currentHistory->presentationIndex}, {"waterTarget", pair.targetGeneration},
				{"waterRevision", water->publicationRevision}, {"waterEpoch", water->time.epoch}, {"waterTick", water->time.tick},
				{"jitterPhase", pair.currentHistory->jitterPhase}, {"currentJitterUV", pair.currentJitterUV},
				{"previousJitterUV", pair.previousJitterUV}, {"sharpening", pair.sharpening},
				{"coveringFenceEpoch", submitted.fenceEpoch}, {"submissionSerial", submitted.submitSerial}, {"frameSlot", frameSlot},
				{"format", static_cast<unsigned>(pair.format)}, {"width", pair.extent.width}, {"height", pair.extent.height},
				{"normalPath", normal}, {"normalBytes", pixels.normalHdr.size()},
				{"currentOnlyPath", reference}, {"currentOnlyBytes", pixels.currentOnlyHdr.size()}};
			if (finished.anchor)
			{
				auto coverage = WaterEventCoverage::CompleteAnchored(finished.anchor->recording, submitted, root, reason);
				if (!coverage.is_null() && finished.anchor->permitAccepted && finished.anchor->permit)
				{
					const auto& permit = *finished.anchor->permit;
					coverage["ordinal"] = finished.anchor->ordinal;
				coverage["pose"] = *finished.anchor->pose;
					receipt["anchoredCoverage"] = std::move(coverage);
				receipt["capturePermit"] = {{"permitId", std::to_string(permit.permit->id)},
					{"runNonce", permit.permit->runNonce}, {"ordinal", permit.ordinal},
					{"requestedCount", permit.permit->captureCount}, {"queueAccepted", true}};
				}
				else receipt["anchorUnavailable"] = reason;
			}
			return receipt;
		});
	}
	catch (...) { /* Optional diagnostic I/O does not affect the normal frame. */ }
}

void VulkanContext::Impl::SubmitGameViewGraphicsCapture(std::span<const VkCommandBuffer> commands,
	std::uint32_t frameSlot, VkFence fence) noexcept
{
	if (frameSlot < waterTemporalBoundaryCaptures.size())
	{
		auto& capture = waterTemporalBoundaryCaptures[frameSlot];
		if (capture.pair && !capture.fence)
		{
			const bool newlyAccepted = !capture.accepted &&
				std::find(commands.begin(), commands.end(), capture.pair->command) != commands.end();
			capture.accepted |= newlyAccepted;
			if (newlyAccepted && capture.anchor && gameViewGraphicsCapture &&
				TerraEngine::TestSupport::WaterEventCoverage::AnchorRecorded(capture.anchor->recording))
			{
				auto& state = *gameViewGraphicsCapture;
				auto& chain = state.anchoredWater;
				auto& anchor = *capture.anchor;
				anchor.permitAccepted = anchor.permit && state.waterPermitReader && state.waterPermitReader->Accept(*anchor.permit);
				if (anchor.permitAccepted && anchor.settled)
					++chain.settledCounts[anchor.ordinal];
				else if (anchor.permitAccepted && anchor.ordinal == chain.recoveryCount)
				{
				// The slot's recording holds its own key. Move the accepted
				// selection and share the allocated pose in this noexcept hook.
				if (!chain.selection.anchor) chain.selection = std::move(anchor.selection);
					chain.recoveryPoses[anchor.ordinal] = anchor.pose;
					chain.lastRecoveryFrame = capture.pair->normal.frameId;
					++chain.recoveryCount;
				}
				if (anchor.permitAccepted)
					TerraEngine::TestSupport::WaterNativeTrace::Observe("water-capture-permit-accepted", [&] {
						const auto& permit = *anchor.permit;
						return nlohmann::json{{"permitId", std::to_string(permit.permit->id)}, {"runNonce", permit.permit->runNonce},
							{"ordinal", permit.ordinal}, {"accepted", true}, {"anchored", true},
							{"scope", TerraEngine::TestSupport::WaterCapture::Scope(permit.candidate)}};
					});
			}
			if (capture.accepted && fence)
			{
				// The editor can supply the covering fence on a later same-queue
				// command. Keep the original recorded command in the receipt.
				capture.fence = fence;
				capture.submissionSerial = waterTemporalBoundarySerial++;
				const TerraEngine::TestSupport::FrameColorSubmission submitted{capture.pair->command, fence,
					capture.submissionSerial, capture.submissionSerial, frameSlot};
				std::string reason;
				(void)TerraEngine::Renderer::Vulkan::MarkTemporalBoundaryPairSubmitted(*capture.pair, submitted, reason);
				if (capture.anchor && capture.anchor->permitAccepted)
					(void)TerraEngine::TestSupport::WaterEventCoverage::SubmitAnchored(capture.anchor->recording, submitted);
			}
		}
	}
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
	const bool acceptedNow=std::find(commands.begin(), commands.end(), command) != commands.end();
	if(acceptedNow && !pending.acceptedUnfenced && pending.waterPermit)
	{
		pending.waterPermitAccepted=state.waterPermitReader && state.waterPermitReader->Accept(*pending.waterPermit);
		TerraEngine::TestSupport::WaterNativeTrace::Observe("water-capture-permit-accepted",[&]{
			return nlohmann::json{{"permitId",std::to_string(pending.waterPermit->permit->id)},{"runNonce",pending.waterPermit->permit->runNonce},
				{"ordinal",pending.waterPermit->ordinal},{"accepted",pending.waterPermitAccepted},{"scope",TerraEngine::TestSupport::WaterCapture::Scope(pending.waterPermit->candidate)}};});
	}
	pending.acceptedUnfenced |= acceptedNow;
	if (!fence || !pending.acceptedUnfenced) return;
	// Editor views can submit before the editor's own fence-bearing command.
	// Only that later native fence proves completion on the same queue.
	const auto epoch = state.nextSubmission++;
	TerraEngine::TestSupport::FrameColorSubmission submitted{command, fence, epoch, epoch, frameSlot};
	std::string reason;
	if (pending.readback) pending.readback->MarkSubmitted(pending.recording, submitted, reason);
	if(pending.waterEventCoverage&&!TerraEngine::TestSupport::WaterEventCoverage::Submitted(pending.waterEventCoverage,submitted))
		state.ReportIssue("Event coverage could not bind the exact accepted color submission.");
	if (pending.motionRecording) pending.motionReadback->MarkSubmitted(*pending.motionRecording, submitted, reason);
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
	for (auto& capture : waterTemporalBoundaryCaptures)
		if (capture.pair && !capture.accepted && std::find(commands.begin(), commands.end(), capture.pair->command) != commands.end())
			capture = {};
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
	CompleteWaterTemporalBoundaryPair(frameSlot, fence);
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
		if(WaterEventCoverage::Enabled()&&observed.pixels){
			const auto& identity=pixels.recording.source.identity;const auto& recorded=pending.job.recorded;
			const auto& water=pending.job.publication->waterPublication.current;
			const auto u=[](std::uint64_t value){return std::to_string(value);};
			nlohmann::json join{{"publicationIndex",identity.publicationIndex},{"settingsRevision",u(identity.settingsRevision)},
				{"presentationTarget",u(identity.targetGeneration)},{"physicalPassGeneration",u(recorded.physicalPassGeneration)},{"waterTarget",pending.waterEventTargetGeneration?nlohmann::json(u(pending.waterEventTargetGeneration)):nlohmann::json(nullptr)},
				{"sceneGeneration",u(pending.job.publication->sceneGeneration)},{"waterRevision",water?nlohmann::json(u(water->publicationRevision)):nlohmann::json(nullptr)},
				{"waterEpoch",water?nlohmann::json(u(water->time.epoch)):nlohmann::json(nullptr)},{"waterTick",water?nlohmann::json(u(water->time.tick)):nlohmann::json(nullptr)},
				{"outputKind",std::uint32_t(identity.view.outputKind)},{"outputId",identity.view.outputId},{"viewLifetime",u(identity.view.lifetimeGeneration)},
				{"runNonce",pending.waterPermit?pending.waterPermit->permit->runNonce:std::string{}},
				{"capturePermit",pending.waterPermit?nlohmann::json{{"permitId",u(pending.waterPermit->permit->id)},{"ordinal",pending.waterPermit->ordinal},{"queueAccepted",pending.waterPermitAccepted}}:nlohmann::json(nullptr)}};
			if(const auto* root=WaterNativeTrace::OutputRoot();root&&pending.waterEventCoverage){
				std::string eventReason;WaterEventCoverage::Complete(pending.waterEventCoverage,pending.submission,std::filesystem::path(root),join,eventReason);
				if(!eventReason.empty())state.ReportIssue(eventReason);
			}else WaterNativeTrace::Observe("water-event-coverage-unavailable",[&]{auto row=join;row["frame"]=u(identity.frameId);row["renderer"]=u(identity.lifecycle.rendererSessionGeneration);row["backend"]=u(identity.lifecycle.backendResourceGeneration);row["reason"]=pending.waterEventCoverageReason;return row;});
		}
		if (pending.waterOutput)
		{
			if (const auto* outputRoot = WaterNativeTrace::OutputRoot(); observed.pixels && outputRoot && (!pending.waterPermit || pending.waterPermitAccepted))
			{
				const auto& source = pixels.recording.source;
				const auto& identity = source.identity;
				const std::filesystem::path root(outputRoot);
				const auto suffix=pending.waterPermit ? "-permit-"+std::to_string(pending.waterPermit->permit->id)+"-"+std::to_string(pending.waterPermit->ordinal) : std::string{};
				const auto name = "water-" + std::to_string(identity.frameId) + "-" + std::to_string(identity.publicationIndex) + suffix + ".rgba8";
				const auto finalPath = root / name;
				// Capture only into a fresh, explicitly configured Testing root.
				// Write the file before publishing the exact completion receipt.
				if (root.is_absolute() && std::filesystem::is_directory(root)
					&& !std::filesystem::exists(finalPath) && !pixels.rgba8.empty())
				{
					std::ofstream file(finalPath, std::ios::binary);
					file.write(reinterpret_cast<const char*>(pixels.rgba8.data()),
						static_cast<std::streamsize>(pixels.rgba8.size()));
					file.close();
					if (file)
					{
						WaterNativeTrace::Observe("water-output-completed", [&] {
							return nlohmann::json{
								{"frame", identity.frameId}, {"renderer", identity.lifecycle.rendererSessionGeneration},
								{"backend", identity.lifecycle.backendResourceGeneration},
								{"deviceUuid", WaterNativeTrace::EncodeUuid(pending.waterDeviceUuid.data()).data()},
								{"presentationTarget", identity.targetGeneration}, {"publicationIndex", identity.publicationIndex},
								{"settingsRevision", identity.settingsRevision}, {"frameSlot", pending.submission.frameSlot},
								{"acceptedManagedRequestId", pending.waterOutputKey ? pending.waterOutputKey->managedRequest : 0u},
								{"readbackSerial", pending.submission.submitSerial}, {"width", source.extent.width},
								{"height", source.extent.height}, {"encoding", static_cast<unsigned>(pixels.deliveredEncoding)},
								{"extent", {source.extent.width, source.extent.height}},
								{"imageStage", "Composited"}, {"path", name}, {"bytes", pixels.rgba8.size()},
								{"captureProof",pending.waterCaptureProof},
								{"capturePermit",pending.waterPermit ? nlohmann::json{{"permitId",std::to_string(pending.waterPermit->permit->id)},
									{"runNonce",pending.waterPermit->permit->runNonce},{"ordinal",pending.waterPermit->ordinal},
									{"requestedCount",pending.waterPermit->permit->captureCount},{"queueAccepted",pending.waterPermitAccepted}} : nlohmann::json(nullptr)},
								{"recordedQpc",std::to_string(pending.waterRecordedQpc)},{"completionObservedQpc",std::to_string(CaptureQpc())},{"qpcFrequency",std::to_string(CaptureQpcFrequency())},
								{"coveringFenceEpoch",pending.submission.fenceEpoch}
							};
						});
						// Permit images never replace the baseline settings-owner cache.
						if(!pending.waterPermit) state.lastWaterOutput = pending.waterOutputKey;
					}
				}
				// The optional motion readback is the sampled result of the same
				// camera's physical sample-zero resolve and covering fence.
				FrameColorPixels motion;
				if (pending.motionRecording &&
					pending.motionReadback->ReadCompleted(pending.submission, VK_SUCCESS, motion, reason) &&
					motion.recording.source.format == VK_FORMAT_R32G32B32A32_SFLOAT)
				{
					const auto& motionSource = motion.recording.source;
					const auto motionName = "water-motion-" + std::to_string(identity.frameId) + "-" +
						std::to_string(identity.publicationIndex) + ".rgba32f";
					const auto motionPath = root / motionName;
					if (root.is_absolute() && std::filesystem::is_directory(root) &&
						!std::filesystem::exists(motionPath) && !motion.nativeBytes.empty())
					{
						std::ofstream file(motionPath, std::ios::binary);
						file.write(reinterpret_cast<const char*>(motion.nativeBytes.data()),
							static_cast<std::streamsize>(motion.nativeBytes.size()));
						file.close();
						if (file) WaterNativeTrace::Observe("water-motion-completed", [&] {
							return nlohmann::json{
								{"frame", identity.frameId}, {"renderer", identity.lifecycle.rendererSessionGeneration},
								{"backend", identity.lifecycle.backendResourceGeneration}, {"publicationIndex", identity.publicationIndex},
								{"settingsRevision", identity.settingsRevision}, {"frameSlot", pending.submission.frameSlot},
								{"readbackSerial", pending.submission.submitSerial}, {"rasterTarget", motionSource.identity.targetGeneration},
								{"width", motionSource.extent.width}, {"height", motionSource.extent.height},
								{"sampleZero", pending.job.recorded.sampleZeroMotion},
								{"path", motionName}, {"bytes", motion.nativeBytes.size()}
							};
						});
					}
				}
			}
			if(pending.witnessRecording && pending.waterCoarseDraw)
			{
				// The generic queue hook already admitted both recordings to this
				// exact covering fence epoch. Read both only after real fence success.
				const auto& submitted=pending.submission;RateWitnessResult native;
				if(pending.witness->ReadCompleted({submitted.command,submitted.fence,submitted.fenceEpoch,
					submitted.submitSerial,submitted.frameSlot},VK_SUCCESS,native,reason))
				{
					const auto& id=native.identity;bool matched=false;
					if(observed.pixels){const auto& color=observed.pixels->recording.source.identity;
						matched=color.frameId==id.frameId&&color.settingsRevision==id.settingsRevision&&color.view==id.view
							&&color.publicationIndex==id.publicationIndex&&color.lifecycle==id.lifecycle
							&&id.targetGeneration==pending.job.recorded.rasterTargetGeneration;}
					const bool positive=matched&&pending.waterCoarseOwnerMatched&&native.validation==GameViewRateWitness::HistogramValidation::ConsistentCoarse
						&&native.counters.eligibleInvocations>0&&native.counters.coarseInvocations>0;
					const char* result=!matched||!pending.waterCoarseOwnerMatched?"UnverifiedOwnerJoin":
						positive?"PositiveOpaqueCoarse":native.validation==GameViewRateWitness::HistogramValidation::ConsistentFine?"CompletedNoCoarse":"InvalidOrNoEligible";
					if(const auto* output=WaterNativeTrace::OutputRoot())
					{
						const std::filesystem::path root(output);const auto name="water-coarse-"+std::to_string(id.frameId)+"-"+std::to_string(id.publicationIndex)+".json";
						const auto destination=root/name;
						if(root.is_absolute()&&std::filesystem::is_directory(root)&&!std::filesystem::exists(destination))
						{
							const nlohmann::json artifact={{"schemaVersion",1},{"fixtureId","water-original-opaque-coarse-v1"},
								{"status",result},{"waterFineStatus","Unverified"},{"scope","Opaque background only; never Water motion/fine proof"},
								{"runNonce",pending.rateMaskProof.at("runNonce")},{"hostType",pending.rateMaskProof.at("hostType")},
								{"bootId",pending.rateMaskProof.at("bootId")},{"caseId",pending.rateMaskProof.at("caseId")},
								{"requestId",pending.rateMaskProof.at("requestId")},
								{"frame",id.frameId},{"settingsRevision",id.settingsRevision},{"publicationIndex",id.publicationIndex},
								{"renderer",id.lifecycle.rendererSessionGeneration},{"backend",id.lifecycle.backendResourceGeneration},
								{"project",id.lifecycle.projectGeneration},{"play",id.lifecycle.playSessionGeneration},
								{"viewLifetime",id.view.lifetimeGeneration},{"viewType",static_cast<unsigned>(id.view.viewType)},{"outputKind",static_cast<unsigned>(id.view.outputKind)},
								{"outputId",id.view.outputId},{"rasterTarget",id.targetGeneration},{"rateImageGeneration",id.rateImageGeneration},
								{"rateInputFrame",id.inputColorFrameId},{"rasterExtent",{id.rasterExtent.width,id.rasterExtent.height}},
								{"rasterSamples",native.header.rasterSamples},{"allowedRateMask",native.header.allowedRateMask},
								{"eligibleFragments",native.counters.eligibleInvocations},{"coarseFragments",native.counters.coarseInvocations},
								{"rateInvocations",native.counters.rateInvocations},{"invalidRateInvocations",native.counters.invalidRateInvocations},
								{"histogramValidation",static_cast<unsigned>(native.validation)},{"maskWords",pending.witness->EligibleMask()},
								{"independentInputs",pending.rateMaskProof},{"normalReadbackMatched",matched},{"actualGpuSourceOwnerMatched",pending.waterCoarseOwnerMatched},
								{"deviceUuid",WaterNativeTrace::EncodeUuid(pending.waterDeviceUuid.data()).data()},
								{"sourceRecordingId",native.recordingId},{"readbackRecordingId",pending.recording.recordingId},
								{"coveringFenceEpoch",submitted.fenceEpoch},{"submissionSerial",submitted.submitSerial},{"frameSlot",submitted.frameSlot}};
							std::ofstream file(destination,std::ios::binary);file<<artifact.dump(2);file.close();
							if(file)WaterNativeTrace::Observe("water-opaque-coarse-completed",[&]{return nlohmann::json{{"frame",id.frameId},{"settingsRevision",id.settingsRevision},
								{"runNonce",artifact.at("runNonce")},{"hostType",artifact.at("hostType")},{"bootId",artifact.at("bootId")},
								{"caseId",artifact.at("caseId")},{"requestId",artifact.at("requestId")},{"frameSlot",submitted.frameSlot},
								{"renderer",id.lifecycle.rendererSessionGeneration},{"backend",id.lifecycle.backendResourceGeneration},{"publicationIndex",id.publicationIndex},
								{"rasterTarget",id.targetGeneration},{"coveringFenceEpoch",submitted.fenceEpoch},{"submissionSerial",submitted.submitSerial},
								{"eligibleFragments",native.counters.eligibleInvocations},{"coarseFragments",native.counters.coarseInvocations},
								{"normalReadbackMatched",matched},{"status",result},{"artifact",name}};});
						}
					}
				}
				else state.ReportWitnessIssue(reason);
			}
			state.pending.reset();
			return;
		}
		if (pending.replay)
		{
			// Completion can publish only the admitted camera's exact color and
			// optional motion copies, and only after actual GUI sampling in Editor.
			if (pending.replayAccepted && observed.pixels && observed.device.validationErrors == 0u)
			{
				FrameColorPixels motion;
				const bool hasMotion = pending.motionRecording
					&& pending.motionReadback->ReadCompleted(pending.submission,VK_SUCCESS,motion,reason);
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
