// All IO is opt-in validation IO. No renderer command, submit or completion is fabricated.
#include "GameViewGraphicsNativeEvidence.h"
#include "GameViewRateWitnessProtocol.h"
#include "GraphicsFixtureFileRead.h"
#include "Renderer/RenderCaptureEncoding.h"
#include "Renderer/RHI/Vulkan/VulkanReadbackConversion.h"
#include "Utilities/AtomicFileWrite.h"
#ifdef _WIN32
#include <bcrypt.h>
#endif
#include <array>
#include <charconv>
#include <filesystem>
#include <mutex>
#include <set>
#include <stdexcept>

namespace TerraEngine::TestSupport
{
	namespace
	{
		using Json=nlohmann::json;
		using namespace Renderer::GraphicsSettings;
		void Require(bool value,const char* reason){if(!value)throw std::runtime_error(reason);}
		void Fail(std::string& reason,const char* text) noexcept {try{reason=text;}catch(...) {}}
		std::filesystem::path::string_type Env(const char* name)
		{
#ifdef _WIN32
			const std::wstring key(name,name+std::char_traits<char>::length(name));
			const auto count=GetEnvironmentVariableW(key.c_str(),nullptr,0);if(!count)return {};
			std::wstring value(count,L'\0');const auto read=GetEnvironmentVariableW(key.c_str(),value.data(),count);
			Require(read&&read<count,"Matrix opt-in environment changed during capture.");value.resize(read);return value;
#else
			(void)name;
			return {}; // The installed matrix uses the Windows SHA-256 provider.
#endif
		}
		bool Token(std::string_view value)
		{
			if(value.empty()||value.size()>128)return false;
			for(const unsigned char c:value)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'))return false;
			return true;
		}
		std::string Ascii(const std::filesystem::path::string_type& value)
		{std::string result;for(const auto c:value){Require(c>0&&c<128,"Matrix identity is not ASCII.");result.push_back(static_cast<char>(c));}return result;}
		std::uint64_t U64(const Json& value)
		{
			if(value.is_number_unsigned())return value.get<std::uint64_t>();
			if(value.is_number_integer()){auto v=value.get<std::int64_t>();Require(v>=0,"Negative matrix identifier.");return static_cast<std::uint64_t>(v);}
			Require(value.is_string(),"Matrix identifier has the wrong type.");const auto text=value.get<std::string>();std::uint64_t result=0;
			const auto parsed=std::from_chars(text.data(),text.data()+text.size(),result);
			Require(!text.empty()&&parsed.ec==std::errc{}&&parsed.ptr==text.data()+text.size(),"Malformed matrix identifier.");return result;
		}
		std::string Hash(std::span<const std::uint8_t> bytes)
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
		std::string Hash(std::string_view bytes){return Hash({reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()});}
		std::filesystem::path Secure(const std::filesystem::path& root,const std::filesystem::path& relative)
		{
			Require(!relative.empty()&&!relative.is_absolute()&&!relative.has_root_name()&&!relative.has_root_directory(),"Matrix artifact path must be relative.");
			for(const auto& part:relative)Require(part!=".."&&part!="."&&part.native().find(':')==std::filesystem::path::string_type::npos,"Matrix artifact path traversal is invalid.");
			const auto target=root/relative;
			// Reject junctions/symlinks in existing components, including the pinned
			// lane ancestors. All generated artifacts use controlled single names.
			for(auto current=target;!current.empty();current=current.parent_path())
			{
#ifdef _WIN32
				const auto attributes=GetFileAttributesW(current.c_str());
				if(attributes!=INVALID_FILE_ATTRIBUTES)Require(!(attributes&FILE_ATTRIBUTE_REPARSE_POINT),"Matrix artifact uses a reparse point.");
#else
				std::error_code error;
				Require(!std::filesystem::is_symlink(std::filesystem::symlink_status(current,error)),"Matrix artifact uses a symbolic link.");
#endif
				if(current==current.parent_path())break;
			}
			return target;
		}
		std::string Read(const std::filesystem::path& path)
		{
			auto text=ReadGraphicsFixtureFile(path,8u*1024u*1024u);
			Require(bool(text),"Matrix input is unavailable or exceeds its bounded size.");return std::move(*text);
		}
		void Write(const std::filesystem::path& path,std::string_view bytes)
		{Utilities::AtomicFileWriteTransaction transaction(path);const auto result=transaction.Commit(bytes);Require(result.committed,"Atomic matrix artifact publication failed.");}
		bool Same(const FrameColorIdentity& a,const FrameColorIdentity& b)
		{return a.source==b.source&&a.lifecycle==b.lifecycle&&a.view==b.view&&a.frameId==b.frameId&&a.settingsRevision==b.settingsRevision&&a.targetGeneration==b.targetGeneration&&a.publicationIndex==b.publicationIndex&&a.imageStage==b.imageStage;}
		const std::array<const char*,6> labels{"off","fxaa","smaa","cmaa2","msaa4","taa"};
		std::string Case(std::uint32_t up,std::uint32_t aa,bool rate)
		{Require(up<2&&aa<6,"Matrix tuple is invalid.");return std::string(up?"temporal-":"native-")+labels[aa]+"-rate-"+(rate?"on":"off");}
	}
	struct GameViewGraphicsNativeEvidence::State
	{
		std::filesystem::path root;
		std::string nonce,host,boot;
		std::optional<Json> capability;
		std::mutex mutex;
		Json Observation()
		{
			auto value=Json::parse(Read(Secure(root,"matrix-observation.json")));
			Require(value.at("schemaVersion")==1&&value.at("fixtureId")=="game-view-graphics-matrix-v1"
				&&value.at("runNonce")==nonce&&value.at("hostType")==host,"Managed matrix checkpoint identity differs.");
			const auto actual=value.at("bootId").get<std::string>();Require(Token(actual),"Matrix boot identity is invalid.");
			if(boot.empty())boot=actual;Require(boot==actual,"Managed matrix process changed under the pinned lane.");return value;
		}
		std::string Artifact(std::string_view name,std::span<const std::uint8_t> bytes)
		{
			auto path=Secure(root,std::string(name));if(std::filesystem::exists(path)){const auto prior=Read(path);Require(Hash(prior)==Hash(bytes),"Matrix artifact already exists with different bytes.");return Hash(bytes);}
			Write(path,{reinterpret_cast<const char*>(bytes.data()),bytes.size()});return Hash(bytes);
		}
	};
	GameViewGraphicsNativeEvidence::GameViewGraphicsNativeEvidence(std::unique_ptr<State> value):state(std::move(value)){}
	GameViewGraphicsNativeEvidence::~GameViewGraphicsNativeEvidence()=default;
	bool GameViewGraphicsNativeEvidence::MatchesRateMaskDigest(std::span<const std::uint32_t> words, std::string_view digest) noexcept
	{
		try
		{
			std::vector<std::uint8_t> bytes;
			bytes.reserve(words.size() * sizeof(std::uint32_t));
			for (const auto word : words)
				for (unsigned byte = 0; byte < sizeof(word); ++byte)
					bytes.push_back(static_cast<std::uint8_t>(word >> (8u * byte)));
			return Hash(bytes) == digest;
		}
		catch (...) { return false; }
	}
	std::unique_ptr<GameViewGraphicsNativeEvidence> GameViewGraphicsNativeEvidence::OpenFromEnvironment(std::string& reason) noexcept
	{
		try
		{
			const auto root=Env("TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_ROOT"),nonce=Env("TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_RUN_NONCE"),host=Env("TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_HOST_TYPE");
			if(root.empty()&&nonce.empty()&&host.empty()){reason.clear();return {};}
			auto candidate=std::make_unique<State>();candidate->root=std::filesystem::path(root);candidate->nonce=Ascii(nonce);candidate->host=Ascii(host);
			Require(candidate->root.is_absolute()&&std::filesystem::is_directory(candidate->root)&&Token(candidate->nonce)
				&&(candidate->host=="EditorGameView"||candidate->host=="ExportedRuntime"),"Matrix opt-in lane is invalid.");
			Secure(candidate->root,"matrix-observation.json");reason.clear();return std::unique_ptr<GameViewGraphicsNativeEvidence>(new GameViewGraphicsNativeEvidence(std::move(candidate)));
		}
		catch(const std::exception& e){Fail(reason,e.what());return {};}
		catch(...){Fail(reason,"Matrix opt-in failed.");return {};}
	}

	bool GameViewGraphicsNativeEvidence::PublishBaseline(const Renderer::GraphicsSettings::GraphicsCatalogCapabilities& caps,
		const GameViewNativeDeviceFacts& device,std::string& reason) noexcept
	{
		try
		{
			std::lock_guard guard(state->mutex);const auto checkpoint=state->Observation();
			Require(checkpoint.at("phase")=="Baseline","Capability publication requires the actual managed Baseline checkpoint.");
			const auto& effective=checkpoint.at("effective");Require(U64(effective.at("renderer"))==device.renderer
				&&U64(effective.at("backend"))==device.backend,"Native capabilities belong to another managed baseline lifetime.");
			const bool known=device.renderer&&device.backend&&caps.cameraRaster.backendResourceGeneration==device.backend
				&&!device.adapter.empty()&&device.api&&device.targetFormats.is_object()&&!device.targetFormats.empty();
			Json output={{"schemaVersion",1},{"fixtureId","game-view-graphics-capabilities-v1"},{"runNonce",state->nonce},
				{"bootId",state->boot},{"hostType",state->host},{"adapter",device.adapter},{"driver",device.driver},{"api",device.api},
				{"renderer",std::to_string(device.renderer)},{"backend",std::to_string(device.backend)},{"targetFormats",device.targetFormats},
				{"rateCodeMask1",caps.cameraRaster.rateCodeMask1},{"rateCodeMask4",caps.cameraRaster.rateCodeMask4},{"cases",Json::array()}};
			for(std::uint32_t up=0;up<2;++up)for(std::uint32_t aa=0;aa<6;++aa)for(const bool rate:{false,true})
			{
				GraphicsAAConfiguration configuration;configuration.antiAliasing=static_cast<GraphicsAntiAliasingMode>(aa);
				configuration.upscaling=static_cast<GraphicsUpscalingMode>(up);configuration.internalScale=up?0.5f:1.0f;
				configuration.sampleCount=aa==4?4:1;configuration.variableRateShading=rate;
				const auto raster=QualifyGameViewRasterConfiguration(configuration,caps.cameraRaster,device.backend,up?320:640,up?180:360);
				bool supported=raster==GraphicsRasterQualification::Qualified;std::string why=GraphicsRasterQualificationDetail(raster);
				if(aa>=1&&aa<=3&&!(caps.spatialAAModeMask&(1u<<aa))){supported=false;why="Captured native spatial filter is unavailable.";}
				if(aa==4&&!caps.msaa4Supported){supported=false;why="Captured native coverage path is unavailable.";}
				if(aa==5&&!caps.taaSupported){supported=false;why="Captured native temporal AA path is unavailable.";}
				if(up&&!caps.temporalUpscalingSupported){supported=false;why="Captured native temporal upscaling path is unavailable.";}
				output["cases"].push_back({{"caseId",Case(up,aa,rate)},{"known",known},{"supported",known?Json(supported):Json(nullptr)},
					{"reason",known?why:"Exact native device/format qualification was not captured."},{"aaMode",aa},{"upscalingMode",up},
					{"vrsEnabled",rate},{"sampleCount",configuration.sampleCount},{"internalExtent",{up?320:640,up?180:360}},{"outputExtent",{640,360}}});
			}
			const auto path=Secure(state->root,"matrix-capabilities.json");
			if(std::filesystem::exists(path)){const auto prior=Json::parse(Read(path));Require(prior.at("runNonce")==state->nonce&&prior.at("bootId")==state->boot,"Capability file belongs to another run.");}
			Write(path,output.dump(2));state->capability=std::move(output);reason.clear();return true;
		}
		catch(const std::exception& e){Fail(reason,e.what());return false;}
		catch(...){Fail(reason,"Native baseline publication failed.");return false;}
	}
	std::optional<GameViewNativeEvidenceJob> GameViewGraphicsNativeEvidence::ResolveNextMatchingJob(
		std::shared_ptr<const Renderer::RenderFramePublication> publication,const VulkanContext::RecordedGraphicsView& recorded,
		std::shared_ptr<const GraphicsSettingsSnapshot> canonicalGame,std::string& reason) noexcept
	{
		try
		{
			std::lock_guard guard(state->mutex);const auto checkpoint=state->Observation();
			if(checkpoint.at("phase")!="NativeEvidence"){reason.clear();return {};}
			Require(publication&&recorded.publicationIndex<publication->presentationInputs.size(),"Native matrix publication is unavailable.");
			const auto& view=publication->presentationInputs[recorded.publicationIndex];
			Require(view.graphicsSettings&&view.graphicsView&&view.output.diagnosticsView==RenderViewType::Game,"Matrix frame has no actual Game view/settings.");
			const auto& effective=checkpoint.at("effective");const auto& settings=*view.graphicsSettings;
			// The receipt names canonical Game. The editor's independently
			// projected camera revision belongs to the image and can differ.
			if(!canonicalGame || canonicalGame->target != GraphicsTarget{} || canonicalGame->lifecycle != settings.lifecycle
				|| canonicalGame->revision!=U64(effective.at("revision")) || canonicalGame->publishedFrameId<U64(effective.at("frameId"))
				|| publication->frameId<canonicalGame->publishedFrameId
				||publication->rendererSessionGeneration!=U64(effective.at("renderer"))||publication->backendResourceGeneration!=U64(effective.at("backend")))
			{
				reason="Native frame does not match the managed effective owner. Canonical revision "
					+ std::to_string(canonicalGame ? canonicalGame->revision : 0) + ", expected "
					+ std::to_string(U64(effective.at("revision"))) + ", camera backend "
					+ std::to_string(settings.lifecycle.backendResourceGeneration);
				return {};
			}
			const auto caseId=checkpoint.at("caseId").get<std::string>();Require(Token(caseId),"Matrix case identity is unsafe.");
			const auto start=Json::parse(Read(Secure(state->root,"matrix-start.json")));const auto manifestBytes=Read(Secure(state->root,"host-manifest.json"));
			const auto manifest=Json::parse(manifestBytes);const auto hash=Hash(manifestBytes);
			Require(start.at("runNonce")==state->nonce&&start.at("bootId")==state->boot&&start.at("manifestSha256")==hash
				&&manifest.at("schemaVersion")==1&&manifest.at("fixtureId")=="game-view-graphics-matrix-v1"
				&&manifest.at("runNonce")==state->nonce&&manifest.at("bootId")==state->boot&&manifest.at("hostType")==state->host,
				"Pinned host manifest/start identities differ.");
			Require(manifest.at("cases").is_array()&&manifest.at("cases").size()==24,"Pinned host manifest must contain exactly 24 cases.");
			std::set<std::string> identities;const Json* selected=nullptr;
			for(const auto& row:manifest.at("cases"))
			{
				const auto id=row.at("caseId").get<std::string>();const auto& tuple=row.at("requested");
				const auto up=U64(tuple.at("upscalingMode")),aa=U64(tuple.at("aaMode"));
				Require(up<2&&aa<6&&id==Case(static_cast<std::uint32_t>(up),static_cast<std::uint32_t>(aa),tuple.at("vrsEnabled").get<bool>())
					&&row.at("hostType")==state->host&&identities.insert(id).second,"Pinned matrix contains an invalid/duplicate requested tuple.");
				if(id==caseId)selected=&row;
			}
			Require(selected&&selected->at("hostType")==state->host,"Checkpoint case is absent from pinned host manifest.");
			const auto& requested=selected->at("requested");const auto receiptState=checkpoint.at("receipt").at("state");
			Require(receiptState=="Applied"||receiptState=="Rejected","Native matrix request is not terminal.");
			if(receiptState=="Applied")Require(recorded.antiAliasingMode==U64(requested.at("aaMode"))
				&&recorded.upscalingMode==U64(requested.at("upscalingMode"))
				&&recorded.actualRateAttachment==requested.at("vrsEnabled").get<bool>(),"Recorded tuple differs from the pinned applied request.");
			const auto request=checkpoint.at("requestId").get<std::string>();Require(Token(request)&&U64(Json(request))>0,"Invalid matrix request ID.");
			Require(checkpoint.at("receipt").at("requestId")==request,"Managed terminal receipt belongs to another request.");
			if(std::filesystem::exists(Secure(state->root,"matrix-native-"+caseId+".json"))){reason.clear();return {};}
			reason.clear();return GameViewNativeEvidenceJob{state->nonce,state->boot,state->host,caseId,request,hash,
				std::move(publication),std::move(canonicalGame),recorded,manifest.value("sensitiveRateWitnessFixture",false)};
		}
		catch(const std::exception& e){Fail(reason,e.what());return {};}
		catch(...){Fail(reason,"Native matrix job resolution failed.");return {};}
	}

	bool GameViewGraphicsNativeEvidence::SubmitObservation(const GameViewNativeEvidenceJob& job,
		const GameViewNativeObservation& observation,std::string& reason) noexcept
	{
		try
		{
			// Re-read independent managed/start/manifest owners immediately before
			// consuming a supplied native result. No stale job is acknowledged.
			const auto current=ResolveNextMatchingJob(job.publication,job.recorded,job.canonicalGame,reason);
			Require(current&&current->caseId==job.caseId&&current->requestId==job.requestId&&current->bootId==job.bootId
				&&current->runNonce==job.runNonce&&current->hostType==job.hostType&&current->hostManifestSha256==job.hostManifestSha256,
				"Native matrix job no longer matches the independent managed checkpoint.");
			std::lock_guard guard(state->mutex);const auto checkpoint=state->Observation();
			Require(checkpoint.at("phase")=="NativeEvidence"&&checkpoint.at("requestId")==job.requestId,"Managed matrix checkpoint advanced before publication.");
			const auto& publication=*job.publication;const auto& recorded=job.recorded;
			const auto& view=publication.presentationInputs.at(recorded.publicationIndex);const auto& settings=*view.graphicsSettings;
			Require(observation.device.renderer==publication.rendererSessionGeneration&&observation.device.backend==publication.backendResourceGeneration,
				"Observed device differs from the actual native publication.");
			Json result={{"schemaVersion",1},{"fixtureId","game-view-graphics-native-v1"},{"runNonce",job.runNonce},{"bootId",job.bootId},
				{"caseId",job.caseId},{"hostType",job.hostType},{"requestId",job.requestId},{"hostManifestSha256",job.hostManifestSha256},
				{"status","Unverified"},{"reason","Only genuine supplied native groups are recorded; independent quality/display/content may be missing."}};
			Json owner={{"frameId",std::to_string(publication.frameId)},{"settingsRevision",std::to_string(settings.revision)},
				{"canonicalGameRevision",std::to_string(job.canonicalGame->revision)},{"canonicalGameFrameId",std::to_string(job.canonicalGame->publishedFrameId)},
				{"publicationIndex",recorded.publicationIndex},{"renderer",std::to_string(publication.rendererSessionGeneration)},
				{"backend",std::to_string(publication.backendResourceGeneration)},{"viewLifetime",std::to_string(view.graphicsView->lifetimeGeneration)},
				{"outputKind",static_cast<std::uint32_t>(view.graphicsView->outputKind)},{"outputId",view.graphicsView->outputId},
				{"physicalPassGeneration",std::to_string(recorded.physicalPassGeneration)},
				{"rasterTargetGeneration",std::to_string(recorded.rasterTargetGeneration)},
				{"displayTargetGeneration",std::to_string(recorded.presentationTargetGeneration)},
				{"processingTargetGeneration",observation.processingTargetGeneration?Json(std::to_string(*observation.processingTargetGeneration)):Json(nullptr)},
				{"cameraId",view.graphicsCamera?Json(ToHexString(view.graphicsCamera->cameraId)):Json(nullptr)}};
			result["owner"]=std::move(owner);
			GraphicsAAConfiguration configuration;
			Require(DeriveGraphicsAAConfiguration(settings.values,configuration)==GraphicsRequestReason::None,"Actual published graphics tuple cannot be decoded.");
			result["configuration"]={{"aaMode",recorded.antiAliasingMode},{"upscalingMode",recorded.upscalingMode},
				{"vrsEnabled",recorded.actualRateAttachment},{"internalExtent",{recorded.internalWidth,recorded.internalHeight}},
				{"outputExtent",{recorded.width,recorded.height}},{"sharpness",configuration.sharpening}};
			result["execution"]={{"meshTaskDrawCount",recorded.meshTaskDrawCount},{"indexedDrawCount",recorded.indexedDrawCount},
				{"coverageSamples",recorded.rasterSampleCount},{"temporalResolveCount",recorded.temporalResolveCount},
				{"spatialFilterMode",recorded.spatialFilterMode},{"spatialFilterCount",recorded.spatialFilterCount},
				{"previousFrameId",std::to_string(recorded.temporalPreviousFrameId)},{"historyOwner",std::to_string(recorded.historyCompatibilityGeneration)}};
			if(observation.colorResolveMode)result["execution"]["colorResolveMode"]=*observation.colorResolveMode;
			if(observation.depthResolveMode)result["execution"]["depthResolveMode"]=*observation.depthResolveMode;
			if(observation.identityResolveMode)result["execution"]["identityResolveMode"]=*observation.identityResolveMode;
			if(observation.motionDepthSample)result["execution"]["motionDepthSample"]=*observation.motionDepthSample;
			// Timing is joined to this retained camera, never a latest-frame sample.
			Json performance={{"cpuPrimaryPreCopyMilliseconds",nullptr},{"gpuMilliseconds",nullptr},
				{"gpuMeasured",false},{"gpuMissingReason","No completed matched query observation."},
				{"memoryComplete",false},{"knownAllocatedBytes",nullptr},{"allocations",Json::array()}};
			if (observation.performance && observation.performance->owner)
			{
				const auto& gpu=*observation.performance;
				const auto& timing=gpu.owner;
				Require(timing->frameId==publication.frameId&&timing->publicationIndex==recorded.publicationIndex
					&&timing->settingsRevision==settings.revision&&timing->renderer==publication.rendererSessionGeneration
					&&timing->backend==publication.backendResourceGeneration,"Performance owner differs from actual camera publication.");
				performance["cpuPrimaryPreCopyMilliseconds"]=timing->cpuMeasured?Json(timing->cpuPrimaryPreCopyMilliseconds):Json(nullptr);
				performance["cpuScope"]="Primary native recording before telemetry enumeration and validation capture copies; includes enabled validation command recording.";
				performance["rateWitness"]=timing->rateWitness;
				performance["performanceOnly"]=true;
				performance["backendFrameSerial"]=std::to_string(timing->backendFrameSerial);
				performance["frameSlot"]=timing->frameSlot;
				performance["outputExtent"]={timing->outputWidth,timing->outputHeight};
				performance["knownAllocatedBytes"]=std::to_string(timing->knownAllocatedBytes);
				performance["memoryScope"]="Active same-camera native VMA suballocation sizes; deduplicated by allocation/image, not device heap reservation.";
				performance["missingCategories"]=timing->missingCategories;
				std::uint64_t targetImageBytes=0, motionBufferBytes=0;
				for(const auto& allocation:timing->allocations) if(allocation.counted)
				{
					if(allocation.buffer) motionBufferBytes+=allocation.bytes; else targetImageBytes+=allocation.bytes;
				}
				performance["knownTargetImageBytes"]=std::to_string(targetImageBytes);
				performance["knownMotionBufferBytes"]=std::to_string(motionBufferBytes);
				for(const auto& allocation:timing->allocations) performance["allocations"].push_back({
					{"name",allocation.name},{"image",std::to_string(allocation.image)},{"buffer",std::to_string(allocation.buffer)},{"allocation",std::to_string(allocation.allocation)},
					{"bytes",allocation.measured?Json(std::to_string(allocation.bytes)):Json(nullptr)},
					{"counted",allocation.counted},{"aliasOf",allocation.aliasOf},{"missingReason",allocation.missingReason}});
				Require(observation.pixels&&timing->command==observation.pixels->recording.command
					&&gpu.completedSubmission.command==observation.pixels->submission.command
					&&gpu.completedSubmission.fence==observation.pixels->submission.fence
					&&gpu.completedSubmission.fenceEpoch==observation.pixels->submission.fenceEpoch
					&&gpu.completedSubmission.submitSerial==observation.pixels->submission.submitSerial,
					"Performance data did not complete with this exact capture submission.");
				performance["gpuMeasured"]=gpu.measured;performance["gpuMilliseconds"]=gpu.measured?Json(gpu.milliseconds):Json(nullptr);
				performance["gpuMissingReason"]=gpu.reason;performance["beginTick"]=std::to_string(gpu.beginTick);
				performance["endTick"]=std::to_string(gpu.endTick);performance["firstQuery"]=timing->firstQuery;
				performance["queryPoolGeneration"]=std::to_string(timing->poolGeneration);
				performance["timestampValidBits"]=timing->timestampValidBits;
				performance["timestampPeriodNanoseconds"]=timing->timestampPeriodNanoseconds;
				performance["gpuScope"]="Native primary camera commands before validation capture copy; query ownership and actual completion checked.";
			}
			result["performance"]=std::move(performance);
			result["validation"]={{"requested",observation.device.validationRequested},{"enabled",observation.device.validationEnabled},
				{"errorCount",observation.device.validationErrors?Json(*observation.device.validationErrors):Json(nullptr)}};
			const auto capabilityPath=Secure(state->root,"matrix-capabilities.json");
			if(std::filesystem::exists(capabilityPath))
			{
				const auto bytes=Read(capabilityPath);const auto caps=Json::parse(bytes);
				Require(caps.at("runNonce")==job.runNonce&&caps.at("bootId")==job.bootId,"Capability record differs from native job.");
				for(const auto& row:caps.at("cases"))if(row.at("caseId")==job.caseId)
					result["capability"]={{"known",row.at("known")},{"supported",row.at("supported")},{"reason",row.at("reason")},
						{"recordPath","matrix-capabilities.json"},{"recordSha256",Hash(bytes)}};
			}
			result["captures"]=Json::array();
			if(const auto* pixels=observation.pixels)
			{
				const auto& capture=pixels->recording;const auto& source=capture.source;const auto& identity=source.identity;
				Require(capture.lifetime&&capture.recordingId&&capture.command&&pixels->submission.command==capture.command
					&&pixels->submission.fence&&pixels->submission.fenceEpoch&&pixels->submission.submitSerial,
					"Native pixels have no retained completed staging/submission owner.");
				Require(identity.frameId==publication.frameId&&identity.settingsRevision==settings.revision
					&&identity.publicationIndex==recorded.publicationIndex&&identity.lifecycle==settings.lifecycle&&identity.view==*view.graphicsView
					&&identity.targetGeneration==recorded.presentationTargetGeneration&&source.extent.width==recorded.width&&source.extent.height==recorded.height,
					"Readback pixels differ from their actual normal camera publication.");
				Require((job.hostType=="EditorGameView"&&identity.source==NormalCameraOutput::EditorGameView)
					||(job.hostType=="ExportedRuntime"&&identity.source==NormalCameraOutput::MainRuntime),"Native image is not this lane's normal output.");
				const auto converted=Renderer::VulkanReadback::ConvertToRgba8(pixels->nativeBytes,source.extent.width,source.extent.height,source.format,source.encoding);
				Require(converted==pixels->rgba8&&pixels->deliveredEncoding==(source.encoding==Renderer::RenderCaptureColorEncoding::Linear
					?Renderer::RenderCaptureColorEncoding::Srgb:source.encoding),"Encoded pixels differ from the exact native byte/encoding payload.");
				Require(identity.imageStage==Renderer::RenderCaptureImageStage::Raw||identity.imageStage==Renderer::RenderCaptureImageStage::Processed
					||identity.imageStage==Renderer::RenderCaptureImageStage::Composited||identity.imageStage==Renderer::RenderCaptureImageStage::Legacy,
					"Normal output capture stage is unknown.");
				const auto png=Renderer::EncodeRgba8ToPng(pixels->rgba8,source.extent.width,source.extent.height);
				const auto pngName=job.caseId+"-normal.png",rawName=job.caseId+"-normal.bin";
				const auto hash=state->Artifact(pngName,png);const auto nativeHash=state->Artifact(rawName,pixels->nativeBytes);
				const auto stage=identity.imageStage==Renderer::RenderCaptureImageStage::Raw?"raw":identity.imageStage==Renderer::RenderCaptureImageStage::Processed?"processed"
					:identity.imageStage==Renderer::RenderCaptureImageStage::Composited?"composited":"legacy";
				result["normalOutput"]=true;
				result["captures"].push_back({{"stage",stage},{"path",pngName},{"sha256",hash},{"nativePath",rawName},{"nativeSha256",nativeHash},
					{"nativeFormat",static_cast<std::uint32_t>(source.format)},{"frameId",std::to_string(identity.frameId)},{"settingsRevision",std::to_string(identity.settingsRevision)},
					{"targetGeneration",std::to_string(identity.targetGeneration)},{"processingTargetGeneration",result["owner"]["processingTargetGeneration"]},
					{"extent",{source.extent.width,source.extent.height}},{"sourceEncoding",static_cast<std::uint32_t>(source.encoding)},
					{"deliveredEncoding",static_cast<std::uint32_t>(pixels->deliveredEncoding)},{"backendReadback",true},{"deterministicFallback",false},{"completed",true}});
				result["submission"]={{"accepted",true},{"completed",true},{"serial",std::to_string(pixels->submission.submitSerial)},
					{"completionSerial",observation.completionSerial?Json(std::to_string(*observation.completionSerial)):Json(nullptr)},
					{"commandSerial",observation.commandSerial?Json(std::to_string(*observation.commandSerial)):Json(nullptr)}};
				if(observation.content)
				{
					const auto& content=*observation.content;Require(Same(content.identity,identity)&&content.actualOwnerProof.is_object()&&!content.actualOwnerProof.empty(),"Content proof belongs to another capture.");
					const auto name=job.caseId+"-owners.json",bytes=content.actualOwnerProof.dump(2);
					const auto proofHash=state->Artifact(name,{reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()});
					result["content"]={{"graphicsProfileId",content.graphicsProfileId},{"graphicsProfileSha256",content.graphicsProfileSha256},
						{"poseFileSha256",content.poseFileSha256},{"archiveControlsSha256",content.archiveControlsSha256},{"actualOwnerProofPath",name},{"actualOwnerProofSha256",proofHash}};
				}
				if(observation.display)
				{
					const auto& display=*observation.display;Require(job.hostType=="EditorGameView"&&Same(display.identity,identity)
						&&display.sampledGeneration==identity.targetGeneration&&display.contentSerial&&display.submitSerial&&display.completionSerial>=display.submitSerial,
						"Editor display proof differs from the exact completed sampled content.");
					result["display"]={{"sampledGeneration",std::to_string(display.sampledGeneration)},{"contentSerial",std::to_string(display.contentSerial)},
						{"submitSerial",std::to_string(display.submitSerial)},{"completionSerial",std::to_string(display.completionSerial)}};
				}
				if(observation.witness)
				{
					const auto& witness=*observation.witness;Require(witness.frameId==identity.frameId&&witness.settingsRevision==identity.settingsRevision
						&&witness.renderer==identity.lifecycle.rendererSessionGeneration&&witness.backend==identity.lifecycle.backendResourceGeneration
						&&witness.viewLifetime==identity.view.lifetimeGeneration&&witness.view==identity.view
						&&witness.targetGeneration==recorded.rasterTargetGeneration&&witness.targetGeneration&&witness.commandSerial
						&&observation.commandSerial&&witness.commandSerial==*observation.commandSerial
						&&witness.submitSerial&&witness.completionSerial>=witness.submitSerial
						&&witness.artifact.is_object()&&!witness.artifact.empty(),"Completed fragment witness belongs to another native frame.");
					const auto name=job.caseId+"-rates.json",bytes=witness.artifact.dump(2);
					const auto rateHash=state->Artifact(name,{reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()});
					result["execution"]["observedEligibleFragments"]=std::to_string(witness.observedEligibleFragments);
					result["execution"]["observedCoarseFragments"]=std::to_string(witness.observedCoarseFragments);
					result["execution"]["observedSensitiveFragments"]=witness.observedSensitiveFragments?Json(std::to_string(*witness.observedSensitiveFragments)):Json(nullptr);
					result["execution"]["observedSensitiveCoarseFragments"]=witness.observedSensitiveCoarseFragments?Json(std::to_string(*witness.observedSensitiveCoarseFragments)):Json(nullptr);
					result["execution"]["rateEvidencePath"]=name;result["execution"]["rateEvidenceSha256"]=rateHash;
				}
				if (observation.hudWitness)
				{
					const auto& hud = *observation.hudWitness;
					Require(hud.frameId == identity.frameId && hud.settingsRevision == identity.settingsRevision
						&& hud.renderer == identity.lifecycle.rendererSessionGeneration && hud.backend == identity.lifecycle.backendResourceGeneration
						&& hud.view == identity.view && hud.viewLifetime == identity.view.lifetimeGeneration
						&& hud.targetGeneration == identity.targetGeneration && observation.commandSerial
						&& hud.commandSerial == *observation.commandSerial && hud.submitSerial == pixels->submission.submitSerial
						&& hud.completionSerial >= hud.submitSerial && hud.artifact.is_object(), "HUD witness differs from its actual normal output command.");
					// Verify the authored black/white marker in actual completed normal
					// pixels. This does not infer whole-image quality or a no-HUD baseline.
					bool markerPixels = source.extent.width >= 32u && source.extent.height >= 32u;
					for (std::uint32_t y = 8u; markerPixels && y < 24u; ++y)
						for (std::uint32_t x = 8u; x < 24u; ++x)
						{
							const auto offset = (std::size_t(y) * source.extent.width + x) * 4u;
							const auto expected = x < 16u ? 0u : 255u;
							if (pixels->rgba8[offset] != expected || pixels->rgba8[offset+1u] != expected
								|| pixels->rgba8[offset+2u] != expected || pixels->rgba8[offset+3u] != 255u) { markerPixels = false; break; }
						}
					const bool fine = hud.observedEligibleFragments > 0u && hud.observedCoarseFragments == 0u
						&& hud.artifact.at("validation").get<std::uint32_t>() == static_cast<std::uint32_t>(GameViewRateWitness::HistogramValidation::ConsistentFine)
						&& hud.artifact.at("invalidRateInvocations").get<std::uint32_t>() == 0u;
					const auto hudName = job.caseId + "-hud-rates.json", hudBytes = hud.artifact.dump(2);
					const auto hudHash = state->Artifact(hudName, {reinterpret_cast<const std::uint8_t*>(hudBytes.data()), hudBytes.size()});
					result["hud"] = {{"normalPath", pngName}, {"normalSha256", hash}, {"imageStage", "composited"},
						{"frameId", std::to_string(identity.frameId)}, {"settingsRevision", std::to_string(identity.settingsRevision)},
						{"targetGeneration", std::to_string(identity.targetGeneration)}, {"extent", {source.extent.width, source.extent.height}},
						{"fixedMarkerBounds", {8,8,24,24}}, {"markerPixelBoundsPassed", markerPixels}, {"observedFineRatePassed", fine},
						{"singleFrameMarkerAndFineRatePassed", markerPixels && fine}, {"crossConfigurationNormalPairStatus", "Unverified"},
						{"rateEvidencePath", hudName}, {"rateEvidenceSha256", hudHash},
						{"observedFragments", std::to_string(hud.observedEligibleFragments)}, {"observedCoarseFragments", std::to_string(hud.observedCoarseFragments)},
						{"commandSerial", std::to_string(hud.commandSerial)}, {"submitSerial", std::to_string(hud.submitSerial)}, {"completionSerial", std::to_string(hud.completionSerial)}};
					if (const auto* before = observation.hudBeforePixels)
					{
						const auto& prior = before->recording; const auto& priorSource = prior.source; const auto& priorId = priorSource.identity;
						Require(prior.lifetime && prior.recordingId && prior.command == capture.command && before->submission == pixels->submission
							&& priorId.frameId == identity.frameId && priorId.settingsRevision == identity.settingsRevision
							&& priorId.lifecycle == identity.lifecycle && priorId.view == identity.view && priorId.publicationIndex == identity.publicationIndex
							&& priorId.targetGeneration == recorded.rasterTargetGeneration && priorId.imageStage == Renderer::RenderCaptureImageStage::Processed
							&& priorSource.extent.width == source.extent.width && priorSource.extent.height == source.extent.height,
							"Supporting processed HUD source differs from its completed frame/target.");
						const auto exact = Renderer::VulkanReadback::ConvertToRgba8(before->nativeBytes, priorSource.extent.width, priorSource.extent.height, priorSource.format, priorSource.encoding);
						Require(exact == before->rgba8 && before->deliveredEncoding == Renderer::RenderCaptureColorEncoding::Srgb,
							"Supporting processed HUD source encoding differs from actual native bytes.");
						const auto beforeName = job.caseId + "-hud-processed-source.png";
						const auto beforePng = Renderer::EncodeRgba8ToPng(before->rgba8, priorSource.extent.width, priorSource.extent.height);
						const auto beforeHash = state->Artifact(beforeName, beforePng);
						result["hud"]["supportingProcessedSource"] = {{"path", beforeName}, {"sha256", beforeHash}, {"stage", "processed"},
							{"normalCompositedOutput", false}, {"isolatesOnlyHud", false}, {"frameId", std::to_string(priorId.frameId)},
							{"settingsRevision", std::to_string(priorId.settingsRevision)}, {"targetGeneration", std::to_string(priorId.targetGeneration)},
							{"recordingId", std::to_string(prior.recordingId)}, {"nativeFormat", static_cast<std::uint32_t>(priorSource.format)},
							{"sourceEncoding", static_cast<std::uint32_t>(priorSource.encoding)}, {"deliveredEncoding", static_cast<std::uint32_t>(before->deliveredEncoding)}};
					}
				}
			}
			const auto output=Secure(state->root,"matrix-native-"+job.caseId+".json");Require(!std::filesystem::exists(output),"Native evidence already exists.");
			Write(output,result.dump(2));reason.clear();return true;
		}
		catch(const std::exception& e){Fail(reason,e.what());return false;}
		catch(...){Fail(reason,"Native matrix observation publication failed.");return false;}
	}
}
