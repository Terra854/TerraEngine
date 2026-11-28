// Validation-only protocol IO; no scene mutation, submission or GPU wait lives here.
#include "GameViewTemporalReplayProtocol.h"
#include "GraphicsFixtureFileRead.h"
#include "Renderer/RenderCaptureEncoding.h"
#include "Renderer/RHI/Vulkan/VulkanReadbackConversion.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsCatalog.h"
#include "Utilities/AtomicFileWrite.h"
#ifdef _WIN32
#include <bcrypt.h>
#endif
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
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
		Json SettingsValues(const GraphicsSettingsSnapshot& snapshot)
		{
			// Preserve variant kinds and full-width integers in the external proof;
			// the reader can independently compare the entire canonical value set.
			Json values=Json::array();
			for(const auto& setting:snapshot.values)
			{
				Json value;
				std::visit([&](const auto& typed){using T=std::decay_t<decltype(typed)>;
					if constexpr(std::is_same_v<T,UUID>)value=ToHexString(typed);
					else if constexpr(std::is_same_v<T,std::uint64_t>)value=std::to_string(typed);
					else value=typed;},setting.value);
				values.push_back({{"id",static_cast<std::uint32_t>(setting.id)},{"kind",setting.value.index()},{"value",std::move(value)}});
			}
			return values;
		}
		void Fail(std::string& reason,const char* text) noexcept {try{reason=text;}catch(...) {}}
		std::filesystem::path::string_type Env(const char* name)
		{
#ifdef _WIN32
			const std::wstring key(name,name+std::char_traits<char>::length(name));
			const auto count=GetEnvironmentVariableW(key.c_str(),nullptr,0);if(!count)return {};
			std::wstring value(count,L'\0');const auto read=GetEnvironmentVariableW(key.c_str(),value.data(),count);
			Require(read&&read<count,"Replay opt-in environment changed during capture.");value.resize(read);return value;
#else
			(void)name;
			return {}; // The installed replay uses the Windows SHA-256 provider.
#endif
		}
		bool Token(std::string_view value)
		{
			if(value.empty()||value.size()>128)return false;
			for(const unsigned char c:value)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'))return false;
			return true;
		}
		std::string Ascii(const std::filesystem::path::string_type& value)
		{std::string result;for(const auto c:value){Require(c>0&&c<128,"Replay identity is not ASCII.");result.push_back(static_cast<char>(c));}return result;}
		std::uint64_t U64(const Json& value)
		{
			if(value.is_number_unsigned())return value.get<std::uint64_t>();
			if(value.is_number_integer()){auto v=value.get<std::int64_t>();Require(v>=0,"Negative replay identifier.");return static_cast<std::uint64_t>(v);}
			Require(value.is_string(),"Replay identifier has the wrong type.");const auto text=value.get<std::string>();std::uint64_t result=0;
			const auto parsed=std::from_chars(text.data(),text.data()+text.size(),result);
			Require(!text.empty()&&parsed.ec==std::errc{}&&parsed.ptr==text.data()+text.size(),"Malformed replay identifier.");return result;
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
			throw std::runtime_error("The installed replay witness requires the Windows SHA-256 provider.");
#endif
		}
		std::string Hash(std::string_view bytes){return Hash({reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()});}
		std::filesystem::path Secure(const std::filesystem::path& root,const std::filesystem::path& relative)
		{
			Require(!relative.empty()&&!relative.is_absolute()&&!relative.has_root_name()&&!relative.has_root_directory(),"Replay artifact path must be relative.");
			for(const auto& part:relative)Require(part!=".."&&part!="."&&part.native().find(':')==std::filesystem::path::string_type::npos,"Replay artifact path traversal is invalid.");
			const auto target=root/relative;
			// Reject junctions/symlinks in existing components, including the pinned
			// lane ancestors. All generated artifacts use controlled single names.
			for(auto current=target;!current.empty();current=current.parent_path())
			{
#ifdef _WIN32
				const auto attributes=GetFileAttributesW(current.c_str());
				if(attributes!=INVALID_FILE_ATTRIBUTES)Require(!(attributes&FILE_ATTRIBUTE_REPARSE_POINT),"Replay artifact uses a reparse point.");
#else
				std::error_code error;
				Require(!std::filesystem::is_symlink(std::filesystem::symlink_status(current,error)),"Replay artifact uses a symbolic link.");
#endif
				if(current==current.parent_path())break;
			}
			return target;
		}
		std::string Read(const std::filesystem::path& path)
		{
			auto text=ReadGraphicsFixtureFile(path,8u*1024u*1024u);
			Require(bool(text),"Replay input is unavailable or exceeds its bounded size.");return std::move(*text);
		}
		void Write(const std::filesystem::path& path,std::string_view bytes)
		{Utilities::AtomicFileWriteTransaction transaction(path);const auto result=transaction.Commit(bytes);Require(result.committed,"Atomic replay artifact publication failed.");}

		bool Hex(std::string_view value)
		{
			if(value.size()!=64)return false;
			for(char c:value)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
			return true;
		}
		std::int64_t I64(const Json& v)
		{
			Require(v.is_number_integer(),"Replay signed coordinate is not an integer.");
			if(v.is_number_unsigned())Require(v.get<std::uint64_t>()<=INT64_MAX,"Replay coordinate overflows int64.");
			return v.get<std::int64_t>();
		}
		std::vector<GameViewReplayGeometry> Geometry(const Json& rows,bool hasOccluder)
		{
			// Disocclusion and replacement author a fourth, independently owned
			// foreground occluder. The original three-geometry recipe stays pinned.
			Require(rows.is_array()&&rows.size()==(hasOccluder?4u:3u),"Replay frozen geometry owner count differs.");
			std::vector<GameViewReplayGeometry> result;std::set<std::string> names;
			for(const auto& row:rows)
			{
				GameViewReplayGeometry g;g.name=row.at("id").get<std::string>();
				const bool occluder=g.name=="occluder";
				Require(g.name=="slanted-panel"||g.name=="thin-rigid-foreground"||g.name=="deforming-ribbon"||g.name=="replacement-ribbon"||(hasOccluder&&occluder),"Unknown replay geometry owner.");
				Require(names.insert(g.name).second,"Duplicate replay geometry owner.");
				const auto depth=I64(row.at("depth"));Require(occluder?depth==0:(depth>=1&&depth<=3),"Replay geometry depth is outside the frozen scene.");g.depth=static_cast<std::int32_t>(depth);
				const auto& vertices=row.at("verticesTicks");Require(vertices.is_array()&&vertices.size()==4,"Replay quad vertex count differs.");
				for(std::size_t i=0;i<4;++i){Require(vertices[i].is_array()&&vertices[i].size()==2,"Replay vertex dimensions differ.");for(std::size_t axis=0;axis<2;++axis){g.verticesTicks[i][axis]=I64(vertices[i][axis]);Require(std::abs(static_cast<double>(g.verticesTicks[i][axis]))<=4096.0*8192.0,"Replay vertex exceeds protected localization range.");}}
				result.push_back(std::move(g));
			}
			Require(names.contains("slanted-panel")&&names.contains("thin-rigid-foreground")&&(names.contains("deforming-ribbon")!=names.contains("replacement-ribbon"))&&names.contains("occluder")==hasOccluder,"Replay frozen owner set differs.");return result;
		}
		bool SameGeometry(const std::vector<GameViewReplayGeometry>& a,const std::vector<GameViewReplayGeometry>& b)
		{
			if(a.size()!=b.size())return false;
			for(std::size_t i=0;i<a.size();++i)if(a[i].name!=b[i].name||a[i].depth!=b[i].depth||a[i].verticesTicks!=b[i].verticesTicks)return false;
			return true;
		}
		std::string Stage(const FrameColorPixels& pixels)
		{
			if(pixels.recording.source.rawMotion)return "motion-validity";
			Require(pixels.recording.source.identity.imageStage==Renderer::RenderCaptureImageStage::Composited,"Replay color is not the ordinary composited output.");return "composited";
		}
	}
	struct GameViewTemporalReplayProtocol::State
	{
		std::filesystem::path root;std::string nonce,host,boot,planHash,planBytes;Json plan;
		std::uint64_t completed=0;std::mutex mutex;
		struct Previous { std::uint64_t frameId;std::uint32_t sampleIndex;std::string sequence;VulkanContext::RecordedGraphicsView recorded; };
		std::optional<Previous> previous;
		GameViewTemporalReplayProtocolStep Load()
		{
			Require(Read(Secure(root,"sequence-plan.json"))==planBytes,"Pinned replay plan changed during this boot.");
			// Each immutable phase has its own name. Never race a managed atomic
			// replacement while the native reader holds an older Windows handle.
			// Render wins only for this exact next permit; a malformed Render file
			// must fail rather than silently reverting to an earlier Prepare.
			const auto stem="sequence-permit-"+std::to_string(completed+1);
			const auto renderPath=Secure(root,stem+"-render.json");
			const auto preparePath=Secure(root,stem+"-prepare.json");
			const bool immutableRender=std::filesystem::exists(renderPath);
			const bool immutablePrepare=!immutableRender&&std::filesystem::exists(preparePath);
			const auto packet=Json::parse(Read(immutableRender?renderPath:immutablePrepare?preparePath:Secure(root,"sequence-permit.json")));
			Require(packet.at("schemaVersion")==1&&packet.at("fixtureId")=="game-view-temporal-sequence-v1"&&packet.at("runNonce")==nonce&&packet.at("hostType")==host&&packet.at("caseId")==plan.at("caseId")&&packet.at("planSha256")==planHash,"Replay permit identity differs from pinned plan.");
			const auto incomingBoot=packet.at("bootId").get<std::string>();Require(Token(incomingBoot),"Invalid replay boot identity.");
			Require(boot.empty()||boot==incomingBoot,"Replay boot changed in an active protocol owner.");
			const auto id=U64(packet.at("permitId"));Require(id==completed+1&&id<=plan.at("steps").size(),"Replay permit skipped, repeated a completed step, or exceeded the plan.");
			const auto& row=plan.at("steps").at(static_cast<std::size_t>(id-1));Require(packet.at("step")==row,"Replay permit step is not exactly the pinned immutable step.");
			GameViewTemporalReplayProtocolStep result;result.bootId=incomingBoot;result.caseId=plan.at("caseId").get<std::string>();result.planSha256=planHash;
			result.phase=packet.at("phase").get<std::string>();Require(result.phase=="Prepare"||result.phase=="Render","Unknown replay permit phase.");
			Require((!immutableRender||result.phase=="Render")&&(!immutablePrepare||result.phase=="Prepare"),"Immutable replay permit filename and phase disagree.");
			result.graphicsRequestId=U64(packet.at("graphicsRequestId"));result.effectiveRevision=U64(packet.at("effectiveRevision"));
			if(result.phase=="Render")Require(result.graphicsRequestId&&result.effectiveRevision,"Render permit lacks actual managed receipt identity.");
			result.sequence=row.at("sequence").get<std::string>();Require(Token(result.sequence),"Invalid replay sequence identity.");
			const auto sample=U64(row.at("sampleIndex"));Require(sample<=UINT32_MAX,"Replay sample index overflows.");result.sampleIndex=static_cast<std::uint32_t>(sample);
			result.action=row.at("action").get<std::string>();Require(result.action=="render"||result.action=="fresh"||result.action=="replace-render-owner","Unknown replay action.");
			const bool fresh=plan.at("requiresIndependentBoot").get<bool>();
			const auto expectedReset=!fresh&&result.sampleIndex==0&&result.sequence=="cut"?GameViewTemporalReplayResetKind::CameraCut
				:(!fresh&&result.sampleIndex==0&&(result.sequence=="resize"||result.sequence=="odd-resize")?GameViewTemporalReplayResetKind::Resize:GameViewTemporalReplayResetKind::None);
			const auto reset=row.value("resetKind",std::string("None"));
			result.resetKind=reset=="CameraCut"?GameViewTemporalReplayResetKind::CameraCut:reset=="Resize"?GameViewTemporalReplayResetKind::Resize:GameViewTemporalReplayResetKind::None;
			Require((reset=="None"||reset=="CameraCut"||reset=="Resize")&&result.resetKind==expectedReset,"Replay reset expectation differs from the exact sequence boundary.");
			std::set<std::string> stages;for(const auto& stage:row.at("captureStages")){const auto text=stage.get<std::string>();Require(text=="composited"||text=="motion-validity","Unknown requested replay image stage.");Require(stages.insert(text).second,"Duplicate replay capture stage.");result.captureStages.push_back(text);}
			auto& request=result.request;request.permit.permitId=id;request.producerSequence=id;request.transactionId="temporal-"+nonce+"-"+std::to_string(id);
			request.poseSha256=row.at("poseSha256").get<std::string>();const auto canonical=row.at("poseCanonicalJson").get<std::string>();Require(Hex(request.poseSha256)&&Hash(canonical)==request.poseSha256&&Json::parse(canonical)==row.at("pose"),"Replay pose canonical bytes/hash/object disagree.");
			request.simulationTick=I64(row.at("simulationTick"));Require(request.simulationTick>=0&&request.simulationTick==I64(row.at("pose").at("simulationStep")),"Replay animator tick differs from frozen pose.");
			request.replaceRibbon=row.at("replaceRibbon").get<bool>();Require(request.replaceRibbon==(result.action=="replace-render-owner"),"Replay replacement action differs.");
			const bool hasOccluder=result.sequence.starts_with("disocclusion") || result.sequence.starts_with("invalid-motion-wide");
			request.geometry=Geometry(row.at("pose").at("geometry"),hasOccluder);
			request.referenceGeometry=Geometry(plan.at("referenceGeometry"),hasOccluder);
			const auto& extent=row.at("outputExtent");Require(extent.is_array()&&extent.size()==2&&extent==row.at("pose").at("outputExtent"),"Replay output extent differs from pose.");
			for(std::size_t axis=0;axis<2;++axis){const auto size=U64(extent[axis]);Require(size&&size<=8192,"Replay extent is outside bounded native target range.");request.permit.outputExtent[axis]=static_cast<std::uint32_t>(size);}
			const auto& projection=plan.at("projectionFloat32");Require(projection.is_array()&&projection.size()==16,"Replay projection dimensions differ.");
			for(int column=0;column<4;++column)for(int r=0;r<4;++r){const auto value=projection.at(column*4+r).get<double>();const auto f=static_cast<float>(value);Require(std::isfinite(value)&&std::isfinite(f)&&static_cast<double>(f)==value,"Replay projection is not exact finite float32.");request.permit.projection[column][r]=f;}
			const auto& ticks=row.at("pose").at("cameraPositionTicks");Require(ticks.is_array()&&ticks.size()==3,"Replay camera coordinate dimensions differ.");
			for(std::size_t axis=0;axis<3;++axis){const auto metres=static_cast<double>(I64(ticks[axis]))/4096.0;Require(std::isfinite(metres)&&std::abs(metres)<8192,"Replay camera position exceeds local canonical range.");request.permit.cameraPose.position.offsetMetres[axis]=metres;}
			boot=incomingBoot;return result;
		}
		std::string Artifact(const std::string& name,std::span<const std::uint8_t> bytes)
		{
			const auto path=Secure(root,name);Require(!std::filesystem::exists(path),"Replay artifact would overwrite existing evidence.");
			Write(path,{reinterpret_cast<const char*>(bytes.data()),bytes.size()});return Hash(bytes);
		}
	};
	GameViewTemporalReplayProtocol::GameViewTemporalReplayProtocol(std::unique_ptr<State> value):state(std::move(value)){}
	GameViewTemporalReplayProtocol::~GameViewTemporalReplayProtocol()=default;
	std::unique_ptr<GameViewTemporalReplayProtocol> GameViewTemporalReplayProtocol::OpenFromEnvironment(std::string& reason) noexcept
	{
		try
		{
			const auto root=Env("TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_ROOT");const auto nonce=Ascii(Env("TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_RUN_NONCE"));const auto host=Ascii(Env("TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_HOST_TYPE"));
			Require(!root.empty()&&Token(nonce)&&(host=="EditorGameView"||host=="ExportedRuntime"),"Replay opt-in identity is absent or invalid.");
			auto s=std::make_unique<State>();s->root=std::filesystem::path(root);Require(s->root.is_absolute()&&std::filesystem::is_directory(s->root),"Replay root must be an existing absolute directory.");s->nonce=nonce;s->host=host;
			s->planBytes=Read(Secure(s->root,"sequence-plan.json"));s->planHash=Hash(s->planBytes);s->plan=Json::parse(s->planBytes);
			const auto& plan=s->plan;Require(plan.at("schemaVersion")==1&&plan.at("fixtureId")=="game-view-temporal-sequence-plan-v1"&&plan.at("runNonce")==nonce&&plan.at("hostType")==host&&Token(plan.at("caseId").get<std::string>()),"Replay plan identity differs from explicit host opt-in.");
			Require(plan.at("nativeEvidenceRequired")==true&&plan.at("qualificationComplete")==false,"Replay plan cannot claim prequalified native output.");
			const auto& steps=plan.at("steps");Require(steps.is_array()&&!steps.empty()&&steps.size()<=4096,"Replay plan step count is invalid.");for(std::size_t i=0;i<steps.size();++i)Require(U64(steps[i].at("permitId"))==i+1,"Replay plan permit order is not contiguous.");
			const auto& requested=plan.at("requested");Require(U64(requested.at("aaMode"))<=5&&U64(requested.at("upscalingMode"))<=1&&requested.at("vrsEnabled").is_boolean(),"Replay requested native tuple is malformed.");
			for(const char* key:{"internalScale","sharpness"}){const auto v=requested.at(key).get<double>();Require(std::isfinite(v)&&v>=0&&v<=1,"Replay requested resolution/sharpness is invalid.");}Require(requested.at("internalScale").get<double>()>0,"Replay internal scale is zero.");
			reason.clear();return std::unique_ptr<GameViewTemporalReplayProtocol>(new GameViewTemporalReplayProtocol(std::move(s)));
		}
		catch(const std::exception& e){Fail(reason,e.what());return {};}catch(...){Fail(reason,"Replay protocol initialization failed.");return {};}
	}
	bool GameViewTemporalReplayProtocol::ReadPermit(GameViewTemporalReplayProtocolStep& output,std::string& reason) noexcept
	{
		try{std::lock_guard lock(state->mutex);auto result=state->Load();output=std::move(result);reason.clear();return true;}
		catch(const std::exception& e){Fail(reason,e.what());return false;}catch(...){Fail(reason,"Replay permit loading failed.");return false;}
	}

	bool GameViewTemporalReplayProtocol::PublishCompleted(const GameViewTemporalReplayProtocolStep& step,
		const GameViewTemporalReplayCompleted& actual,std::string& reason) noexcept
	{
		try
		{
			std::lock_guard lock(state->mutex);const auto current=state->Load();
			Require(current.phase=="Render"&&step.phase=="Render"&&step.bootId==current.bootId&&step.caseId==current.caseId
				&&step.planSha256==current.planSha256&&step.graphicsRequestId==current.graphicsRequestId&&step.effectiveRevision==current.effectiveRevision
				&&step.resetKind==current.resetKind&&step.sampleIndex==current.sampleIndex&&step.sequence==current.sequence&&step.action==current.action&&step.captureStages==current.captureStages,
				"Completed replay does not belong to the exact outstanding Render permit.");
			const auto& request=step.request;const auto& expected=current.request;const auto& permit=request.permit;
			Require(permit.permitId==expected.permit.permitId&&request.poseSha256==expected.poseSha256&&request.transactionId==expected.transactionId
				&&request.simulationTick==expected.simulationTick&&request.producerSequence==expected.producerSequence&&request.replaceRibbon==expected.replaceRibbon
				&&SameGeometry(request.geometry,expected.geometry)&&SameGeometry(request.referenceGeometry,expected.referenceGeometry)
				&&permit.projection==expected.permit.projection&&permit.outputExtent==expected.permit.outputExtent
				&&permit.cameraPose.position==expected.permit.cameraPose.position&&permit.cameraPose.rotation==expected.permit.cameraPose.rotation&&permit.cameraPose.scale==expected.permit.cameraPose.scale,
				"Native copied replay request differs from the pinned pose input.");
			Require(permit.lifecycle.projectGeneration&&permit.lifecycle.rendererSessionGeneration&&permit.lifecycle.backendResourceGeneration
				&&permit.camera.cameraId!=EMPTY_UUID&&permit.camera.sceneGeneration&&permit.camera.objectLifetimeGeneration&&permit.camera.componentGeneration&&permit.camera.bindingGeneration,
				"Protected camera/lifecycle resolution is absent.");
			Require(actual.poseReceipt.permitId==permit.permitId&&actual.poseReceipt.scene.status==Scene::TransactionStatus::Committed
				&&actual.poseReceipt.scene.transactionId==request.transactionId&&actual.poseReceipt.scene.appliedWriteCount>0
				&&actual.poseObservation.ready&&actual.poseObservation.permitId==permit.permitId&&actual.poseObservation.resolvedTick==request.simulationTick
				&&actual.poseObservation.animatorObjectId==actual.poseReceipt.animatorObjectId&&actual.poseReceipt.animatorObjectId!=EMPTY_UUID,
				"Replay pose lacks the exact committed scene and observed animator receipt.");
			Require(bool(actual.publication),"Replay completion has no retained native publication.");
			const auto& publication=*actual.publication;const auto& recorded=actual.recorded;
			Require(publication.frameId&&publication.rendererSessionGeneration==permit.lifecycle.rendererSessionGeneration
				&&publication.backendResourceGeneration==permit.lifecycle.backendResourceGeneration&&publication.sceneGeneration==permit.camera.sceneGeneration
				&&recorded.publicationIndex<publication.presentationInputs.size(),"Replay publication lifecycle or source index differs.");
			const auto& view=publication.presentationInputs[recorded.publicationIndex];
			Require(view.graphicsCamera&&*view.graphicsCamera==permit.camera&&view.graphicsView&&view.graphicsView->lifetimeGeneration
				&&view.graphicsView->viewType==RenderViewType::Game&&view.graphicsSettings
				&&view.graphicsSettings->lifecycle==permit.lifecycle&&view.graphicsSettings->revision
				&&recorded.width==permit.outputExtent.x&&recorded.height==permit.outputExtent.y
				&&view.projectionMatrix==permit.projection&&view.referenceFrame.canonicalOrigin==permit.cameraPose.position&&view.cameraLocalPosition==glm::vec3(0),
				"Replay normal camera/projection/settings/extent differs from the prepared protected owner.");
			// The preview's native revision and the managed Game revision have
			// different owners. Verify both without treating their numbers as aliases.
			const auto& canonical=actual.canonicalSettings;
			Require(canonical&&canonical->revision==step.effectiveRevision
				&&canonical->target.scope==GraphicsScope::Game&&!canonical->target.camera&&!canonical->target.view
				&&canonical->publishedFrameId&&canonical->publishedFrameId<=publication.frameId
				&&canonical->acceptedIntent&&canonical->acceptedIntent->requestId==step.graphicsRequestId,
				"Replay is missing the exact accepted canonical Game settings owner.");
			const auto& currentCanonical=actual.currentCanonicalSettings?actual.currentCanonicalSettings:canonical;
			const bool backendRebased=canonical->lifecycle!=permit.lifecycle;
			// Native catalog refresh is not another C# command. Keep both owners and
			// allow only backend-generation movement with identical complete intent.
			if(backendRebased)
				Require(actual.currentCanonicalSettings
					&&canonical->lifecycle.projectGeneration==permit.lifecycle.projectGeneration
					&&canonical->lifecycle.playSessionGeneration==permit.lifecycle.playSessionGeneration
					&&canonical->lifecycle.rendererSessionGeneration==permit.lifecycle.rendererSessionGeneration
					&&canonical->lifecycle.backendResourceGeneration<permit.lifecycle.backendResourceGeneration
					&&currentCanonical->revision>canonical->revision
					&&currentCanonical->publishedFrameId>=canonical->publishedFrameId
					&&(!currentCanonical->acceptedIntent||currentCanonical->acceptedIntent==canonical->acceptedIntent),
					"Replay native rebase changed managed authority or a stable lifecycle owner.");
			else Require(currentCanonical->revision==canonical->revision&&currentCanonical->acceptedIntent==canonical->acceptedIntent,
				"Replay replaced canonical authority without an actual backend rebase.");
			Require(currentCanonical->lifecycle==permit.lifecycle&&currentCanonical->publishedFrameId
				&&currentCanonical->publishedFrameId<=publication.frameId
				&&currentCanonical->target==canonical->target&&currentCanonical->values==canonical->values
				&&currentCanonical->preset==canonical->preset&&currentCanonical->sampleCount==canonical->sampleCount
				&&currentCanonical->customPostProcessStages==canonical->customPostProcessStages,
				"Replay current canonical Game owner differs from the original complete managed value set.");
			// The sealed view is a distinct camera/authoring projection (see
			// RenderFrameSealing), not a copy of the canonical Game root. Its exact
			// owner is checked above and its actual native tuple is checked below;
			// comparing unrelated preset/value arrays would reject valid inheritance.
			const bool editor=state->host=="EditorGameView";
			Require(editor?actual.editorUiSubmission>0:actual.editorUiSubmission==0,"Replay editor display submit proof is absent or incorrectly attributed to runtime.");
			Require(view.graphicsView->outputKind==(editor?RenderOutputKind::GameView:RenderOutputKind::MainRuntimeView),"Replay publication is not this host's normal output.");
			const auto& tuple=state->plan.at("requested");GraphicsAAConfiguration aa;
			Require(DeriveGraphicsAAConfiguration(view.graphicsSettings->values,aa)==GraphicsRequestReason::None
				&&recorded.antiAliasingMode==U64(tuple.at("aaMode"))&&recorded.upscalingMode==U64(tuple.at("upscalingMode"))
				&&recorded.actualRateAttachment==tuple.at("vrsEnabled").get<bool>()
				&&aa.internalScale==tuple.at("internalScale").get<float>()&&aa.sharpening==tuple.at("sharpness").get<float>(),
				"Replay actual native AA/upscaling/rate tuple differs from the pinned plan.");
			// Expected labels do not change history. Qualify them only against the
			// recorded native predecessor/jitter and actual target change below.
			const bool temporal=U64(tuple.at("aaMode"))==5||U64(tuple.at("upscalingMode"))==1;
			if(temporal) Require(recorded.temporalResolveCount==1&&recorded.temporalRecordingId==publication.frameId,"Replay temporal owner did not record the actual accepted frame.");
			const bool fresh=state->plan.at("requiresIndependentBoot").get<bool>();
			if((fresh&&state->completed==0)||step.resetKind!=GameViewTemporalReplayResetKind::None)
				Require(recorded.temporalPreviousFrameId==0&&recorded.temporalJitterPhase==0,"First fresh/reset frame retained prior native history or jitter.");
			if(step.resetKind!=GameViewTemporalReplayResetKind::None)
			{
				Require(state->previous&&state->previous->sequence=="continuous"&&state->previous->sampleIndex==63,"Reset sequence lacks its actual completed warmup predecessor.");
				if(temporal) Require(state->previous->recorded.temporalPreviousFrameId!=0,"Reset warmup did not establish native history.");
				if(step.resetKind==GameViewTemporalReplayResetKind::Resize)
					Require((recorded.width!=state->previous->recorded.width||recorded.height!=state->previous->recorded.height)
						&&(recorded.presentationTargetGeneration!=state->previous->recorded.presentationTargetGeneration||recorded.rasterTargetGeneration!=state->previous->recorded.rasterTargetGeneration),"Resize did not produce an actual changed native extent and target.");
			}
			Require(recorded.presentationTargetGeneration&&recorded.rasterTargetGeneration&&!actual.captures.empty(),"Replay completion lacks actual target generations or normal pixels.");
			struct Artifact { std::string stage,path,rawPath;std::vector<std::uint8_t> png;const FrameColorPixels* pixels; };
			std::vector<Artifact> artifacts;std::set<std::string> seen;const FrameColorSubmission* completed=nullptr;bool normal=false;
			for(const auto* pixels:actual.captures)
			{
				Require(pixels!=nullptr,"Replay completion contains a missing capture.");const auto& capture=pixels->recording;const auto& source=capture.source;const auto& id=source.identity;
				Require(capture.lifetime&&capture.recordingId&&capture.command&&pixels->submission.command==capture.command&&pixels->submission.fence
					&&pixels->submission.fenceEpoch&&pixels->submission.submitSerial,"Replay pixels lack actual retained staging/submission ownership.");
				if(completed)Require(*completed==pixels->submission,"Replay stages completed under different native command/fence epochs.");else completed=&pixels->submission;
				Require(id.source==(editor?NormalCameraOutput::EditorGameView:NormalCameraOutput::MainRuntime)&&id.frameId==publication.frameId
					&&id.settingsRevision==view.graphicsSettings->revision&&id.lifecycle==permit.lifecycle&&id.view==*view.graphicsView
					&&id.publicationIndex==recorded.publicationIndex
					&&source.extent.width==(source.rawMotion?recorded.internalWidth:recorded.width)
					&&source.extent.height==(source.rawMotion?recorded.internalHeight:recorded.height)
					&&source.samples==VK_SAMPLE_COUNT_1_BIT&&source.image&&id.targetGeneration,"Replay readback source does not match exact publication/extent/lifecycle.");
				const auto stage=Stage(*pixels);Require(seen.insert(stage).second,"Duplicate replay capture stage.");
				if(stage=="composited")Require(id.targetGeneration==recorded.presentationTargetGeneration,"Replay normal output target differs.");
				else Require(id.targetGeneration==recorded.rasterTargetGeneration,"Replay processing/motion source target differs from retained raster owner.");
				if(source.rawMotion)
				{
					Require((recorded.rasterSampleCount==1u||recorded.sampleZeroMotion)&&source.format==VK_FORMAT_R32G32B32A32_SFLOAT&&pixels->nativeBytes.size()==std::size_t(source.extent.width)*source.extent.height*16u&&pixels->rgba8.empty(),"Replay motion attachment is not exact native RGBA32F.");
					for(std::size_t offset=0;offset<pixels->nativeBytes.size();offset+=16){std::array<float,4> value{};std::memcpy(value.data(),pixels->nativeBytes.data()+offset,16);for(float f:value)Require(std::isfinite(f),"Replay motion attachment contains non-finite data.");Require(value[3]==0.0f||value[3]==1.0f,"Replay motion W is not exact binary validity.");}
				}
				else
				{
					normal=normal||stage=="composited";
					const auto converted=Renderer::VulkanReadback::ConvertToRgba8(pixels->nativeBytes,recorded.width,recorded.height,source.format,source.encoding);
					Require(converted==pixels->rgba8&&pixels->deliveredEncoding==(source.encoding==Renderer::RenderCaptureColorEncoding::Linear?Renderer::RenderCaptureColorEncoding::Srgb:source.encoding),"Replay encoded color differs from its exact native bytes/transfer.");
				}
				if(std::find(step.captureStages.begin(),step.captureStages.end(),stage)!=step.captureStages.end())
				{
					Artifact artifact;artifact.stage=stage;artifact.pixels=pixels;const auto prefix="sequence-"+std::to_string(permit.permitId)+"-"+stage;artifact.rawPath=prefix+".bin";
					if(!source.rawMotion){artifact.path=prefix+".png";artifact.png=Renderer::EncodeRgba8ToPng(pixels->rgba8,recorded.width,recorded.height);}artifacts.push_back(std::move(artifact));
				}
			}
			Require(normal,"Replay has no completed normal composited output witness.");for(const auto& stage:step.captureStages)Require(seen.contains(stage),"A required native replay capture artifact is absent.");
			Json result={{"schemaVersion",1},{"fixtureId","game-view-temporal-sequence-native-v1"},{"runNonce",state->nonce},{"bootId",state->boot},{"hostType",state->host},
				{"caseId",step.caseId},{"planSha256",step.planSha256},{"permitId",std::to_string(permit.permitId)},{"status","Completed"},{"accepted",true},{"completed",true},{"effectiveRevision",std::to_string(step.effectiveRevision)},{"sequence",step.sequence},{"sampleIndex",step.sampleIndex},
				{"graphicsRequestId",std::to_string(step.graphicsRequestId)},{"frameId",std::to_string(publication.frameId)},{"settingsRevision",std::to_string(view.graphicsSettings->revision)},
				{"canonicalAppliedFrameId",std::to_string(canonical->publishedFrameId)},
				{"backendRebase",{{"active",backendRebased},{"originalBackend",std::to_string(canonical->lifecycle.backendResourceGeneration)},
					{"currentBackend",std::to_string(currentCanonical->lifecycle.backendResourceGeneration)},
					{"originalRevision",std::to_string(canonical->revision)},{"currentRevision",std::to_string(currentCanonical->revision)},
					{"originalAppliedFrameId",std::to_string(canonical->publishedFrameId)},{"currentPublishedFrameId",std::to_string(currentCanonical->publishedFrameId)},
					{"originalTarget",{{"scope",static_cast<unsigned>(canonical->target.scope)},{"camera",nullptr},{"view",nullptr}}},
					{"currentTarget",{{"scope",static_cast<unsigned>(currentCanonical->target.scope)},{"camera",nullptr},{"view",nullptr}}},
					{"originalPreset",canonical->preset?Json(static_cast<unsigned>(*canonical->preset)):Json(nullptr)},
					{"currentPreset",currentCanonical->preset?Json(static_cast<unsigned>(*currentCanonical->preset)):Json(nullptr)},
					{"originalSampleCount",canonical->sampleCount},{"currentSampleCount",currentCanonical->sampleCount},
					{"originalCustomPostProcessStages",canonical->customPostProcessStages},{"currentCustomPostProcessStages",currentCanonical->customPostProcessStages},
					{"fullValuesEqual",true},{"originalValues",SettingsValues(*canonical)},{"currentValues",SettingsValues(*currentCanonical)}}},
				{"resetKind",step.resetKind==GameViewTemporalReplayResetKind::CameraCut?"CameraCut":step.resetKind==GameViewTemporalReplayResetKind::Resize?"Resize":"None"},
				{"nativeResetVerified",temporal&&step.resetKind!=GameViewTemporalReplayResetKind::None},{"editorUiSubmission",std::to_string(actual.editorUiSubmission)},{"temporalRecordingId",std::to_string(recorded.temporalRecordingId)},
				{"temporalPreviousFrameId",std::to_string(recorded.temporalPreviousFrameId)},{"historyValid",recorded.temporalPreviousFrameId!=0},
				{"nativeJitterPhase",recorded.temporalJitterPhase},{"historyCompatibilityGeneration",std::to_string(recorded.historyCompatibilityGeneration)},
				{"physicalPassGeneration",std::to_string(recorded.physicalPassGeneration)},{"recordedMotionDrawCount",recorded.recordedMotionDrawCount},
				{"internalExtent",{recorded.internalWidth,recorded.internalHeight}},{"poseSha256",request.poseSha256},{"outputExtent",{recorded.width,recorded.height}},{"publicationIndex",recorded.publicationIndex},
				{"renderer",std::to_string(publication.rendererSessionGeneration)},{"backend",std::to_string(publication.backendResourceGeneration)},
				{"lifecycle",{{"projectGeneration",std::to_string(permit.lifecycle.projectGeneration)},{"playSessionGeneration",std::to_string(permit.lifecycle.playSessionGeneration)},{"rendererSessionGeneration",std::to_string(permit.lifecycle.rendererSessionGeneration)},{"backendResourceGeneration",std::to_string(permit.lifecycle.backendResourceGeneration)}}},
				{"camera",{{"cameraId",ToHexString(permit.camera.cameraId)},{"sceneGeneration",std::to_string(permit.camera.sceneGeneration)},{"objectLifetimeGeneration",std::to_string(permit.camera.objectLifetimeGeneration)},{"componentGeneration",std::to_string(permit.camera.componentGeneration)},{"bindingGeneration",std::to_string(permit.camera.bindingGeneration)}}},
				{"view",{{"viewType",static_cast<unsigned>(view.graphicsView->viewType)},{"outputKind",static_cast<unsigned>(view.graphicsView->outputKind)},{"outputId",view.graphicsView->outputId},{"lifetimeGeneration",std::to_string(view.graphicsView->lifetimeGeneration)}}},
				{"cameraId",ToHexString(permit.camera.cameraId)},{"viewLifetime",std::to_string(view.graphicsView->lifetimeGeneration)},
				{"presentationTargetGeneration",std::to_string(recorded.presentationTargetGeneration)},{"rasterTargetGeneration",std::to_string(recorded.rasterTargetGeneration)},
				{"submission",{{"accepted",true},{"completed",true},{"submitSerial",std::to_string(completed->submitSerial)},{"fenceEpoch",std::to_string(completed->fenceEpoch)},{"frameSlot",completed->frameSlot},{"command",std::to_string(reinterpret_cast<std::uintptr_t>(completed->command))},{"fence",std::to_string(reinterpret_cast<std::uintptr_t>(completed->fence))}}},
				{"poseProof",{{"ready",true},{"transactionId",actual.poseReceipt.scene.transactionId},{"transactionStatus",static_cast<int>(actual.poseReceipt.scene.status)},
					{"appliedWrites",actual.poseReceipt.scene.appliedWriteCount},{"resolvedTick",actual.poseObservation.resolvedTick},{"animatorObjectId",ToHexString(actual.poseReceipt.animatorObjectId)},
					{"poseGeneration",std::to_string(actual.poseObservation.poseGeneration)},{"replacementObjectId",ToHexString(actual.poseReceipt.replacementObjectId)}}},{"captures",Json::array()}};
			result["poseProof"]["objects"]=Json::array();
			for(const auto& object:actual.poseReceipt.objects) result["poseProof"]["objects"].push_back({
				{"name",object.name},{"objectId",ToHexString(object.objectId)},{"lifetimeGeneration",std::to_string(object.lifetimeGeneration)}});
			for(const auto& artifact:artifacts)
			{
				const auto& source=artifact.pixels->recording.source;Json row={{"stage",artifact.stage},{"nativePath",artifact.rawPath},{"nativeSha256",state->Artifact(artifact.rawPath,artifact.pixels->nativeBytes)},
					{"nativeFormat",static_cast<std::uint32_t>(source.format)},{"frameId",std::to_string(publication.frameId)},{"settingsRevision",std::to_string(view.graphicsSettings->revision)},
					{"targetGeneration",std::to_string(source.identity.targetGeneration)},{"extent",{source.extent.width,source.extent.height}},{"backendReadback",true},{"completed",true},{"deterministicFallback",false},{"rawMotion",source.rawMotion}};
				if(!artifact.path.empty()){row["path"]=artifact.path;row["sha256"]=state->Artifact(artifact.path,artifact.png);row["sourceEncoding"]=static_cast<std::uint32_t>(source.encoding);row["deliveredEncoding"]=static_cast<std::uint32_t>(artifact.pixels->deliveredEncoding);}
				else {row["binaryValidityW"]=true;row["sampleZeroMotion"]=recorded.sampleZeroMotion;row["domain"]="native-internal-resolution";row["componentType"]="float32-le";}
				result["captures"].push_back(std::move(row));
			}
			const auto output=Secure(state->root,"sequence-native-"+std::to_string(permit.permitId)+".json");Require(!std::filesystem::exists(output),"Replay completion evidence would be overwritten.");
			// Allocate copied bookkeeping before committing the completion file.
			State::Previous previous{publication.frameId,step.sampleIndex,step.sequence,recorded};
			Write(output,result.dump(2));state->previous=std::move(previous);state->completed=permit.permitId;reason.clear();return true;
		}
		catch(const std::exception& e){Fail(reason,e.what());return false;}catch(...){Fail(reason,"Replay completion publication failed.");return false;}
	}
}
