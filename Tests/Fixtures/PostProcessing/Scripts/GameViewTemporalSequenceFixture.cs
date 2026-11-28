using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text.Json;
using TerraEngine;

// Normal editor/export sequence ingress only. Native protected pose production,
// accepted submission and completed readback are separate mandatory owners.
public sealed partial class GameViewTemporalSequenceFixture : Script
{
	private string _root="",_run="",_host="",_case="",_planHash="",_phase="Disabled",_failure="";
	private readonly string _boot=Guid.NewGuid().ToString("N");
	private JsonElement _plan;
	private JsonElement[] _steps=Array.Empty<JsonElement>();
	private readonly List<JsonElement> _observations=new();
	private GraphicsSettingsSnapshot? _effective;
	private GraphicsRequestReceipt? _receipt;
	private ulong _requestId;
	private int _index;
	private int _startupRetries;
	private long _entered;
	private bool _configured,_done;
	public override void OnStart()
	{
		string? root=Environment.GetEnvironmentVariable("TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_ROOT");
		if(string.IsNullOrWhiteSpace(root))return;
		try {
			_root=Path.GetFullPath(root);_run=Environment.GetEnvironmentVariable("TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_RUN_NONCE")??"";
			_host=Environment.GetEnvironmentVariable("TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_HOST_TYPE")??"";
			Require(Directory.Exists(_root)&&_run.Length>0&&(_host=="EditorGameView"||_host=="ExportedRuntime"),"Missing sequence root/run/host.");
			byte[] bytes=File.ReadAllBytes(Path.Combine(_root,"sequence-plan.json"));_planHash=Hash(bytes);
			using var document=JsonDocument.Parse(bytes);_plan=document.RootElement.Clone();
			Require(_plan.GetProperty("schemaVersion").GetInt32()==1&&Text(_plan,"fixtureId")=="game-view-temporal-sequence-plan-v1"&&Text(_plan,"runNonce")==_run&&Text(_plan,"hostType")==_host,"Sequence plan identity differs.");
			_case=Text(_plan,"caseId");_steps=_plan.GetProperty("steps").EnumerateArray().Select(s=>s.Clone()).ToArray();Require(_steps.Length>0,"Empty sequence plan.");
			for(int i=0;i<_steps.Length;++i){var step=_steps[i];Require(Text(step,"permitId")==Decimal((ulong)i+1)&&Hash(System.Text.Encoding.UTF8.GetBytes(Text(step,"poseCanonicalJson")))==Text(step,"poseSha256"),"Noncanonical sequence permit/pose hash.");}
			_configured=true;Enter("Prepare");WritePermit("Prepare");
		}catch(Exception error){Fail(error);}
	}
	public override void OnUpdate()
	{
		if(!_configured||_done)return;
		try {
			Require(Stopwatch.GetElapsedTime(_entered).TotalSeconds<120,"Timed out waiting for genuine sequence receipt in "+_phase);
			_effective=Graphics.ReadSettings().Snapshot;if(_effective is null||_effective.PublishedFrameId==0)return;
			if(_phase=="Prepare") {
				if(_requestId==0){
					if(_startupRetries==0 || Stopwatch.GetElapsedTime(_entered).TotalMilliseconds>=100)Apply();
					return;
				}
				WritePermit("Render");Enter("Native");return;
			}
			if(_phase=="Settings") {
				_receipt=Graphics.ReadRequest(_requestId);if(_receipt is null)return;
				if(_receipt.State is GraphicsRequestState.Submitted or GraphicsRequestState.Accepted or GraphicsRequestState.PendingRebuild)return;
				// Startup can publish new settings or recreate the swapchain between
				// the fixture's snapshot and request. Retry before arming any pose.
				bool startupSnapshotChanged = (_receipt.State==GraphicsRequestState.Cancelled && _receipt.Reason==GraphicsRequestReason.StaleLifetime)
					|| (_receipt.State==GraphicsRequestState.Rejected && _receipt.Reason==GraphicsRequestReason.StaleRevision);
				if(_index==0 && startupSnapshotChanged && _startupRetries<3){
					// The same Prepare record already names the desired camera and
					// extent. Only the eventual Render record needs the new receipt.
					++_startupRetries;_requestId=0;_receipt=null;Enter("Prepare");return;
				}
				if(_receipt.State!=GraphicsRequestState.Applied){_phase="Rejected";_done=true;Publish();return;}
				if(_effective.Revision!=_receipt.EffectiveRevision||_effective.PublishedFrameId<_receipt.AppliedFrameId)return;
				var requested=_plan.GetProperty("requested");Require(Unsigned(_effective,GraphicsSettingId.AntiAliasingMode)==requested.GetProperty("aaMode").GetUInt32()&&Unsigned(_effective,GraphicsSettingId.UpscalingMode)==requested.GetProperty("upscalingMode").GetUInt32(),"Published AA/upscale differs.");
				Require(_effective.Values.Any(v=>v.Id==GraphicsSettingId.VariableRateShading&&v.Value is bool enabled&&enabled==requested.GetProperty("vrsEnabled").GetBoolean()),"Published VRS differs.");
				WritePermit("Render");Enter("Native");return;
			}
			if(_phase=="Native") {
				string path=Path.Combine(_root,"sequence-native-"+Text(_steps[_index],"permitId")+".json");if(!File.Exists(path))return;
				using var input=ReadShared(path);var native=input.RootElement;
				foreach(string field in new[]{"runNonce","bootId","hostType","caseId","planSha256","permitId"})Require(Text(native,field)==Expected(field),"Native sequence "+field+" differs.");
				Require(native.GetProperty("schemaVersion").GetInt32()==1&&Text(native,"fixtureId")=="game-view-temporal-sequence-native-v1","Native sequence schema differs.");
				Require(Text(native,"status")=="Completed","Native sequence did not complete: "+native.ToString());
				Require(native.GetProperty("accepted").GetBoolean()&&native.GetProperty("completed").GetBoolean()&&ReadUInt(native,"frameId")>0,"No actual completed normal frame.");
				Require(Text(native,"poseSha256")==Text(_steps[_index],"poseSha256")&&ReadUInt(native,"graphicsRequestId")==_requestId&&ReadUInt(native,"effectiveRevision")==_receipt!.EffectiveRevision,"Native pose/settings receipt join differs.");
				foreach(var stage in _steps[_index].GetProperty("captureStages").EnumerateArray()) {
					var captures=native.GetProperty("captures").EnumerateArray().Where(c=>Text(c,"stage")==stage.GetString()).ToArray();Require(captures.Length==1,"Missing/duplicate native capture stage.");var capture=captures[0];
					Require(capture.GetProperty("backendReadback").GetBoolean()&&capture.GetProperty("completed").GetBoolean()&&!capture.GetProperty("deterministicFallback").GetBoolean()&&ReadUInt(capture,"frameId")==ReadUInt(native,"frameId"),"Stage is not the same actual native frame.");
					// All stages retain original bytes. Only the composited stage also
					// delivers an encoded image. Motion validity remains native float32.
					string raw=SafePath(Text(capture,"nativePath"));Require(Hash(File.ReadAllBytes(raw))==Text(capture,"nativeSha256"),"Native capture byte hash differs.");
					if(stage.GetString()=="composited") {
						string file=SafePath(Text(capture,"path"));Require(Hash(File.ReadAllBytes(file))==Text(capture,"sha256"),"Composited image hash differs.");
					}
				}
				_observations.Add(native.Clone());++_index;
				if(_index==_steps.Length){_phase="Collected";_done=true;Publish();return;}
				Enter("Prepare");WritePermit("Prepare");
			}
		}catch(Exception error){Fail(error);}
	}
	private void Apply()
	{
		var r=_plan.GetProperty("requested");var desired=new List<GraphicsSettingValue>{new(GraphicsSettingId.AntiAliasingMode,r.GetProperty("aaMode").GetUInt32()),new(GraphicsSettingId.UpscalingMode,r.GetProperty("upscalingMode").GetUInt32()),new(GraphicsSettingId.InternalResolutionScale,r.GetProperty("internalScale").GetSingle()),new(GraphicsSettingId.UpscalingSharpness,0F),new(GraphicsSettingId.VariableRateShading,r.GetProperty("vrsEnabled").GetBoolean()),new(GraphicsSettingId.ExposureMode,1U),new(GraphicsSettingId.FixedExposureCompensation,0F),new(GraphicsSettingId.ToneMappingMode,0U)};
		// Disabled unsupported effects are not submitted as fictional live options.
		// The actual native owner still checks baseline/effective values separately.
		var catalog=Graphics.DiscoverSettings();foreach(var id in new[]{GraphicsSettingId.BloomEnabled,GraphicsSettingId.ColorGradingEnabled,GraphicsSettingId.FilmGrainEnabled})if(catalog.Any(d=>d.Id==id&&d.Available&&d.GameScope))desired.Add(new(id,false));
		_receipt=Graphics.ApplySettings(desired.ToArray(),expectedRevision:_effective!.Revision);_requestId=_receipt.RequestId;
		Require(_requestId>0,"Sequence graphics request was not admitted: "+_receipt.Detail);Enter("Settings");
	}
	private string Expected(string field)=>field switch {"runNonce"=>_run,"bootId"=>_boot,"hostType"=>_host,"caseId"=>_case,"planSha256"=>_planHash,"permitId"=>Text(_steps[_index],"permitId"),_=>throw new InvalidOperationException()};
	// Native readers can hold a Windows file open while the next phase is
	// published. Each permit phase has its own immutable filename.
	private void WritePermit(string phase)=>Write($"sequence-permit-{Text(_steps[_index],"permitId")}-{phase.ToLowerInvariant()}.json",writer=>{
		writer.WriteStartObject();Identity(writer);writer.WriteString("permitId",Text(_steps[_index],"permitId"));writer.WriteString("phase",phase);writer.WriteString("graphicsRequestId",Decimal(_requestId));writer.WriteString("effectiveRevision",Decimal(_receipt?.EffectiveRevision??0));writer.WritePropertyName("step");_steps[_index].WriteTo(writer);writer.WriteEndObject();});
	private void Publish(){if(_root.Length==0)return;Write("sequence-observation.json",writer=>{
		writer.WriteStartObject();Identity(writer);writer.WriteString("phase",_phase);writer.WriteString("status",_failure.Length>0?"Failed":_done?_phase:"Pending");writer.WriteString("failure",_failure);writer.WriteNumber("completedStepCount",_observations.Count);writer.WriteNumber("requiredStepCount",_steps.Length);writer.WriteBoolean("qualificationComplete",false);writer.WriteBoolean("qualityPassed",false);writer.WriteString("graphicsRequestId",Decimal(_requestId));
		if(_receipt is not null){writer.WriteStartObject("receipt");writer.WriteString("state",_receipt.State.ToString());writer.WriteString("reason",_receipt.Reason.ToString());writer.WriteString("effectiveRevision",Decimal(_receipt.EffectiveRevision));writer.WriteString("appliedFrameId",Decimal(_receipt.AppliedFrameId));writer.WriteEndObject();}
		writer.WriteStartArray("observations");foreach(var observation in _observations)observation.WriteTo(writer);writer.WriteEndArray();writer.WriteEndObject();});}
	private void Identity(Utf8JsonWriter writer){writer.WriteNumber("schemaVersion",1);writer.WriteString("fixtureId","game-view-temporal-sequence-v1");writer.WriteString("runNonce",_run);writer.WriteString("bootId",_boot);writer.WriteString("hostType",_host);writer.WriteString("caseId",_case);writer.WriteString("planSha256",_planHash);}
	// Completed native receipts show partial progress. Publish the aggregate
	// only once, when the collection has a terminal outcome.
	private void Enter(string phase){_phase=phase;_entered=Stopwatch.GetTimestamp();}
	private void Fail(Exception error){_failure=error.ToString();_done=true;_phase="Failed";Publish();}
	private static void Require(bool condition,string detail){if(!condition)throw new InvalidOperationException(detail);}
	private static string Text(JsonElement value,string field)=>value.GetProperty(field).GetString()??throw new InvalidDataException(field);
	private static string Decimal(ulong value)=>value.ToString(CultureInfo.InvariantCulture);
	private static ulong ReadUInt(JsonElement value,string field)=>ulong.Parse(Text(value,field),NumberStyles.None,CultureInfo.InvariantCulture);
	private static uint Unsigned(GraphicsSettingsSnapshot snapshot,GraphicsSettingId id)=>snapshot.Values.First(v=>v.Id==id).Value is uint value?value:throw new InvalidDataException(id.ToString());
	private static string Hash(byte[] bytes)=>Convert.ToHexString(SHA256.HashData(bytes)).ToLowerInvariant();
	private string SafePath(string relative){Require(!Path.IsPathRooted(relative),"Native artifact must be relative.");string file=Path.GetFullPath(Path.Combine(_root,relative));Require(file.StartsWith(_root.TrimEnd(Path.DirectorySeparatorChar)+Path.DirectorySeparatorChar,StringComparison.OrdinalIgnoreCase),"Native artifact escapes owned evidence.");return file;}
	private static JsonDocument ReadShared(string path){using var stream=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete);return JsonDocument.Parse(stream);}
	private void Write(string name,Action<Utf8JsonWriter> action)
	{
		using var bytes=new MemoryStream();
		using(var writer=new Utf8JsonWriter(bytes))
		{
			action(writer);
			writer.Flush();
		}
		string destination=Path.Combine(_root,name);
		string temporary=destination+"."+_boot+".pending";
		File.WriteAllBytes(temporary,bytes.ToArray());
		File.Move(temporary,destination);
	}
}
