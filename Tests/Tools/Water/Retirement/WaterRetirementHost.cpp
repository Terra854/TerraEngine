// Standalone installed Testing host. All Water geometry is authored explicitly
// here and checked by the production kernel/sealer; GPU receipts are never made up.
#include "WaterRetirementMirror.h"
#include "Water/WaterBoundary.h"
#include "Renderer/Frame/WaterVisibilityIdentity.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsTypes.h"
#include "Resource/ResourceManager.h"
#include "ThreadPool/ThreadPool.h"
#include "Window/WindowSystem.h"
#include "Window/GLFW/GlfwWindowBackend.h"
#include "Core/Logger/Logger.h"
#include "Utilities/UUID.h"
#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_vulkan.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace
{
	using namespace TerraEngine;
	using namespace TerraEngine::Renderer;
	using namespace TerraEngine::Renderer::GraphicsSettings;
	using namespace TerraEngine::TestSupport::WaterRetirement;
	using Json = nlohmann::json;
	std::atomic<unsigned> backendErrors{0}, validationErrors{0};
	void Need(bool value, const std::string& message)
	{
		if (!value) throw std::runtime_error(message);
	}
	template<class T> std::string Handle(T value)
	{
		return std::to_string(reinterpret_cast<std::uintptr_t>(value));
	}
	struct Session
	{
		VulkanContext context;
		bool initialized = false, imgui = false, closed = false;
		void Initialize(WindowSystem& window)
		{
			context.SetValidationLayersRequested(true);
			context.Initialize(window);
			initialized = true;
			const auto facts = context.GetEmptyFrameValidationReceipt();
			Need(facts.initialized && facts.validationActuallyEnabled, "Actual Vulkan and validation layers are required.");
			context.EnableEditorMode();
			VulkanContext::EditorHandles handles;
			context.GetEditorHandles(handles);
			IMGUI_CHECKVERSION();
			ImGui::CreateContext();
			ImGui::GetIO().IniFilename = nullptr;
			Need(ImGui_ImplGlfw_InitForVulkan(static_cast<GLFWwindow*>(window.GetNativeHandle()), true), "Real ImGui GLFW startup failed.");
			std::pair<PFN_vkGetInstanceProcAddr, VkInstance> loader{
				reinterpret_cast<PFN_vkGetInstanceProcAddr>(handles.vkGetInstanceProcAddr), reinterpret_cast<VkInstance>(handles.instance)};
			Need(ImGui_ImplVulkan_LoadFunctions(VK_API_VERSION_1_3, [](const char* name, void* data)
			{
				const auto& functions = *static_cast<decltype(loader)*>(data);
				return functions.first(functions.second, name);
			}, &loader), "Real ImGui Vulkan function loading failed.");
			ImGui_ImplVulkan_InitInfo info{};
			info.Instance = reinterpret_cast<VkInstance>(handles.instance);
			info.PhysicalDevice = reinterpret_cast<VkPhysicalDevice>(handles.physicalDevice);
			info.Device = reinterpret_cast<VkDevice>(handles.device);
			info.Queue = reinterpret_cast<VkQueue>(handles.queue);
			info.QueueFamily = handles.queueFamily;
			info.DescriptorPool = reinterpret_cast<VkDescriptorPool>(handles.descriptorPool);
			info.MinImageCount = handles.minImageCount;
			info.ImageCount = handles.imageCount;
			info.PipelineInfoMain.RenderPass = reinterpret_cast<VkRenderPass>(handles.renderPass);
			info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
			info.CheckVkResultFn = [](VkResult result) { if (result < 0) ++backendErrors; };
			Need(ImGui_ImplVulkan_Init(&info), "Real ImGui Vulkan backend initialization failed.");
			imgui = true;
		}
		void Close()
		{
			if (closed || !initialized) return;
			const auto gate = context.GetReadbackLifetimeValidationSnapshot();
			if (gate.gateCreated > gate.gateDestroyed && !gate.hostReleased)
				Need(context.ReleaseReadbackLifetimeGate(), "Cannot idle a queue with an unreleased native transfer gate.");
			context.WaitIdle();
			if (imgui)
			{
				ImGui_ImplVulkan_Shutdown();
				ImGui_ImplGlfw_Shutdown();
				ImGui::DestroyContext();
				imgui = false;
			}
			context.Shutdown();
			Need(context.IsShutdownComplete(), "Native context teardown did not complete.");
			closed = true;
		}
		~Session()
		{
			try { Close(); }
			catch (...) { std::fputs("Water retirement orderly cleanup failed.\n", stderr); }
		}
	};
	std::shared_ptr<const Water::WaterSurfaceState> Shape()
	{
		Water::WaterBoundaryInput authored;
		authored.poolSizeMetres = {4.0, 3.0};
		const auto prepared = Water::PrepareWaterBoundary(authored, {});
		Need(prepared.Succeeded(), "The actual authored rectangle failed production boundary preparation.");
		auto body = std::make_shared<Water::WaterPreparedBody>();
		body->identity = {*ParseUUID("07101600000000000000000000000001"), 1, 1, 1};
		body->componentGeneration = body->transformRevision = 1;
		body->boundary = prepared.boundary;
		auto state = std::make_shared<Water::WaterSurfaceState>();
		state->sceneGeneration = state->publicationRevision = 1;
		state->time = {1, 0, 0};
		state->bodies.push_back(std::move(body));
		return state;
	}
	std::shared_ptr<const RenderFramePublication> Publication(VulkanContext& context,
		std::uint64_t frame, glm::uvec2 extent, const std::shared_ptr<const Water::WaterSurfaceState>& water)
	{
		const auto session = context.GetLatestRendererRecoverySnapshot().renderSessionGeneration;
		auto result = std::make_shared<RenderFramePublication>();
		result->frameId = result->generation = frame;
		result->rendererSessionGeneration = session;
		result->backendResourceGeneration = context.GetBackendResourceGeneration();
		result->sceneGeneration = water->sceneGeneration;
		result->waterPublication.current = water;
		auto identities = std::make_shared<WaterVisibilityIdentityTable>();
		identities->push_back({WaterVisibilityIndex(0), water->bodies.front()->identity,
			water->bodies.front()->componentGeneration, water->time.epoch, water->bodies.front()});
		result->waterVisibilityIdentityTable = std::move(identities);
		auto topology = std::make_shared<RenderPersistentTopologyRoot>();
		auto dynamic = std::make_shared<RenderDynamicStateRoot>();
		topology->generation = dynamic->generation = frame;
		topology->rendererSessionGeneration = dynamic->rendererSessionGeneration = session;
		result->persistent = std::move(topology); result->dynamic = std::move(dynamic);
		auto backend = std::make_shared<RenderBackendWorkPublication>();
		backend->frameId = backend->animationWork.frameId = frame;
		backend->valid = backend->animationWork.valid = true;
		result->backendWork = std::move(backend);
		RenderViewPresentationInput input;
		input.output.kind = RenderOutputKind::SceneView;
		input.output.diagnosticsView = RenderViewType::Scene;
		input.output.targetSize = extent;
		input.output.outputId = 1;
		// This standalone producer owns one stable Scene view across its resize.
		// Native content admission requires this exact nonzero view lifetime,
		// independently of the borrowed offscreen image's changing generation.
		input.graphicsView = GraphicsViewIdentity{RenderViewType::Scene, 1u, 1u, RenderOutputKind::SceneView};
		input.referenceFrame.frameId = frame;
		input.referenceFrame.viewId = input.referenceFrame.outputId = 1;
		input.referenceFrame.originGeneration = input.referenceFrame.spatialGeneration = input.referenceFrame.residencyGeneration = 1;
		input.cameraLocalPosition = {0, 4, 5};
		input.viewMatrix = glm::lookAtRH(input.cameraLocalPosition, glm::vec3(0), glm::vec3(0, 1, 0));
		input.projectionMatrix = glm::perspectiveRH_ZO(glm::radians(60.0f), float(extent.x) / float(extent.y), 0.1f, 100.0f);
		input.projectionMatrix[1][1] *= -1;
		input.sceneViewGridVisible = false;
		input.settings.variableRateShading = 0;
		input.waterPatches = PrepareWaterViewPatches(*water, input.referenceFrame,
			input.projectionMatrix * input.viewMatrix, extent);
		Need(!input.waterPatches.empty(), "Production camera preparation selected no authored Water geometry.");
		auto settings = std::make_shared<GraphicsSettingsSnapshot>();
		settings->lifecycle = {1, 0, session, result->backendResourceGeneration};
		settings->target.view = input.graphicsView;
		settings->revision = settings->publishedFrameId = frame;
		settings->internalWidth = settings->outputWidth = extent.x;
		settings->internalHeight = settings->outputHeight = extent.y;
		settings->values = {{GraphicsSettingId::AntiAliasingMode, std::uint32_t(0)},
			{GraphicsSettingId::FixedExposureCompensation, 0.0f}};
		input.graphicsSettings = settings;
		std::string reason;
		Need(context.PreparePostProcessCandidate(input, *settings, reason), "Actual Water pass preparation failed: " + reason);
		settings->postProcessResourceGeneration = context.GetBackendResourceGeneration();
		RenderViewSelection selection;
		selection.generation = frame; selection.outputId = 1;
		selection.outputKind = RenderOutputKind::SceneView; selection.viewType = RenderViewType::Scene;
		result->views.push_back(selection);
		result->referenceFrames.push_back(input.referenceFrame);
		result->presentationInputs.push_back(std::move(input));
		const auto sealed = SealRenderFramePublication(std::move(result), session);
		Need(sealed.Receipt().IsSuccess() && sealed.Publication(), "Production sealer rejected actual Water publication.");
		return sealed.Publication();
	}
	Json SnapshotJson(const Snapshot& snapshot)
	{
		Json value{{"renderer",snapshot.rendererGeneration},{"backend",snapshot.backendGeneration},
			{"currentSceneImage",Handle(snapshot.sceneImage)},{"currentOffscreenGeneration",snapshot.sceneGeneration},
			{"offscreen",Json::array()},{"waterTargets",Json::array()},{"readbacks",Json::array()}};
		for (const auto& row : snapshot.offscreen) value["offscreen"].push_back({{"image",Handle(row.image)},
			{"view",Handle(row.view)},{"offscreenGeneration",row.generation},{"replacementGeneration",row.replacementGeneration},
			{"retireAfterSerial",row.retireAfterSerial},{"completedEditorSerial",row.completedEditorSerial},
			{"editorHeld",row.editorHeld},{"serialHeld",row.serialHeld},{"colorReadbackHeld",row.colorReadbackHeld},
			{"identityReadbackHeld",row.identityReadbackHeld},{"postProcessOwnersPresent",row.postProcessOwnersPresent}});
		for (const auto& row : snapshot.waterTargets) value["waterTargets"].push_back({{"borrowedImage",Handle(row.borrowedOffscreenImage)},
			{"waterTargetGeneration",row.waterTargetGeneration},{"acceptedSourceGeneration",row.acceptedSourceGeneration},
			{"acceptedFrameId",row.acceptedFrameId},{"renderer",row.acceptedRenderer},{"backend",row.acceptedBackend},
			{"view",row.acceptedView},{"waterPublicationRevision",row.publicationRevision},{"waterEpoch",row.waterEpoch},
			{"waterTick",row.waterTick},{"retired",row.retired}});
		for (const auto& row : snapshot.readbacks) value["readbacks"].push_back({{"operationId",row.operationId},
			{"sourceImage",Handle(row.sourceImage)},{"fence",Handle(row.fence)},{"actualFenceResult",row.observedFenceResult},
			{"sourceHeld",row.sourceHeld},{"nativeState",static_cast<unsigned>(row.nativeState)}});
		return value;
	}
	Json ReadbackJson(const Renderer::Vulkan::ReadbackLifetimeValidationSnapshot& value)
	{
		Json result{{"operationId",value.operationId},{"nativeState",static_cast<unsigned>(value.nativeState)},
			{"clientState",static_cast<unsigned>(value.clientState)},{"lastObservedFenceResult",value.lastFenceResult},
			{"sourceImageBlocked",value.sourceImageBlocked},{"hostReleased",value.hostReleased},
			{"terminalDeliveries",value.terminalDeliveries},{"sourceImageDestroyObserved",value.sourceImageDestroyObserved},
			{"sourceImageDestroyedBeforeRetirement",value.sourceImageDestroyedBeforeRetirement},
			{"validationErrorsBefore",value.validationErrorsBefore},{"validationErrorsAfter",value.validationErrorsAfter},
			{"events",Json::array()}};
		for (std::uint32_t index=0;index<std::min<std::size_t>(value.eventCount,value.events.size());++index)
			result["events"].push_back({{"sequence",value.events[index].sequence},
				{"kind",static_cast<unsigned>(value.events[index].kind)},{"nativeResult",value.events[index].nativeResult}});
		return result;
	}
	Json ReportJson(const MirrorReport& report)
	{
		return {{"status","Passed"},{"oldOffscreenGeneration",report.oldSourceGeneration},
			{"replacementOffscreenGeneration",report.replacementSourceGeneration},
			{"actualSampledUiSerial",report.sampledEditorSerial},{"lastOldImageUiSerial",report.finalOldImageUseSerial},
			{"descriptorRetireAfterSerial",report.descriptorRetireAfterSerial},
			{"initial",SnapshotJson(report.initial)},{"bothHeld",SnapshotJson(report.bothHeld)},
			{"independentHeld",SnapshotJson(report.independentHeld)},{"retired",SnapshotJson(report.retired)},
			{"blockedReadback",ReadbackJson(report.blockedReadback)},{"retiredReadback",ReadbackJson(report.retiredReadback)}};
	}
}

int main(int argc, char** argv)
{
	Json output{{"schemaVersion",1},{"fixtureId","water-independent-native-retirement-v1"},
		{"status","Unverified"},{"nativeExecuted",false},{"orders",Json::array()}};
	std::filesystem::path root, destination;
	std::string nonce, expectedUuid;
	bool outputAdmitted = false;
	int exitCode = 2;
	try
	{
		std::vector<std::string> seen;
		for (int index=1;index<argc;index+=2)
		{
			Need(index+1<argc,"Every option requires a value.");
			const std::string key=argv[index],value=argv[index+1];
			Need(std::find(seen.begin(),seen.end(),key)==seen.end(),"Duplicate option: "+key);
			seen.push_back(key);
			if(key=="--install-root") root=value;
			else if(key=="--output") destination=value;
			else if(key=="--run-nonce") nonce=value;
			else if(key=="--adapter-uuid") expectedUuid=value;
			else throw std::runtime_error("Unknown option: "+key);
		}
		const char* optIn=std::getenv("TERRAENGINE_WATER_NATIVE_ACCEPTANCE");
		Need(optIn && std::string_view(optIn)=="1","Explicit native Water opt-in is required.");
		Need(root.is_absolute() && std::filesystem::is_directory(root/"Editor")
			&& destination.is_absolute() && !std::filesystem::exists(destination)
			&& std::filesystem::is_directory(destination.parent_path()) && !nonce.empty(),"Fresh absolute output, installed root and nonce are required.");
		outputAdmitted = true;
		Need(expectedUuid.size()==32 && std::all_of(expectedUuid.begin(),expectedUuid.end(),[](char c)
			{ return (c>='0'&&c<='9')||(c>='a'&&c<='f'); }),"Expected Vulkan UUID must contain 32 lowercase hex digits.");
		ResourceManager::Instance().SetEngineRoot(root/"Editor");
		ThreadPool::instance().initialize(2);
		auto& window=WindowSystem::Instance();
		window.Configure(std::make_unique<GlfwWindowBackend>(),{640,360,"Water retirement native validation",false},[]{});
		window.Initialize();
		const auto sink=Logger::Instance().AddSink([](const LogEntry& entry)
		{
			if(entry.level>=LogLevel::Error && entry.message.find("[Vulkan]")!=std::string::npos) ++validationErrors;
		});
		for(const auto order:{ReleaseOrder::EditorFirst,ReleaseOrder::ReadbackFirst})
		{
			Session session;
			session.Initialize(window);
			const auto facts=session.context.ReadPhysicalDeviceFacts();
			Need(facts && TerraEngine::ToHexString(facts->deviceUuid)==expectedUuid,"Actual engine-selected Vulkan device UUID mismatches requested adapter.");
			output["adapter"]={{"deviceUuid",TerraEngine::ToHexString(facts->deviceUuid)},{"vendorId",facts->vendorId},
				{"deviceId",facts->deviceId},{"name",facts->name},{"driverVersionRaw",facts->driverVersion},{"apiVersionRaw",facts->apiVersion}};
			const auto shape=Shape();
			const auto a=Publication(session.context,1,{320,180},shape);
			const auto b=Publication(session.context,2,{352,198},shape);
			output["nativeExecuted"]=true;
			const auto report=Run(session.context,a,0,b,0,nonce+(order==ReleaseOrder::EditorFirst?":editor-first":":readback-first"),order);
			auto row=ReportJson(report);
			row["order"]=order==ReleaseOrder::EditorFirst?"editor-first":"readback-first";
			output["orders"].push_back(std::move(row));
			session.Close();
		}
		Logger::Instance().Shutdown();
		Logger::Instance().RemoveSink(sink);
		Need(backendErrors==0 && validationErrors==0,"Actual Vulkan/backend error observed, including teardown.");
		window.Shutdown();
		ThreadPool::instance().shutdown();
		output["status"]="Passed";
		exitCode=0;
	}
	catch(const std::exception& error)
	{
		output["status"]="Failed";
		output["reason"]=error.what();
		exitCode=1;
		// Every Session releases any armed native gate before ordinary teardown.
		WindowSystem::Instance().Shutdown();
		ThreadPool::instance().shutdown();
	}
	output["backendErrors"]=backendErrors.load();
	output["validationErrors"]=validationErrors.load();
	if(outputAdmitted)
	{
		std::ofstream stream(destination,std::ios::binary|std::ios::trunc);
		stream<<output.dump(2)<<'\n';
		if(!stream) return 3;
	}
	std::cout<<output.dump()<<'\n';
	return exitCode;
}
