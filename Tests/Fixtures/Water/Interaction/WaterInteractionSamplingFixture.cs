using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;
using TerraEngine;

// Opt-in original Interaction sampling controller. All calls use the copied native facade.
// One cohort has one expected stamp: a race discards the whole cohort instead
// of stitching together samples from different native publications.
public sealed partial class WaterInteractionSamplingFixture : Script
{
	private string _root="", _nonce="", _host="", _pointsHash="";
	private readonly string _boot=Guid.NewGuid().ToString("N");
	private readonly Stopwatch _clock=new();
	private sealed class SampleRow
	{
		public string Id="";
		public WorldPosition Requested;
		public WaterSample Sample;
		public bool ExpectedWet,Agrees,SurfaceFinite;
	}
	private sealed class Cohort
	{
		public WaterStatus ReadStatus;
		public WaterPublicationStamp Publication;
		public bool Coherent;
		public List<string> Problems=new();
		public List<SampleRow> Rows=new();
	}
	private readonly List<Cohort> _attempts=new();
	private readonly List<WaterPublicationStamp> _accepted=new();
	private JsonDocument? _points;
	private bool _finished, _terminalPublished;
	private uint _nativeAbi;
	private string _scenario="";
	private ulong _firstTick;
	public override void OnStart()
	{
		_root=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_INTERACTION_SAMPLE_ROOT")??"";
		if(_root.Length==0) return;
		try
		{
			_nonce=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_INTERACTION_SAMPLE_RUN_NONCE")??"";
			_host=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_INTERACTION_SAMPLE_HOST_TYPE")??"";
			if(!Guid.TryParseExact(_nonce,"N",out _) || (_host!="EditorGameView"&&_host!="ExportedRuntime")) throw new InvalidOperationException("Invalid explicit sampling identity");
			if(!Path.IsPathFullyQualified(_root)||!Directory.Exists(_root)) throw new InvalidOperationException("Sampling root must already exist");
			byte[] bytes=File.ReadAllBytes(Path.Combine(_root,"sampling-points.json"));
			_pointsHash=Convert.ToHexString(SHA256.HashData(bytes)).ToLowerInvariant();
			_points=JsonDocument.Parse(bytes);
			_scenario=_points.RootElement.GetProperty("scene").GetString()??"";
			int count=_points.RootElement.GetProperty("points").GetArrayLength();
			if((_scenario!="project/Assets/Scenes/sampling-still.tescene"||count!=100)&&(_scenario!="project/Assets/Scenes/sampling-cutout.tescene"||count!=6)) throw new InvalidOperationException("Wrong original Interaction point set");
			var ids=new HashSet<string>();
			foreach(var point in _points.RootElement.GetProperty("points").EnumerateArray())
			{
				if(!ids.Add(point.GetProperty("id").GetString()??""))throw new InvalidOperationException("Duplicate point identity");
				string? domain=point.GetProperty("domain").GetString();
				if(domain!="Surface"&&domain!="Volume")throw new InvalidOperationException("Unknown sample domain");
			}
			_nativeAbi=Water.AbiVersion;
			if(_nativeAbi!=Water.AbiVersionConstant) throw new InvalidOperationException("Native ABI version mismatch");
			_clock.Start();
		}
		catch(Exception e){_finished=true;Write("Failed",e.Message);}
	}
	
	
	private static bool Equal(WaterPublicationStamp a,WaterPublicationStamp b)=>a.SceneGeneration==b.SceneGeneration&&a.PublicationRevision==b.PublicationRevision&&a.Epoch==b.Epoch&&a.Tick==b.Tick&&a.Seconds==b.Seconds;
	private static string Id(WaterBodyId id)
	{
		// Match native UUID bytes, not Guid's field-endian textual convention.
		Span<byte> bytes=stackalloc byte[16];BitConverter.TryWriteBytes(bytes[..8],id.First);BitConverter.TryWriteBytes(bytes[8..],id.Second);
		return Convert.ToHexString(bytes).ToLowerInvariant();
	}
	
	private static bool Finite(WaterVector3d p)=>double.IsFinite(p.X)&&double.IsFinite(p.Y)&&double.IsFinite(p.Z);
	
	public override void OnUpdate()
	{
		if(_root.Length==0||_finished||_points==null)return;
		try
		{
			if(_clock.Elapsed.TotalSeconds>90||_attempts.Count>=128){_finished=true;Write("Unverified","No coherent initial/mid/final native cohorts spanning 1800 ticks before bounded deadline");return;}
			WaterStatus read=Water.ReadPublication(out var stamp);
			if(read!=WaterStatus.Success||!stamp.IsValid)return; // Startup absence is not a sampled cohort.
			if(_accepted.Count>0)
			{
				var first=_accepted[0];
				if(stamp.SceneGeneration!=first.SceneGeneration||stamp.Epoch!=first.Epoch){_finished=true;Write("Failed","Scene/epoch replaced during the fixed sampling interval");return;}
				// Read the actual native clock. Never turn managed update count or
				// wall time into provider ticks; skip early publications entirely.
				ulong offset=_accepted.Count==1?900UL:1800UL;
				if(stamp.Tick<_firstTick||stamp.Tick-_firstTick<offset)return;
			}
			var rows=new List<SampleRow>();var problems=new List<string>();
			foreach(var p in _points.RootElement.GetProperty("points").EnumerateArray())
			{
				string name=p.GetProperty("id").GetString()!;var authoredPosition=p.GetProperty("position");var xyz=authoredPosition.GetProperty("offsetMetres");var cell=authoredPosition.GetProperty("cell");
				var position=new WorldPosition(new WorldCell(long.Parse(cell.GetProperty("x").GetString()!,CultureInfo.InvariantCulture),long.Parse(cell.GetProperty("y").GetString()!,CultureInfo.InvariantCulture),long.Parse(cell.GetProperty("z").GetString()!,CultureInfo.InvariantCulture)),xyz[0].GetDouble(),xyz[1].GetDouble(),xyz[2].GetDouble());
				WaterSample s=Water.Sample(position,in stamp,p.GetProperty("domain").GetString()=="Volume"?WaterSampleDomain.Volume:WaterSampleDomain.Surface);
				bool expectedWet=p.GetProperty("authoredExpectedWet").GetBoolean();bool valid=s.Status==WaterStatus.Success&&Equal(s.Publication,stamp)&&s.IsWet==expectedWet;
				bool surfaceFinite=false;
				if(s.IsWet)
				{
					double depth=4.0; // Both original SamplingWater scenes author the same 4m finite depth.
					double norm=s.Normal.X*s.Normal.X+s.Normal.Y*s.Normal.Y+s.Normal.Z*s.Normal.Z;
					valid &= Id(s.Body.ObjectId)=="e3000000000000000000000000000001"&&s.Body.SceneGeneration==stamp.SceneGeneration&&s.Body.ObjectGeneration!=0&&s.Body.ComponentGeneration!=0&&s.Body.AuthoredRevision!=0&&s.Body.TransformRevision!=0
						&&double.IsFinite(s.BottomDepthMetres)&&Math.Abs(s.BottomDepthMetres-depth)<=1e-6&&Finite(s.Normal)&&Math.Abs(norm-1)<=1e-6&&Finite(s.SurfaceVelocityMetresPerSecond)&&Finite(s.MeanCurrentMetresPerSecond)
						&&double.IsFinite(s.SurfacePosition.OffsetX)&&double.IsFinite(s.SurfacePosition.OffsetY)&&double.IsFinite(s.SurfacePosition.OffsetZ);
					// Invalid nonfinite native data remains an explicit failure. Do not
					// feed NaN to JSON or accidentally label missing values as zero.
					surfaceFinite=Finite(s.Normal)&&Finite(s.SurfaceVelocityMetresPerSecond)&&Finite(s.MeanCurrentMetresPerSecond)&&double.IsFinite(s.BottomDepthMetres)&&double.IsFinite(s.SurfacePosition.OffsetX)&&double.IsFinite(s.SurfacePosition.OffsetY)&&double.IsFinite(s.SurfacePosition.OffsetZ);
				}
				if(!valid)problems.Add(name);
				rows.Add(new SampleRow{Id=name,Requested=position,Sample=s,ExpectedWet=expectedWet,Agrees=valid,SurfaceFinite=surfaceFinite});
			}
			bool coherent=problems.Count==0;
			if(coherent&&_accepted.Count>0){var previous=_accepted[^1];coherent=stamp.SceneGeneration==previous.SceneGeneration&&stamp.Epoch==previous.Epoch&&stamp.Tick>previous.Tick&&stamp.Seconds>previous.Seconds;}
			_attempts.Add(new Cohort{ReadStatus=read,Publication=stamp,Coherent=coherent,Problems=problems,Rows=rows});
			if(coherent){if(_accepted.Count==0)_firstTick=stamp.Tick;_accepted.Add(stamp);}
			if(_accepted.Count==3)_finished=true;
			if(_finished) Write("Collected","");
		}
		catch(Exception e){_finished=true;Write("Failed",e.Message);}
	}
	private void Write(string status,string detail)
	{
		if(_terminalPublished||_root.Length==0||!Directory.Exists(_root))return;
		if(status!="Collected"&&status!="Failed"&&status!="Unverified") throw new InvalidOperationException("Only terminal checkpoints are publishable");

		// Readers cannot observe this boot's destination before rename. It is
		// never replaced afterward, so a Windows reader without FileShare.Delete
		// cannot break later cohort collection or turn it into a failure.
		string target=Path.Combine(_root,"water-interaction-sampling-"+_boot+".json");
		PublishTerminalCheckpoint(target,SerializeCheckpoint(status,detail));
		_terminalPublished=true;
	}
	// Explicit typed writing is valid when NativeAOT disables reflection JSON.
	// The shape matches the original checkpoint; no native query is performed.
	private string SerializeCheckpoint(string status,string detail)
	{
		using var bytes=new MemoryStream();
		using(var w=new Utf8JsonWriter(bytes,new JsonWriterOptions{Indented=true}))
		{
			w.WriteStartObject();w.WriteNumber("schemaVersion",1);w.WriteString("fixtureId","water-interaction-native-sampling-v1");w.WriteString("runNonce",_nonce);w.WriteString("bootId",_boot);w.WriteString("hostType",_host);w.WriteString("scenario",_scenario);w.WriteString("checkpointPolicy","CreateOnceTerminal");w.WriteString("status",status);w.WriteString("detail",detail);w.WriteString("pointsSha256",_pointsHash);w.WriteNumber("abiVersion",Water.AbiVersionConstant);w.WriteNumber("nativeAbiVersion",_nativeAbi);w.WriteNumber("acceptedCohorts",_accepted.Count);
			w.WriteStartArray("attempts");
			foreach(var a in _attempts)
			{
				w.WriteStartObject();w.WriteString("readStatus",a.ReadStatus.ToString());w.WritePropertyName("publication");WriteStamp(w,a.Publication);w.WriteBoolean("coherent",a.Coherent);w.WriteStartArray("problems");foreach(string problem in a.Problems)w.WriteStringValue(problem);w.WriteEndArray();w.WriteStartArray("rows");
				foreach(var r in a.Rows)
				{
					var s=r.Sample;w.WriteStartObject();w.WriteString("id",r.Id);w.WritePropertyName("requested");WritePosition(w,r.Requested);w.WriteString("domain",s.Domain.ToString());w.WriteString("status",s.Status.ToString());w.WriteBoolean("wet",s.IsWet);w.WritePropertyName("publication");WriteStamp(w,s.Publication);w.WriteNumber("geometryReason",s.GeometryReason);w.WriteNumber("disturbanceReason",s.DisturbanceReason);w.WriteNumber("worldCoordinateError",s.WorldCoordinateError);w.WriteBoolean("expectedWet",r.ExpectedWet);w.WriteBoolean("agrees",r.Agrees);w.WritePropertyName("surface");
					if(!s.IsWet||!r.SurfaceFinite)w.WriteNullValue();else
					{
						w.WriteStartObject();w.WriteString("bodyId",Id(s.Body.ObjectId));WriteU(w,"sceneGeneration",s.Body.SceneGeneration);WriteU(w,"objectGeneration",s.Body.ObjectGeneration);WriteU(w,"componentGeneration",s.Body.ComponentGeneration);WriteU(w,"authoredRevision",s.Body.AuthoredRevision);WriteU(w,"transformRevision",s.Body.TransformRevision);w.WritePropertyName("surfacePosition");WritePosition(w,s.SurfacePosition);w.WritePropertyName("normal");WriteVector(w,s.Normal);w.WritePropertyName("surfaceVelocityMetresPerSecond");WriteVector(w,s.SurfaceVelocityMetresPerSecond);w.WritePropertyName("meanCurrentMetresPerSecond");WriteVector(w,s.MeanCurrentMetresPerSecond);w.WriteNumber("bottomDepthMetres",s.BottomDepthMetres);w.WriteEndObject();
					}
					w.WriteEndObject();
				}
				w.WriteEndArray();w.WriteEndObject();
			}
			w.WriteEndArray();w.WriteString("managedQueryGrade",_accepted.Count==3?"ObservedCopiedNativeQueries":"Unverified");w.WriteString("providerClockGrade",_accepted.Count==3?"ObservedNative1800TickSpan":"Unverified");w.WriteString("typedDepthResourceGrade","Unverified");w.WriteString("nativeOutputGrade","Unverified");w.WriteString("scope","Managed calls only. Native rendered frame/fence/readback and independent visible-height/normal comparison require separate exact proof.");w.WriteEndObject();w.Flush();
		}
		return System.Text.Encoding.UTF8.GetString(bytes.ToArray());
	}
	private static void WriteU(Utf8JsonWriter w,string key,ulong value)=>w.WriteString(key,value.ToString(CultureInfo.InvariantCulture));
	private static void WriteStamp(Utf8JsonWriter w,WaterPublicationStamp s){w.WriteStartObject();WriteU(w,"sceneGeneration",s.SceneGeneration);WriteU(w,"publicationRevision",s.PublicationRevision);WriteU(w,"epoch",s.Epoch);WriteU(w,"tick",s.Tick);if(double.IsFinite(s.Seconds))w.WriteNumber("seconds",s.Seconds);else w.WriteNull("seconds");w.WriteEndObject();}
	private static void WritePosition(Utf8JsonWriter w,WorldPosition p){w.WriteStartObject();w.WriteStartArray("cell");w.WriteStringValue(p.Cell.X.ToString(CultureInfo.InvariantCulture));w.WriteStringValue(p.Cell.Y.ToString(CultureInfo.InvariantCulture));w.WriteStringValue(p.Cell.Z.ToString(CultureInfo.InvariantCulture));w.WriteEndArray();w.WriteStartArray("offsetMetres");w.WriteNumberValue(p.OffsetX);w.WriteNumberValue(p.OffsetY);w.WriteNumberValue(p.OffsetZ);w.WriteEndArray();w.WriteEndObject();}
	private static void WriteVector(Utf8JsonWriter w,WaterVector3d v){w.WriteStartArray();w.WriteNumberValue(v.X);w.WriteNumberValue(v.Y);w.WriteNumberValue(v.Z);w.WriteEndArray();}
	private static void PublishTerminalCheckpoint(string target,string json)
	{
		string temporary=target+".pending-"+Guid.NewGuid().ToString("N");
		try
		{
			using(var file=new FileStream(temporary,FileMode.CreateNew,FileAccess.Write,FileShare.None))
			{
				byte[] bytes=System.Text.Encoding.UTF8.GetBytes(json);
				file.Write(bytes);file.Flush(true);
			}
			// Fail on an unexpected duplicate instead of overwriting evidence.
			File.Move(temporary,target,false);
		}
		finally { if(File.Exists(temporary)) File.Delete(temporary); }
	}
}
