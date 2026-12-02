#include "WaterPoolPreviewProbe.h"
#include "Tests/Support/Water/WaterNativeTrace.h"
#include "Tests/Support/PostProcessing/GraphicsFixtureFileRead.h"
#include "Water/WaterSystem.h"
#include "Water/WaterSurfaceSampling.h"
#include "Water/WaterDisturbance.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <limits>
#include <optional>
#include <stdexcept>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace TerraEngine::TestSupport::WaterPreview
{
	namespace
	{
		using Json=nlohmann::json;
		constexpr std::size_t kMaximumPlanBytes=64u*1024u,kMaximumMarks=16,kMaximumSampleTicks=64,kMaximumOwnerRows=128;
		std::uint64_t ProcessId() noexcept {
#ifdef _WIN32
			return static_cast<std::uint64_t>(_getpid());
#else
			return static_cast<std::uint64_t>(getpid());
#endif
		}
		bool Token(std::string_view value) {return !value.empty()&&value.size()<=96&&std::all_of(value.begin(),value.end(),[](unsigned char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_';});}
		template<class T>T Decimal(const Json& value,bool allowZero=false) {
			if(!value.is_string())throw std::invalid_argument("integer must be a decimal string");
			const auto text=value.get<std::string>();T out{};const auto parsed=std::from_chars(text.data(),text.data()+text.size(),out);
			if(text.empty()||parsed.ec!=std::errc{}||parsed.ptr!=text.data()+text.size()||(!allowZero&&out==0))throw std::invalid_argument("invalid bounded decimal integer");return out;
		}
		void Keys(const Json& value,std::initializer_list<const char*> keys) {
			if(!value.is_object()||value.size()!=keys.size())throw std::invalid_argument("unexpected plan object fields");
			for(const auto* key:keys)if(!value.contains(key))throw std::invalid_argument("missing plan field");
		}
		Scene::WorldPosition Position(const Json& value) {
			Keys(value,{"cell","offsetMetres"});Keys(value.at("cell"),{"x","y","z"});Scene::WorldPosition p;
			p.cell={Decimal<std::int64_t>(value["cell"]["x"],true),Decimal<std::int64_t>(value["cell"]["y"],true),Decimal<std::int64_t>(value["cell"]["z"],true)};
			const auto& offset=value.at("offsetMetres");if(!offset.is_array()||offset.size()!=3)throw std::invalid_argument("position needs three canonical offsets");
			for(int i=0;i<3;++i){if(!offset[i].is_number())throw std::invalid_argument("position offset must be numeric");const auto n=offset[i].get<double>();if(!std::isfinite(n)||n < -Scene::kWorldCellHalfEdgeMetres||n>=Scene::kWorldCellHalfEdgeMetres)throw std::invalid_argument("noncanonical position offset");p.offsetMetres[i]=n;}return p;
		}
		Json Encode(const Scene::WorldPosition& p) {return {{"cell",{{"x",std::to_string(p.cell.x)},{"y",std::to_string(p.cell.y)},{"z",std::to_string(p.cell.z)}}},{"offsetMetres",{p.offsetMetres.x,p.offsetMetres.y,p.offsetMetres.z}}};}
		Json Identity(const Water::WaterBodyIdentity& b) {return {{"objectId",ToHexString(b.objectId)},{"sceneGeneration",std::to_string(b.sceneGeneration)},{"objectGeneration",std::to_string(b.objectGeneration)},{"authoredRevision",std::to_string(b.authoredRevision)}};}
		Json Time(const Water::WaterTime& t) {return {{"epoch",std::to_string(t.epoch)},{"tick",std::to_string(t.tick)},{"seconds",t.seconds}};}
		const char* Status(Water::WaterPreviewImpulseStatus s) {switch(s){case Water::WaterPreviewImpulseStatus::Pending:return "Pending";case Water::WaterPreviewImpulseStatus::Applied:return "Applied";case Water::WaterPreviewImpulseStatus::Dry:return "Dry";case Water::WaterPreviewImpulseStatus::Invalid:return "RejectedInvalid";case Water::WaterPreviewImpulseStatus::Stale:return "Stale";case Water::WaterPreviewImpulseStatus::PreparationFailed:return "RejectedPreparation";}return "Unknown";}
		struct Mark {std::string id;Scene::WorldPosition position;};
		struct Plan {Water::WaterPreviewImpulse impulse;std::uint64_t armedTick=0;std::vector<Mark> marks;std::vector<std::uint64_t> sampleTicks;Json copiedJson;};
	}
	struct WaterPoolPreviewProbe::State
	{
		std::filesystem::path path;std::string nonce;UUID objectId=EMPTY_UUID;std::uint64_t processId=0,framesObserved=0,requestId=0,lastEngineFrame=0,planFreezeObservation=0;
		std::size_t ownerRows=0,nextSample=0;bool terminal=false,attempted=false;std::optional<Plan> plan;
		std::optional<Water::WaterPreviewImpulseStatus> lastReceipt;
		std::shared_ptr<const Water::WaterPreparedBody> lastOwner;std::uint64_t lastEpoch=0;
		Json Scope(std::uint64_t frame) const {return {{"fixtureId","water-pool-preview-v1"},{"runNonce",nonce},{"processId",std::to_string(processId)},{"engineObserverFrameId",std::to_string(frame)},{"nativeFrameAccepted",nullptr},{"nativeFrameCompleted",nullptr}};}
		void Event(const char* kind,std::uint64_t frame,Json extra) const {WaterNativeTrace::Observe(kind,[&]{auto row=Scope(frame);row.update(extra);return row;});}
		Plan Decode(const Json& j) const {
			Keys(j,{"schemaVersion","fixtureId","runNonce","processId","body","componentGeneration","transformRevision","epoch","armedTick","impulse","marks","sampleTicks"});
			if(j["schemaVersion"]!=1||j["fixtureId"]!="water-pool-preview-v1"||j["runNonce"]!=nonce||Decimal<std::uint64_t>(j["processId"])!=processId)throw std::invalid_argument("plan scope mismatch");
			Plan p;const auto& body=j.at("body");Keys(body,{"objectId","sceneGeneration","objectGeneration","authoredRevision"});
			const auto id=ParseUUID(body["objectId"].get<std::string>());if(!id||*id!=objectId)throw std::invalid_argument("wrong owned body");
			p.impulse.body={*id,Decimal<std::uint64_t>(body["sceneGeneration"]),Decimal<std::uint64_t>(body["objectGeneration"]),Decimal<std::uint64_t>(body["authoredRevision"])};
			p.impulse.componentGeneration=Decimal<std::uint64_t>(j["componentGeneration"]);p.impulse.transformRevision=Decimal<std::uint64_t>(j["transformRevision"],true);p.impulse.epoch=Decimal<std::uint64_t>(j["epoch"]);p.armedTick=Decimal<std::uint64_t>(j["armedTick"]);
			const auto& impulse=j.at("impulse");Keys(impulse,{"position","radiusMetres","velocityMetresPerSecond"});p.impulse.position=Position(impulse["position"]);if(!impulse["radiusMetres"].is_number()||!impulse["velocityMetresPerSecond"].is_number())throw std::invalid_argument("impulse scalars must be numeric");p.impulse.radiusMetres=impulse["radiusMetres"].get<double>();p.impulse.velocityMetresPerSecond=impulse["velocityMetresPerSecond"].get<double>();
			if(!std::isfinite(p.impulse.radiusMetres)||p.impulse.radiusMetres<=0||p.impulse.radiusMetres>100||!std::isfinite(p.impulse.velocityMetresPerSecond)||p.impulse.velocityMetresPerSecond==0||std::abs(p.impulse.velocityMetresPerSecond)>Water::WaterRippleSettings{}.maximumVelocityMetresPerSecond)throw std::invalid_argument("impulse outside bounded fixture limits");
			if(!j["marks"].is_array()||j["marks"].empty()||j["marks"].size()>kMaximumMarks||!j["sampleTicks"].is_array()||j["sampleTicks"].empty()||j["sampleTicks"].size()>kMaximumSampleTicks)throw std::invalid_argument("sample bound exceeded");
			for(const auto& m:j["marks"]){Keys(m,{"id","position"});Mark mark{m["id"].get<std::string>(),Position(m["position"])};if(!Token(mark.id)||std::any_of(p.marks.begin(),p.marks.end(),[&](const auto& old){return old.id==mark.id;}))throw std::invalid_argument("invalid/duplicate mark ID");p.marks.push_back(std::move(mark));}
			for(const auto& t:j["sampleTicks"]){const auto tick=Decimal<std::uint64_t>(t,true);if((!p.sampleTicks.empty()&&tick<=p.sampleTicks.back())||tick<p.armedTick||tick-p.armedTick>3600)throw std::invalid_argument("sample ticks must be ordered/bounded from arm");p.sampleTicks.push_back(tick);}p.copiedJson=j;return p;
		}
	};
	WaterPoolPreviewProbe::WaterPoolPreviewProbe(std::unique_ptr<State> value):state(std::move(value)){}
	WaterPoolPreviewProbe::~WaterPoolPreviewProbe()=default;
	std::unique_ptr<WaterPoolPreviewProbe> CreateOwnedPreviewProbe(std::string& reason) noexcept
	{
		try {
#if !defined(TERRAENGINE_RENDERER_EFFICIENCY_VALIDATION)
			reason="Testing observer was not compiled";return {};
#else
			if(!WaterNativeTrace::Enabled()){reason="native Water opt-in absent";return {};}
			const auto* root=WaterNativeTrace::OutputRoot();const auto* path=std::getenv("TERRAENGINE_WATER_PREVIEW_PLAN");const auto* nonce=std::getenv("TERRAENGINE_WATER_PREVIEW_RUN_NONCE");const auto* body=std::getenv("TERRAENGINE_WATER_PREVIEW_BODY_ID");
			if(!root||!path||!nonce||!body||!Token(nonce)){reason="owned preview scope absent";return {};}
			const auto id=ParseUUID(body);const std::filesystem::path output(root),plan(path);
			if(!id||*id==EMPTY_UUID||!output.is_absolute()||!plan.is_absolute()||!std::filesystem::is_directory(output)||plan.filename()!=std::string("water-preview-")+nonce+".json"||std::filesystem::weakly_canonical(plan.parent_path())!=std::filesystem::weakly_canonical(output)){reason="owned preview path/body rejected";return {};}
			auto s=std::make_unique<WaterPoolPreviewProbe::State>();s->path=plan;s->nonce=nonce;s->objectId=*id;s->processId=ProcessId();reason.clear();return std::unique_ptr<WaterPoolPreviewProbe>(new WaterPoolPreviewProbe(std::move(s)));
#endif
		}catch(...){try{reason="preview scope unavailable";}catch(...){}return {};}
	}
	void WaterPoolPreviewProbe::ObserveProtected(Water::WaterSystem& water,std::uint64_t frame) noexcept
	{
		if(!state||state->terminal||!frame||frame==state->lastEngineFrame)return;
		auto& s=*state;s.lastEngineFrame=frame;++s.framesObserved;
		try {
			const auto publication=water.AcquirePublication();const auto current=publication.current;if(!current)return;
			std::shared_ptr<const Water::WaterPreparedBody> owner;
			for(const auto& b:current->bodies)if(b&&b->identity.objectId==s.objectId){owner=b;break;}
			if(owner&&(owner!=s.lastOwner||current->time.epoch!=s.lastEpoch||s.framesObserved%60==1)&&s.ownerRows<kMaximumOwnerRows){
				s.Event("water-preview-owner",frame,{{"body",Identity(owner->identity)},{"componentGeneration",std::to_string(owner->componentGeneration)},{"transformRevision",std::to_string(owner->transformRevision)},{"waterTime",Time(current->time)},{"publicationRevision",std::to_string(current->publicationRevision)},{"authoredValueMutationRevision",std::to_string(current->authoredValueMutationRevision)},{"enabled",owner->enabled}});++s.ownerRows;s.lastOwner=owner;s.lastEpoch=current->time.epoch;
			}
			// No plan means no mutation. Freeze one copied late publication only;
			// polling uses a share-delete reader and does not lock a managed rename.
			if(!s.plan&&s.framesObserved%15==1){
				if(const auto bytes=ReadGraphicsFixtureFile(s.path,kMaximumPlanBytes)){
					auto p=s.Decode(Json::parse(*bytes));
					if(!owner||!owner->enabled||owner->identity!=p.impulse.body||owner->componentGeneration!=p.impulse.componentGeneration||owner->transformRevision!=p.impulse.transformRevision||current->time.epoch!=p.impulse.epoch||current->time.tick>=p.armedTick||p.armedTick-current->time.tick>3600)throw std::invalid_argument("late/stale plan owner or arm tick");
					s.plan=std::move(p);s.planFreezeObservation=s.framesObserved;s.Event("water-preview-plan",frame,{{"status","Frozen"},{"plan",s.plan->copiedJson}});
				}
			}
			if(!s.plan)return;auto& plan=*s.plan;
			if(s.framesObserved-s.planFreezeObservation>=7200){s.Event("water-preview-probe-state",frame,{{"status","Unavailable"},{"reason","ProtectedObservationLimit"},{"requestId",std::to_string(s.requestId)}});s.terminal=true;return;}
			if(!owner||!owner->enabled||owner->identity!=plan.impulse.body||owner->componentGeneration!=plan.impulse.componentGeneration||owner->transformRevision!=plan.impulse.transformRevision||current->time.epoch!=plan.impulse.epoch){s.Event("water-preview-probe-state",frame,{{"status","Stale"},{"requestId",std::to_string(s.requestId)}});s.terminal=true;return;}
			if(!s.attempted&&current->time.tick>=plan.armedTick){
				s.attempted=true;
				if(current->time.tick!=plan.armedTick){s.Event("water-preview-probe-state",frame,{{"status","Unavailable"},{"reason","ArmedTickNotObserved"},{"observedWaterTime",Time(current->time)}});s.terminal=true;return;}
				// Real queue admission only; actual Applied time comes from its future
				// receipt. Store the ID before any evidence allocation can fail.
				s.requestId=water.QueuePreviewImpulse(plan.impulse);s.Event("water-preview-request",frame,{{"status",s.requestId?"Pending":"RejectedAdmission"},{"requestId",std::to_string(s.requestId)},{"armedWaterTime",Time(current->time)},{"publicationRevision",std::to_string(current->publicationRevision)}});
				if(!s.requestId){s.terminal=true;return;}
			}
			if(s.requestId){
				const auto receipt=water.ReadPreviewImpulse(s.requestId);
				if(!receipt){s.Event("water-preview-probe-state",frame,{{"status","Unavailable"},{"reason","ReceiptNotRetained"},{"requestId",std::to_string(s.requestId)}});s.terminal=true;return;}
				if(!s.lastReceipt||*s.lastReceipt!=receipt->status){s.lastReceipt=receipt->status;s.Event("water-preview-receipt",frame,{{"requestId",std::to_string(receipt->requestId)},{"status",Status(receipt->status)},{"appliedWaterTime",Time(receipt->appliedAt)},{"publicationRevision",std::to_string(receipt->publicationRevision)}});}
			}
			while(s.nextSample<plan.sampleTicks.size()&&plan.sampleTicks[s.nextSample]<=current->time.tick){
				const auto tick=plan.sampleTicks[s.nextSample++];
				if(tick!=current->time.tick){s.Event("water-preview-sample-gap",frame,{{"requestedTick",std::to_string(tick)},{"observedWaterTime",Time(current->time)},{"reason","ExactTickNotObserved"}});continue;}
				for(const auto& mark:plan.marks){
					const auto result=Water::SampleWaterSurface(*current,mark.position,Water::WaterSampleDomain::Surface);Json row={{"markId",mark.id},{"requestId",std::to_string(s.requestId)},{"requestedPosition",Encode(mark.position)},{"publicationRevision",std::to_string(current->publicationRevision)},{"waterTime",Time(current->time)},{"body",Identity(owner->identity)},{"componentGeneration",std::to_string(owner->componentGeneration)},{"transformRevision",std::to_string(owner->transformRevision)},{"succeeded",result.Succeeded()},{"geometryReason",static_cast<unsigned>(result.reason)},{"disturbanceReason",static_cast<unsigned>(result.disturbanceReason)},{"worldError",static_cast<unsigned>(result.worldError)},{"sample",nullptr}};
					if(result.sample){const auto& value=*result.sample;row["sample"]={{"body",Identity(value.identity)},{"waterTime",Time(value.time)},{"surfacePosition",Encode(value.surfacePosition)},{"normal",{value.normal.x,value.normal.y,value.normal.z}},{"surfaceVelocityMetresPerSecond",{value.surfaceVelocityMetresPerSecond.x,value.surfaceVelocityMetresPerSecond.y,value.surfaceVelocityMetresPerSecond.z}},{"meanCurrentMetresPerSecond",{value.meanCurrentMetresPerSecond.x,value.meanCurrentMetresPerSecond.y,value.meanCurrentMetresPerSecond.z}},{"bottomDepthMetres",value.bottomDepthMetres}};}
					s.Event("water-preview-sample",frame,std::move(row));
				}
			}
			if(current->time.tick>plan.sampleTicks.back()+120){s.Event("water-preview-probe-state",frame,{{"status","StoppedObserving"},{"reason",s.lastReceipt==Water::WaterPreviewImpulseStatus::Pending?"PendingAtObservationBound":"ObservationBoundReached"},{"requestId",std::to_string(s.requestId)}});s.terminal=true;}
		}catch(const std::exception& e){s.terminal=true;try{s.Event("water-preview-probe-state",frame,{{"status","Unavailable"},{"reason",e.what()},{"requestId",std::to_string(s.requestId)}});}catch(...){} }
		catch(...){s.terminal=true;}
	}
}
