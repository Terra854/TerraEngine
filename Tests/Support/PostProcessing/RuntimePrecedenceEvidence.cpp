// Test-only copied observation receiver; it never mutates graphics or scene state.
#include "RuntimePrecedenceEvidence.h"
#include "Renderer/RHI/Vulkan/VulkanReadbackConversion.h"
#include "GraphicsFixtureFileRead.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsCatalog.h"
#include "Utilities/AtomicFileWrite.h"
#if defined(_WIN32)
#include <Windows.h>
#include <bcrypt.h>
#endif
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <array>
#include <cmath>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <string_view>

namespace TerraEngine::TestSupport
{
	namespace
	{
		using Json=nlohmann::json;
		using namespace Renderer::GraphicsSettings;
		void Require(bool value,const char* text){if(!value)throw std::runtime_error(text);}
		void Fail(std::string& reason,const char* text) noexcept {try{reason=text;}catch(...) {}}
		std::filesystem::path::string_type Env(const char* key)
		{
#if defined(_WIN32)
			// Native UTF-16 preserves arbitrary Windows evidence-directory names.
			std::wstring wideKey;for(const char c:std::string_view(key))wideKey.push_back(static_cast<wchar_t>(c));
			const auto count=GetEnvironmentVariableW(wideKey.c_str(),nullptr,0);if(!count)return {};
			std::wstring value(count,L'\0');const auto read=GetEnvironmentVariableW(wideKey.c_str(),value.data(),count);
			Require(read&&read<count,"Precedence environment changed during capture.");value.resize(read);return value;
#else
			// POSIX paths retain their native UTF-8 bytes; no locale-dependent
			// widening or Windows environment API is needed by Testing builds.
			const auto* value=std::getenv(key);return value?std::string(value):std::string{};
#endif
		}
		std::string Token(const std::filesystem::path::string_type& input)
		{
			Require(!input.empty()&&input.size()<=128,"Precedence token is absent or oversized.");std::string value;
			for(const auto c:input){Require((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-',"Invalid precedence token.");value.push_back(static_cast<char>(c));}return value;
		}

		std::uint64_t Id(const Json& value)
		{
			Require(value.is_string(),"Precedence identifier must retain its decimal string.");const auto text=value.get<std::string>();std::uint64_t result=0;
			const auto parsed=std::from_chars(text.data(),text.data()+text.size(),result);
			Require(!text.empty()&&parsed.ec==std::errc{}&&parsed.ptr==text.data()+text.size(),"Malformed precedence identifier.");return result;
		}
		std::filesystem::path Checked(const std::filesystem::path& root,const std::string& name)
		{
			Require(!name.empty()&&name.find_first_of("/\\:")==std::string::npos&&name!="."&&name!="..","Precedence path is not a single relative filename.");
			const auto path=root/name;
			for(auto current=path;!current.empty();current=current.parent_path())
			{
#if defined(_WIN32)
				const auto attributes=GetFileAttributesW(current.c_str());if(attributes!=INVALID_FILE_ATTRIBUTES)
					Require(!(attributes&FILE_ATTRIBUTE_REPARSE_POINT),"Precedence path uses a reparse point.");
#else
				std::error_code error;const auto status=std::filesystem::symlink_status(current,error);
				Require(!std::filesystem::is_symlink(status),"Precedence path uses a symbolic link.");
#endif
				if(current==current.parent_path())break;
			}

			return path;
		}
		Json Read(const std::filesystem::path& path)
		{
			const auto text=ReadGraphicsFixtureFile(path,4u*1024u*1024u);
			Require(bool(text),"Precedence checkpoint is unavailable or exceeds its bounded size.");return Json::parse(*text);
		}
		Json Value(const GraphicsValue& value)
		{
			return std::visit([](const auto& actual)->Json {
				using T=std::decay_t<decltype(actual)>;
				if constexpr(std::is_same_v<T,UUID>)return ToHexString(actual);
				else if constexpr(std::is_same_v<T,std::uint64_t>)return std::to_string(actual);
				else return actual;
			},value);
		}
		Json Snapshot(const GraphicsSettingsSnapshot& snapshot)
		{
			Json values=Json::array();for(const auto& field:snapshot.values)values.push_back({{"id",static_cast<std::uint32_t>(field.id)},{"value",Value(field.value)}});
			return {{"revision",std::to_string(snapshot.revision)},{"frameId",std::to_string(snapshot.publishedFrameId)},
				{"project",std::to_string(snapshot.lifecycle.projectGeneration)},{"play",std::to_string(snapshot.lifecycle.playSessionGeneration)},
				{"renderer",std::to_string(snapshot.lifecycle.rendererSessionGeneration)},{"backend",std::to_string(snapshot.lifecycle.backendResourceGeneration)},{"values",std::move(values)}};
		}

		Json Receipt(const GraphicsRequestReceipt& receipt)
		{
			Json affected=Json::array();for(const auto id:receipt.affectedSettings)affected.push_back(static_cast<std::uint32_t>(id));
			return {{"requestId",std::to_string(receipt.requestId)},{"sequence",std::to_string(receipt.sequence)},
				{"state",static_cast<std::uint32_t>(receipt.state)},{"reason",static_cast<std::uint32_t>(receipt.reason)},
				{"effectiveRevision",std::to_string(receipt.effectiveRevision)},{"appliedFrameId",std::to_string(receipt.appliedFrameId)},
				{"affectedSettings",std::move(affected)},{"detail",receipt.detail}};
		}
	}

	namespace
	{
		std::string PrecedenceImageHash(std::span<const std::uint8_t> bytes)
		{
#ifdef _WIN32
			struct Algorithm{BCRYPT_ALG_HANDLE handle=nullptr;~Algorithm(){if(handle)BCryptCloseAlgorithmProvider(handle,0);}} algorithm;
			Require(BCryptOpenAlgorithmProvider(&algorithm.handle,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0,"SHA256 provider failed.");
			DWORD length=0,returned=0;Require(BCryptGetProperty(algorithm.handle,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&length),sizeof(length),&returned,0)>=0,"SHA256 storage query failed.");
			std::vector<std::uint8_t> storage(length);
			struct Digest{BCRYPT_HASH_HANDLE handle=nullptr;~Digest(){if(handle)BCryptDestroyHash(handle);}} digest;
			Require(BCryptCreateHash(algorithm.handle,&digest.handle,storage.data(),length,nullptr,0,0)>=0,"SHA256 initialization failed.");
			for(std::size_t offset=0;offset<bytes.size();){const auto count=static_cast<ULONG>((std::min)(bytes.size()-offset,std::size_t(1u<<20)));
				Require(BCryptHashData(digest.handle,const_cast<PUCHAR>(bytes.data()+offset),count,0)>=0,"SHA256 update failed.");offset+=count;}
			std::array<std::uint8_t,32> result{};Require(BCryptFinishHash(digest.handle,result.data(),32,0)>=0,"SHA256 finalization failed.");
			constexpr char hex[]="0123456789abcdef";std::string text;for(const auto value:result){text+=hex[value>>4];text+=hex[value&15];}return text;
#else
			(void)bytes;
			throw std::runtime_error("The installed matrix witness requires the Windows SHA-256 provider.");
#endif
		}
	}
	struct PrecedenceImageEvidence::State
	{
		std::filesystem::path root;
		std::string nonce, host, boot;
		std::mutex mutex;
		void Identity(const Json& value, const char* fixture)
		{
			Require(value.at("schemaVersion")==1 && value.at("fixtureId")==fixture && value.at("runNonce")==nonce && value.at("hostType")==host,
				"Rejected-image checkpoint belongs to another lane.");
			const auto actual=value.at("bootId").get<std::string>();
			Require(!actual.empty() && actual.size()<=128, "Rejected-image boot is absent.");
			if(boot.empty())boot=actual;
			Require(actual==boot, "Rejected-image managed boot changed.");
		}
		std::optional<Json> Command()
		{
			const auto observation=Read(Checked(root,"precedence-observation.json")); Identity(observation,"game-view-graphics-precedence-v1");
			if(observation.at("phase")!="BeforeRejectedImage" && observation.at("phase")!="NativeEvidence")return {};
			const auto command=Read(Checked(root,"precedence-command.json")); Identity(command,"game-view-graphics-precedence-command-v1");
			if(!command.contains("imageRequest"))return {};
			Require(command.at("commandId")==observation.at("commandId") && command.at("caseId")==observation.at("caseId"), "Rejected-image command/checkpoint differs.");
			const auto expectedCase=host=="EditorGameView"?"managed-invalid-rejected":"export-managed-invalid";
			Require(command.at("caseId")==expectedCase, "Image-only request is not the rejected-control case.");
			const auto& request=command.at("imageRequest"); const auto role=request.at("role").get<std::string>();
			Require(request.at("schemaVersion")==1 && (role=="Before" || role=="After") && Id(command.at("commandId")), "Malformed image role/identity.");
			Require(role=="Before" ? observation.at("phase")=="BeforeRejectedImage" && command.at("action")=="rejectionImageBefore"
				: observation.at("phase")=="NativeEvidence" && command.at("action")=="baselineObserve" && Id(request.at("beforeCommandId"))<Id(command.at("commandId")),
				"Image role does not match its real managed phase.");
			if(role=="After")Require(command.at("managedRequest").at("state")=="Rejected" && command.at("managedRequest").at("reason")=="InvalidValue"
				&& Id(command.at("managedRequest").at("requestId")), "After image has no identified terminal rejected managed command.");
			return command;
		}
	};
	PrecedenceImageEvidence::PrecedenceImageEvidence(std::unique_ptr<State> value):state(std::move(value)){}
	PrecedenceImageEvidence::~PrecedenceImageEvidence()=default;
	std::unique_ptr<PrecedenceImageEvidence> PrecedenceImageEvidence::OpenFromEnvironment(std::string& reason) noexcept
	{
		try {
			const auto root=Env("TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_ROOT"), nonce=Env("TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_RUN_NONCE"), host=Env("TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_HOST_TYPE");
			if(root.empty()&&nonce.empty()&&host.empty()){reason.clear();return {};}
			auto candidate=std::make_unique<State>(); candidate->root=std::filesystem::path(root); candidate->nonce=Token(nonce); candidate->host=Token(host);
			Require(candidate->host=="EditorGameView" || candidate->host=="ExportedRuntime", "Unknown rejected-image host.");
			Require(candidate->root.is_absolute()&&std::filesystem::is_directory(candidate->root), "Rejected-image root is unavailable.");
			Checked(candidate->root,"precedence-observation.json"); reason.clear();return std::unique_ptr<PrecedenceImageEvidence>(new PrecedenceImageEvidence(std::move(candidate)));
		}catch(const std::exception& e){Fail(reason,e.what());return {};}catch(...){Fail(reason,"Rejected-image opt-in failed.");return {};}
	}
	std::optional<PrecedenceImageJob> PrecedenceImageEvidence::ResolveNextMatchingJob(
		std::shared_ptr<const Renderer::RenderFramePublication> publication, const VulkanContext::RecordedGraphicsView& recorded,
		std::shared_ptr<const GraphicsSettingsSnapshot> game, std::string& reason) noexcept
	{
		try {
			std::lock_guard guard(state->mutex);const auto command=state->Command();if(!command){reason.clear();return {};}
			const auto id=Id(command->at("commandId"));if(std::filesystem::exists(Checked(state->root,"precedence-image-"+std::to_string(id)+".json"))){reason.clear();return {};}
			Require(publication&&game&&recorded.publicationIndex<publication->presentationInputs.size(), "Rejected-image frame owner is unavailable.");
			const auto& view=publication->presentationInputs[recorded.publicationIndex];const bool editor=state->host=="EditorGameView";
			Require(view.output.kind==(editor?RenderOutputKind::GameView:RenderOutputKind::MainRuntimeView) && view.output.diagnosticsView==RenderViewType::Game
				&& view.graphicsSettings&&view.graphicsView&&view.graphicsCamera&&publication->frameId&&recorded.width&&recorded.height, "Rejected-image source is not a normal authored Game output.");
			const auto& expected=command->at("imageRequest").at("expectedGame");
			Require(Id(expected.at("revision"))==game->revision && Id(expected.at("project"))==game->lifecycle.projectGeneration
				&& Id(expected.at("play"))==game->lifecycle.playSessionGeneration && Id(expected.at("renderer"))==game->lifecycle.rendererSessionGeneration
				&& Id(expected.at("backend"))==game->lifecycle.backendResourceGeneration && view.graphicsSettings->lifecycle==game->lifecycle
				&& publication->rendererSessionGeneration==game->lifecycle.rendererSessionGeneration && publication->backendResourceGeneration==game->lifecycle.backendResourceGeneration,
				"Rejected-image native frame does not match the pinned managed canonical owner.");
			const auto& request=command->at("imageRequest");PrecedenceImageJob job;
			job.runNonce=state->nonce;job.bootId=state->boot;job.hostType=state->host;job.caseId=command->at("caseId").get<std::string>();job.role=request.at("role").get<std::string>();
			job.commandId=id;job.beforeCommandId=job.role=="Before"?id:Id(request.at("beforeCommandId"));
			job.publication=std::move(publication);job.recorded=recorded;job.canonicalGame=std::move(game);reason.clear();return job;
		}catch(const std::exception& e){Fail(reason,e.what());return {};}catch(...){Fail(reason,"Rejected-image frame matching failed.");return {};}
	}
	bool PrecedenceImageEvidence::SubmitObservation(const PrecedenceImageJob& job, const PrecedenceImageObservation& observation, std::string& reason) noexcept
	{
		try {
			std::lock_guard guard(state->mutex);const auto command=state->Command();
			Require(command&&Id(command->at("commandId"))==job.commandId&&job.runNonce==state->nonce&&job.bootId==state->boot&&job.hostType==state->host
				&&command->at("caseId")==job.caseId&&command->at("imageRequest").at("role")==job.role,"Rejected-image job was replaced before completion.");
			Require(job.publication&&job.canonicalGame&&observation.pixels&&job.recorded.publicationIndex<job.publication->presentationInputs.size(), "Completed rejected-image owners are missing.");
			const auto& publication=*job.publication;const auto& view=publication.presentationInputs[job.recorded.publicationIndex];const auto& pixels=*observation.pixels;
			const auto& recording=pixels.recording;const auto& source=recording.source;const auto& identity=source.identity;const auto& submission=pixels.submission;
			const bool editor=job.hostType=="EditorGameView";
			Require(observation.editorMode==editor&&recording.lifetime&&recording.command&&recording.recordingId&&submission.command==recording.command&&submission.fence&&submission.fenceEpoch&&submission.submitSerial
				&&observation.commandSerial&&observation.completionSerial>=submission.submitSerial,"Rejected-image pixels have no completed real queue owner.");
			Require(view.graphicsSettings&&view.graphicsView&&view.graphicsCamera&&identity.frameId==publication.frameId&&identity.settingsRevision==view.graphicsSettings->revision
				&&identity.lifecycle==view.graphicsSettings->lifecycle&&identity.view==*view.graphicsView&&identity.publicationIndex==job.recorded.publicationIndex
				&&identity.targetGeneration==job.recorded.presentationTargetGeneration&&identity.imageStage==Renderer::RenderCaptureImageStage::Composited
				&&identity.source==(editor?NormalCameraOutput::EditorGameView:NormalCameraOutput::MainRuntime)
				&&source.extent.width==job.recorded.width&&source.extent.height==job.recorded.height,"Rejected-image readback identity differs from the actual composited output.");
			Require(source.extent.width&&source.extent.height&&std::uint64_t(source.extent.width)*source.extent.height<=16u*1024u*1024u
				&&pixels.rgba8.size()==std::uint64_t(source.extent.width)*source.extent.height*4u,"Rejected-image bytes are empty or exceed their bounded extent.");
			Require(Renderer::VulkanReadback::ConvertToRgba8(pixels.nativeBytes,source.extent.width,source.extent.height,source.format,source.encoding)==pixels.rgba8,
				"Rejected-image bytes do not match the supplied native format/transfer.");
			Require(pixels.deliveredEncoding==(source.encoding==Renderer::RenderCaptureColorEncoding::Linear
				?Renderer::RenderCaptureColorEncoding::Srgb:source.encoding), "Rejected-image delivered transfer metadata differs from its conversion.");
			Json display=nullptr;
			if(observation.display){const auto& actual=*observation.display;const auto& d=actual.identity;
				Require(editor&&d.frameId==identity.frameId&&d.settingsRevision==identity.settingsRevision&&d.lifecycle==identity.lifecycle&&d.view==identity.view
					&&d.targetGeneration==identity.targetGeneration&&actual.sampledGeneration==identity.targetGeneration&&actual.contentSerial&&actual.submitSerial
					&&actual.completionSerial>=actual.submitSerial,"Rejected-image display fence does not cover this exact normal image.");
				display={{"sampledGeneration",std::to_string(actual.sampledGeneration)},{"contentSerial",std::to_string(actual.contentSerial)},
					{"submitSerial",std::to_string(actual.submitSerial)},{"completionSerial",std::to_string(actual.completionSerial)}};
			}
			const auto matrix=[](const glm::mat4& value){Json result=Json::array();for(int c=0;c<4;++c)for(int r=0;r<4;++r){Require(std::isfinite(value[c][r]),"Nonfinite rejected-image camera matrix.");result.push_back(value[c][r]);}return result;};
			const auto& origin=view.referenceFrame.canonicalOrigin;
			for(int axis=0;axis<3;++axis)Require(std::isfinite(view.cameraLocalPosition[axis])&&std::isfinite(origin.offsetMetres[axis]),"Nonfinite rejected-image canonical pose.");
			Json pose={{"view",matrix(view.viewMatrix)},{"projection",matrix(view.projectionMatrix)},
				{"cameraLocal",{view.cameraLocalPosition.x,view.cameraLocalPosition.y,view.cameraLocalPosition.z}},
				{"originCell",{std::to_string(origin.cell.x),std::to_string(origin.cell.y),std::to_string(origin.cell.z)}},
				{"originOffset",{origin.offsetMetres.x,origin.offsetMetres.y,origin.offsetMetres.z}}};
			Json draws=Json::array();const auto resolver=Renderer::MakeRenderViewCommandResolver(publication,job.recorded.publicationIndex);
			Require(resolver.Count()<=128,"Rejected-image fixed scene exceeds its bounded draw proof.");
			for(std::size_t i=0;i<resolver.Count();++i){::RenderItemRecord item;Require(resolver.Resolve(i,item),"Rejected-image draw owner is unavailable.");
				draws.push_back({{"objectId",ToHexString(item.objectId)},{"meshId",ToHexString(item.meshId)},{"materialId",ToHexString(item.materialId)},{"model",matrix(item.modelMatrix)}});}
			pose["draws"]=std::move(draws);
			const auto stem="precedence-image-"+std::to_string(job.commandId);const auto imageName=stem+".rgba8";
			Utilities::AtomicFileWriteTransaction image(Checked(state->root,imageName));
			Require(image.Commit(std::string_view(reinterpret_cast<const char*>(pixels.rgba8.data()),pixels.rgba8.size())).committed,"Rejected-image pixel publication failed.");
			Json output={{"schemaVersion",1},{"fixtureId","game-view-graphics-rejected-image-v1"},{"runNonce",job.runNonce},{"bootId",job.bootId},
				{"hostType",job.hostType},{"caseId",job.caseId},{"commandId",std::to_string(job.commandId)},{"beforeCommandId",std::to_string(job.beforeCommandId)},{"role",job.role},
				{"status","Observed"},{"normalOutput",true},{"imageStage","Composited"},{"scope",display.is_null()?"UnderlyingComposited":"DisplayedComposited"},
				{"imagePath",imageName},{"imageSha256",PrecedenceImageHash(pixels.rgba8)},{"byteCount",pixels.rgba8.size()},{"extent",{source.extent.width,source.extent.height}},
				{"nativeFormat",static_cast<std::uint32_t>(source.format)},{"sourceEncoding",static_cast<std::uint32_t>(source.encoding)},
				{"deliveredEncoding",static_cast<std::uint32_t>(pixels.deliveredEncoding)},{"pose",std::move(pose)},{"display",std::move(display)},
				{"canonicalGame",Snapshot(*job.canonicalGame)},{"viewSettings",Snapshot(*view.graphicsSettings)},
				{"owner",{{"frameId",std::to_string(publication.frameId)},{"settingsRevision",std::to_string(identity.settingsRevision)},
					{"targetGeneration",std::to_string(identity.targetGeneration)},{"viewLifetime",std::to_string(identity.view.lifetimeGeneration)},
					{"outputId",identity.view.outputId},{"outputKind",static_cast<std::uint32_t>(identity.view.outputKind)},{"viewType",static_cast<std::uint32_t>(identity.view.viewType)},
					{"cameraId",ToHexString(view.graphicsCamera->cameraId)},{"commandSerial",std::to_string(observation.commandSerial)},
					{"submissionSerial",std::to_string(submission.submitSerial)},{"completionSerial",std::to_string(observation.completionSerial)}}}};
			Utilities::AtomicFileWriteTransaction acknowledgement(Checked(state->root,stem+".json"));Require(acknowledgement.Commit(output.dump(2)).committed,"Rejected-image acknowledgement publication failed.");
			reason.clear();return true;
		}catch(const std::exception& e){Fail(reason,e.what());return false;}catch(...){Fail(reason,"Rejected-image publication failed.");return false;}
	}
	struct RuntimePrecedenceEvidence::State
	{
		std::filesystem::path root;
		std::string nonce,boot;
		std::shared_ptr<const GraphicsSettingsSnapshot> previous;
		std::mutex mutex;
		void Identity(const Json& value,const char* fixture)
		{
			Require(value.at("schemaVersion")==1&&value.at("fixtureId")==fixture&&value.at("runNonce")==nonce&&value.at("hostType")=="ExportedRuntime",
				"Precedence checkpoint identity differs from the pinned exported runtime.");
			const auto actual=value.at("bootId").get<std::string>();Require(!actual.empty()&&actual.size()<=128,"Precedence managed boot is absent.");
			if(boot.empty())boot=actual;Require(boot==actual,"Managed precedence boot changed during the native session.");
		}
		Json Observation(){auto value=Read(Checked(root,"precedence-observation.json"));Identity(value,"game-view-graphics-precedence-v1");return value;}
		std::optional<Json> Command()
		{
			const auto observation=Observation();if(observation.at("phase")!="NativeEvidence")return {};
			auto command=Read(Checked(root,"precedence-command.json"));Identity(command,"game-view-graphics-precedence-command-v1");
			Require(command.at("commandId")==observation.at("commandId")&&command.at("caseId")==observation.at("caseId")&&Id(command.at("commandId")),
				"Precedence command does not match its independent managed checkpoint.");
			const std::array<const char*,4> cases{"export-authored-isolation","export-managed-accepted","export-managed-same-value","export-managed-invalid"};
			bool found=false;for(const auto* name:cases)found|=command.at("caseId")==name;Require(found,"Precedence case is not part of the exported runtime lane.");return command;
		}
	};
	RuntimePrecedenceEvidence::RuntimePrecedenceEvidence(std::unique_ptr<State> value):state(std::move(value)){}
	RuntimePrecedenceEvidence::~RuntimePrecedenceEvidence()=default;
	std::unique_ptr<RuntimePrecedenceEvidence> RuntimePrecedenceEvidence::OpenFromEnvironment(std::string& reason) noexcept
	{
		try
		{
			const auto root=Env("TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_ROOT"),nonce=Env("TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_RUN_NONCE"),host=Env("TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_HOST_TYPE");
			if(root.empty()&&nonce.empty()&&host.empty()){reason.clear();return {};}
			Require(host==std::filesystem::path("ExportedRuntime").native(),"Runtime precedence receiver requires ExportedRuntime host opt-in.");
			auto candidate=std::make_unique<State>();candidate->root=std::filesystem::path(root);candidate->nonce=Token(nonce);
			Require(candidate->root.is_absolute()&&std::filesystem::is_directory(candidate->root),"Precedence evidence root is not an actual absolute directory.");
			Checked(candidate->root,"precedence-observation.json");reason.clear();return std::unique_ptr<RuntimePrecedenceEvidence>(new RuntimePrecedenceEvidence(std::move(candidate)));
		}
		catch(const std::exception& e){Fail(reason,e.what());return {};}
		catch(...){Fail(reason,"Runtime precedence opt-in failed.");return {};}
	}
	std::optional<std::uint64_t> RuntimePrecedenceEvidence::PendingManagedRequestId(std::string& reason) noexcept
	{
		try{std::lock_guard guard(state->mutex);const auto command=state->Command();if(!command||command->at("managedRequest").is_null()){reason.clear();return {};}
			const auto request=Id(command->at("managedRequest").at("requestId"));Require(request,"Managed precedence request has no actual ID.");reason.clear();return request;}
		catch(const std::exception& e){Fail(reason,e.what());return {};}
		catch(...){Fail(reason,"Pending precedence request could not be read.");return {};}
	}

	bool RuntimePrecedenceEvidence::ObserveFrame(const RuntimePrecedenceFrame& frame,std::string& reason) noexcept
	{
		try
		{
			std::lock_guard guard(state->mutex);const auto command=state->Command();if(!command){reason.clear();return false;}
			const auto id=command->at("commandId").get<std::string>();const auto path=Checked(state->root,"precedence-evidence-"+id+".json");
			if(std::filesystem::exists(path))
			{
				const auto existing=Read(path);state->Identity(existing,"game-view-graphics-precedence-evidence-v1");
				Require(existing.at("commandId")==id&&existing.at("caseId")==command->at("caseId"),"Existing precedence evidence differs.");reason.clear();return false;
			}
			Json output={{"schemaVersion",1},{"fixtureId","game-view-graphics-precedence-evidence-v1"},{"runNonce",state->nonce},{"bootId",state->boot},
				{"hostType","ExportedRuntime"},{"commandId",id},{"caseId",command->at("caseId")},{"backendAvailable",false},{"status","Unverified"}};
			const auto publish=[&]{Utilities::AtomicFileWriteTransaction transaction(path);const auto result=transaction.Commit(output.dump(2));Require(result.committed,"Native precedence evidence atomic publication failed.");};
			if(command->at("action")!="baselineObserve")
			{output["reason"]="Requested action is unavailable in the normal exported runtime receiver.";publish();reason.clear();return true;}
			Require(frame.publication&&frame.canonicalGame&&frame.recorded.publicationIndex<frame.publication->presentationInputs.size(),
				"Native precedence has no exact actual frame and canonical Game root.");
			const auto& publication=*frame.publication;const auto& view=publication.presentationInputs[frame.recorded.publicationIndex];const auto& game=*frame.canonicalGame;
			Require(!frame.editorMode&&view.output.kind==RenderOutputKind::MainRuntimeView&&view.output.diagnosticsView==RenderViewType::Game
				&&view.graphicsSettings
				&&game.target.scope==GraphicsScope::Game&&!game.target.camera&&!game.target.view,
				"Native precedence did not observe an isolated normal runtime Game publication.");
			// The Game receipt and the projected camera have separate revisions.
			// This fixture has no authored camera override, so its recorded modes
			// must agree with the exact canonical Game values we report.
			GraphicsAAConfiguration aa;
			Require(ResolveGraphicsAAConfiguration(game.values,aa)==GraphicsRequestReason::None
				&&frame.recorded.antiAliasingMode==static_cast<std::uint32_t>(aa.antiAliasing)
				&&frame.recorded.upscalingMode==static_cast<std::uint32_t>(aa.upscaling)
				&&frame.recorded.actualRateAttachment==aa.variableRateShading,"Normal runtime camera did not record the canonical Game modes.");
			Require(frame.submittedFrameId==publication.frameId&&publication.frameId&&frame.submitSerial
				&&frame.completionSerial>=frame.submitSerial&&frame.commandSerial&&frame.recorded.width&&frame.recorded.height,
				"Native precedence normal output has no matching completed actual queue owner.");
			Require(game.lifecycle.rendererSessionGeneration==publication.rendererSessionGeneration
				&&game.lifecycle.backendResourceGeneration==publication.backendResourceGeneration
				&&view.graphicsSettings->lifecycle==game.lifecycle,"Canonical Game root belongs to another actual native frame lifetime.");
			const auto checkpoint=state->Observation();const auto& managedGame=checkpoint.at("game");
			Require(Id(managedGame.at("revision"))==game.revision&&Id(managedGame.at("frameId"))<=game.publishedFrameId&&game.publishedFrameId<=publication.frameId
				&&Id(managedGame.at("renderer"))==game.lifecycle.rendererSessionGeneration&&Id(managedGame.at("backend"))==game.lifecycle.backendResourceGeneration,
				"Canonical native Game root does not match the independently read managed checkpoint.");
			if(!command->at("managedRequest").is_null())
			{
				Require(frame.managedReceipt.has_value(),"Actual native managed receipt lookup is missing.");
				const auto& supplied=*frame.managedReceipt;const auto& expected=command->at("managedRequest");
				Require(supplied.requestId==Id(expected.at("requestId"))&&supplied.sequence==Id(expected.at("sequence"))
					&&supplied.effectiveRevision==Id(expected.at("effectiveRevision"))&&supplied.appliedFrameId==Id(expected.at("appliedFrameId"))
					&&((supplied.state==GraphicsRequestState::Applied&&expected.at("state")=="Applied")
						||(supplied.state==GraphicsRequestState::Rejected&&expected.at("state")=="Rejected")),
					"Actual native and managed terminal receipts differ.");
				const auto nativeReceipt=Receipt(supplied);
				Require(nativeReceipt.at("affectedSettings")==expected.at("affectedSettings"),
					"Actual native and managed affected-setting footprints differ.");
				if(command->at("caseId")=="export-managed-invalid")
					Require(supplied.reason==GraphicsRequestReason::InvalidValue&&expected.at("reason")=="InvalidValue",
						"Native invalid-value rejection differs from the independent managed receipt.");
				output["managedReceipt"]=nativeReceipt;
			}
			// ExportedRuntime has no editor preview or popup. These false values
			// are emitted ONLY after the real backend flag and MainRuntime frame
			// above prove that host, never to stand in for missing editor evidence.
			const auto model=[](const GraphicsSettingsSnapshot& snapshot)->Json {
				return {{"game",Snapshot(snapshot)},{"preview",{{"exists",false}}},{"panel",{{"exists",false}}}};
			};
			output["before"]=model(state->previous?*state->previous:game);output["after"]=model(game);
			output["hostProof"]={{"editorMode",false},{"normalOutput",true},{"frameId",std::to_string(publication.frameId)},
				{"settingsRevision",std::to_string(game.revision)},{"submissionSerial",std::to_string(frame.submitSerial)},
				{"cameraSettingsRevision",std::to_string(view.graphicsSettings->revision)},
				{"completionSerial",std::to_string(frame.completionSerial)},{"commandSerial",std::to_string(frame.commandSerial)},
				{"publicationIndex",frame.recorded.publicationIndex},{"outputKind",static_cast<std::uint32_t>(view.output.kind)},
				{"outputId",view.output.outputId},{"physicalPassGeneration",std::to_string(frame.recorded.physicalPassGeneration)},
				{"displayTargetGeneration",std::to_string(frame.recorded.presentationTargetGeneration)}};
			output["backendAvailable"]=true;output["status"]="Observed";
			const auto latest=state->Observation();Require(latest.at("phase")=="NativeEvidence"&&latest.at("commandId")==id
				&&latest.at("caseId")==command->at("caseId"),"Managed precedence advanced before native publication.");
			publish();state->previous=frame.canonicalGame;reason.clear();return true;
		}
		catch(const std::exception& e){Fail(reason,e.what());return false;}
		catch(...){Fail(reason,"Native precedence frame could not be observed.");return false;}
	}
	bool RuntimePrecedenceEvidence::ShouldStop(std::string& reason) noexcept
	{
		try
		{
			std::lock_guard guard(state->mutex);const auto observation=state->Observation();
			if(observation.at("status")=="Collected"){reason.clear();return true;}
			if(observation.at("status")=="Failed"){reason=observation.value("failure",std::string("Managed precedence failed."));if(reason.empty())reason="Managed precedence failed.";return true;}
			reason.clear();return false;
		}
		catch(const std::exception& e){Fail(reason,e.what());return false;}
		catch(...){Fail(reason,"Precedence terminal checkpoint is unavailable.");return false;}
	}
}
