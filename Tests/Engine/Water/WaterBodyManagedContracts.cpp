// Pure copied-request contracts. These tests do not synthesize a solver,
// committed scene result, actual provider completion or displayed Water frame.
#include "TestHarness.h"
#include "Scripting/WaterBodyManagedEdits.h"
#include "Scripting/WaterBodyManagedImpulse.h"
#include "Scripting/WaterBodyManagedRuntime.h"
namespace TerraEngine::Tests
{
	namespace {
		using namespace Water::ManagedBody;
		AuthoringSnapshot Input(){AuthoringSnapshot s;s.entity=7;s.objectId=*ParseUUID("e7000000000000000000000000000001");s.sceneGeneration=2;s.objectGeneration=3;s.componentGeneration=4;s.transformRevision=5;s.playSessionGeneration=6;s.authoringLease=7;s.snapshotFrameId=8;return s;}
		nlohmann::json Envelope(const AuthoringSnapshot& b,nlohmann::json patch){return {{"schemaVersion",1},{"baseline",{{"entity",b.entity},{"objectId",ToHexString(b.objectId)},{"sceneGeneration",std::to_string(b.sceneGeneration)},{"objectGeneration",std::to_string(b.objectGeneration)},{"componentGeneration",std::to_string(b.componentGeneration)},{"transformRevision",std::to_string(b.transformRevision)},{"playSessionGeneration",std::to_string(b.playSessionGeneration)},{"authoringLease",std::to_string(b.authoringLease)},{"snapshotFrameId",std::to_string(b.snapshotFrameId)},{"activeInHierarchy",b.activeInHierarchy},{"authored",WaterBodyComponent::SerializeAuthored(b.authored)}}},{"patch",std::move(patch)}};}
		NativeWaterImpulseRequest Packet(){NativeWaterImpulseRequest p;p.body={1,2,3,4,5,6,7};p.expected={3,8,9,10,1.25};p.authoringLease=11;p.targetTick=11;return p;}
	}
	void RegisterWaterBodyManagedTests(TestRegistry& registry)
	{
		registry.Add("Water.Managed.BodyStoreRequiresProtectedPublishedLease",[](TestContext& t){
			BodyStore store;std::string reason;const auto bytes=Envelope(Input(),{{"active",false}}).dump();
			t.Expect(!store.Submit(bytes,reason)&&!store.ReadSnapshot(7),"No scene snapshot can be fabricated by an edit payload.");
			store.ActivateProtected(6);t.Expect(!store.Submit(bytes,reason)&&!store.Read(1),"Active Play alone cannot mint a body lease or receipt.");
			store.InvalidateProtected();store.ActivateProtected(0);t.Expect(!store.Submit(bytes,reason),"Revocation leaves no stale snapshot admission.");
		});
		registry.Add("Water.Managed.BodyRuntimeInboxCannotInventCompletion",[](TestContext& t){
			BodyStore bodies;RuntimeStore inbox;auto packet=Packet();packet.playSessionGeneration=6;
			auto result=inbox.Submit(packet,bodies,{});t.Expect(!result.requestId&&result.status!=NativeWaterImpulseStatus::Applied,"Absent publication/lease cannot create a solver completion.");
			inbox.SetAuthorityProtected(6);result=inbox.Submit(packet,bodies,{});t.Expect(!result.requestId&&result.status!=NativeWaterImpulseStatus::Applied,"Runtime authority does not substitute for an immutable body publication.");
			inbox.FailProtected(123);inbox.RevokeProtected();t.Expect(!inbox.Read(1),"Failure/revocation do not synthesize unknown receipts.");
		});
		registry.Add("Water.Managed.BodyPatchUsesStrictCompleteCopiedSchema",[](TestContext& t){
			auto current=Input();EditRequest decoded;std::string reason;const auto valid=Envelope(current,{{"active",false},{"waterlineMetres",.2}});t.Expect(DecodeEdit(valid.dump(),decoded,reason),"Real full body codec and copied patch parser accept a complete input envelope.");
			for(const auto* key:{"sceneGeneration","objectGeneration","componentGeneration","transformRevision","playSessionGeneration","authoringLease","snapshotFrameId"}){auto bad=valid;bad["baseline"][key]=2;const auto before=decoded.expected.objectId;t.Expect(!DecodeEdit(bad.dump(),decoded,reason)&&decoded.expected.objectId==before,"Wrong generation kind rejects without partial decoded output.");}
			auto bad=valid;bad["patch"]["volumeCubicMetres"]=1;t.Expect(!DecodeEdit(bad.dump(),decoded,reason),"No finite accumulation property exists.");bad=valid;bad["patch"]["active"]=0;t.Expect(!DecodeEdit(bad.dump(),decoded,reason),"Boolean edits need actual Boolean values.");bad=valid;bad["patch"]["preset"]=4;t.Expect(!DecodeEdit(bad.dump(),decoded,reason),"Unknown preset rejects.");bad=valid;bad["baseline"]["authored"].erase("quality");t.Expect(!DecodeEdit(bad.dump(),decoded,reason),"Copied baselines retain full schema, although native scene loader still accepts legacy defaults.");t.Expect(!DecodeEdit("{\"schemaVersion\":1,\"schemaVersion\":1}",decoded,reason),"Duplicate keys reject.");t.Expect(!DecodeEdit(std::string(kBodyEditMaximumBytes+1,' '),decoded,reason),"Body request bytes are bounded.");
		});
		registry.Add("Water.Managed.BodyPresetAndStillPatchPrepareOneCandidate",[](TestContext& t){
			auto current=Input();current.authored.SetPreset(static_cast<std::uint32_t>(Water::WaterPreset::Ocean));current.authored.waves=Water::MakeDefaultWaterAuthoredWaves(Water::WaterPreset::Ocean);EditRequest edit;edit.expected=current;edit.patch.preset=0;std::string reason;
			t.Expect(!PrepareEdit(edit,current,10,reason),"Active Ocean waves cannot silently become Pool waves.");edit.patch.ambientStill=true;auto prepared=PrepareEdit(edit,current,11,reason);t.Expect(prepared&&prepared->origin==Scene::TransactionOrigin::ManagedCallback&&prepared->writeSet.operations.size()==2&&prepared->readSet.componentValues.size()==1,"Coupled explicit preset/still edit prepares typed writes under one exact authored condition.");t.Expect(current.authored.preset==Water::WaterPreset::Ocean&&!current.authored.waves.still,"Preparing a transaction does not mutate copied baseline or live state.");
		});
		registry.Add("Water.Managed.BodyWaveAndCurrentPatchesKeepPhysicalMeaning",[](TestContext& t){
			auto current=Input();current.authored.SetPreset(3);current.authored.waves=Water::MakeDefaultWaterAuthoredWaves(Water::WaterPreset::Ocean);EditRequest edit;edit.expected=current;edit.patch.waveAmplitude=WaveAmplitudePatch{Water::WaveBand::Swell,0,.2};std::string reason;auto prepared=PrepareEdit(edit,current,30,reason);t.Expect(prepared&&prepared->writeSet.operations.size()==1,"Amplitude edits prepare one actual typed waves property.");
			if(prepared){const auto* waves=prepared->writeSet.operations.front().propertyValue.try_cast<Water::WaterAuthoredWaveSettings>();t.Expect(waves&&waves->swell[0].amplitudeMetres==.2&&waves->swell[0].angularFrequency==current.authored.waves.swell[0].angularFrequency&&waves->swell[0].phaseRadians==current.authored.waves.swell[0].phaseRadians&&waves->swell[0].direction==current.authored.waves.swell[0].direction,"Wave strength does not reset source frequency, phase or direction.");}
			edit.patch={};edit.patch.riverCurrentSpeedMetresPerSecond=.4;t.Expect(!PrepareEdit(edit,current,31,reason),"Ocean has no invented downstream mean current.");current.authored.SetPreset(2);edit.expected=current;edit.patch.meanCurrentEnabled=false;prepared=PrepareEdit(edit,current,32,reason);t.Expect(prepared&&prepared->writeSet.operations.size()==2,"River current uses separate typed river and waves properties.");if(prepared)for(const auto& operation:prepared->writeSet.operations){if(operation.propertyName=="river"){const auto* river=operation.propertyValue.try_cast<Water::WaterRiverInput>();t.Expect(river&&river->knots.size()==current.authored.river.knots.size()&&river->knots.front().downstreamSpeedMetresPerSecond==.4&&river->knots.front().positionMetres==current.authored.river.knots.front().positionMetres,"Current speed does not move the river path.");}if(operation.propertyName=="waves"){const auto* waves=operation.propertyValue.try_cast<Water::WaterAuthoredWaveSettings>();t.Expect(waves&&!waves->meanCurrentEnabled&&waves->swell[0].amplitudeMetres==current.authored.waves.swell[0].amplitudeMetres,"Mean-flow toggle does not modify vertical wave amplitude.");}}
		});
		registry.Add("Water.Managed.BodyStaleAndCustomFootprintRejectBeforeWrites",[](TestContext& t){
			auto current=Input();EditRequest edit;edit.expected=current;edit.patch.active=false;std::string reason;
			for(int field=0;field<4;++field){auto stale=current;if(field==0)++stale.authoringLease;else if(field==1)++stale.playSessionGeneration;else if(field==2)++stale.componentGeneration;else ++stale.transformRevision;t.Expect(!PrepareEdit(edit,stale,20,reason),"Lease/Play/reattachment/pose changes reject the old complete candidate.");}
			current.authored.boundary.outer.vertices={{-1,-1},{1,-1},{1,1},{-1,1}};edit.expected=current;edit.patch={};edit.patch.widthMetres=5;t.Expect(!PrepareEdit(edit,current,21,reason),"A Pool width is not a custom ring resizer.");current.authored.SetPreset(1);edit.expected=current;t.Expect(!PrepareEdit(edit,current,22,reason),"A Lake does not become a Pool rectangle from a width edit.");
		});
		registry.Add("Water.Managed.LocalImpulseNeverUsesPreviewOrPreparedReceipt",[](TestContext& t){
			const auto packet=Packet();Water::WaterRuntimeImpulseRequest destination;destination.requestId=77;ImpulseContext unavailable;t.Expect(PrepareImpulse(packet,unavailable,1,*ParseUUID("e7000000000000000000000000000002"),1,destination)==ImpulseReason::Unavailable&&destination.requestId==77,"Absent real runtime owner rejects without preview fallback or partial output.");
			Water::WaterRuntimeImpulseRequest request;request.requestId=1;Water::WaterRuntimeOwnerAdoption preparedOnly;preparedOnly.reason=Water::WaterRuntimeOwnerReason::None;preparedOnly.publication.current=std::make_shared<Water::WaterSurfaceState>();NativeWaterImpulseReceipt out;out.requestId=99;t.Expect(!ObserveRuntimeCompletion(request,preparedOnly,{},out)&&out.requestId==99,"A prepared-only owner cannot become an Applied receipt; this negative fixture has no actual provider completion.");
		});
	}
}
