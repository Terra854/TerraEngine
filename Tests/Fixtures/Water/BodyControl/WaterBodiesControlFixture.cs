using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Text.Json;
using TerraEngine;

// Attached only to the original Water body in a fresh disposable Pool copy.
// Real receipts/stamps establish authoring and solver outcomes independently.
public sealed partial class WaterBodiesControlFixture : Script
{
	private sealed class ImpulseAttempt {
		public string Kind="";public ulong Frame;public WaterBodyAuthoringSnapshot Author=null!;
		public WaterPublicationStamp Expected;public WaterBodyIdentity Body;public WaterSample NativeSample;
		public WaterImpulseReceipt Admission,Latest;public int Polls;
	}
	private readonly Stopwatch _clock=new();private readonly string _boot=Guid.NewGuid().ToString("N");
	private readonly List<ImpulseAttempt> _impulses=new();
	private string _root="",_nonce="",_host="";private bool _done,_written;
	private int _phase,_wetAttempts;private double _phaseStart;
	private WaterBodyAuthoringSnapshot? _initial,_afterCommit,_afterReject;
	private WaterBodyEditReceipt _commitAdmission,_commitTerminal,_rejectAdmission,_rejectTerminal;
	private WaterSample _sampled;private WaterPublicationStamp _oldStamp;
	private ImpulseAttempt? _pending;private bool _wetApplied,_dryObserved,_staleObserved;
	private string _wetMissing="No actual Applied receipt observed";
	private static WorldPosition Wet=>new(new WorldCell(0,0,0),0,.8,0);
	private static WorldPosition Dry=>new(new WorldCell(0,0,0),20,.8,0);
	public override void OnStart(){
		_root=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_BODY_CONTROL_ROOT")??"";if(_root.Length==0)return;
		_nonce=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_BODY_CONTROL_RUN_NONCE")??"";_host=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_BODY_CONTROL_HOST_TYPE")??"";
		try{if(!Path.IsPathFullyQualified(_root)||!Directory.Exists(_root)||!Guid.TryParseExact(_nonce,"N",out _)||(_host!="EditorGameView"&&_host!="ExportedRuntime"))throw new InvalidOperationException("Invalid owned body lane identity");_clock.Start();}catch(Exception e){Finish("Failed",e.Message);}
	}
	private static bool Owner(WaterBodyAuthoringSnapshot a,WaterBodyAuthoringSnapshot b)=>a.ObjectId==b.ObjectId&&a.SceneGeneration==b.SceneGeneration&&a.ObjectGeneration==b.ObjectGeneration&&a.PlaySessionGeneration==b.PlaySessionGeneration;
	private void Phase(int phase){_phase=phase;_phaseStart=_clock.Elapsed.TotalSeconds;_pending=null;}
	private bool Sample(out WaterPublicationStamp stamp,out WaterBodyIdentity body){body=default;if(Water.ReadPublication(out stamp)!=WaterStatus.Success||!stamp.IsValid)return false;var s=Water.Sample(Wet,stamp);if(s.Status!=WaterStatus.Success||!s.IsWet)return false;if(s.SurfacePosition.Cell.Y!=0||Math.Abs(s.SurfacePosition.OffsetY-.8)>1e-9||Math.Abs(s.BottomDepthMetres-1.75)>1e-9)return false;_sampled=s;body=s.Body;return true;}
	private ImpulseAttempt Submit(string kind,WaterBodyAuthoringSnapshot author,in WaterPublicationStamp expected,in WaterBodyIdentity body,WorldPosition position){
		var row=new ImpulseAttempt{Kind=kind,Frame=Time.FrameCount,Author=author,Expected=expected,Body=body,NativeSample=_sampled};row.Admission=WaterBodies.LocalImpulse(author,body,expected,position,.3,.1);row.Latest=row.Admission;_impulses.Add(row);return row;
	}
	private bool Poll(ImpulseAttempt row){if(row.Latest.RequestId!=0){row.Latest=WaterBodies.ReadImpulseReceipt(row.Latest.RequestId);row.Polls++;}return row.Latest.Status is not (WaterImpulseStatus.Pending or WaterImpulseStatus.PendingResources);}
	public override void OnUpdate(){
		if(_root.Length==0||_done)return;
		try{
			if(_clock.Elapsed.TotalSeconds>70){Finish("Unverified","Bounded native body/receipt/publication deadline reached");return;}
			var author=WaterBodies.Read(Object);if(author==null)return;
			if(author.ObjectId!="c2000000000000000000000000000002"||author.Preset!=WaterBodyPreset.Pool||!author.EffectiveAuthoredActive)throw new InvalidOperationException("Original active Swimming Pool owner changed");
			if(_initial!=null&&!Owner(_initial,author))throw new InvalidOperationException("Scene/object/Play owner changed during body lane");
			if(_phase==0){_initial=author;_commitAdmission=WaterBodies.Edit(author,new(Active:true,LocalDisturbancesEnabled:true,LocalDisplacementEnabled:true,WaterlineMetres:.8,BottomDepthMetres:1.75,AmbientStill:true));_commitTerminal=_commitAdmission;if(_commitAdmission.Status!=WaterBodyEditStatus.Pending||_commitAdmission.RequestId==0){Finish("Unverified","Native typed batch admission unavailable: "+_commitAdmission.Detail);return;}Phase(1);return;}
			if(_phase==1){_commitTerminal=WaterBodies.ReadEditReceipt(_commitAdmission.RequestId);if(_commitTerminal.Status==WaterBodyEditStatus.Pending||_commitTerminal.Status==WaterBodyEditStatus.Unavailable)return;if(_commitTerminal.Status!=WaterBodyEditStatus.Committed)throw new InvalidOperationException("Typed batch did not commit: "+_commitTerminal.Detail);
				// No lease advance is required for a real same-value batch. A fresh
				// protected read still must represent the requested active Pool.
				if(author.SnapshotFrameId<_initial!.SnapshotFrameId)return;_afterCommit=author;
				_rejectAdmission=WaterBodies.SetPoolShape(author,new(2e9,10,0,.8,1.75));_rejectTerminal=_rejectAdmission;if(_rejectAdmission.Status!=WaterBodyEditStatus.Pending||_rejectAdmission.RequestId==0){Finish("Unverified","Native rejection candidate was not admitted with an exact receipt: "+_rejectAdmission.Detail);return;}Phase(2);return;}
			if(_phase==2){if(_rejectAdmission.RequestId!=0)_rejectTerminal=WaterBodies.ReadEditReceipt(_rejectAdmission.RequestId);if(_rejectTerminal.Status==WaterBodyEditStatus.Pending||_rejectTerminal.Status==WaterBodyEditStatus.Unavailable)return;if(_rejectTerminal.Status!=WaterBodyEditStatus.Rejected)throw new InvalidOperationException("Out-of-bounds complete native body candidate did not reject");
				if(author.AuthoringLease!=_afterCommit!.AuthoringLease||author.ComponentGeneration!=_afterCommit.ComponentGeneration||author.TransformRevision!=_afterCommit.TransformRevision)throw new InvalidOperationException("Rejected complete batch changed protected body lease/attachment/pose");_afterReject=author;Phase(3);return;}
			if(_phase==3){if(!Sample(out var stamp,out var body)||stamp.SceneGeneration!=author.SceneGeneration)return;_oldStamp=stamp;Phase(4);return;}
			if(_phase==4){
				if(_pending!=null){bool terminal=Poll(_pending);if(_pending.Latest.Status==WaterImpulseStatus.Applied){var v=_pending.Latest;if(v.RequestId==0||v.AppliedTick!=v.TargetTick||v.AppliedEpoch!=v.CommittedPublication.Epoch)throw new InvalidOperationException("Malformed native Applied proof");_wetApplied=true;Phase(5);return;}if(!terminal&&_clock.Elapsed.TotalSeconds-_phaseStart<25)return;_wetMissing=_pending.Latest.Status+"/"+_pending.Latest.Reason;_pending=null;}
				if(_wetAttempts>=24||_clock.Elapsed.TotalSeconds-_phaseStart>25){Phase(5);return;}
				if(!Sample(out var stamp,out var body))return;
				// Every cold retry rereads both actual lease and exact native stamp;
				// previous requests remain archived and are never retargeted.
				_pending=Submit("wet-next-step",author,stamp,body,Wet);_wetAttempts++;return;
			}
			if(_phase==5){if(_pending==null){if(!Sample(out var stamp,out var body))return;var dry=Water.Sample(Dry,stamp);if(dry.Status!=WaterStatus.Success)return;if(dry.IsWet)throw new InvalidOperationException("Frozen outside-footprint negative mark became wet");_pending=Submit("dry",author,stamp,body,Dry);}
				if(!Poll(_pending)&&_clock.Elapsed.TotalSeconds-_phaseStart<10)return;_dryObserved=_pending.Latest.Status==WaterImpulseStatus.Dry;if(_pending.Latest.Status==WaterImpulseStatus.Applied)throw new InvalidOperationException("Dry request became Applied");Phase(6);return;}
			if(_phase==6){if(_pending==null){if(!Sample(out var stamp,out var body)||stamp.Epoch==_oldStamp.Epoch&&stamp.PublicationRevision==_oldStamp.PublicationRevision)return;_pending=Submit("stale-publication",author,_oldStamp,body,Wet);}
				if(!Poll(_pending)&&_clock.Elapsed.TotalSeconds-_phaseStart<10)return;_staleObserved=_pending.Latest.Status==WaterImpulseStatus.Stale;if(_pending.Latest.Status==WaterImpulseStatus.Applied)throw new InvalidOperationException("Stale expected publication became Applied");Finish(_wetApplied&&_dryObserved&&_staleObserved?"Collected":"Unverified",_wetApplied?"Native negative cases inspected":_wetMissing);}
		}catch(Exception e){Finish("Failed",e.Message);}
	}
	private static void U(Utf8JsonWriter w,string k,ulong v)=>w.WriteString(k,v.ToString(CultureInfo.InvariantCulture));
	private static void Stamp(Utf8JsonWriter w,WaterPublicationStamp s){w.WriteStartObject();U(w,"sceneGeneration",s.SceneGeneration);U(w,"publicationRevision",s.PublicationRevision);U(w,"epoch",s.Epoch);U(w,"tick",s.Tick);if(double.IsFinite(s.Seconds))w.WriteNumber("seconds",s.Seconds);else w.WriteNull("seconds");w.WriteEndObject();}
	private static void Body(Utf8JsonWriter w,WaterBodyIdentity b){w.WriteStartObject();U(w,"objectIdFirst",b.ObjectId.First);U(w,"objectIdSecond",b.ObjectId.Second);U(w,"sceneGeneration",b.SceneGeneration);U(w,"objectGeneration",b.ObjectGeneration);U(w,"componentGeneration",b.ComponentGeneration);U(w,"authoredRevision",b.AuthoredRevision);U(w,"transformRevision",b.TransformRevision);w.WriteEndObject();}
	private static void Snapshot(Utf8JsonWriter w,WaterBodyAuthoringSnapshot? s){if(s==null){w.WriteNullValue();return;}w.WriteStartObject();w.WriteNumber("entity",s.Entity);w.WriteString("objectId",s.ObjectId);U(w,"sceneGeneration",s.SceneGeneration);U(w,"objectGeneration",s.ObjectGeneration);U(w,"componentGeneration",s.ComponentGeneration);U(w,"transformRevision",s.TransformRevision);U(w,"playSessionGeneration",s.PlaySessionGeneration);U(w,"authoringLease",s.AuthoringLease);U(w,"snapshotFrameId",s.SnapshotFrameId);w.WriteBoolean("active",s.ComponentActive);w.WriteBoolean("activeInHierarchy",s.ActiveInHierarchy);w.WriteNumber("preset",(uint)s.Preset);w.WriteEndObject();}
	private static void Edit(Utf8JsonWriter w,WaterBodyEditReceipt r){w.WriteStartObject();U(w,"requestId",r.RequestId);w.WriteString("status",r.Status.ToString());w.WriteString("detail",r.Detail??"");w.WriteEndObject();}
	private static void Receipt(Utf8JsonWriter w,WaterImpulseReceipt r){w.WriteStartObject();U(w,"requestId",r.RequestId);w.WriteString("status",r.Status.ToString());w.WriteString("reason",r.Reason.ToString());U(w,"targetTick",r.TargetTick);U(w,"appliedEpoch",r.AppliedEpoch);U(w,"appliedTick",r.AppliedTick);if(double.IsFinite(r.AppliedSeconds))w.WriteNumber("appliedSeconds",r.AppliedSeconds);else w.WriteNull("appliedSeconds");w.WritePropertyName("committedPublication");Stamp(w,r.CommittedPublication);w.WritePropertyName("body");Body(w,r.Body);w.WriteEndObject();}
	private void Finish(string status,string detail){_done=true;if(_written||!Directory.Exists(_root))return;using var bytes=new MemoryStream();using(var w=new Utf8JsonWriter(bytes,new JsonWriterOptions{Indented=true})){
		w.WriteStartObject();w.WriteNumber("schemaVersion",1);w.WriteString("fixtureId","water-bodies-control-native-v1");w.WriteString("runNonce",_nonce);w.WriteString("bootId",_boot);w.WriteString("hostType",_host);w.WriteNumber("processId",Environment.ProcessId);w.WriteString("checkpointPolicy","CreateOnceTerminal");w.WriteString("status",status);w.WriteString("detail",detail);w.WriteString("bodyObjectId","c2000000000000000000000000000002");w.WriteString("authoringGrade",_afterCommit!=null&&_afterReject!=null?"ObservedCommittedAndRejectedBodyEdits":"Unverified");w.WriteString("wetImpulseGrade",_wetApplied?"ObservedNativeAppliedLocalImpulse":"Unverified");w.WriteString("dryGrade",_dryObserved?"ObservedDryReceipt":"Unverified");w.WriteString("staleGrade",_staleObserved?"ObservedStaleReceipt":"Unverified");w.WriteString("nativeOutputGrade","Unverified");w.WriteString("scope","Native scene receipts and exact runtime impulse adoption only; no displayed pixel/finite accumulation proof.");
		w.WritePropertyName("initial");Snapshot(w,_initial);w.WritePropertyName("afterCommit");Snapshot(w,_afterCommit);w.WritePropertyName("afterReject");Snapshot(w,_afterReject);w.WritePropertyName("commitAdmission");Edit(w,_commitAdmission);w.WritePropertyName("commitTerminal");Edit(w,_commitTerminal);w.WritePropertyName("rejectAdmission");Edit(w,_rejectAdmission);w.WritePropertyName("rejectTerminal");Edit(w,_rejectTerminal);
		w.WriteStartArray("impulses");foreach(var a in _impulses){w.WriteStartObject();w.WriteString("kind",a.Kind);U(w,"managedFrame",a.Frame);w.WriteNumber("receiptPolls",a.Polls);w.WritePropertyName("author");Snapshot(w,a.Author);w.WritePropertyName("expected");Stamp(w,a.Expected);w.WritePropertyName("body");Body(w,a.Body);w.WriteStartObject("nativeSample");w.WriteBoolean("isWet",a.NativeSample.IsWet);w.WriteNumber("surfaceOffsetY",a.NativeSample.SurfacePosition.OffsetY);w.WriteNumber("bottomDepthMetres",a.NativeSample.BottomDepthMetres);w.WritePropertyName("publication");Stamp(w,a.NativeSample.Publication);w.WritePropertyName("body");Body(w,a.NativeSample.Body);w.WriteEndObject();w.WritePropertyName("admission");Receipt(w,a.Admission);w.WritePropertyName("latest");Receipt(w,a.Latest);w.WriteEndObject();}w.WriteEndArray();w.WriteEndObject();w.Flush();}
		string target=Path.Combine(_root,"water-bodies-control-"+_boot+".json"),temp=target+".pending-"+Guid.NewGuid().ToString("N");try{using(var f=new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None)){f.Write(bytes.ToArray());f.Flush(true);}File.Move(temp,target,false);_written=true;}finally{if(File.Exists(temp))File.Delete(temp);}
	}
}
