#include "TestHarness.h"
#include "VulkanSourceTestUtils.h"

#include "Renderer/Graph/RenderFrameSnapshot.h"
#include "Renderer/RHI/Vulkan/VulkanHiZ.h"
#include "Renderer/RHI/Vulkan/VulkanHiZDescriptorPlan.h"
#include "Renderer/RenderTypes.h"

#include <array>
#include <bit>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <sstream>
#include <string>
#include <type_traits>

namespace TerraEngine::Tests
{
	namespace
	{
		// Source checks supplement runtime tests. Missing definitions must fail even
		// when the caller only searches for forbidden text; ordering stays in one file.
		std::string RequiredContractSource(const std::filesystem::path& relative)
		{
			std::ifstream input(std::filesystem::path(TERRAENGINE_SOURCE_DIR) / relative, std::ios::binary);
			std::string text((std::istreambuf_iterator<char>(input)), {});
			if(!input || input.bad() || text.empty())
				throw std::runtime_error("Required source unavailable: " + relative.generic_string());
			return text;
		}
		std::string RequiredContractRegion(const std::string& text, const char* first, const char* next)
		{
			const auto begin = text.find(first);
			const auto end = begin == std::string::npos ? std::string::npos : text.find(next, begin + std::string(first).size());
			if(begin == std::string::npos || end == std::string::npos || end <= begin)
				throw std::runtime_error(std::string("Required definition boundaries unavailable: ") + first);
			return text.substr(begin, end - begin);
		}

		std::string ReadDefaultFragmentShader()
		{
			// Shader debug modes are a source-level contract: the C++ enum and
			// HLSL constants must move together because the push constant only
			// carries a small numeric value into the fragment shader.
			const std::filesystem::path shaderPath =
				std::filesystem::path(TERRAENGINE_SOURCE_DIR) / "Engine/Shaders/Default/Default.frag.hlsl";
			std::ifstream input(shaderPath, std::ios::binary);
			std::ostringstream buffer;
			buffer << input.rdbuf();
			if(!input || input.bad() || buffer.str().empty()) throw std::runtime_error("Required shader/source contract input unavailable: " + shaderPath.string());
			return buffer.str();
		}

		std::string ReadDefaultTaskShader()
		{
			// Hi-Z culling behavior lives in shader source, so this helper lets
			// regression tests verify the task-stage contract without depending
			// on a specific graphics device being available on the test runner.
			const std::filesystem::path shaderPath =
				std::filesystem::path(TERRAENGINE_SOURCE_DIR) / "Engine/Shaders/Default/Default.task.hlsl";
			std::ifstream input(shaderPath, std::ios::binary);
			std::ostringstream buffer;
			buffer << input.rdbuf();
			if(!input || input.bad() || buffer.str().empty()) throw std::runtime_error("Required shader/source contract input unavailable: " + shaderPath.string());
			return buffer.str();
		}

		std::string ReadDefaultMeshShader()
		{
			// Mesh shader debug propagation is also a source-level contract; the
			// packet/batch counters are packed into interpolators before the
			// fragment visualizer can color selected virtual geometry.
			const std::filesystem::path shaderPath =
				std::filesystem::path(TERRAENGINE_SOURCE_DIR) / "Engine/Shaders/Default/Default.mesh.hlsl";
			std::ifstream input(shaderPath, std::ios::binary);
			std::ostringstream buffer;
			buffer << input.rdbuf();
			if(!input || input.bad() || buffer.str().empty()) throw std::runtime_error("Required shader/source contract input unavailable: " + shaderPath.string());
			return buffer.str();
		}

		std::string ReadVirtualGeometryPacketCompactionShader()
		{
			// The compaction shader is a separate source-level contract because
			// it will become the GPU authority for candidate packet filtering.
			const std::filesystem::path shaderPath =
				std::filesystem::path(TERRAENGINE_SOURCE_DIR) / "Engine/Shaders/VirtualGeometry/VirtualGeometryPacketCompaction.comp.hlsl";
			std::ifstream input(shaderPath, std::ios::binary);
			std::ostringstream buffer;
			buffer << input.rdbuf();
			if(!input || input.bad() || buffer.str().empty()) throw std::runtime_error("Required shader/source contract input unavailable: " + shaderPath.string());
			return buffer.str();
		}

		std::string ReadVirtualGeometryGeneratedIndirectShader()
		{
			const std::filesystem::path shaderPath =
				std::filesystem::path(TERRAENGINE_SOURCE_DIR)
				/ "Engine/Shaders/VirtualGeometry/VirtualGeometryGeneratedIndirect.comp.hlsl";
			std::ifstream input(shaderPath, std::ios::binary);
			std::ostringstream buffer;
			buffer << input.rdbuf();
			if(!input || input.bad() || buffer.str().empty()) throw std::runtime_error("Required shader/source contract input unavailable: " + shaderPath.string());
			return buffer.str();
		}

		std::string ReadVirtualGeometryCompositeShader(const char* stage)
		{
			// The composite stage topology is a source-level runtime contract. This
			// helper keeps the assertions independent of mesh-shader hardware in CI.
			const std::filesystem::path shaderPath =
				std::filesystem::path(TERRAENGINE_SOURCE_DIR)
				/ "Engine/Shaders/VirtualGeometry"
				/ (std::string("VirtualGeometryComposite.") + stage + ".hlsl");
			std::ifstream input(shaderPath, std::ios::binary);
			std::ostringstream buffer;
			buffer << input.rdbuf();
			if(!input || input.bad() || buffer.str().empty()) throw std::runtime_error("Required shader/source contract input unavailable: " + shaderPath.string());
			return buffer.str();
		}

		std::string ReadVirtualGeometryAbi()
		{
			// The feature ABI is intentionally policy-free and shared by every
			// backend stage. Reading the dedicated shader file catches accidental
			// binding renumbering or loss of generation guards before runtime.
			const std::filesystem::path shaderPath =
				std::filesystem::path(TERRAENGINE_SOURCE_DIR) / "Engine/Shaders/VirtualGeometry/VirtualGeometryAbi.hlsli";
			std::ifstream input(shaderPath, std::ios::binary);
			std::ostringstream buffer;
			buffer << input.rdbuf();
			if(!input || input.bad() || buffer.str().empty()) throw std::runtime_error("Required shader/source contract input unavailable: " + shaderPath.string());
			return buffer.str();
		}

		std::string ReadVulkanContextSource()
		{
			// The Vulkan draw path owns the final push-constant submission.
			// Hi-Z culling depends on the task shader receiving its reflected
			// byte range even when another stage has a smaller legacy range.
			return VulkanSourceContracts::ReadContextSources();
		}

		std::string ReadVulkanContextImplSource()
		{
			// The implementation header owns backend lifetime state. Reading it
			// here lets the regression tests verify that resize intent is stored
			// until BeginFrame can safely recreate Vulkan objects.
			const std::filesystem::path sourcePath =
				std::filesystem::path(TERRAENGINE_SOURCE_DIR) / "Engine/Renderer/RHI/Vulkan/VulkanContextImpl.h";
			std::ifstream input(sourcePath, std::ios::binary);
			std::ostringstream buffer;
			buffer << input.rdbuf();
			if(!input || input.bad() || buffer.str().empty()) throw std::runtime_error("Required shader/source contract input unavailable: " + sourcePath.string());
			return buffer.str();
		}

		std::string ReadVulkanContextResourcesSource()
		{
			// Hi-Z descriptor publication is also a source-level contract for
			// editor multi-view rendering: one missing view must not block the
			// other view from sampling its current pyramid.
			return VulkanSourceContracts::ReadResourceSources();
		}

		std::string ReadVulkanContextInitSource()
		{
			// Vulkan lifetime rules are split between backend initialization and
			// resource upload helpers, so tests read this file when validating
			// command-pool ownership contracts.
			const std::filesystem::path sourcePath =
				std::filesystem::path(TERRAENGINE_SOURCE_DIR) / "Engine/Renderer/RHI/Vulkan/VulkanContextInit.cpp";
			std::ifstream input(sourcePath, std::ios::binary);
			std::ostringstream buffer;
			buffer << input.rdbuf();
			if(!input || input.bad() || buffer.str().empty()) throw std::runtime_error("Required shader/source contract input unavailable: " + sourcePath.string());
			return buffer.str();
		}

		std::string ReadRhiDefinitionsSource()
		{
			// RHI defaults are source-level policy because validation must remain
			// selectable in Release/export builds without requiring a Vulkan SDK
			// on every end-user machine.
			const std::filesystem::path sourcePath =
				std::filesystem::path(TERRAENGINE_SOURCE_DIR) / "Engine/Renderer/RHI/RHIDefinitions.h";
			std::ifstream input(sourcePath, std::ios::binary);
			std::ostringstream buffer;
			buffer << input.rdbuf();
			if(!input || input.bad() || buffer.str().empty()) throw std::runtime_error("Required shader/source contract input unavailable: " + sourcePath.string());
			return buffer.str();
		}

		std::string ReadRenderSystemSource()
		{
			// The protected initializer delegates graphics startup policy to its
			// dedicated owner; keep this region for checking that call ordering.
			return RequiredContractRegion(RequiredContractSource("Engine/Renderer/RenderSystem.cpp"),
				"void RenderSystem::Initialize()", "void RenderSystem::Update(");
		}

		std::string ReadResourceManagerSource()
		{
			// ResourceManager is the startup authority for project/export profile
			// flags that must be known before RenderSystem creates a Vulkan
			// instance.
			const std::filesystem::path sourcePath =
				std::filesystem::path(TERRAENGINE_SOURCE_DIR) / "Engine/Resource/ResourceManager.cpp";
			std::ifstream input(sourcePath, std::ios::binary);
			std::ostringstream buffer;
			buffer << input.rdbuf();
			if(!input || input.bad() || buffer.str().empty()) throw std::runtime_error("Required shader/source contract input unavailable: " + sourcePath.string());
			return buffer.str();
		}

		bool ShaderContains(const std::string& shader, const std::string& token)
		{
			return shader.find(token) != std::string::npos;
		}
	}

	void RegisterVirtualGeometryShaderLayoutTests(TestRegistry& registry)
	{
		registry.Add("VirtualGeometry.ShaderLayout.CompositeUsesTaskMeshFragmentPipeline", [](TestContext& context) {
			const std::string taskShader = ReadVirtualGeometryCompositeShader("task");
			const std::string meshShader = ReadVirtualGeometryCompositeShader("mesh");
			const std::string fragmentShader = ReadVirtualGeometryCompositeShader("frag");
			const std::string vulkanInit = ReadVulkanContextInitSource();
			const std::string vulkanSource = ReadVulkanContextSource();

			context.Expect(ShaderContains(taskShader, "DispatchMesh(1u, 1u, 1u"), "The composite task stage should dispatch exactly one procedural mesh group.");
			context.Expect(ShaderContains(meshShader, "SetMeshOutputCounts(3u, 1u)"), "The composite mesh stage should emit one fullscreen triangle.");
			context.Expect(!fragmentShader.empty(), "The task/mesh composite must retain its production fragment stage.");
			context.Expect(ShaderContains(vulkanInit, "VK_SHADER_STAGE_TASK_BIT_EXT, taskModule"), "The Vulkan composite pipeline should bind the task shader stage.");
			context.Expect(ShaderContains(vulkanInit, "VK_SHADER_STAGE_MESH_BIT_EXT, meshModule"), "The Vulkan composite pipeline should bind the mesh shader stage.");
			context.Expect(!ShaderContains(vulkanInit, "VirtualGeometryComposite.vert.spv"), "The Vulkan runtime must not load the retired composite vertex artifact.");
			context.Expect(ShaderContains(vulkanSource, "vkCmdDrawMeshTasksEXT(composite, 1u, 1u, 1u)"), "Composite recording should dispatch mesh tasks rather than issuing a vertex draw.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.FeatureAbiOwnsBindingsAndGenerationGuards", [](TestContext& context) {
			const std::string abi = ReadVirtualGeometryAbi();
			context.Expect(!abi.empty(), "The virtual-geometry ABI shader include must be readable from the source tree.");
			context.Expect(ShaderContains(abi, "#define TE_VIRTUAL_GEOMETRY_ABI_VERSION 1u"),
				"The feature ABI must publish an explicit version for host/backend compatibility checks.");
			context.Expect(ShaderContains(abi, "#define TE_VIRTUAL_GEOMETRY_BINDING_COUNT 14u"),
				"The feature ABI must keep one explicit descriptor-binding count.");
			context.Expect(ShaderContains(abi, "uint2 rendererGeneration;")
					&& ShaderContains(abi, "uint2 geometryGeneration;")
					&& ShaderContains(abi, "uint2 residencyGeneration;")
					&& ShaderContains(abi, "uint2 descriptorGeneration;"),
				"Every generated packet must be guarded by renderer, geometry, residency, and descriptor generations.");
			context.Expect(ShaderContains(abi, "bool TeVirtualGeometryGenerationMatches("),
				"Backends must share one generation-match predicate instead of inventing route-specific acceptance.");
			context.Expect(ShaderContains(abi, "bool TeVirtualGeometryWithinCapacity(uint index, uint capacity)"),
				"Backends must share the bounded-capacity predicate used by fail-open overflow handling.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.PushConstantsCarrySelectedLodRange", [](TestContext& context) {
			context.Expect(offsetof(PushConstants, virtualMeshletOffset) > offsetof(PushConstants, indirectDrawOffset), "Virtual geometry range should follow indirect draw metadata.");
			context.ExpectEqual(offsetof(PushConstants, virtualMeshletOffset) + sizeof(std::uint32_t), offsetof(PushConstants, virtualMeshletCount), "Virtual meshlet offset/count should be tightly packed.");
			context.ExpectEqual(offsetof(PushConstants, selectedVirtualLod) + sizeof(std::uint32_t), offsetof(PushConstants, virtualGeometryFlags), "Selected LOD and flags should mirror shader uint fields.");
			context.ExpectEqual(offsetof(PushConstants, virtualGeometryFlags) + sizeof(std::uint32_t), offsetof(PushConstants, selectedVirtualClusterOffset), "Virtual cluster payload should begin immediately after virtual geometry flags.");
			context.ExpectEqual(offsetof(PushConstants, selectedVirtualClusterOffset) + sizeof(std::uint32_t), offsetof(PushConstants, selectedVirtualClusterCount), "Selected cluster offset/count should be tightly packed for mesh shader decoding.");
			context.ExpectEqual(offsetof(PushConstants, selectedVirtualPageNeedOffset) + sizeof(std::uint32_t), offsetof(PushConstants, selectedVirtualPageNeedCount), "Page need offset/count should be tightly packed for streaming diagnostics.");
			context.ExpectEqual(offsetof(PushConstants, virtualGeometryPagePayloadByteSize) + sizeof(std::uint32_t), offsetof(PushConstants, virtualGeometryPacketDescriptorIndex), "Page-local packet descriptor id should occupy the final scalar slot before editor tint padding.");
			context.Expect((offsetof(PushConstants, editorTint) % 16u) == 0u, "Editor tint should remain 16-byte aligned after virtual geometry push constants.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.ClusterSelectionRecordsStayCompact", [](TestContext& context) {
			context.Expect(sizeof(TerraEngine::Renderer::VirtualGeometrySelectedClusterRecord) <= 64u, "Selected cluster records should stay compact enough for per-view payload uploads.");
			context.Expect(sizeof(TerraEngine::Renderer::VirtualGeometryPageNeedRecord) <= 80u, "Page need records should stay compact enough for streaming handoff snapshots.");
			context.ExpectEqual(static_cast<std::size_t>(48u), sizeof(MeshletCullingCountersGPU), "Meshlet GPU counters should include the Hi-Z diagnostic breakdown while remaining 16-byte aligned.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.GpuPacketAndBatchRecordsStayUploadable", [](TestContext& context) {
			context.Expect(std::is_copy_constructible_v<GpuVirtualGeometryPacketRecord>, "GPU virtual geometry packet records should remain value-copyable for immutable frame snapshots.");
			context.Expect(std::is_copy_constructible_v<GpuVirtualGeometryBatchDescriptor>, "GPU virtual geometry batch descriptors should remain value-copyable for immutable frame snapshots.");
			context.Expect(sizeof(GpuVirtualGeometryPacketRecord) <= 224u, "GPU packet mirrors should stay compact enough for dense per-view packet buffers.");
			context.Expect(sizeof(GpuVirtualGeometryBatchDescriptor) <= 160u, "GPU batch descriptors should stay compact enough for bounded packet batches.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.SelectedClusterRecordsCarrySparseIdentity", [](TestContext& context) {
			using TerraEngine::Renderer::VirtualGeometrySelectedClusterRecord;
			context.Expect(std::is_standard_layout_v<VirtualGeometrySelectedClusterRecord>, "Selected cluster records should stay standard-layout for future GPU upload buffers.");
			context.Expect(offsetof(VirtualGeometrySelectedClusterRecord, clusterId) < offsetof(VirtualGeometrySelectedClusterRecord, lodIndex), "Cluster id should be stored before LOD metadata for compact shader decoding.");
			context.Expect(offsetof(VirtualGeometrySelectedClusterRecord, pageId) < offsetof(VirtualGeometrySelectedClusterRecord, fallbackClusterId), "Page id and fallback cluster id should both be present, not replaced by a selected-cluster counter only.");
			context.Expect(offsetof(VirtualGeometrySelectedClusterRecord, usingFallback) > offsetof(VirtualGeometrySelectedClusterRecord, fallbackClusterId), "Fallback state should travel with each sparse cluster record.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.PacketBatchMetadataStaysVisible", [](TestContext& context) {
			const std::string taskShader = ReadDefaultTaskShader();
			const std::string meshShader = ReadDefaultMeshShader();

			context.Expect(ShaderContains(taskShader, "selectedVirtualClusterCount; // Number of selected clusters in this packet batch draw."), "Task shader push constants should document that cluster count can describe a packet batch.");
			context.Expect(ShaderContains(taskShader, "this draw references one record or a packet run"), "Task shader should preserve the packet-run contract without changing meshlet output.");
			context.Expect(ShaderContains(taskShader, "virtualGeometryPacketBufferIndex"), "Task shader push constants should carry the uploaded GPU packet table binding.");
			context.Expect(ShaderContains(taskShader, "virtualGeometryBatchBufferIndex"), "Task shader push constants should carry the uploaded GPU batch descriptor binding.");
			context.Expect(ShaderContains(taskShader, "LoadVirtualGeometryPacketRunSeed"), "Task shader should read packet-run metadata from the bindless packet table when it is available.");
			context.Expect(ShaderContains(meshShader, "packet-run ownership"), "Mesh shader debug propagation should name packet-run ownership.");
			context.Expect(ShaderContains(meshShader, "ResolveVirtualGeometryPacketRunDebugId"), "Mesh shader should derive debug identity from uploaded packet metadata when packet buffers are available.");
			context.Expect(ShaderContains(meshShader, "globalBuffers[NonUniformResourceIndex(bufferIndex)]"), "Mesh shader should use the global bindless buffer table for packet debug metadata.");
			context.Expect(ShaderContains(meshShader, "SceneUniforms.selectedVirtualClusterCount"), "Mesh shader should continue packing the selected packet count into debug data.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.PacketCompactionComputeShaderKeepsFailOpenContract", [](TestContext& context) {
			const std::string shader = ReadVirtualGeometryPacketCompactionShader();

			context.Expect(!shader.empty(), "Virtual geometry packet compaction shader should be present in Engine/Shaders/VirtualGeometry.");
			context.Expect(ShaderContains(shader, "StructuredBuffer<GpuVirtualGeometryPacketRecord> candidatePackets"), "Compaction shader should read candidate packet records.");
			context.Expect(ShaderContains(shader, "RWStructuredBuffer<GpuVirtualGeometryPacketRecord> compactedPackets"), "Compaction shader should write compacted packet records.");
			context.Expect(ShaderContains(shader, "RWStructuredBuffer<uint4> generatedSubmissions"), "Compaction shader should publish generated submission metadata.");
			context.Expect(ShaderContains(shader, "RWStructuredBuffer<GpuPacketCompactionCounters> compactionCounters"), "Compaction shader should publish candidate, compacted, rejected, and fail-open counters.");
			context.Expect(ShaderContains(shader, "Compaction.failOpenOnInvalid"), "Compaction shader should preserve fail-open coverage for invalid or missing-resource packets.");
			context.Expect(ShaderContains(shader, "ProjectedBoundsOutsideView"), "Compaction shader should own frustum-style projected-bounds rejection.");
			context.Expect(ShaderContains(shader, "compactedIndex >= Compaction.outputCapacity"), "Compaction shader should guard output overflow instead of writing past compacted capacity.");
			context.Expect(!ShaderContains(shader, "generatedSubmissions[compactedIndex] ="), "Compaction must not leave packet metadata in the indirect-command buffer.");
			context.Expect(ShaderContains(shader, "[numthreads(64, 1, 1)]"), "Compaction shader should use an explicit, bounded thread-group size.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.GeneratedIndirectUsesStableBoundedTaskCommands", [](TestContext& context) {
			const std::string shader = ReadVirtualGeometryGeneratedIndirectShader();

			context.Expect(!shader.empty(), "Generated indirect shader should remain available as a separate engine shader.");
			context.Expect(ShaderContains(shader, "packet.generatedCommandIndex >= Indirect.argumentCapacity"), "Generated commands must validate the stable graphics descriptor index.");
			context.Expect(ShaderContains(shader, "InterlockedMax(")
				&& ShaderContains(shader, "packet.generatedCommandTaskGroupCount"),
				"Every surviving packet must conservatively publish its complete compatible-batch command.");
			context.Expect(ShaderContains(shader, "if it rejects the entire batch, the cleared command remains zero"), "Generated commands should document the all-rejected zero-work contract.");
			context.Expect(ShaderContains(shader, "1u << packet.emittedSource"), "The route mask must treat emitted-source values as enum identities rather than raw bit masks.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.PageLocalPacketsPreserveMaterialAndPayloadIdentity", [](TestContext& context) {
			const std::string shader = ReadVirtualGeometryPacketCompactionShader();
			const std::string fragmentShader = ReadDefaultFragmentShader();

			context.Expect(offsetof(GpuVirtualGeometryPacketRecord, materialId) < offsetof(GpuVirtualGeometryPacketRecord, pageId), "GPU packet records should carry material identity before page-local payload metadata.");
			context.Expect(offsetof(GpuVirtualGeometryPacketRecord, pageId) < offsetof(GpuVirtualGeometryPacketRecord, payloadSource), "Page id should stay adjacent to payload source metadata.");
			context.Expect(offsetof(GpuVirtualGeometryPacketRecord, payloadSource) < offsetof(GpuVirtualGeometryPacketRecord, pagePayloadByteOffset), "Payload source should be hashed and uploaded before the page-local byte range.");
			context.Expect(ShaderContains(shader, "uint4 materialIdWords;"), "Compaction shader packets should keep material identity for page-local batch boundaries.");
			context.Expect(ShaderContains(shader, "uint pageId;"), "Compaction shader packets should carry the requested page id.");
			context.Expect(ShaderContains(shader, "uint fallbackPageId;"), "Compaction shader packets should carry fallback page identity.");
			context.Expect(ShaderContains(shader, "uint payloadSource;"), "Compaction shader packets should label the resident payload source.");
			context.Expect(ShaderContains(shader, "uint emittedSource;"), "Compaction shader packets should label whether high detail or fallback coverage is emitted.");
			context.Expect(ShaderContains(shader, "uint2 pagePayloadByteOffset;"), "Compaction shader packets should keep page-local payload byte offsets.");
			context.Expect(ShaderContains(shader, "uint payloadBufferIndex;"), "Compaction shader packets should carry physical page payload buffer bindings.");
			context.Expect(ShaderContains(shader, "uint payloadDescriptorIndex;"), "Compaction shader packets should carry physical page payload descriptor indices.");
			context.Expect(ShaderContains(shader, "compactedPackets[compactedIndex] = packet;"), "Compaction shader should preserve material/page/payload identity when copying surviving packets.");
			context.Expect(ShaderContains(fragmentShader, "uint virtualGeometryPagePayloadBufferIndex;"), "Fragment push constants should keep the page payload buffer field so all default stages share the same range.");
			context.Expect(ShaderContains(fragmentShader, "uint virtualGeometryPayloadSource;"), "Fragment push constants should keep payload source identity even when fragment shading only reads common material/debug fields.");
			context.Expect(ShaderContains(fragmentShader, "uint virtualGeometryEmittedSource;"), "Fragment push constants should keep emitted source identity so the default push range stays byte-compatible across stages.");
			context.Expect(ShaderContains(fragmentShader, "uint virtualGeometryPagePayloadByteOffset;"), "Fragment push constants should keep page-local payload byte offsets to preserve the default Vulkan push range.");
			context.Expect(ShaderContains(fragmentShader, "uint virtualGeometryPagePayloadByteSize;"), "Fragment push constants should keep page-local payload byte sizes to preserve the default Vulkan push range.");
			context.Expect(ShaderContains(fragmentShader, "uint virtualGeometryPacketDescriptorIndex;"), "Fragment push constants should mirror the packet descriptor id so all default stages share one layout.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.PhysicalPagePayloadDescriptorWordsAreStable", [](TestContext& context) {
			const std::string taskShader = ReadDefaultTaskShader();
			const std::string meshShader = ReadDefaultMeshShader();
			const std::string vulkanResources = ReadVulkanContextResourcesSource();

			context.Expect(ShaderContains(taskShader, "kVirtualGeometryPayloadDescriptorStrideWords = 32u"), "Task shader should know the physical page payload descriptor stride.");
			context.Expect(ShaderContains(taskShader, "kVirtualGeometryPayloadDescriptorBufferIndexWord = 8u"), "Task shader should read the physical payload buffer binding word.");
			context.Expect(ShaderContains(taskShader, "kVirtualGeometryPayloadDescriptorIndexWord = 9u"), "Task shader should read the physical payload descriptor index word.");
			context.Expect(ShaderContains(taskShader, "LoadVirtualGeometryPagePayloadDescriptorWord"), "Task shader should read page payload descriptors through a single helper.");
			context.Expect(ShaderContains(meshShader, "kVirtualGeometryPayloadDescriptorStrideWords = 32u"), "Mesh shader should share the physical page payload descriptor stride.");
			context.Expect(ShaderContains(meshShader, "physicalPayloadBindingSeed"), "Mesh shader debug identity should include physical page payload bindings.");
			context.Expect(!ShaderContains(meshShader, "Geometry emission continues to come from"), "Mesh shader source must not document resident page payloads as metadata-only owning-mesh rendering.");
			context.Expect(ShaderContains(vulkanResources, "Virtual Geometry Physical Page Payload Descriptor Buffer"), "Vulkan should publish a physical page payload descriptor buffer, not a metadata-only source table.");
			context.Expect(ShaderContains(vulkanResources, "packet.payloadBufferIndex"), "Vulkan descriptor publication should include packet payload buffer bindings.");
			context.Expect(ShaderContains(vulkanResources, "packet.payloadDescriptorIndex"), "Vulkan descriptor publication should include packet payload descriptor indices.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.PageLocalGeometryStreamsAreShaderDecodable", [](TestContext& context) {
			const std::string taskShader = ReadDefaultTaskShader();
			const std::string meshShader = ReadDefaultMeshShader();
			const std::string vulkanResources = ReadVulkanContextResourcesSource();
			const auto renderSystem = RequiredContractRegion(RequiredContractSource("Engine/Renderer/Frame/RenderVirtualGeometrySelection.cpp"),
				"TerraEngine::Renderer::Frame::VirtualGeometryViewSelectionPacket RenderSystem::ApplyFrameVirtualGeometrySelection(",
				"void RenderSystem::ApplyFrameShadowVirtualGeometrySelection(");
			const auto gpuPackets = RequiredContractRegion(RequiredContractSource("Engine/Renderer/Frame/RenderVirtualGeometryPackets.cpp"),
				"std::vector<GpuVirtualGeometryPacketRecord> RenderSystem::BuildGpuVirtualGeometryPacketRecords(",
				"std::vector<GpuVirtualGeometryBatchDescriptor> RenderSystem::BuildGpuVirtualGeometryBatchDescriptors(");

			context.Expect(ShaderContains(taskShader, "TryLoadPageLocalPayloadDescriptor"), "Task shader should validate page-local stream descriptors before culling resident page packets.");
			context.Expect(ShaderContains(taskShader, "LoadPageLocalMeshletRecord"), "Task shader should cull resident pages from page-local meshlet records.");
			context.Expect(ShaderContains(taskShader, "LoadPageLocalMeshletBounds"), "Task shader should cull resident pages from page-local bounds.");
			context.Expect(ShaderContains(taskShader, "DecodePageLocalMeshletPosition"), "Task shader Hi-Z projection should reconstruct positions from page-local vertex/remap streams.");
			context.Expect(ShaderContains(taskShader, "SceneUniforms.virtualGeometryPacketDescriptorIndex"), "Task shader should address page-local descriptors by packet descriptor id, not selected cluster row.");
			context.Expect(ShaderContains(taskShader, "TryResolvePageLocalMeshlet"), "Task shader should resolve each meshlet in a batched page-local packet run.");
			context.Expect(ShaderContains(taskShader, "payloadEntry = uint4(meshletIndex, packetDescriptorIndex,")
				&& ShaderContains(taskShader, "gTaskPayload.packetDescriptorIndices[slot] = payloadEntry.y;"),
				"Task payloads should preserve the descriptor selected for every compacted meshlet.");
			context.Expect(ShaderContains(taskShader, "wordOffset >= elementCount"), "Task shader should fail open before a stale packet can read beyond the physical page table.");
			context.Expect(ShaderContains(taskShader, "0xffffffffu - descriptorWord"), "Task shader should reject overflowing packet-descriptor address arithmetic.");
			context.Expect(ShaderContains(taskShader, "kVirtualGeometryPayloadDescriptorMaterialWordOffset"), "Task shader descriptor layout should keep page-local material stream slots.");
			context.Expect(ShaderContains(meshShader, "TryUsePageLocalGeometry"), "Mesh shader should choose page-local geometry for resident page and fallback packets.");
			context.Expect(ShaderContains(meshShader, "LoadPageLocalPackedVertexWord"), "Mesh shader should emit resident pages from page-local packed vertices.");
			context.Expect(ShaderContains(meshShader, "LoadPageLocalPrimitiveIndex"), "Mesh shader should emit resident pages from page-local primitive indices.");
			context.Expect(ShaderContains(meshShader, "LoadPageLocalMeshletRecord"), "Mesh shader should emit resident pages from page-local meshlet records.");
			context.Expect(ShaderContains(meshShader, "SceneUniforms.virtualGeometryPacketDescriptorIndex"), "Mesh shader should address page-local descriptors by packet descriptor id, not selected cluster row.");
			context.Expect(ShaderContains(meshShader, "taskPayload.packetDescriptorIndices[visibleIndex]"), "Mesh shader should consume the per-meshlet descriptor chosen by the task shader.");
			context.Expect(ShaderContains(meshShader, "TryLoadPageLocalPayloadDescriptorAt"), "Mesh shader should load independently addressed descriptors inside a page-local packet run.");
			context.Expect(ShaderContains(meshShader, "wordOffset >= elementCount"), "Mesh shader should fail open before a stale packet can read beyond the physical page table.");
			context.Expect(ShaderContains(meshShader, "0xffffffffu - descriptorWord"), "Mesh shader should reject overflowing packet-descriptor address arithmetic.");
			context.Expect(ShaderContains(meshShader, "const uint pageLocalMeshletIndex = taskPayload.meshletIndices[visibleIndex];"), "Mesh shader should preserve the packet-local meshlet index resolved by the task stage.");
			context.Expect(ShaderContains(meshShader, "if (pageLocalMeshletIndex >= pageDescriptor.meshletCount)"), "Mesh shader should validate the resolved packet-local index instead of the task-group output slot.");
			context.Expect(ShaderContains(meshShader, "kVirtualGeometryPayloadDescriptorMaterialWordOffset"), "Mesh shader descriptor layout should keep page-local material stream slots.");
			context.Expect(ShaderContains(vulkanResources, "BuildVirtualGeometryPageLocalPayloadWords"), "Vulkan should synthesize shader-readable page-local stream payload words.");
			context.Expect(ShaderContains(vulkanResources, "AppendVirtualGeometryPageLocalPacketPayload"), "Vulkan should append page-local stream bytes for every resident page packet.");
			context.Expect(ShaderContains(vulkanResources, "descriptorWordOffset"), "Vulkan should address page-local descriptor rows by index so payload appends cannot invalidate descriptor writes.");
			context.Expect(ShaderContains(vulkanResources, "AppendVirtualGeometryPageLocalPacketPayload(result.words, descriptorIndex, packet, &appendedGpuBytes)"), "Page-local payload publication should pass descriptor indices instead of raw vector pointers.");
			context.Expect(ShaderContains(vulkanResources, "AddVirtualGeometryPagePayloadBytes"), "Vulkan should attribute exact page-local payload bytes back to the owning mesh asset.");
			context.Expect(ShaderContains(vulkanResources, "pagePayloadBytesByMesh"), "Per-view page-local payload resources should publish exact per-mesh byte ownership.");
			context.Expect(ShaderContains(vulkanResources, "vulkan virtual geometry page-local payload"), "Backend residency snapshots should expose page-local VG payload bytes as mesh-owned Render GPU Bytes.");
			context.Expect(ShaderContains(renderSystem, "batchCommand.virtualGeometryPacketDescriptorIndex = firstPacket.packetId"), "RenderSystem should bind each draw to the packet-local descriptor generated for that packet.");
			context.Expect(ShaderContains(gpuPackets, "record.packetId = packet.packetId"), "GPU packet publication should preserve CPU packet ids so page-local descriptors stay aligned after compaction.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.PageLocalBranchesDoNotEagerlyReadOwnerStreams", [](TestContext& context) {
			const std::string taskShader = ReadDefaultTaskShader();
			const std::string meshShader = ReadDefaultMeshShader();

			// Resident page packets deliberately skip the full owner allocation. These
			// source-level guards prevent a convenient default initializer from issuing
			// an owner-buffer read before the shader selects the page-local branch.
			const std::size_t taskDecodeDeclaration = taskShader.find("MeshDecodeInfo decode;", taskShader.find("void main(uint3 groupId"));
			const std::size_t taskPageDecode = taskShader.find("decode = LoadPageLocalDecodeInfo(pageDescriptor);", taskDecodeDeclaration);
			const std::size_t taskDecodeElse = taskShader.find("else", taskPageDecode);
			const std::size_t taskOwnerDecode = taskShader.find("decode = meshDecodeInfo[0];", taskPageDecode);
			context.Expect(
				taskDecodeDeclaration != std::string::npos
					&& taskPageDecode < taskDecodeElse
					&& taskDecodeElse < taskOwnerDecode,
				"Task shader should confine owner decode metadata to the non-page-local branch.");

			const std::size_t taskRecordDeclaration = taskShader.find("MeshletRecord record;", taskShader.find("bool TryBuildProjectedMeshletRect"));
			const std::size_t taskPageRecord = taskShader.find("record = LoadPageLocalMeshletRecord(pageDescriptor, meshletIndex);", taskRecordDeclaration);
			const std::size_t taskRecordElse = taskShader.find("else", taskPageRecord);
			const std::size_t taskOwnerRecord = taskShader.find("record = meshletRecords[meshletIndex];", taskPageRecord);
			context.Expect(
				taskRecordDeclaration != std::string::npos
					&& taskPageRecord < taskRecordElse
					&& taskRecordElse < taskOwnerRecord,
				"Task shader should confine owner meshlet records to the non-page-local branch.");

			const std::size_t taskBoundsDeclaration = taskShader.find("MeshletBounds bounds;", taskShader.find("void main(uint3 groupId"));
			const std::size_t taskPageBounds = taskShader.find("bounds = LoadPageLocalMeshletBounds(activePageDescriptor, meshletIndex);", taskBoundsDeclaration);
			const std::size_t taskBoundsElse = taskShader.find("else", taskPageBounds);
			const std::size_t taskOwnerBounds = taskShader.find("bounds = meshletBounds[meshletIndex];", taskPageBounds);
			context.Expect(
				taskBoundsDeclaration != std::string::npos
					&& taskPageBounds < taskBoundsElse
					&& taskBoundsElse < taskOwnerBounds,
				"Task shader should confine owner bounds to the non-page-local branch.");

			const std::size_t meshDecodeDeclaration = meshShader.find("MeshDecodeInfo decode;", meshShader.find("void main("));
			const std::size_t meshPageDecode = meshShader.find("decode = LoadPageLocalDecodeInfo(pageDescriptor);", meshDecodeDeclaration);
			const std::size_t meshDecodeElse = meshShader.find("else", meshPageDecode);
			const std::size_t meshOwnerDecode = meshShader.find("decode = meshDecodeInfo[0];", meshPageDecode);
			context.Expect(
				meshDecodeDeclaration != std::string::npos
					&& meshPageDecode < meshDecodeElse
					&& meshDecodeElse < meshOwnerDecode,
				"Mesh shader should confine owner decode metadata to the non-page-local branch.");

			const std::size_t pageIndex = meshShader.find("const uint pageLocalMeshletIndex = taskPayload.meshletIndices[visibleIndex];");
			const std::size_t pageIndexValidation = meshShader.find("if (pageLocalMeshletIndex >= pageDescriptor.meshletCount)", pageIndex);
			const std::size_t pageEmit = meshShader.find("EmitPageLocalMeshlet(", pageIndexValidation);
			const std::size_t branchReturn = pageEmit == std::string::npos ? std::string::npos : meshShader.find("return;", pageEmit);
			// Primitive-identity output is an additional argument, but ownership
			// ordering still depends only on the owner-mesh call occurring later.
			// Cooperative mesh emission passes lane and cached animation state before
			// the output arrays. The ownership contract still depends on the page
			// branch returning before any owner-mesh emission call can execute.
			const std::size_t ownerEmit = meshShader.find(
				"EmitMeshlet(",
				pageEmit);
			context.Expect(
				pageIndex != std::string::npos
					&& pageIndexValidation != std::string::npos
					&& pageEmit != std::string::npos
					&& branchReturn != std::string::npos
					&& ownerEmit != std::string::npos
					&& pageIndex < pageIndexValidation
					&& pageIndexValidation < pageEmit
					&& pageEmit < branchReturn
					&& branchReturn < ownerEmit,
				"Page-local mesh emission should validate the resolved local index and return before owner-mesh emission can execute.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.PageLocalDrawsLaunchLocalMeshletRanges", [](TestContext& context) {
			const std::string vulkanSource = ReadVulkanContextSource();

			context.Expect(ShaderContains(vulkanSource, "const bool pageLocalGeometry ="), "Vulkan draw preparation should classify resident page/fallback payload draws before clamping meshlet ranges.");
			context.Expect(ShaderContains(vulkanSource, "VirtualGeometryPagePayloadSource::ResidentPagePayload"), "Resident high-detail page packets should participate in the page-local launch path.");
			context.Expect(ShaderContains(vulkanSource, "VirtualGeometryPagePayloadSource::ResidentFallbackPayload"), "Resident fallback page packets should participate in the page-local launch path.");
			context.Expect(ShaderContains(vulkanSource, "push.virtualMeshletOffset = ownerMeshletOffset"), "Page-local draws should keep the owner meshlet offset available for descriptor fail-open rendering.");
			context.Expect(ShaderContains(vulkanSource, "? command.virtualMeshletCount"), "Page-local draws should launch the packet-local meshlet count instead of clamping by the owner mesh offset.");
			context.Expect(ShaderContains(vulkanSource, "std::min(command.virtualMeshletOffset,")
				&& ShaderContains(vulkanSource, "staticPreparation->meshletCount"),
				"Owner-mesh fallback draws should clamp against the copied resident meshlet count without retaining an unsafe mesh-cache pointer.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.AnimatedPagesUseCanonicalComputeOutput", [](TestContext& context) {
			const auto renderSystemSource = RequiredContractRegion(RequiredContractSource("Engine/Renderer/Frame/RenderVirtualGeometrySelection.cpp"),
				"TerraEngine::Renderer::Frame::VirtualGeometryViewSelectionPacket RenderSystem::ApplyFrameVirtualGeometrySelection(",
				"void RenderSystem::ApplyFrameShadowVirtualGeometrySelection(");
			const auto backendInputs = RequiredContractRegion(RequiredContractSource("Engine/Renderer/Frame/RenderFrameCapture.cpp"),
				"RenderSystem::FrameBackendCapture RenderSystem::CaptureFrameBackendInputs()", "RenderSystem::FrameSkyCapture RenderSystem::CaptureFrameSky(");
			const std::string meshShader = ReadDefaultMeshShader();
			const std::string taskShader = ReadDefaultTaskShader();
			const std::string vulkanSource = ReadVulkanContextSource();
			const std::string vulkanImplSource = ReadVulkanContextImplSource();
			const std::string vulkanResourcesSource =
				ReadVulkanContextResourcesSource();

			const std::size_t ownerFallback = renderSystemSource.find(
				"command.animationBinding.RequiresOwnerMeshDeformationFallback()");
			const std::size_t wholeOwnerCount = renderSystemSource.find(
				"command.virtualMeshletCount = mesh->runtimeLayout.meshletCount", ownerFallback);
			const std::size_t packetExpansion = renderSystemSource.find(
				"BuildVirtualGeometryClusterPackets(", ownerFallback);
			context.Expect(
				ownerFallback != std::string::npos
					&& wholeOwnerCount != std::string::npos
					&& packetExpansion != std::string::npos
					&& ownerFallback < wholeOwnerCount
					&& wholeOwnerCount < packetExpansion,
				"A rejected demanded-page input must publish one fail-open owner-mesh fallback before page packets can be expanded.");
			context.Expect(
				ShaderContains(vulkanSource,
					"&& !command.animationBinding.RequiresOwnerMeshDeformationFallback()"),
				"Legacy owner-mesh deformation must stay on the mesh-only Vulkan route because it has no current task-stage bounds; canonical animated pages remain task-pipeline eligible.");
			context.Expect(
				ShaderContains(vulkanSource,
					"resources.graphicsGroupOffsets.find(")
					&& ShaderContains(vulkanImplSource,
						"GraphicsGroupKeyHash")
					&& ShaderContains(vulkanResourcesSource,
						"resources.graphicsGroupOffsets.emplace("),
				"Canonical graphics publications must resolve the exact owner/mesh group so multiple independently animated owners can share one frame safely.");
			context.Expect(
				ShaderContains(vulkanSource,
					"? std::optional<std::uint32_t>(group->second)"),
				"Validated multi-owner demanded-page deformation must publish each owner's bridge header instead of rejecting the entire compute plan.");
			context.Expect(
				ShaderContains(vulkanSource,
					"&& (!multiOwnerCanonicalFallback")
					&& ShaderContains(vulkanSource,
						"|| groupedPerInstanceAnimationBridgeAvailable"),
				"Multi-owner canonical fallback draws must stay mesh-only unless a validated grouped stream supplies every member's independent page bridge.");
			context.Expect(
				!ShaderContains(vulkanSource, "const bool wholeOwnerDeformationFallback =")
					&& ShaderContains(vulkanSource, "requestedPageLocalGeometry")
					&& ShaderContains(vulkanSource, "&& !ownerPaletteDeformation")
					&& ShaderContains(vulkanSource,
						"&& impl->activeVirtualGeometryPagePayloadBufferIndex"),
				"Vulkan should preserve validated device-authored pages while routing only processor-expanded animation through the owner palette bridge.");
			context.Expect(
				ShaderContains(meshShader, "TeTryLoadAnimatedGraphicsBridge(")
					&& ShaderContains(meshShader,
						"kVirtualGeometryFlagOwnerPaletteDeformation")
					&& ShaderContains(meshShader,
						"&& (gMeshShaderCanonicalDeformationAvailable != 0u")
					&& ShaderContains(meshShader,
						"|| gMeshShaderGpuDeformationAvailable == 0u)"),
				"The mesh shader should consume canonical compute output for a matching page while keeping legacy owner deformation on its compatibility path.");
			context.Expect(
				ShaderContains(backendInputs,
					"backendCapabilities.supportsVirtualGeometryGeneratedSubmissions")
					&& ShaderContains(renderSystemSource,
						"kVirtualGeometryFlagOwnerPaletteDeformation")
					&& ShaderContains(vulkanSource,
						"&& !ownerPaletteDeformation")
					&& ShaderContains(vulkanSource,
						"draw.useGeneratedVirtualGeometryIndirect = deviceAuthoredCommand")
					&& ShaderContains(vulkanSource,
						"ApplyAnimationGraphicsBridge(command, push,")
					&& ShaderContains(vulkanSource,
						"ownerPaletteDeformation, canonicalGraphicsGroup)")
					&& ShaderContains(taskShader,
						"kVirtualGeometryFlagOwnerPaletteDeformation"),
				"Processor-expanded animated VG must bind its selected LOD and owner palette bridge to the same per-command device-authored execution decision.");
			context.Expect(
				ShaderContains(taskShader,
					"&& (!gpuDeformationAvailable || canonicalDeformationAvailable)")
					&& ShaderContains(taskShader,
						"!canonicalDeformationAvailable || currentDynamicProof")
					&& ShaderContains(taskShader,
						"&& !canonicalDeformationAvailable)"),
				"Task culling should use current animated bounds, fail open when canonical bounds proof is unavailable, and avoid projecting bind-pose vertices into Hi-Z for moving pages.");
			context.ExpectEqual(
				static_cast<std::uint32_t>(1u << 6u),
				::kVirtualGeometryFlagTaskPayloadValid,
				"The task-payload-valid bit must remain below the virtual-geometry debug-mode byte.");
			context.ExpectEqual(
				static_cast<std::uint32_t>(1u << 7u),
				::kVirtualGeometryFlagOwnerPaletteDeformation,
				"The owner-palette compatibility bit must remain below the virtual-geometry debug-mode byte.");
			const std::size_t visiblePayloadAssignment = vulkanSource.find(
				"push.virtualGeometryFlags |= kVirtualGeometryFlagTaskPayloadValid");
			const std::size_t shadowPayloadAssignment = vulkanSource.find(
				"shadowDraw.push.virtualGeometryFlags |=");
			const std::size_t shadowPayloadFlag = vulkanSource.find(
				"kVirtualGeometryFlagTaskPayloadValid", shadowPayloadAssignment);
			context.Expect(
				visiblePayloadAssignment != std::string::npos
					&& shadowPayloadAssignment != std::string::npos
					&& shadowPayloadFlag != std::string::npos
					&& shadowPayloadFlag - shadowPayloadAssignment < 128u
					&& ShaderContains(meshShader,
						"(SceneUniforms.virtualGeometryFlags & kVirtualGeometryFlagTaskPayloadValid) != 0u")
					&& ShaderContains(meshShader,
						"const uint meshletIndex = taskPayloadValid"),
				"Visible and shadow task pipelines must keep consuming task payload indices when task culling is disabled.");
			context.Expect(
				!ShaderContains(meshShader,
					"const uint meshletIndex = (SceneUniforms.taskCullingEnabled != 0u)"),
				"Meshlet addressing must not mistake the visibility-culling toggle for task-payload validity.");

			// BaseCharacter owns 65 meshlets, which requires three 32-wide task
			// groups. Model the pass-through task payload and prove every owner
			// meshlet reaches one mesh-stage child exactly once.
			std::array<std::uint32_t, 65u> emittedCounts{};
			constexpr std::uint32_t kTaskBatchSize = 32u;
			for (std::uint32_t taskGroup = 0u; taskGroup < 3u; ++taskGroup)
			{
				std::array<std::uint32_t, kTaskBatchSize> payload{};
				std::uint32_t visibleCount = 0u;
				for (std::uint32_t localIndex = 0u;
					localIndex < kTaskBatchSize;
					++localIndex)
				{
					const std::uint32_t meshletIndex =
						taskGroup * kTaskBatchSize + localIndex;
					if (meshletIndex >= emittedCounts.size())
					{
						break;
					}
					payload[visibleCount++] = meshletIndex;
				}
				for (std::uint32_t child = 0u; child < visibleCount; ++child)
				{
					++emittedCounts[payload[child]];
				}
			}
			for (const std::uint32_t emittedCount : emittedCounts)
			{
				context.ExpectEqual(
					static_cast<std::uint32_t>(1u),
					emittedCount,
					"Pass-through task payloads must emit owner meshlets 0 through 64 exactly once.");
			}
		});

		registry.Add("VirtualGeometry.ShaderLayout.PageLocalDescriptorUpdatesDrainRecordedViews", [](TestContext& context) {
			const std::string vulkanResources = ReadVulkanContextResourcesSource();

			context.Expect(ShaderContains(vulkanResources, "publication.buffer == buffer.buffer"), "View-local VG bindless descriptors should skip redundant descriptor-set updates when the published buffer did not change.");
			// A failed idle proof must return before publishing the changed descriptor.
			const auto updateStart = vulkanResources.find("bool VulkanContext::Impl::UpdateGlobalBufferForFrame(");
			const auto updateEnd = updateStart == std::string::npos ? std::string::npos
				: vulkanResources.find("bool VulkanContext::Impl::UpdateGlobalHiZ(", updateStart);
			// Bound the inspected body so an unrelated later idle guard cannot
			// satisfy this descriptor's failure and publication ordering contract.
			const auto updateBody = updateStart == std::string::npos || updateEnd == std::string::npos
				? std::string{} : vulkanResources.substr(updateStart, updateEnd - updateStart);
			const auto checkedIdle = updateBody.find("if (!WaitForDescriptorMutationIdle()) return false;");
			const auto descriptorWrite = updateBody.find("vkUpdateDescriptorSets(device, 1, &descriptorWrite, 0, nullptr);");
			context.Expect(!updateBody.empty() && checkedIdle != std::string::npos
				&& descriptorWrite != std::string::npos && checkedIdle < descriptorWrite,
				"Changing a VG bindless descriptor must fail closed on the shared descriptor-idle proof before descriptor publication.");
			context.Expect(ShaderContains(vulkanResources, "prefixSubmit.pCommandBuffers = pendingCommandBuffers.data();"), "Recorded views should be submitted before a shared descriptor set is updated.");
			context.Expect(ShaderContains(vulkanResources, "WaitGraphicsQueueIdle();"), "The descriptor mutation path should still drain already-submitted view work through the synchronized queue boundary before mutating the shared bindless set.");
			context.Expect(ShaderContains(vulkanResources, "if (currentFrame < pendingPrimaryCommandBuffers.size())"), "The central descriptor mutation idle helper should drain recorded view command buffers in editor and exported runtime builds.");
			context.Expect(ShaderContains(vulkanResources, "pendingPrimaryCommandBuffersSubmitted[currentFrame] != 0u"), "Already-submitted view command buffers should be tracked independently from the UI semaphore state.");
			context.Expect(ShaderContains(vulkanResources, "if (!alreadySubmitted)"), "Only unsubmitted view command buffers should enter the protected prefix-submit path.");
			context.Expect(ShaderContains(vulkanResources, "failed to wait for render command buffers before descriptor mutation"), "The descriptor boundary should report queue-idle failures before mutating descriptors.");
			context.Expect(ShaderContains(vulkanResources, "owner.state = RenderSnapshotState::Submitted"), "Flushed view command buffers should remain truthful submitted work instead of becoming a fallback.");
			context.Expect(!ShaderContains(vulkanResources, "Treat them as stale snapshots and skip"), "Descriptor safety must not silently discard a recorded Scene or Game view.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.ClusterDepthDescriptorPublishesBeforeComputeBind", [](TestContext& context) {
			const std::string vulkanSource = ReadVulkanContextSource();

			const std::size_t depthPreparePosition = vulkanSource.find("const bool depthPreparedForPreSceneCompute = needsPreSceneDepthCompute");
			const std::size_t lightAnalysisBindPosition = vulkanSource.find("vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl->lightingComputePipelineLayout");
			context.Expect(depthPreparePosition != std::string::npos, "Runtime clustered lighting should prepare depth before compute commands consume it.");
			context.Expect(lightAnalysisBindPosition != std::string::npos, "Light-analysis compute should still bind the global descriptor set.");
			context.Expect(
				depthPreparePosition != std::string::npos
					&& lightAnalysisBindPosition != std::string::npos
					&& depthPreparePosition < lightAnalysisBindPosition,
				"Depth descriptor publication must happen before the first global compute descriptor bind.");
			const std::size_t prepareFunctionPosition = vulkanSource.find("bool VulkanContext::Impl::PrepareDepthForCompute");
			const auto prepareFunctionEnd = prepareFunctionPosition == std::string::npos ? std::string::npos
				: vulkanSource.find("void VulkanContext::Impl::RestoreDepthForAttachment", prepareFunctionPosition);
			const auto prepareBody = prepareFunctionPosition == std::string::npos || prepareFunctionEnd == std::string::npos
				? std::string{} : vulkanSource.substr(prepareFunctionPosition, prepareFunctionEnd - prepareFunctionPosition);
			// Failed admission must leave both the descriptor and borrowed depth
			// layout untouched; require the checked guard before either mutation.
			const auto depthIdlePosition = prepareBody.find("if (updateGlobalDepthDescriptor && (globalDescriptorSets[currentFrame] == VK_NULL_HANDLE");
			const auto depthFailurePosition = prepareBody.find("|| !WaitForDescriptorMutationIdle())) return false;", depthIdlePosition);
			const auto depthBarrierPosition = prepareBody.find("vkCmdPipelineBarrier(");
			const auto depthWritePosition = prepareBody.find("VkDescriptorImageInfo sampledDepthInfo{};");
			const auto depthBindingPosition = prepareBody.find("depthWrite.dstBinding = 12u;");
			const auto depthPublishPosition = prepareBody.find("vkUpdateDescriptorSets(device, 1u, &depthWrite, 0u, nullptr);");
			context.Expect(
				!prepareBody.empty()
					&& depthIdlePosition != std::string::npos
					&& depthFailurePosition != std::string::npos
					&& depthBarrierPosition != std::string::npos
					&& depthWritePosition != std::string::npos
					&& depthBindingPosition != std::string::npos
					&& depthPublishPosition != std::string::npos
					&& depthIdlePosition < depthFailurePosition
					&& depthFailurePosition < depthBarrierPosition
					&& depthBarrierPosition < depthWritePosition
					&& depthWritePosition < depthBindingPosition
					&& depthBindingPosition < depthPublishPosition,
				"Binding 12 depth descriptor updates should drain submitted runtime/editor command buffers before mutation.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.AoBlurUsesDescriptorSetAfterGtaoBind", [](TestContext& context) {
			const std::string vulkanSource = ReadVulkanContextSource();

			context.Expect(ShaderContains(vulkanSource, "constexpr uint32_t kAoDescriptorSetsPerSnapshot = 2u"), "GTAO and blur should own separate per-snapshot descriptor sets.");
			context.Expect(ShaderContains(vulkanSource, "VkDescriptorSet gtaoDescriptorSet = aoDescriptorSets[descriptorIndex];"), "The raw GTAO pass should bind the first AO descriptor set.");
			context.Expect(ShaderContains(vulkanSource, "VkDescriptorSet blurDescriptorSet = aoDescriptorSets[descriptorIndex + 1u];"), "The blur pass should bind a second AO descriptor set instead of mutating the bound GTAO set.");
			context.Expect(ShaderContains(vulkanSource, "gtaoWrites[0].dstSet = gtaoDescriptorSet;"), "Depth input writes should target the GTAO descriptor set.");
			context.Expect(ShaderContains(vulkanSource, "blurWrites[0].dstSet = blurDescriptorSet;"), "Blur input writes should target the blur descriptor set.");
			context.Expect(ShaderContains(vulkanSource, "blurWrites[0].dstBinding = 12;"), "The blur descriptor set should publish its own depth input because GTAO blur statically samples binding 12.");
			context.Expect(ShaderContains(vulkanSource, "blurWrites[0].pImageInfo = &depthInfo;"), "The blur depth binding should reuse the validated AO depth-history image.");
			context.Expect(ShaderContains(vulkanSource, "blurWrites[1].dstBinding = 22;"), "The blur raw-AO input should remain on binding 22 after the depth write is added.");
			context.Expect(ShaderContains(vulkanSource, "vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, aoPipelineLayout, 0, 1, &gtaoDescriptorSet"), "The GTAO dispatch should bind the GTAO descriptor set.");
			context.Expect(ShaderContains(vulkanSource, "vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, aoPipelineLayout, 0, 1, &blurDescriptorSet"), "The blur dispatch should bind the blur descriptor set.");
			const std::size_t gtaoBindPosition = vulkanSource.find("&gtaoDescriptorSet");
			const std::size_t blurWritePosition = vulkanSource.find("blurWrites[0].dstSet = blurDescriptorSet;");
			const std::size_t blurBindPosition = vulkanSource.find("&blurDescriptorSet");
			context.Expect(
				gtaoBindPosition != std::string::npos
					&& blurWritePosition != std::string::npos
					&& blurBindPosition != std::string::npos
					&& gtaoBindPosition < blurWritePosition
					&& blurWritePosition < blurBindPosition,
				"Blur descriptors may be updated after the GTAO bind only because they are a different descriptor set.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.HiZDescriptorPoolHasViewportIndependentCapacity", [](TestContext& context) {
			const std::string vulkanSource = ReadVulkanContextSource();

			// Multiple editor views are recorded before one queue submit. The fixed
			// mip stride keeps a differently-sized later view from rebuilding the
			// descriptor pool referenced by an earlier command buffer.
			context.Expect(ShaderContains(vulkanSource, "MAX_HIZ_DESCRIPTOR_MIP_LEVELS"), "Hi-Z descriptor allocation should use a viewport-independent mip capacity.");
			context.Expect(ShaderContains(vulkanSource, "* static_cast<std::size_t>(MAX_HIZ_DESCRIPTOR_MIP_LEVELS);"), "Hi-Z descriptor slices should use the fixed mip capacity as their stride.");
			context.Expect(!ShaderContains(vulkanSource, "* static_cast<std::size_t>(hiZ.mipLevels);"), "Hi-Z descriptor pool capacity must not change with one view's mip count.");
		});

		registry.Add("Renderer.VulkanValidation.RuntimeSettingSurvivesReleaseBuilds", [](TestContext& context) {
			const std::string rhiDefinitions = ReadRhiDefinitionsSource();
			const std::string vulkanHeader = ReadVulkanContextImplSource();
			const std::string vulkanSource = ReadVulkanContextSource();
			const std::string vulkanInit = ReadVulkanContextInitSource();
			const std::string renderSystem = ReadRenderSystemSource();
			const auto startupSource = RequiredContractSource("Engine/Renderer/RenderSystemGraphicsStartup.cpp");
			const auto startupPreparation = RequiredContractRegion(startupSource,
				"void RenderSystem::PrepareGraphicsStartupAtProtectedBoundary()", "void RenderSystem::InitializeConfiguredVulkan()");
			const auto configuredVulkan = RequiredContractRegion(startupSource,
				"void RenderSystem::InitializeConfiguredVulkan()", "void RenderSystem::FinalizeGraphicsStartupAtProtectedBoundary()");
			const std::string resourceManager = ReadResourceManagerSource();

			context.Expect(!ShaderContains(rhiDefinitions, "#ifdef NDEBUG"), "RHI validation defaults should not change only because the binary is a Release build.");
			context.Expect(!ShaderContains(vulkanHeader, "inline const bool enableValidationLayers"), "Vulkan validation should be requested by runtime settings, not a compile-mode constant.");
			context.Expect(ShaderContains(vulkanHeader, "bool validationLayersRequested = false;"), "The Vulkan backend should track the startup validation request explicitly.");
			context.Expect(ShaderContains(vulkanSource, "void VulkanContext::SetValidationLayersRequested(bool enabled)"), "RenderSystem needs a pre-instance hook for validation policy.");
			// Settings can now include a validated next-launch transaction. Follow
			// the actual protected startup chain instead of accepting the policy
			// setter anywhere in an unrelated function or concatenated source.
			const auto prepareCall = renderSystem.find("PrepareGraphicsStartupAtProtectedBoundary();");
			const auto nativeCall = renderSystem.find("InitializeConfiguredVulkan();");
			const auto validationCall = configuredVulkan.find("native->SetValidationLayersRequested(currentSettings.validationEnabled != 0);");
			const auto instanceCall = configuredVulkan.find("rhi->Initialize(WindowSystem::Instance());");
			context.Expect(prepareCall != std::string::npos && nativeCall != std::string::npos && prepareCall < nativeCall
				&& ShaderContains(startupPreparation, "currentSettings.validationEnabled = ResourceManager::Instance().IsRenderValidationEnabled() ? 1u : 0u;")
				&& ShaderContains(startupPreparation, "owner.authoredDefaults = currentSettings;")
				&& validationCall != std::string::npos && instanceCall != std::string::npos && validationCall < instanceCall,
				"Project/editor validation policy must enter protected startup settings and configure Vulkan before instance initialization in every compile mode.");
			context.Expect(ShaderContains(resourceManager, "ApplyRenderDiagnosticFlagsFromSettingsFile"), "Project sessions should read validation/debug flags before RenderSystem initializes Vulkan.");
			context.Expect(ShaderContains(resourceManager, "GetProjectRoot() / \"ProjectSettings\" / \"RenderSettings.json\""), "Project-level RenderSettings should remain available for runtime render profile startup flags.");
			context.Expect(ShaderContains(vulkanInit, "validationLayersEnabled = validationLayersRequested;"), "Instance creation should consume the runtime validation request.");
			context.Expect(ShaderContains(vulkanInit, "validation layers requested, but not available; continuing without validation layers."), "Missing Vulkan SDK validation layers should warn and continue booting.");
		});

		registry.Add("VirtualGeometry.Diagnostics.DetailedInventoryMergePreservesAnimatedFrameFacts", [](TestContext& context) {
			const auto renderSystem = RequiredContractRegion(RequiredContractSource("Engine/Renderer/Frame/RenderDiagnosticsPublication.cpp"),
				"void RenderSystem::EnrichFrameVirtualGeometryDiagnostics(", "void RenderSystem::PublishFrameDiagnostics(");

			context.Expect(
				ShaderContains(renderSystem,
					"target.animatedPageDemandCount =")
					&& ShaderContains(renderSystem,
						"selection.animatedPageDemandCount;"),
				"Detailed cooked-asset diagnostics must retain live animated page demands.");
			context.Expect(
				ShaderContains(renderSystem,
					"target.deformationCurrentBytes =")
					&& ShaderContains(renderSystem,
						"target.deformationHistoryBytes =")
					&& ShaderContains(renderSystem,
						"target.deformationBoundsBytes ="),
				"Detailed diagnostics must retain the live deformation working-set buckets.");
		});

		registry.Add("Renderer.VulkanPipelineCache.LookupUsesCompleteGenerationKey", [](TestContext& context) {
			const std::string vulkanContext = ReadVulkanContextSource();
			const std::string vulkanResources = ReadVulkanContextResourcesSource();
			context.Expect(
				ShaderContains(vulkanResources, "std::optional<PipelineKey> VulkanContext::Impl::BuildPipelineKey"),
				"Pipeline creation and lookup should share one complete key builder.");
			context.Expect(
				ShaderContains(vulkanContext,
					"impl->BuildPipelineKey(selection.collectionId, selection.materialFlags,")
					&& ShaderContains(vulkanContext,
						"selection.conventionalVisibilityIdentity, raster);"),
				"Prepared-resource fallback checks should use the generation-aware pipeline key and the matching identity-target variant.");
			context.Expect(ShaderContains(vulkanContext, "prepared.ensuredGeneration == generation")
				&& ShaderContains(vulkanContext, "if (exact == pass->second.end() || !exact->second.pipeline || !exact->second.layout) return false;")
				&& ShaderContains(vulkanContext, "if (currentReady && prepared.ensuredGeneration == generation"),
				"Only a complete current pipeline may suppress repeated preparation or sealing in a view.");
			// Recording consumes a frozen real pipeline rather than reacquiring a
			// newer shader publication that could replace already copied GPU handles.
			// Preparation and recording must also use the same per-draw shading rate.
			context.Expect(ShaderContains(vulkanContext, "key.shaderCollectionId == collection && key.materialFlags == flags && key.usesConventionalVisibilityIdentity == identity")
				&& ShaderContains(vulkanContext, "key.collectionGeneration > selectedGeneration")
				&& ShaderContains(vulkanContext, "const DrawResourcePreparationKey selection{TerraEngine::EMPTY_UUID, TerraEngine::EMPTY_UUID, collection, pass, flags, identity, shadingPolicy};")
				&& ShaderContains(vulkanContext, "prepared.pipeline = selected;")
				&& ShaderContains(vulkanContext, "shaderCollectionId, currentPass, materialFlags, pipelineUsesConventionalVisibilityIdentity, shadingPolicy};")
				&& ShaderContains(vulkanContext, "preparedFramePipelines.find(selection)"),
				"Draw-time pipeline resolution must use the frozen pipeline for the exact collection, material, pass, identity target and shading policy.");
			context.Expect(ShaderContains(vulkanResources, "key.collectionGeneration = collection.collectionGeneration;")
				&& ShaderContains(vulkanResources, "key.geometryAbiVersion = collection.geometryAbiVersion;")
				&& ShaderContains(vulkanResources, "key.geometryPolicy = static_cast<std::uint32_t>(collection.geometryPolicy);")
				&& ShaderContains(vulkanResources, "key.stagePublications.push_back({binding.stage, binding.shaderId, binding.publicationGeneration});"),
				"Frozen selection still requires complete collection, geometry contract and stage publication keys at pipeline creation.");
			context.Expect(
				!ShaderContains(vulkanContext, "PipelineKey pipeKey = {"),
				"Vulkan pipeline lookups must not silently zero generation and geometry-contract fields.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.TextureUploadsUseDedicatedImmediateCommands", [](TestContext& context) {
			const std::string vulkanImpl = ReadVulkanContextImplSource();
			const std::string vulkanInit = ReadVulkanContextInitSource();
			const std::string vulkanResources = ReadVulkanContextResourcesSource();

			context.Expect(ShaderContains(vulkanImpl, "VkCommandPool immediateCommandPool"), "Single-time texture/layout uploads should own a command pool separate from per-frame Scene/Game/UI pools.");
			context.Expect(ShaderContains(vulkanImpl, "std::mutex immediateCommandMutex"), "Immediate command submission should be serialized because VkQueue and VkCommandPool operations are externally synchronized.");
			context.Expect(ShaderContains(vulkanInit, "VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT"), "The immediate command pool should be marked transient/resettable for short upload command buffers.");
			context.Expect(ShaderContains(vulkanInit, "vkDestroyCommandPool(device, immediateCommandPool"), "The dedicated immediate command pool should be destroyed during Vulkan cleanup.");
			context.Expect(ShaderContains(vulkanResources, "allocInfo.commandPool = immediateCommandPool != VK_NULL_HANDLE ? immediateCommandPool : commandPools[currentFrame]"), "BeginSingleTimeCommands should allocate from the immediate pool instead of the current frame pool.");
			context.Expect(ShaderContains(vulkanResources, "vkCreateFence(device, &fenceInfo, nullptr, &immediateFence)"), "EndSingleTimeCommands should use a fence so command buffers are complete before they are freed.");
			context.Expect(ShaderContains(vulkanResources, "vkWaitForFences(device, 1, &immediateFence, VK_TRUE, UINT64_MAX)"), "Immediate command buffers must wait on their own submit fence before vkFreeCommandBuffers.");
			context.Expect(ShaderContains(vulkanResources, "bool VulkanContext::Impl::EndSingleTimeCommands"), "Immediate submits should return success so callers can stop after failed layout/copy work.");
			context.Expect(ShaderContains(vulkanResources, "const VkResult idleResult = WaitGraphicsQueueIdle();"), "Failed immediate submits should check through the synchronized queue boundary whether the queue proved idle before freeing the command buffer.");
			// Compare semantic token order instead of a newline/indentation byte pattern.
			// Source checkouts may use CRLF on Windows while preserving identical C++.
			const std::size_t idleCheck = vulkanResources.find("const VkResult idleResult = WaitGraphicsQueueIdle();");
			const std::size_t fenceDestroy = vulkanResources.find("vkDestroyFence(device, immediateFence, nullptr);", idleCheck);
			const std::size_t guardedFree = vulkanResources.find("if (idleResult == VK_SUCCESS)", fenceDestroy);
			context.Expect(idleCheck != std::string::npos && fenceDestroy != std::string::npos
				&& guardedFree != std::string::npos && idleCheck < fenceDestroy && fenceDestroy < guardedFree,
				"Temporary immediate fences must be destroyed even when command-buffer freeing remains gated by queue-idle success.");
			context.Expect(ShaderContains(vulkanResources, "uploadBarrier.subresourceRange.levelCount = residentMipCount"), "Texture upload should transition every resident mip in the same command buffer as the copy.");
			context.Expect(ShaderContains(vulkanResources, "vkCmdCopyBufferToImage(commandBuffer, stagingBuffer.buffer, vImage.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL"), "Texture upload should copy all resident mip regions after the in-buffer transfer transition.");
			context.Expect(ShaderContains(vulkanResources, "shaderReadBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL"), "Texture upload should transition resident mips to shader-read before publishing descriptors.");
			context.Expect(ShaderContains(vulkanResources, "if (!EndSingleTimeCommands(commandBuffer, \"texture upload\"))"), "Texture upload should not cache or publish an image whose labeled immediate command did not finish.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.EditorCommandPoolsResetOnlyAfterQueueIdle", [](TestContext& context) {
			const std::string vulkanSource = ReadVulkanContextSource();

			context.Expect(ShaderContains(vulkanSource, "editorCompletionTracker.RecordFenceCompletion"), "BeginFrame should publish frame-slot completion from the completed UI fence.");
			context.Expect(ShaderContains(vulkanSource,
				"const VkResult poolResetResult = vkResetCommandPool"),
				"BeginFrame must retain the completed primary-pool reset required by multi-view and dedicated-capture command buffers.");
			context.Expect(ShaderContains(vulkanSource,
				"correctness boundary for multi-view and dedicated-capture command buffers"),
				"The primary-pool lifetime rule should document why the reset follows the frame fence.");
			context.Expect(ShaderContains(vulkanSource,
				"const VkResult resetCommandResult = vkResetCommandBuffer(cmd, 0)"),
				"The individually reset primary command buffer must reject reset failures before recording begins.");
			context.Expect(!ShaderContains(vulkanSource,
				"for (VkCommandPool pool : framePools)"),
				"BeginFrame should not reset every retained worker pool unconditionally.");
			context.Expect(ShaderContains(vulkanSource,
				"frameUsage[poolIndex] == 0u")
				&& ShaderContains(vulkanSource,
					"Reset active worker command pools"),
				"BeginFrame should reclaim driver recording resources only for worker pools used by the completed frame slot.");
			context.Expect(ShaderContains(vulkanSource,
				"kVulkanDrawsPerRecordingWorker"),
				"Large draw lists should bound secondary-recording workers by useful command chunks instead of hardware-thread count alone.");
			context.Expect(ShaderContains(vulkanSource, "Do not reset or free the pool here: EndFrame may have just submitted"), "PresentEditor must preserve command buffers submitted earlier in the same frame.");
			context.Expect(ShaderContains(vulkanSource, "Skipping editor render recovery because the graphics queue did not prove idle"), "Editor render recovery should not recreate swapchain resources while submitted work may still reference them.");
			context.Expect(ShaderContains(vulkanSource, "fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT"), "Failed UI submits should restore a signaled frame fence after the pre-submit reset.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.NoSelectableHiZQualityTierWasIntroduced", [](TestContext& context) {
			const std::string taskShader = ReadDefaultTaskShader();
			const std::string compactionShader = ReadVirtualGeometryPacketCompactionShader();

			context.Expect(!taskShader.empty(), "The task shader should remain readable for Hi-Z preservation checks.");
			context.Expect(ShaderContains(taskShader, "LoadVirtualGeometryPacketRunSeed"), "Packet-buffer consumption should coexist with the existing task-shader Hi-Z path.");
			context.Expect(ShaderContains(taskShader, "no shader quality tiers are introduced while cluster batches are"), "The shader should document that packet batching keeps one accepted Hi-Z quality path.");
			context.Expect(ShaderContains(taskShader, "if (!culled && hiZPyramidAvailable")
				&& ShaderContains(taskShader, "&& rejectionProofAvailable")
				&& ShaderContains(taskShader, "&& !canonicalDeformationAvailable)"),
				"Task-shader Hi-Z must retain the current pyramid and rejection-proof gates while animated pages fail open until current per-meshlet projection geometry is published.");
			context.Expect(!ShaderContains(taskShader, "HiZQuality"), "Task shader should not expose a selectable Hi-Z quality tier.");
			context.Expect(!ShaderContains(taskShader, "hiZQuality"), "Task shader should not add a lower-case Hi-Z quality control.");
			context.Expect(!ShaderContains(taskShader, "VirtualGeometryHiZQuality"), "Task shader should not mirror a C++ Hi-Z quality enum.");
			context.Expect(!ShaderContains(taskShader, "kHiZQuality"), "Task shader should not branch on quality-tier constants.");
			context.Expect(!ShaderContains(compactionShader, "HiZQuality"), "Compaction shader should not introduce independent Hi-Z quality tiers either.");
			context.Expect(!ShaderContains(compactionShader, "qualityTier"), "Compaction shader should keep Hi-Z baseline metadata as a label, not a selectable tier.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.DefaultDrawsPushReflectedRangesForHiZ", [](TestContext& context) {
			const std::string vulkanSource = ReadVulkanContextSource();

			context.Expect(ShaderContains(vulkanSource, "bool PushDefaultMeshConstants"), "Vulkan draw submission should centralize default mesh push-constant emission.");
			context.Expect(ShaderContains(vulkanSource, "const VkPushConstantRange& range = pushConstantRanges[rangeIndex]"), "Default mesh submission should iterate the copied reflected push-constant ranges.");
			context.Expect(ShaderContains(vulkanSource, "range.stageFlags"), "Default mesh submission should preserve each reflected stage mask.");
			context.Expect(ShaderContains(vulkanSource, "pushBytes + range.offset"), "Default mesh submission should push the byte slice requested by each reflected range.");
			context.Expect(ShaderContains(vulkanSource, "draw.pushConstantRanges.data()")
				&& ShaderContains(vulkanSource, "draw.pushConstantRangeCount"),
				"Visible and shadow draws should consume retained reflected ranges so cache refreshes cannot invalidate recording inputs.");
			context.Expect(!ShaderContains(vulkanSource, "vkCmdPushConstants(secondary, draw.pipeline->layout, draw.pipeline->defaultPushConstantStages, 0, sizeof(PushConstants)"), "Visible draws must not return to a single all-stage full-struct push; stale fragment ranges can make that skip task-stage Hi-Z constants.");
			context.Expect(!ShaderContains(vulkanSource, "vkCmdPushConstants(cmd, draw.pipeline->layout, draw.pipeline->defaultPushConstantStages, 0, sizeof(PushConstants)"), "Shadow draws must not return to the stale defaultPushConstantStages full-struct path.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.EditorPresentDrainsSubmittedRenderSemaphoreOnRecovery", [](TestContext& context) {
			const std::string vulkanSource = ReadVulkanContextSource();

			context.Expect(ShaderContains(vulkanSource, "consumeOutstandingSemaphores"), "Editor present recovery should keep one helper that consumes acquire and offscreen semaphore obligations.");
			context.Expect(ShaderContains(vulkanSource, "drain.waitSemaphoreCount = waitCount"), "The recovery submit must wait on every outstanding binary semaphore before reuse.");
			context.Expect(ShaderContains(vulkanSource, "drain.commandBufferCount") == false, "The recovery path should remain a wait-only submit instead of recording throwaway rendering work.");
			context.Expect(ShaderContains(vulkanSource, "consumeOutstandingSemaphores(false)"), "Resize and out-of-date recovery should drain submitted offscreen work.");
			context.Expect(ShaderContains(vulkanSource, "consumeOutstandingSemaphores(true)"), "Post-acquire failures should consume both acquire and offscreen obligations.");
			context.Expect(ShaderContains(vulkanSource, "BeginFrame failed to drain stranded editor render semaphore"), "BeginFrame should not clear a stranded editor render submission without consuming its binary semaphore.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.GlobalHiZDescriptorsPublishValidViewWhenPeerMissing", [](TestContext& context) {
			const std::string vulkanResourcesSource = ReadVulkanContextResourcesSource();

			// Check descriptor ownership behavior instead of obsolete local variable
			// names. A cold peer must remain valid without borrowing another view's
			// depth content or authorizing occlusion against unfinished history.
			const Renderer::HiZDescriptorOwnerProof white{true, true, true, true, false};
			std::array<Renderer::HiZDescriptorOwnerProof, 2> histories{};
			histories[0] = {true, true, true, true, true};
			const auto plan = Renderer::BuildHiZDescriptorPlan(true, histories, white);
			context.Expect(plan.valid && plan.imageWrites == 2, "A missing peer must not leave either sampled-image descriptor unwritten.");
			context.Expect(plan.imageOwners[0] == 0 && plan.imageOwners[1] == -1, "The completed view keeps its own depth; the cold peer uses the real white fallback.");
			context.Expect(plan.samplerOwner == 0 && !histories[1].completedHistory, "A valid owned sampler must not manufacture completed peer history.");
			context.Expect(ShaderContains(vulkanResourcesSource, "VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT, // 11: Hi-Z sampler"), "The global Hi-Z sampler binding should be update-after-bind so descriptor republish cannot invalidate already-recorded Scene/Game command buffers.");
			context.Expect(ShaderContains(vulkanResourcesSource, "VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT, // 8: Point-shadow sampler"), "The point-shadow sampler binding should be update-after-bind because shadow resource rebuilds can republish it between editor views.");
			context.Expect(!ShaderContains(vulkanResourcesSource, "if (hiZ.fullView == VK_NULL_HANDLE || hiZ.sampler == VK_NULL_HANDLE) return;"), "Global Hi-Z descriptor publication must not return early just because one editor view is missing.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.SkinningDescriptorAlwaysOwnsAValidPayload", [](TestContext& context) {
			const std::string vulkanResourcesSource = ReadVulkanContextResourcesSource();

			// Vulkan validates statically used descriptors independently of the
			// runtime deformation branch. These source contracts keep every
			// reflected binding 6 valid and preserve real deformable owner data.
			context.Expect(ShaderContains(vulkanResourcesSource, "const bool usePageLocalVirtualGeometry = false;"), "Conservative shadow fallback must retain full owner buffers, including deformable skinning payloads.");
			context.Expect(ShaderContains(vulkanResourcesSource, "cpuMesh->meshletSkinningData.data(), skinningDataSize"), "Deformable owner uploads must copy the actual complete skinning payload.");
			context.Expect(ShaderContains(vulkanResourcesSource, "createPlaceholderStorageBuffer(kTemfSkinningStrideBytes, \"Virtual Geometry Owner Placeholder Skinning Buffer\")"), "Page-local static meshes should own an explicit zero skinning record.");
			context.Expect(ShaderContains(vulkanResourcesSource, "createPlaceholderStorageBuffer(kTemfSkinningStrideBytes, \"Static Mesh Skinning Fallback Buffer\")"), "Owning static meshes should own the same stride-correct zero skinning record.");
			context.Expect(ShaderContains(vulkanResourcesSource, "if (HasStorageBinding(6) && mesh.meshSkinningBuffer.buffer == VK_NULL_HANDLE)"), "Descriptor creation should fail closed if the required skinning owner could not be created.");
			context.Expect(ShaderContains(vulkanResourcesSource, "if (HasStorageBinding(6))"), "Reflected skinning binding 6 should always be written, including for static meshes.");
			context.Expect(!ShaderContains(vulkanResourcesSource, "if (hasSkinning && HasStorageBinding(6))"), "Descriptor publication must not silently skip a statically used skinning binding.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.ByteAddressPayloadsOwnCompleteFinalWords", [](TestContext& context) {
			const std::string vulkanResourcesSource = ReadVulkanContextResourcesSource();

			// A u16 remap or u8 primitive may end midway through the 32-bit word
			// fetched by ByteAddressBuffer.Load. GPU-assisted validation requires
			// the descriptor range to include that complete final word.
			context.Expect(ShaderContains(vulkanResourcesSource,
				"const auto AlignByteAddressRange = [](VkDeviceSize byteCount)"),
				"Vulkan mesh uploads should centralize four-byte ByteAddressBuffer padding.");
			context.Expect(ShaderContains(vulkanResourcesSource,
				"CreateBuffer(vertexRemapUploadSize"),
				"16-bit vertex-remap storage should allocate its padded descriptor range.");
			context.Expect(ShaderContains(vulkanResourcesSource,
				"CreateBuffer(primitiveIndexUploadSize"),
				"8-bit primitive storage should allocate its padded descriptor range.");
			// The shared copy loop uses each staging allocation's padded size. Keep
			// both pairings and successful whole-range initialization explicit.
			std::string compactSource;
			for (const char value : vulkanResourcesSource) {
				if (value != ' ' && value != '\t' && value != '\r' && value != '\n') compactSource += value;
			}
			context.Expect(ShaderContains(vulkanResourcesSource, "mappedUploadsReady &= ClearMappedBuffer(allocator, stagingVertexRemap)")
				&& ShaderContains(vulkanResourcesSource, "mappedUploadsReady &= ClearMappedBuffer(allocator, stagingIndex)"),
				"Both padded streams must reject uploads when complete-range initialization fails.");
			context.Expect(ShaderContains(compactSource, "stages[]={&stagingPackedVertex,&stagingVertexRemap,&stagingSkinning,&stagingMorphDeltas,&stagingDecodeInfo,&stagingIndex,&stagingMeshletTable,&stagingMeshletSection,&stagingMeshletBounds}")
				&& ShaderContains(compactSource, "destinations[]={&vMesh.meshShaderVertexBuffer,&vMesh.meshletVertexRemapBuffer,&vMesh.meshSkinningBuffer,&vMesh.meshMorphDeltaBuffer,&vMesh.meshDecodeInfoBuffer,&vMesh.indexBuffer,&vMesh.meshletBuffer,&vMesh.meshletSectionBuffer,&vMesh.meshletBoundsBuffer}"),
				"The upload table must pair remap and primitive staging allocations with their owning destinations.");
			context.Expect(ShaderContains(vulkanResourcesSource,
				"CopyBuffer(stages[index]->buffer, destinations[index]->buffer, stages[index]->size)"),
				"The shared upload must copy each complete padded staging allocation.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.TerrainLayerBlendAppliesComponentTintOnce", [](TestContext& context) {
			const std::string vulkanResourcesSource = ReadVulkanContextResourcesSource();
			const std::string fragmentShader = ReadDefaultFragmentShader();

			context.Expect(ShaderContains(vulkanResourcesSource,
				"data.BaseColorFactor = glm::vec4(1.0F);"),
				"Terrain runtime layers include the component tint, so the generated material factor must be neutral during shading.");
			context.Expect(ShaderContains(fragmentShader, "TerrainDiagnosticPattern")
				&& ShaderContains(fragmentShader, "layerFactor.a < 0.0f")
				&& !ShaderContains(fragmentShader, "float4(1.0f, 0.0f, 1.0f, 1.0f)"),
				"Unavailable terrain layers must use an unmistakable checker diagnostic rather than an ambiguous legitimate magenta color.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.CanonicalGraphicsBridgeIndexesEveryOwnerGroup", [](TestContext& context) {
			const std::string vulkanSource = ReadVulkanContextSource();

			// One frame-owned bridge contains a header for every owner/mesh pair.
			// Draws must select their matched group instead of silently falling
			// back to bind pose whenever more than one animator is visible.
			context.Expect(
				ShaderContains(vulkanSource, "push.textureIndex = canonicalGroup.value();"),
				"Canonical deformation draws should publish the matched owner-group index.");
			context.Expect(
				ShaderContains(vulkanSource, "canonicalGraphicsAvailable"),
				"Canonical page deformation should select a task-stage pipeline that initializes packet payload identity.");
			context.Expect(
				!ShaderContains(vulkanSource, "deformationResources.graphicsGroups.size() == 1u"),
				"Canonical deformation should remain available to multi-owner frames.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.HiZPyramidTracksEditorRenderTargetSize", [](TestContext& context) {
			const std::string vulkanSource = ReadVulkanContextSource();
			const std::string vulkanImplSource = ReadVulkanContextImplSource();
			const std::string vulkanResourcesSource = ReadVulkanContextResourcesSource();

			context.Expect(!ShaderContains(vulkanSource, "EnsureCurrentFrameHiZMatchesRenderTarget"), "RenderFrame must not recreate Hi-Z resources after a view command buffer may have bound the global descriptor set.");
			context.Expect(ShaderContains(vulkanSource, "impl->desiredHiZExtentByView[hiZViewIndex] = glm::uvec2(hiZTargetWidth, hiZTargetHeight);"), "RenderFrame should record the actual Scene/Game render target size without destroying Vulkan objects mid-frame.");
			context.Expect(ShaderContains(vulkanImplSource, "std::array<glm::uvec2, kHiZViewCount> desiredHiZExtentByView{}"), "Per-view desired Hi-Z sizes should live with the backend state so BeginFrame can consume them at a fence-safe boundary.");
			context.Expect(ShaderContains(vulkanSource, "doing this inside"), "The fence-safe resize path should document why RenderFrame is not allowed to rebuild the sampler-backed Hi-Z resources.");
			context.Expect(ShaderContains(vulkanSource, "if (!impl->UpdateGlobalHiZ(impl->currentFrame))"), "Fence-safe Hi-Z publication must stop the frame if native descriptor owners are unavailable.");
			context.Expect(ShaderContains(vulkanSource, "currentFrameHiZ.width == hiZTargetWidth"), "Hi-Z readiness should compare against the current render target width, not just the swapchain width.");
			context.Expect(ShaderContains(vulkanSource, "currentFrameHiZ.height == hiZTargetHeight"), "Hi-Z readiness should compare against the current render target height, not just the swapchain height.");
			context.Expect(ShaderContains(vulkanSource, "hiZ.Create(impl->device, impl->allocator, desiredExtent.x, desiredExtent.y"), "Recreated Hi-Z pyramids should use the queued view render area extent.");
			context.Expect(ShaderContains(vulkanSource, "const VkImageLayout hiZOldLayout = hiZHasPriorRecordedLayout"), "Freshly resized Hi-Z pyramids should transition from UNDEFINED inside their first normal generation pass.");
			context.Expect(ShaderContains(vulkanImplSource, "void ConfirmHiZWritesSubmitted(uint32_t frameIndex)"), "Fresh Hi-Z images should not become readable until their generation command buffer is submitted.");
			context.Expect(ShaderContains(vulkanSource, "impl->readableHiZHistoryByViewFrame[hiZViewIndex][impl->currentFrame] = impl->CurrentHiZ(hiZViewIndex).history;"), "Readable Hi-Z history should be refreshed after resize before the validation gate is evaluated.");
			context.Expect(ShaderContains(vulkanResourcesSource, "const auto hasReadableCompletedHiZ"), "Completed stats should verify the readable Hi-Z resource, not only a raw image handle.");
			context.Expect(ShaderContains(vulkanResourcesSource, "hiZ.width == stats.renderSize.x && hiZ.height == stats.renderSize.y"), "Completed stats should mark Hi-Z active only when the backend pyramid matches the completed view size.");
			// Match qualified names independently of return types, and reject either
			// missing delimiter so the scan cannot silently include the rest of a file.
			const std::size_t updateGlobalHiZStart = vulkanResourcesSource.find("VulkanContext::Impl::UpdateGlobalHiZ(");
			const std::size_t descriptorIdleStart = vulkanResourcesSource.find("VulkanContext::Impl::WaitForDescriptorMutationIdle(");
			context.Expect(updateGlobalHiZStart != std::string::npos && descriptorIdleStart != std::string::npos && descriptorIdleStart > updateGlobalHiZStart, "The Hi-Z descriptor publisher should remain independently inspectable from the general descriptor-mutation synchronization path.");
			if (updateGlobalHiZStart != std::string::npos && descriptorIdleStart != std::string::npos && descriptorIdleStart > updateGlobalHiZStart) {
				const std::string updateGlobalHiZBody = vulkanResourcesSource.substr(updateGlobalHiZStart, descriptorIdleStart - updateGlobalHiZStart);
				context.Expect(!ShaderContains(updateGlobalHiZBody, "WaitForDescriptorMutationIdle();"), "Fence-safe per-frame Hi-Z descriptor publication must not wait for unrelated graphics-queue work.");
			}
		});

		registry.Add("VirtualGeometry.ShaderLayout.FrameCullingDataCarriesHiZAvailabilityGate", [](TestContext& context) {
			context.ExpectEqual(offsetof(FrameCullingDataGPU, renderSettings1) + sizeof(glm::uvec4), offsetof(FrameCullingDataGPU, renderSettings2), "renderSettings2 should remain directly after renderSettings1 for the task shader payload.");
			context.ExpectEqual(sizeof(static_cast<FrameCullingDataGPU*>(nullptr)->renderSettings2), sizeof(glm::vec4), "renderSettings2 should remain a float4 so .w can gate Hi-Z without changing the shader layout.");
			context.Expect(offsetof(FrameCullingDataGPU, renderSettings2) < offsetof(FrameCullingDataGPU, globalTaskCullingEnabled), "The Hi-Z availability gate must remain in frame data before task-culling feature flags.");
			context.ExpectEqual(static_cast<std::size_t>(336u), sizeof(FrameCullingDataGPU), "Adding Hi-Z validation state should not change the task-shader frame-culling upload size.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.HiZUsesBoundedRectSampleBudget", [](TestContext& context) {
			const std::string shader = ReadDefaultTaskShader();
			context.Expect(!shader.empty(), "The default task shader should be readable for Hi-Z sampler contract validation.");
			context.Expect(ShaderContains(shader, "static const uint kMaxHiZRectAxisSamples = 2u;"), "The Hi-Z rectangle sampler should cap each axis at two coarse-mip texels.");
			context.Expect(ShaderContains(shader, "static const uint kMaxHiZRectTexelSamples = 4u;"), "The Hi-Z occlusion proof should issue no more than four texture loads per meshlet.");
			context.Expect(ShaderContains(shader, "const float requestedMip = ceil(log2(max(rectExtentPixels, 1.0f)));"), "The shader should choose a conservative coarse mip directly from projected size instead of scanning and sampling a large rectangle.");
			context.Expect(ShaderContains(shader, "Floating-point edge rounding can very occasionally span an extra"), "Unexpected coarse-mip coverage should fail open instead of exceeding the hard sample budget.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.TaskShaderAggregatesCountersPerTaskGroup", [](TestContext& context) {
			const std::string shader = ReadDefaultTaskShader();
			context.Expect(!shader.empty(), "The default task shader should be readable for counter aggregation contract validation.");
			context.Expect(ShaderContains(shader, "MeshletCullingCounters localCounters = MakeEmptyMeshletCullingCounters();"), "Task groups should accumulate meshlet counters locally before touching the global counter buffer.");
			context.Expect(ShaderContains(shader, "FlushMeshletCullingCounters(statsIndex, localCounters);"), "Task groups should flush one aggregated counter packet before dispatching mesh work.");
			context.Expect(!ShaderContains(shader, "InterlockedAdd(meshletCounters[statsIndex].meshletsTotal, 1u"), "Per-meshlet total-count atomics should stay removed from the hot loop.");
			context.Expect(!ShaderContains(shader, "InterlockedAdd(meshletCounters[statsIndex].meshletsDispatched, 1u"), "Per-meshlet dispatch-count atomics should stay removed from the hot loop.");
			context.Expect(!ShaderContains(shader, "InterlockedAdd(meshletCounters[statsIndex].hiZTests, 1u"), "Per-meshlet Hi-Z-test atomics should stay removed from the hot loop.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.ParallelTaskPayloadPreservesOrderAndValidPrefix", [](TestContext& context) {
			const std::string shader = ReadDefaultTaskShader();
			context.Expect(ShaderContains(shader, "[numthreads(kTaskBatchSize, 1, 1)]")
				&& ShaderContains(shader, "firstbitlow(~gTaskValidMask)")
				&& ShaderContains(shader, "gTaskVisibleMask & validPrefix")
				&& ShaderContains(shader, "countbits(visibleMask & (laneBit - 1u))"),
				"Task groups must keep the original valid prefix and compact surviving lanes in input order.");

			struct TaskMasks
			{
				std::uint32_t valid;
				std::uint32_t visible;
			};
			constexpr std::array masks{
				TaskMasks{0u, 0u},
				TaskMasks{0xffffffffu, 0xffffffffu},
				TaskMasks{0xffffffffu, 0u},
				TaskMasks{0xffffffffu, 0x80010001u},
				TaskMasks{0x00000007u, 0x00000005u},
				TaskMasks{0xfff7ffffu, 0xffffffffu}
			};
			for (const TaskMasks mask : masks)
			{
				// The old serial scan stops at the first missing lane, even
				// if a later packet is valid. Visibility may have any pattern.
				std::array<std::uint32_t, 32> serial{};
				std::uint32_t serialCount = 0u;
				for (std::uint32_t lane = 0u; lane < serial.size(); ++lane)
				{
					const std::uint32_t bit = 1u << lane;
					if ((mask.valid & bit) == 0u) break;
					if ((mask.visible & bit) != 0u) serial[serialCount++] = lane;
				}

				const auto firstInvalid = std::countr_one(mask.valid);
				const std::uint32_t prefix = firstInvalid < 32 ? (1u << firstInvalid) - 1u : 0xffffffffu;
				const std::uint32_t visible = mask.visible & prefix;
				std::array<std::uint32_t, 32> parallel{};
				// Visit lanes in reverse to check that compaction never depends
				// on the order in which workers claim their output slots.
				for (std::uint32_t lane = static_cast<std::uint32_t>(parallel.size()); lane-- > 0u;)
				{
					const std::uint32_t bit = 1u << lane;
					if ((visible & bit) != 0u)
					{
						parallel[std::popcount(visible & (bit - 1u))] = lane;
					}
				}
				context.ExpectEqual(serialCount, static_cast<std::uint32_t>(std::popcount(visible)),
					"Parallel compaction must dispatch the same number of meshlets.");
				context.Expect(serial == parallel,
					"Parallel compaction must emit the same ordered meshlet payload as the serial scan.");
			}
		});

		registry.Add("VirtualGeometry.ShaderLayout.HiZProjectsActualMeshletVertices", [](TestContext& context) {
			const std::string shader = ReadDefaultTaskShader();
			context.Expect(!shader.empty(), "The default task shader should be readable for vertex-projected Hi-Z contract validation.");
			context.Expect(ShaderContains(shader, "[[vk::binding(0, 1)]] ByteAddressBuffer meshletVertexBytes;"), "The task shader should read packed meshlet vertices when building Hi-Z rectangles.");
			context.Expect(ShaderContains(shader, "[[vk::binding(1, 1)]] ByteAddressBuffer primitiveIndices;"), "The task shader should read primitive indices for triangle coverage votes.");
			context.Expect(ShaderContains(shader, "[[vk::binding(2, 1)]] StructuredBuffer<MeshletRecord> meshletRecords;"), "The task shader should read meshlet records for per-meshlet vertex ranges.");
			context.Expect(ShaderContains(shader, "[[vk::binding(3, 1)]] ByteAddressBuffer meshletVertexRemap;"), "The task shader should read the remap table so Hi-Z tests use the same decoded vertices as mesh emission.");
			context.Expect(ShaderContains(shader, "TryProjectMeshletVertex"), "Hi-Z culling should share one decoded vertex projection helper between rectangle and point-coverage tests.");
			context.Expect(ShaderContains(shader, "TryBuildProjectedMeshletRect"), "Hi-Z culling should build a projected rectangle from actual meshlet vertices instead of only from the bounds sphere.");
			context.Expect(ShaderContains(shader, "IsMeshletVertexCoverageOccluded"), "Small projected meshlets should have an all-vertex Hi-Z fallback when their rectangle contains unrelated background texels.");
			context.Expect(ShaderContains(shader, "static const uint kMaxCoverageTriangleSamples = 64u;"), "Triangle coverage votes should keep a bounded loop count for task-shader culling.");
			context.Expect(ShaderContains(shader, "static const float kMaxTriangleCoverageRectExtentPixels = 512.0f;"), "Triangle coverage votes should stay bounded to medium projected meshlets.");
			context.Expect(ShaderContains(shader, "static const float kMaxRectCoverageRectExtentPixels = 320.0f;"), "Coarse rectangle coverage votes should stay bounded to modest projected meshlets.");
			context.Expect(ShaderContains(shader, "static const float kMaxCenterCoverageRectExtentPixels = 128.0f;"), "Center-tap fallback should stay limited to small projected meshlets.");
			context.Expect(ShaderContains(shader, "const float2 uvPadding = 8.0f / viewportSize;"), "Hi-Z should pad projected meshlet rectangles enough that wall-edge silhouettes fail open.");
			context.Expect(ShaderContains(shader, "static const uint kRequiredRectCoverageSamples = kRectCoverageSampleCount;"), "Coarse rectangle coverage should require every coarse sample to be hidden before culling.");
			context.Expect(ShaderContains(shader, "Coverage-vote fallbacks are intentionally diagnostic-only for now."), "Hi-Z coverage-vote fallbacks should fail open until they have a stronger silhouette-safe proof.");
			context.Expect(!ShaderContains(shader, "if (IsMeshletRectCoverageMostlyOccluded"), "Coarse rectangle votes should not actively cull wall-edge silhouettes.");
			context.Expect(!ShaderContains(shader, "if (IsMeshletTriangleCoverageOccluded"), "Triangle centroid votes should not actively cull wall-edge silhouettes.");
			context.Expect(!ShaderContains(shader, "if (IsMeshletVertexCoverageOccluded"), "Vertex votes should not actively cull wall-edge silhouettes.");
			context.Expect(!ShaderContains(shader, "IsSmallMeshletCenterOccluded(hiZViewIndex"), "A single center tap should not cull visible wall-edge silhouettes.");
			context.Expect(ShaderContains(shader, "const uint requiredOccludedVertices = vertexCount;"), "Vertex fallback should require every projected vertex to be hidden before culling.");
			context.Expect(ShaderContains(shader, "const uint requiredOccludedTriangles = sampledTriangleCount;"), "Triangle centroid sampling should require every sampled triangle to be hidden before culling.");
			context.Expect(ShaderContains(shader, "static const float kMaxVertexCoverageRectExtentPixels = 160.0f;"), "The all-vertex fallback should stay limited to modest projected meshlets to avoid silhouette popping.");
			context.Expect(!ShaderContains(shader, "TryGetHiZProjectionScale"), "The old sphere-projection scale path should stay removed from task-shader Hi-Z culling.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.HiZProjectedBoundsContractIsConservative", [](TestContext& context) {
			VulkanHiZProjectedBoundsInput valid{};
			valid.pyramidReady = true;
			valid.clipW = 4.0f;
			valid.uvCenter = glm::vec2(0.5f, 0.5f);
			valid.uvRadius = glm::vec2(0.04f, 0.04f);
			valid.viewportSize = glm::uvec2(1280u, 720u);
			const VulkanHiZProjectedBoundsResult validResult = ValidateVulkanHiZProjectedBounds(valid);
			context.Expect(validResult.sampleAllowed, "The CPU contract should agree with the task shader that fully contained projected bounds may sample Hi-Z.");

			VulkanHiZProjectedBoundsInput edge = valid;
			edge.uvCenter = glm::vec2(0.01f, 0.5f);
			edge.uvRadius = glm::vec2(0.04f, 0.04f);
			const VulkanHiZProjectedBoundsResult edgeResult = ValidateVulkanHiZProjectedBounds(edge);
			context.Expect(!edgeResult.sampleAllowed, "Projected bounds that cross the view edge should fail open before task-shader Hi-Z sampling.");
			context.Expect(edgeResult.failOpen, "Rejected projected bounds should be visible fallback, not hidden geometry.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.UserFacingVisualizerModesMatchFragmentShaderConstants", [](TestContext& context) {
			const std::string shader = ReadDefaultFragmentShader();
			context.Expect(!shader.empty(), "The default fragment shader should be readable for visualizer contract validation.");

			struct ModeConstant
			{
				VirtualGeometryDebugVisualizationMode mode = VirtualGeometryDebugVisualizationMode::None;
				const char* constantName = "";
				const char* expectedValue = "";
			};

			const std::array<ModeConstant, 8u> constants = {
				ModeConstant{ VirtualGeometryDebugVisualizationMode::LOD, "kVirtualGeometryDebugModeLOD", "1u" },
				ModeConstant{ VirtualGeometryDebugVisualizationMode::MeshletId, "kVirtualGeometryDebugModeMeshletId", "2u" },
				ModeConstant{ VirtualGeometryDebugVisualizationMode::Bounds, "kVirtualGeometryDebugModeBounds", "3u" },
				ModeConstant{ VirtualGeometryDebugVisualizationMode::Culling, "kVirtualGeometryDebugModeCulling", "4u" },
				ModeConstant{ VirtualGeometryDebugVisualizationMode::HiZ, "kVirtualGeometryDebugModeHiZ", "5u" },
				ModeConstant{ VirtualGeometryDebugVisualizationMode::Residency, "kVirtualGeometryDebugModeResidency", "6u" },
				ModeConstant{ VirtualGeometryDebugVisualizationMode::Error, "kVirtualGeometryDebugModeError", "7u" },
				ModeConstant{ VirtualGeometryDebugVisualizationMode::Cluster, "kVirtualGeometryDebugModeCluster", "8u" }
			};

			for (const ModeConstant& constant : constants)
			{
				const std::string declaration =
					std::string("static const uint ") + constant.constantName + " = " + constant.expectedValue + ";";
				const std::string branch =
					std::string("if (debugMode == ") + constant.constantName + ")";
				context.Expect(ShaderContains(shader, declaration), "Each exposed virtual geometry visualizer mode should keep its numeric HLSL constant aligned with the C++ enum.");
				context.Expect(ShaderContains(shader, branch), "Each exposed virtual geometry visualizer mode should have a fragment shader branch.");
				context.Expect(IsVirtualGeometryDebugVisualizationModeExposed(constant.mode), "The shader contract table should only list public editor-facing modes.");
			}

			context.Expect(!ShaderContains(shader, "kVirtualGeometryDebugModeBoundaries"), "Removed internal visualizer modes should not leave public shader constants behind.");
			context.Expect(!ShaderContains(shader, "kVirtualGeometryDebugModeScale"), "Removed internal visualizer modes should not leave public shader constants behind.");
			context.Expect(!ShaderContains(shader, "kVirtualGeometryDebugModeFallback"), "Removed internal visualizer modes should not leave public shader constants behind.");
		});

		registry.Add("VirtualGeometry.ShaderLayout.FalseColorBranchesMatchPublishedLegend", [](TestContext& context) {
			const std::string shader = ReadDefaultFragmentShader();
			context.Expect(ShaderContains(shader, "BuildVirtualGeometryHashColor(selectedLod + 17u)"), "LOD mode should use a stable false color from the selected detail level.");
			context.Expect(ShaderContains(shader, "BuildVirtualGeometryHashColor(input.meshletIndex + 31u)"), "Meshlet Id mode should use a stable false color from the rendered meshlet id.");
			context.Expect(ShaderContains(shader, "lerp(float3(0.05f, 0.25f, 1.0f), float3(1.0f, 0.9f, 0.05f), radiusBand)"), "Bounds mode should keep the blue-to-yellow size ramp documented in the legend.");
			context.Expect(ShaderContains(shader, "return hiZTrusted ? float3(0.05f, 0.8f, 1.0f) : float3(0.1f, 0.85f, 0.25f);"), "Culling mode should distinguish drawn meshlets with and without trusted Hi-Z.");
			context.Expect(ShaderContains(shader, "return hiZTrusted ? float3(0.05f, 0.8f, 1.0f) : float3(0.35f, 0.35f, 0.35f);"), "Hi-Z mode should keep cyan active and gray missing-pyramid states.");
			context.Expect(ShaderContains(shader, "missingPageCount > 0u ? float3(1.0f, 0.55f, 0.05f) : float3(0.0f, 0.75f, 0.45f)"), "Residency mode should keep orange requested/missing and green resident states.");
			context.Expect(ShaderContains(shader, "missingPageCount > 0u ? float3(1.0f, 0.55f, 0.05f) : float3(0.2f, 0.9f, 0.9f)"), "Error mode should keep orange missing-page pressure and cyan clean state.");
			context.Expect(ShaderContains(shader, "BuildVirtualGeometryHashColor(clusterSeed + 73u)"), "Cluster mode should use a stable false color from selected cluster identity.");
		});
	}
}
