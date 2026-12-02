using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;
using TerraEngine;

// Actual MoveKinematic requests only. No Transform writes, teleports, contacts,
// wave samples or force outcomes are synthesized by this route controller.
public sealed partial class WaterKinematicInteractionFixture : Script
{
	private sealed class Target {public ulong RelativeTick;public PhysicsPose Pose;}
	private sealed class Command {public ulong RelativeTick,RequestedTick,RequestedCorrelation,ManagedFrame;public PhysicsPose Pose;public PhysicsCommandReceipt Receipt;public WaterPublicationStamp WaterAtEnqueue;public WaterStatus WaterReadStatus;public double ObservedWallSeconds;public ulong ObservedBodyTick;}
	private readonly Stopwatch _clock=new();private readonly string _boot=Guid.NewGuid().ToString("N");
	private readonly HashSet<ulong> _nativeCommandIds=new();
	private readonly List<Target> _route=new();private readonly List<Command> _commands=new();private readonly List<PhysicsBodyState> _observed=new();
	private string _root="",_nonce="",_host="",_routeHash="";private bool _done,_written;private Rigidbody? _rigid;
	private static readonly byte[] ActorBytes=Convert.FromHexString("e3000000000000000000000000000002");
	private PhysicsIdentity _identity;private PhysicsBodyHandle _handle;private ulong _startTick,_lastObservedTick,_pinnedStartTick,_firstProviderTick;private int _next;private float _duration;
	private bool _temporalCoverage, _graphicsReady;
	private ulong _graphicsRequest, _graphicsRevision;
	private static ulong N(JsonElement e,string k)=>ulong.Parse(e.GetProperty(k).GetString()!,CultureInfo.InvariantCulture);
	private static bool Same(PhysicsIdentity a,PhysicsIdentity b)=>a.ObjectId.First==b.ObjectId.First&&a.ObjectId.Second==b.ObjectId.Second&&a.ObjectGeneration==b.ObjectGeneration&&a.ComponentGeneration==b.ComponentGeneration&&a.BindingGeneration==b.BindingGeneration&&a.RecordId.First==b.RecordId.First&&a.RecordId.Second==b.RecordId.Second&&a.RecordGeneration==b.RecordGeneration;
	// A paired opt-in route uses one absolute provider tick in both processes.
	// These pure helpers reject late input; they never advance the real clock.
	internal static ulong ParsePinnedStartTick(string? text)
	{
		if(string.IsNullOrEmpty(text)) return 0;
		if(!ulong.TryParse(text,NumberStyles.None,CultureInfo.InvariantCulture,out var tick)
			|| tick.ToString(CultureInfo.InvariantCulture)!=text || tick<64 || tick>3600)
			throw new InvalidOperationException("Pinned start tick must be canonical decimal in64..3600.");
		return tick;
	}
	internal static ulong ResolveStartTick(ulong actualTick,ulong pinnedTick)
	{
		if(actualTick>ulong.MaxValue-4096) throw new InvalidOperationException("Provider tick cannot represent the complete route.");
		if(pinnedTick==0) return actualTick+16;
		if(pinnedTick<=actualTick || pinnedTick-actualTick<64)
			throw new InvalidOperationException("Pinned provider start is already late or lacks64ticks lead; route was not retimed.");
		return pinnedTick;
	}
	public override void OnStart(){
		_root=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_KINEMATIC_CONTROL_ROOT")??"";if(_root.Length==0)return;
		_nonce=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_KINEMATIC_CONTROL_RUN_NONCE")??"";_host=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_KINEMATIC_CONTROL_HOST_TYPE")??"";_routeHash=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_KINEMATIC_CONTROL_ROUTE_SHA256")??"";
		_temporalCoverage = Environment.GetEnvironmentVariable("TERRAENGINE_WATER_KINEMATIC_TEMPORAL_COVERAGE") == "1";
		try{
			_pinnedStartTick=ParsePinnedStartTick(Environment.GetEnvironmentVariable("TERRAENGINE_WATER_KINEMATIC_START_TICK"));
			if(!Path.IsPathFullyQualified(_root)||!Directory.Exists(_root)||!Guid.TryParseExact(_nonce,"N",out _)||(_host!="EditorGameView"&&_host!="ExportedRuntime"))throw new InvalidOperationException("Invalid explicit owned controller lane");
			byte[] bytes=File.ReadAllBytes(Path.Combine(_root,"kinematic-route.json"));if(bytes.Length>8388608||Convert.ToHexString(SHA256.HashData(bytes)).ToLowerInvariant()!=_routeHash)throw new InvalidOperationException("Frozen route pin mismatch");
			using var doc=JsonDocument.Parse(bytes);var root=doc.RootElement;if(root.GetProperty("id").GetString()!="turning-wake-slow"||root.GetProperty("intent").GetString()!="PhysicsCommand::MakeKinematicTarget")throw new InvalidOperationException("Wrong original route intent");
			_duration=(float)root.GetProperty("fixedDurationSeconds").GetDouble();if(_duration!=0.01666666753590107f)throw new InvalidOperationException("Frozen real provider duration differs");
			foreach(var s in root.GetProperty("samples").EnumerateArray()){
				var pose=s.GetProperty("canonicalPose");var cell=pose.GetProperty("position").GetProperty("cell");foreach(string k in new[]{"x","y","z"})if(cell.GetProperty(k).GetString()!="0")throw new InvalidOperationException("This original primary-frame route requires canonical cell zero");
				var p=pose.GetProperty("position").GetProperty("offsetMetres");var q=pose.GetProperty("rotation");var scale=pose.GetProperty("scale");for(int i=0;i<3;i++)if(scale[i].GetDouble()!=1)throw new InvalidOperationException("Kinematic target must retain authored unit scale");
				var row=new Target{RelativeTick=N(s,"relativeTick"),Pose=new(){Position=new((float)p[0].GetDouble(),(float)p[1].GetDouble(),(float)p[2].GetDouble()),Rotation=new((float)q[1].GetDouble(),(float)q[2].GetDouble(),(float)q[3].GetDouble(),(float)q[0].GetDouble())}};
				if(row.RelativeTick!=(ulong)_route.Count)throw new InvalidOperationException("Frozen route ticks must be consecutive from zero");_route.Add(row);
			}
			if(_route.Count!=1801)throw new InvalidOperationException("Original complete 30 second route is required");_clock.Start();
		}catch(Exception e){Finish("Failed",e.Message);}
	}
	public override void OnUpdate(){
		if(_root.Length==0||_done)return;
		try{
			if(_clock.Elapsed.TotalSeconds>100){Finish("Unverified","Bounded actual provider route deadline; no manual step or application result inferred");return;}
			if (_temporalCoverage && !_graphicsReady && !PrepareTemporalCoverage()) return;
			_rigid??=Object.GetComponent<Rigidbody>();if(_rigid==null)return;
			var settings=Physics.Settings();if(settings.Status!=PhysicsStatus.Success||!settings.World.IsValid)return;PhysicsBodyState? actual=null;foreach(var s in Physics.BodyStates())if(s.Body.IsValid&&s.Body.World.Value==settings.World.Value&&s.Body.World.Generation==settings.World.Generation&&s.Identity.ObjectId.First==BitConverter.ToUInt64(ActorBytes,0)&&s.Identity.ObjectId.Second==BitConverter.ToUInt64(ActorBytes,8)){actual=s;break;}if(actual==null)return;var state=actual.Value;
			if(_startTick==0){
				if(!state.Body.IsValid||!state.Identity.ObjectId.IsValid||state.Tick>ulong.MaxValue-4096)return;if(settings.FixedTimeStep!=_duration)throw new InvalidOperationException("Actual provider fixed step differs from pinned route");
				_identity=state.Identity;_handle=state.Body;_firstProviderTick=state.Tick;_startTick=ResolveStartTick(state.Tick,_pinnedStartTick);
				// A fixed input-only lead leaves time to enqueue future native ticks;
				// it never advances simulation or relabels a missed target.
				var first=_route[0].Pose.Position;if(Math.Abs(state.Pose.Position.X-first.X)>.0001f||Math.Abs(state.Pose.Position.Y-first.Y)>.0001f||Math.Abs(state.Pose.Position.Z-first.Z)>.0001f)throw new InvalidOperationException("Actual initial primary-frame pose differs from canonical original route");
			}
			if(!Same(state.Identity,_identity)||state.Body.World.Value!=_handle.World.Value||state.Body.World.Generation!=_handle.World.Generation||state.Body.SlotIndex!=_handle.SlotIndex||state.Body.SlotGeneration!=_handle.SlotGeneration)throw new InvalidOperationException("Actor provider binding/lifetime changed");
			if(_observed.Count==0||state.Tick>_lastObservedTick){if(_observed.Count>=8192)throw new InvalidOperationException("Actual snapshot archive bound exceeded");_observed.Add(state);_lastObservedTick=state.Tick;}
			int submitted=0;while(_next<_route.Count&&submitted<32){var target=_route[_next];ulong tick=_startTick+target.RelativeTick;if(tick<=state.Tick){Finish("Unverified","A frozen target tick passed before admission; route not retimed");return;}if(tick-state.Tick>64)break;
				var waterStatus=Water.ReadPublication(out var water);var receipt=_rigid.MoveKinematic(target.Pose,_duration,tick,(ulong)_next+1);
				_commands.Add(new(){RelativeTick=target.RelativeTick,RequestedTick=tick,RequestedCorrelation=(ulong)_next+1,ManagedFrame=Time.FrameCount,Pose=target.Pose,Receipt=receipt,WaterAtEnqueue=water,WaterReadStatus=waterStatus,ObservedWallSeconds=_clock.Elapsed.TotalSeconds,ObservedBodyTick=state.Tick});
				if(!receipt.Accepted||receipt.CommandId==0||receipt.EffectiveTick!=tick||!_nativeCommandIds.Add(receipt.CommandId)||(receipt.CorrelationId!=0&&receipt.CorrelationId!=(ulong)_next+1)){Finish("Unverified","Actual native kinematic admission rejected or changed frozen tick: "+receipt.Status+" "+receipt.Diagnostic);return;}_next++;submitted++;
			}
			if(_next==_route.Count&&state.Tick>_startTick+_route[^1].RelativeTick+4)Finish("Collected","Complete frozen route admitted; provider extraction archived, command application/contact/visual proofs remain unverified");
		}catch(Exception e){Finish("Failed",e.Message);}
	}
	private bool PrepareTemporalCoverage()
	{
		// Freeze the same route until the real native request reaches its
		// published settings revision. Retain the receipt for the frame join.
		var snapshot = Graphics.ReadSettings().Snapshot;
		if (snapshot is null || snapshot.PublishedFrameId == 0) return false;
		if (_graphicsRequest == 0)
		{
			var intent = Graphics.ApplySettings(new[] {
				new GraphicsSettingValue((GraphicsSettingId)64, 4U),
				new GraphicsSettingValue((GraphicsSettingId)66, .5F),
				new GraphicsSettingValue((GraphicsSettingId)89, 1U),
				new GraphicsSettingValue(GraphicsSettingId.VariableRateShading, false),
			}, expectedRevision: snapshot.Revision);
			_graphicsRequest = intent.RequestId;
			if (_graphicsRequest == 0) throw new InvalidOperationException("Combined camera settings have no native request ID: " + intent.Reason);
			return false;
		}
		var receipt = Graphics.ReadRequest(_graphicsRequest);
		if (receipt is null || receipt.State is GraphicsRequestState.Submitted or GraphicsRequestState.Accepted or GraphicsRequestState.PendingRebuild) return false;
		if (receipt.State != GraphicsRequestState.Applied) throw new InvalidOperationException("Combined camera settings did not apply: " + receipt.Reason);
		if (snapshot.Revision != receipt.EffectiveRevision || snapshot.PublishedFrameId < receipt.AppliedFrameId) return false;
		if (snapshot.SampleCount != 4U || snapshot.InternalWidth != Math.Max(1U, snapshot.OutputWidth / 2U) ||
			snapshot.InternalHeight != Math.Max(1U, snapshot.OutputHeight / 2U))
			throw new InvalidOperationException("The actual camera publication differs from the requested combined graphics mode.");
		_graphicsRevision = snapshot.Revision;
		_graphicsReady = true;
		return true;
	}
	private static void U(Utf8JsonWriter w,string k,ulong v)=>w.WriteString(k,v.ToString(CultureInfo.InvariantCulture));
	private static void Pose(Utf8JsonWriter w,PhysicsPose p){w.WriteStartObject();w.WriteStartArray("position");w.WriteNumberValue(p.Position.X);w.WriteNumberValue(p.Position.Y);w.WriteNumberValue(p.Position.Z);w.WriteEndArray();w.WriteStartArray("rotationXyzw");w.WriteNumberValue(p.Rotation.X);w.WriteNumberValue(p.Rotation.Y);w.WriteNumberValue(p.Rotation.Z);w.WriteNumberValue(p.Rotation.W);w.WriteEndArray();w.WriteEndObject();}
	private static void Identity(Utf8JsonWriter w,PhysicsIdentity i){w.WriteStartObject();U(w,"objectIdFirst",i.ObjectId.First);U(w,"objectIdSecond",i.ObjectId.Second);w.WriteNumber("objectGeneration",i.ObjectGeneration);w.WriteNumber("componentGeneration",i.ComponentGeneration);w.WriteNumber("bindingGeneration",i.BindingGeneration);U(w,"recordIdFirst",i.RecordId.First);U(w,"recordIdSecond",i.RecordId.Second);w.WriteNumber("recordGeneration",i.RecordGeneration);w.WriteEndObject();}
	private static void Stamp(Utf8JsonWriter w,WaterPublicationStamp s){w.WriteStartObject();U(w,"sceneGeneration",s.SceneGeneration);U(w,"publicationRevision",s.PublicationRevision);U(w,"epoch",s.Epoch);U(w,"tick",s.Tick);if(double.IsFinite(s.Seconds))w.WriteNumber("seconds",s.Seconds);else w.WriteNull("seconds");w.WriteEndObject();}
	private void Finish(string status,string detail){_done=true;if(_written||!Directory.Exists(_root))return;using var bytes=new MemoryStream();using(var w=new Utf8JsonWriter(bytes,new JsonWriterOptions{Indented=true})){
		w.WriteStartObject();w.WriteNumber("schemaVersion",1);w.WriteString("fixtureId","water-kinematic-interaction-control-v1");w.WriteString("runNonce",_nonce);w.WriteString("bootId",_boot);w.WriteString("hostType",_host);w.WriteNumber("processId",Environment.ProcessId);w.WriteString("checkpointPolicy","CreateOnceTerminal");w.WriteString("status",status);w.WriteString("detail",detail);w.WriteString("routeSha256",_routeHash);U(w,"startProviderTick",_startTick);U(w,"requestedPinnedStartTick",_pinnedStartTick);U(w,"firstObservedProviderTick",_firstProviderTick);w.WriteString("startTickPolicy",_pinnedStartTick==0?"ObservedPlus16":"PinnedAbsoluteProviderTick");w.WriteNumber("routeSamples",_route.Count);w.WriteNumber("admittedSamples",_next);w.WriteString("commandAdmissionGrade",_next==_route.Count?"ObservedNativeKinematicAdmissions":"Unverified");foreach(string k in new[]{"commandApplicationGrade","waterContactGrade","wakeGrade","nativeOutputGrade"})w.WriteString(k,"Unverified");w.WriteString("missingCommandResultSeam","Current managed Physics API has immediate command admissions but no per-command terminal result getter. Later body pose is not an application ACK.");w.WriteString("correlationEchoGrade","UnverifiedCurrentAbiMayOmitNumericEcho");w.WriteStartObject("providerBodyHandle");U(w,"worldId",_handle.World.Value);w.WriteNumber("worldGeneration",_handle.World.Generation);w.WriteNumber("slotIndex",_handle.SlotIndex);w.WriteNumber("slotGeneration",_handle.SlotGeneration);w.WriteEndObject();w.WritePropertyName("identity");Identity(w,_identity);
		w.WriteBoolean("temporalCoverageRequested", _temporalCoverage); U(w,"graphicsRequestId",_graphicsRequest); U(w,"graphicsRevision",_graphicsRevision);
		w.WriteStartArray("commands");foreach(var c in _commands){w.WriteStartObject();U(w,"relativeTick",c.RelativeTick);U(w,"requestedEffectiveTick",c.RequestedTick);U(w,"requestedCorrelationId",c.RequestedCorrelation);w.WriteString("correlationEcho",c.Receipt.CorrelationId==0?"OmittedByCurrentNativeAbi":c.Receipt.CorrelationId==c.RequestedCorrelation?"Echoed":"Mismatch");U(w,"managedFrame",c.ManagedFrame);U(w,"observedProviderTickAtEnqueue",c.ObservedBodyTick);w.WritePropertyName("targetPose");Pose(w,c.Pose);w.WriteStartObject("nativeAdmission");w.WriteString("status",c.Receipt.Status.ToString());U(w,"commandId",c.Receipt.CommandId);U(w,"effectiveTick",c.Receipt.EffectiveTick);U(w,"correlationId",c.Receipt.CorrelationId);w.WriteString("diagnostic",c.Receipt.Diagnostic??"");w.WriteEndObject();w.WriteString("waterReadStatus",c.WaterReadStatus.ToString());w.WriteNumber("wallElapsedSecondsAtEnqueue",c.ObservedWallSeconds);w.WritePropertyName("waterAtEnqueue");Stamp(w,c.WaterAtEnqueue);w.WriteEndObject();}w.WriteEndArray();w.WriteStartArray("actualBodySnapshots");foreach(var s in _observed){w.WriteStartObject();U(w,"providerTick",s.Tick);w.WritePropertyName("identity");Identity(w,s.Identity);w.WritePropertyName("pose");Pose(w,s.Pose);w.WriteStartArray("linearVelocity");w.WriteNumberValue(s.LinearVelocity.X);w.WriteNumberValue(s.LinearVelocity.Y);w.WriteNumberValue(s.LinearVelocity.Z);w.WriteEndArray();w.WriteEndObject();}w.WriteEndArray();w.WriteEndObject();w.Flush();}
		string target=Path.Combine(_root,"water-kinematic-control-"+_boot+".json"),temp=target+".pending-"+Guid.NewGuid().ToString("N");try{using(var f=new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None)){f.Write(bytes.ToArray());f.Flush(true);}File.Move(temp,target,false);_written=true;}finally{if(File.Exists(temp))File.Delete(temp);}
	}
}
