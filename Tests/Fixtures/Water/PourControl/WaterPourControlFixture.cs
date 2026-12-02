using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Text.Json;
using TerraEngine;

// Attach to the real fixed WaterSource object in the disposable scene. Native
// authoring Committed means a scene edit, never an emission/contact acceptance.
public sealed partial class WaterPourControlFixture : Script
{
	private sealed class Attempt
	{
		public string Operation="";
		public WaterSourceSnapshot Baseline=null!;
		public WaterSourceSnapshot? After;
		public WaterSourceRequestReceipt Admission,Terminal;
		public int Polls;
		public WaterPublicationStamp BeforeHold,AfterHold;
		public bool ClockAdvanced;
	}
	private readonly string _boot=Guid.NewGuid().ToString("N");
	private readonly Stopwatch _deadline=new();
	private readonly List<Attempt> _attempts=new();
	private string _root="",_nonce="",_host="";
	private WaterSourceSnapshot? _initial;
	private Attempt? _pending;
	private int _next;
	private bool _done,_published;
	public override void OnStart()
	{
		_root=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_POUR_CONTROL_ROOT")??"";
		if(_root.Length==0)return;
		_nonce=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_POUR_CONTROL_RUN_NONCE")??"";
		_host=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_POUR_CONTROL_HOST_TYPE")??"";
		try
		{
			if(!Path.IsPathFullyQualified(_root)||!Directory.Exists(_root)||!Guid.TryParseExact(_nonce,"N",out _)||(_host!="EditorGameView"&&_host!="ExportedRuntime"))throw new InvalidOperationException("Invalid explicit Pour control identity/root");
			_deadline.Start();
		}
		catch(Exception e){Finish("Failed",e.Message);}
	}
	private static bool SameOwner(WaterSourceSnapshot a,WaterSourceSnapshot b)=>a.ObjectId==b.ObjectId&&a.SceneGeneration==b.SceneGeneration&&a.ObjectGeneration==b.ObjectGeneration&&a.PlaySessionGeneration==b.PlaySessionGeneration;
	private static bool Wanted(Attempt a,WaterSourceSnapshot s)=>a.Operation switch {"start"=>s.Enabled&&s.FlowCubicMetresPerSecond==.0005,"flow"=>s.Enabled&&s.FlowCubicMetresPerSecond==.00025,"stop"=>!s.Enabled&&s.FlowCubicMetresPerSecond==.00025,_=>false};
	public override void OnUpdate()
	{
		if(_root.Length==0||_done)return;
		try
		{
			if(_deadline.Elapsed.TotalSeconds>45){Finish("Unverified","Actual source read/receipt/clock progression did not complete before bounded deadline");return;}
			if(_pending==null)
			{
				WaterSourceSnapshot? s=WaterSources.Read(Object);if(s==null)return;
				// Ordinary editor control must target an actual Play publication, not
				// an earlier edit snapshot. Standalone runtime may legitimately use0.
				if(_host=="EditorGameView"&&s.PlaySessionGeneration==0)return;
				if(s.ObjectId!="d6000000000000000000000000000003"||!s.EffectiveAuthoredActive||s.SpeedMetresPerSecond!=1)throw new InvalidOperationException("Actual source owner/active/speed differs from fixed fixture");
				if(_initial==null){if(s.Enabled||s.FlowCubicMetresPerSecond!=.0005)throw new InvalidOperationException("Initial source is not the authored stopped .0005 state");_initial=s;}
				if(!SameOwner(_initial,s))throw new InvalidOperationException("Source scene/object/Play lifetime changed during control pilot");
				var a=new Attempt{Operation=_next switch{0=>"start",1=>"flow",2=>"stop",_=>throw new InvalidOperationException("Unexpected operation")},Baseline=s};
				a.Admission=_next switch{0=>WaterSources.Start(s),1=>WaterSources.SetFlow(s,.00025),_=>WaterSources.Stop(s)};
				_attempts.Add(a);_pending=a;
				if(a.Admission.Status!=WaterSourceRequestStatus.Pending||a.Admission.RequestId==0){Finish(a.Admission.Status==WaterSourceRequestStatus.Rejected?"Failed":"Unverified","Actual native source admission unavailable/rejected: "+a.Admission.Detail);return;}
			}
			var current=_pending!;
			if(current.Terminal.Status!=WaterSourceRequestStatus.Committed)
			{
				current.Terminal=WaterSources.ReadRequest(current.Admission.RequestId);current.Polls++;
				if(current.Terminal.RequestId!=current.Admission.RequestId)throw new InvalidOperationException("Native source receipt ID changed");
				if(current.Terminal.Status is WaterSourceRequestStatus.Rejected or WaterSourceRequestStatus.Cancelled or WaterSourceRequestStatus.Expired){Finish("Failed","Actual native source terminal "+current.Terminal.Status+": "+current.Terminal.Detail);return;}
				if(current.Terminal.Status!=WaterSourceRequestStatus.Committed)return;
			}
			if(current.After==null)
			{
				var s=WaterSources.Read(Object);if(s==null)return;
				if(!s.EffectiveAuthoredActive||s.SpeedMetresPerSecond!=1)throw new InvalidOperationException("Source active/speed unexpectedly changed after commit");
				if(!SameOwner(current.Baseline,s))throw new InvalidOperationException("Source physical owner changed after committed authoring");
				// Re-read after each commit. Component generation may conservatively
				// change on a native value notification; never reuse its old snapshot.
				if(!Wanted(current,s)||s.AuthoringLease==current.Baseline.AuthoringLease||s.SnapshotFrameId<=current.Baseline.SnapshotFrameId)return;
				current.After=s;
			}
			if(Water.ReadPublication(out var stamp)!=WaterStatus.Success||!stamp.IsValid||stamp.SceneGeneration!=current.After.SceneGeneration)return;
			if(!current.BeforeHold.IsValid){current.BeforeHold=stamp;return;}
			if(stamp.SceneGeneration!=current.BeforeHold.SceneGeneration||stamp.Epoch!=current.BeforeHold.Epoch)throw new InvalidOperationException("Actual Water clock lifecycle changed during hold");
			double hold=current.Operation=="start"?1.0:(current.Operation=="flow"?.5:2.0);
			if(stamp.Tick<=current.BeforeHold.Tick||stamp.Seconds-current.BeforeHold.Seconds<hold)return;
			current.AfterHold=stamp;current.ClockAdvanced=true;_next++;_pending=null;
			if(_next==3)Finish("Collected","");
		}
		catch(Exception e){Finish("Failed",e.Message);}
	}
	private void Finish(string status,string detail)
	{
		_done=true;if(_published||!Directory.Exists(_root))return;
		using var bytes=new MemoryStream();
		using(var w=new Utf8JsonWriter(bytes,new JsonWriterOptions{Indented=true}))
		{
			w.WriteStartObject();w.WriteNumber("schemaVersion",1);w.WriteString("fixtureId","water-pour-control-native-v1");w.WriteString("runNonce",_nonce);w.WriteString("bootId",_boot);w.WriteString("hostType",_host);w.WriteString("checkpointPolicy","CreateOnceTerminal");w.WriteString("status",status);w.WriteString("detail",detail);w.WriteString("sourceObjectId","d6000000000000000000000000000003");
			bool committed=_attempts.Count==3&&_attempts.TrueForAll(a=>a.Admission.RequestId!=0&&a.Terminal.Status==WaterSourceRequestStatus.Committed&&a.After!=null);
			w.WriteString("authoringGrade",committed?"ObservedCommittedSourceAuthoringAndReadback":"Unverified");w.WriteString("providerClockGrade",committed&&_attempts.TrueForAll(a=>a.ClockAdvanced)?"ObservedNativeWaterClockProgress":"Unverified");
			foreach(string key in new[]{"emissionGrade","contactMarksGrade","stopTrailingGrade","settlingGrade","nativeOutputGrade","reopenGrade"})w.WriteString(key,"Unverified");
			w.WriteString("scope","Committed is scene authoring only. Water clock progress is not a source emission/impact/retirement or settling ACK.");
			w.WritePropertyName("initial");Snapshot(w,_initial);w.WriteStartArray("attempts");
			foreach(var a in _attempts){w.WriteStartObject();w.WriteString("operation",a.Operation);w.WritePropertyName("baseline");Snapshot(w,a.Baseline);w.WritePropertyName("admission");Receipt(w,a.Admission);w.WritePropertyName("terminal");Receipt(w,a.Terminal);w.WriteNumber("receiptPolls",a.Polls);w.WritePropertyName("after");Snapshot(w,a.After);w.WriteBoolean("clockAdvanced",a.ClockAdvanced);w.WritePropertyName("beforeHold");Stamp(w,a.BeforeHold);w.WritePropertyName("afterHold");Stamp(w,a.AfterHold);w.WriteEndObject();}
			w.WriteEndArray();w.WriteEndObject();w.Flush();
		}
		PublishTerminal(Path.Combine(_root,"water-pour-control-"+_boot+".json"),bytes.ToArray());_published=true;
	}
	private static void U(Utf8JsonWriter w,string key,ulong value)=>w.WriteString(key,value.ToString(CultureInfo.InvariantCulture));
	private static void Snapshot(Utf8JsonWriter w,WaterSourceSnapshot? s)
	{
		if(s==null){w.WriteNullValue();return;}w.WriteStartObject();w.WriteNumber("entity",s.Entity);w.WriteString("objectId",s.ObjectId);U(w,"sceneGeneration",s.SceneGeneration);U(w,"objectGeneration",s.ObjectGeneration);U(w,"componentGeneration",s.ComponentGeneration);U(w,"playSessionGeneration",s.PlaySessionGeneration);U(w,"authoringLease",s.AuthoringLease);U(w,"snapshotFrameId",s.SnapshotFrameId);w.WriteBoolean("activeInHierarchy",s.ActiveInHierarchy);w.WriteBoolean("componentActive",s.ComponentActive);w.WriteBoolean("effectiveAuthoredActive",s.EffectiveAuthoredActive);w.WriteBoolean("enabled",s.Enabled);w.WriteNumber("flowCubicMetresPerSecond",s.FlowCubicMetresPerSecond);w.WriteNumber("speedMetresPerSecond",s.SpeedMetresPerSecond);w.WriteEndObject();
	}
	private static void Receipt(Utf8JsonWriter w,WaterSourceRequestReceipt r){w.WriteStartObject();U(w,"requestId",r.RequestId);w.WriteString("status",r.Status.ToString());w.WriteString("detail",r.Detail??"");w.WriteEndObject();}
	private static void Stamp(Utf8JsonWriter w,WaterPublicationStamp s){w.WriteStartObject();U(w,"sceneGeneration",s.SceneGeneration);U(w,"publicationRevision",s.PublicationRevision);U(w,"epoch",s.Epoch);U(w,"tick",s.Tick);if(double.IsFinite(s.Seconds))w.WriteNumber("seconds",s.Seconds);else w.WriteNull("seconds");w.WriteEndObject();}
	private static void PublishTerminal(string target,byte[] bytes)
	{
		string temp=target+".pending-"+Guid.NewGuid().ToString("N");try{using(var file=new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None)){file.Write(bytes);file.Flush(true);}File.Move(temp,target,false);}finally{if(File.Exists(temp))File.Delete(temp);}
	}
}
