using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;
using TerraEngine;

// Optional disposable Play-mode controller. It asks for an actual zero time
// scale and waits for three exact copied stamps; it never pauses callbacks.
// Every query point is native-D32 reconstructed. No authored points enter here.
public sealed partial class WaterVisibleQueryFixture : Script
{
	private string _root="",_nonce="",_boot="";
	private float _oldScale;
	private bool _owned,_done,_restoring,_readyWritten;
	private string _terminalStatus="",_terminalDetail="";
	private readonly Stopwatch _restoreClock=new();
	private int _stable;
	private WaterPublicationStamp _held;
	private readonly Stopwatch _clock=new();
	private readonly System.Collections.Generic.HashSet<string> _processed=new();
	public override void OnStart()
	{
		_root=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_VISIBLE_QUERY_ROOT")??"";
		if(_root.Length==0)return;
		try
		{
			_nonce=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_VISIBLE_RUN_NONCE")??"";
			_boot=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_VISIBLE_BOOT_ID")??"";
			if(!Path.IsPathFullyQualified(_root)||!Directory.Exists(_root)||!Safe(_nonce)||!Safe(_boot))throw new InvalidOperationException("Missing explicit native query lane identity");
			for(var parent=new DirectoryInfo(_root);parent!=null;parent=parent.Parent)if((parent.Attributes&FileAttributes.ReparsePoint)!=0)throw new InvalidOperationException("Query root uses a reparse ancestor");
			if(File.Exists(Path.Combine(_root,"water-visible-query-result.json"))||File.Exists(Path.Combine(_root,"water-visible-query-terminal.json")))throw new InvalidOperationException("Use a fresh disposable query root");
			if(Water.AbiVersion!=Water.AbiVersionConstant)throw new InvalidOperationException("Actual native Water ABI mismatch");
			_oldScale=Time.Snapshot.TimeScale;Time.TimeScale=0;_owned=true;_clock.Start();
		}
		catch(Exception e){Finish("Failed",e.Message,null);}
	}
	private static bool Safe(string s)=>s.Length>0&&s.Length<=96&&System.Linq.Enumerable.All(s,c=>char.IsAsciiLetterOrDigit(c)||c=='-');
	private static byte[] Read(string path,int maximum)
	{
		if((File.GetAttributes(path)&FileAttributes.ReparsePoint)!=0)throw new InvalidOperationException("Query input uses reparse point");
		using var file=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete);
		if(file.Length<0||file.Length>maximum)throw new InvalidOperationException("Query input exceeds bound");
		var bytes=new byte[checked((int)file.Length)];file.ReadExactly(bytes);return bytes;
	}
	private static string Hash(byte[] bytes)=>Convert.ToHexString(SHA256.HashData(bytes)).ToLowerInvariant();
	private static ulong U(JsonElement v)=>ulong.Parse(v.GetString()!,CultureInfo.InvariantCulture);
	private static bool Same(WaterPublicationStamp a,WaterPublicationStamp b)=>a.SceneGeneration==b.SceneGeneration&&a.PublicationRevision==b.PublicationRevision&&a.Epoch==b.Epoch&&a.Tick==b.Tick&&BitConverter.DoubleToUInt64Bits(a.Seconds)==BitConverter.DoubleToUInt64Bits(b.Seconds);
	private static WaterPublicationStamp Stamp(JsonElement j)=>new(){SceneGeneration=U(j.GetProperty("sceneGeneration")),PublicationRevision=U(j.GetProperty("publicationRevision")),Epoch=U(j.GetProperty("epoch")),Tick=U(j.GetProperty("tick")),Seconds=BitConverter.UInt64BitsToDouble(U(j.GetProperty("secondsBits")))};
	private static WorldPosition Position(JsonElement j)
	{
		var c=j.GetProperty("cell");var p=j.GetProperty("offsetMetres");
		return new(new(long.Parse(c[0].GetString()!,CultureInfo.InvariantCulture),long.Parse(c[1].GetString()!,CultureInfo.InvariantCulture),long.Parse(c[2].GetString()!,CultureInfo.InvariantCulture)),p[0].GetDouble(),p[1].GetDouble(),p[2].GetDouble());
	}
	private void Write(string name,Action<Utf8JsonWriter> content)
	{
		// The native reader sees one complete generation. Runtime artifacts only.
		using var memory=new MemoryStream();using(var w=new Utf8JsonWriter(memory)){content(w);}
		var temp=Path.Combine(_root,name+"."+Guid.NewGuid().ToString("N")+".tmp");File.WriteAllBytes(temp,memory.ToArray());File.Move(temp,Path.Combine(_root,name));
	}
	private static void WriteStamp(Utf8JsonWriter w,WaterPublicationStamp p)
	{
		w.WriteStartObject();w.WriteString("sceneGeneration",p.SceneGeneration.ToString(CultureInfo.InvariantCulture));w.WriteString("publicationRevision",p.PublicationRevision.ToString(CultureInfo.InvariantCulture));w.WriteString("epoch",p.Epoch.ToString(CultureInfo.InvariantCulture));w.WriteString("tick",p.Tick.ToString(CultureInfo.InvariantCulture));w.WriteString("secondsBits",BitConverter.DoubleToUInt64Bits(p.Seconds).ToString(CultureInfo.InvariantCulture));w.WriteEndObject();
	}
	private static void World(Utf8JsonWriter w,WorldPosition p)
	{
		w.WriteStartObject();w.WriteStartArray("cell");w.WriteStringValue(p.Cell.X.ToString(CultureInfo.InvariantCulture));w.WriteStringValue(p.Cell.Y.ToString(CultureInfo.InvariantCulture));w.WriteStringValue(p.Cell.Z.ToString(CultureInfo.InvariantCulture));w.WriteEndArray();w.WriteStartArray("offsetMetres");w.WriteNumberValue(p.OffsetX);w.WriteNumberValue(p.OffsetY);w.WriteNumberValue(p.OffsetZ);w.WriteEndArray();w.WriteEndObject();
	}
	private void Header(Utf8JsonWriter w,string status)
	{w.WriteStartObject();w.WriteNumber("schemaVersion",1);w.WriteString("fixtureId","water-visible-query-v1");w.WriteString("runNonce",_nonce);w.WriteString("bootId",_boot);w.WriteString("status",status);w.WriteNumber("actualTimeScale",Time.Snapshot.TimeScale);}
	public override void OnUpdate()
	{
		if(!_owned||_done)return;
		try
		{
			if(_restoring)
			{
				bool restored=Time.Snapshot.TimeScale==_oldScale;
				if(restored||_restoreClock.Elapsed.TotalSeconds>5)
				{Write("water-visible-query-terminal.json",w=>{Header(w,restored?_terminalStatus:"Failed");w.WriteString("detail",_terminalDetail);w.WriteBoolean("restorationVerified",restored);w.WriteNumber("originalTimeScale",_oldScale);w.WriteEndObject();});_done=true;if(restored)_owned=false;}
				return;
			}
			if(_clock.Elapsed.TotalSeconds>120)throw new TimeoutException("Bounded native-depth query lane timed out");
			if(Time.Snapshot.TimeScale!=0){_stable=0;return;}
			if(Water.ReadPublication(out var now)!=WaterStatus.Success||!now.IsValid){_stable=0;return;}
			// An armed native cohort belongs to one immutable root. Publish the
			// readiness file once so Windows readers can keep it open safely.
			if (_readyWritten && !Same(_held, now)) throw new InvalidOperationException("Held Water publication changed after readiness");
			_stable=Same(_held,now)?_stable+1:1;_held=now;if(_stable<3)return;
			if (!_readyWritten)
			{
				Write("water-visible-query-ready.json",w=>{Header(w,"Ready");w.WriteNumber("stableObservations",_stable);w.WritePropertyName("waterStamp");WriteStamp(w,_held);w.WriteEndObject();});
				_readyWritten = true;
			}
			var path=Path.Combine(_root,"water-visible-query-request.json");if(!File.Exists(path))return;
			var bytes=Read(path,16*1024);if(bytes.Length>16*1024)throw new InvalidOperationException("Oversized query request");
			using var request=JsonDocument.Parse(bytes);var req=request.RootElement;
			if(req.GetProperty("schemaVersion").GetInt32()!=1||req.GetProperty("runNonce").GetString()!=_nonce||req.GetProperty("bootId").GetString()!=_boot)throw new InvalidOperationException("Foreign native query request");
			var cohort=req.GetProperty("cohortId").GetString()!;if(_processed.Contains(cohort))return;if(!Safe(cohort))throw new InvalidOperationException("Invalid native cohort name");
			var native=Read(Path.Combine(_root,"water-visible-"+cohort,"completed.json"),1024*1024);if(native.Length>1024*1024||Hash(native)!=req.GetProperty("nativeManifestSha256").GetString())throw new InvalidOperationException("Native completion bytes differ from pinned request");
			using var document=JsonDocument.Parse(native);var j=document.RootElement;var scope=j.GetProperty("scope");
			if(j.GetProperty("fixtureId").GetString()!="water-visible-depth-normal-native-v1"||j.GetProperty("status").GetString()!="Completed"||scope.GetProperty("runNonce").GetString()!=_nonce||scope.GetProperty("bootId").GetString()!=_boot||scope.GetProperty("cohortId").GetString()!=cohort)throw new InvalidOperationException("Native completion belongs to another scope");
			var raw=Read(Path.Combine(_root,"water-visible-"+cohort,"records.bin"),64*96);if(raw.Length>64*96||Hash(raw)!=j.GetProperty("raw").GetProperty("sha256").GetString())throw new InvalidOperationException("Raw native records differ");
			var expected=Stamp(j.GetProperty("waterStamp"));if(!Same(expected,_held))throw new InvalidOperationException("Native cohort is stale; retain it and capture a new cohort");
			var records=j.GetProperty("records");if(records.GetArrayLength()==0||records.GetArrayLength()>64||raw.Length!=records.GetArrayLength()*96)throw new InvalidOperationException("Native cohort count differs");
			var samples=new WaterSample[records.GetArrayLength()];var queried=new bool[samples.Length];int index=0;
			foreach(var record in records.EnumerateArray())
			{
				if(record.GetProperty("correlated").GetBoolean()&&record.GetProperty("queryPosition").ValueKind!=JsonValueKind.Null)
				{samples[index]=Water.Sample(Position(record.GetProperty("queryPosition")),in expected);queried[index]=true;if(!Same(samples[index].Publication,expected))throw new InvalidOperationException("Whole query cohort raced native publication");}
				++index;
			}
			// Wet/dry margin queries are pinned to both native scope and exact plan
			// bytes. They cannot turn a missed GPU surface pixel into a parity pass.
			JsonElement domain=default;WaterSample[] domainSamples=Array.Empty<WaterSample>();
			if(req.TryGetProperty("domainPoints",out domain))
			{
				var planBytes=Read(Path.Combine(_root,"water-visible-domain-plan.json"),16*1024);
				var planHash=Hash(planBytes);
				if(planHash!=req.GetProperty("domainPlanSha256").GetString()||planHash!=scope.GetProperty("domainPlanSha256").GetString())throw new InvalidOperationException("Domain plan is not pinned by native scope");
				using var plan=JsonDocument.Parse(planBytes);
				if(!JsonElement.DeepEquals(domain,plan.RootElement.GetProperty("points"))||domain.GetArrayLength()!=scope.GetProperty("domainPointCount").GetInt32()||domain.GetArrayLength()>64)throw new InvalidOperationException("Domain plan points differ");
				domainSamples=new WaterSample[domain.GetArrayLength()];int di=0;
				foreach(var point in domain.EnumerateArray()){domainSamples[di]=Water.Sample(Position(point.GetProperty("position")),in expected);if(!Same(domainSamples[di].Publication,expected))throw new InvalidOperationException("Domain query raced actual Runtime root");++di;}
			}
			if(Water.ReadPublication(out var after)!=WaterStatus.Success||!Same(expected,after)||Time.Snapshot.TimeScale!=0)throw new InvalidOperationException("Publication changed during actual managed queries");
			if(File.Exists(Path.Combine(_root,"water-visible-query-"+cohort+".json")))throw new InvalidOperationException("Managed cohort artifact already exists");
			Write("water-visible-query-"+cohort+".json",w=>
			{
				Header(w,"Observed");w.WriteString("grading","Unverified");w.WriteString("nativeManifestSha256",Hash(native));w.WriteString("cohortId",cohort);w.WritePropertyName("waterStamp");WriteStamp(w,expected);w.WriteStartArray("records");int i=0;
				foreach(var record in records.EnumerateArray())
				{
					w.WriteStartObject();w.WritePropertyName("nativeRecord");record.WriteTo(w);w.WriteBoolean("queried",queried[i]);
					if(queried[i]){var sample=samples[i];w.WriteString("sampleStatus",sample.Status.ToString());w.WriteBoolean("wet",sample.IsWet);w.WritePropertyName("sampleStamp");WriteStamp(w,sample.Publication);if(sample.IsWet){w.WritePropertyName("surfacePosition");World(w,sample.SurfacePosition);w.WriteStartArray("normal");w.WriteNumberValue(sample.Normal.X);w.WriteNumberValue(sample.Normal.Y);w.WriteNumberValue(sample.Normal.Z);w.WriteEndArray();Span<byte> id=new byte[16];BitConverter.TryWriteBytes(id[..8],sample.Body.ObjectId.First);BitConverter.TryWriteBytes(id[8..],sample.Body.ObjectId.Second);var bodyHex=Convert.ToHexString(id).ToLowerInvariant();w.WriteString("bodyId",bodyHex);var expectedBody=scope.GetProperty("body");w.WriteBoolean("bodyMatchesNativeScope",bodyHex==expectedBody.GetProperty("objectId").GetString()&&sample.Body.SceneGeneration==U(expectedBody.GetProperty("sceneGeneration"))&&sample.Body.ObjectGeneration==U(expectedBody.GetProperty("objectGeneration"))&&sample.Body.ComponentGeneration==U(expectedBody.GetProperty("componentGeneration"))&&sample.Body.AuthoredRevision==U(expectedBody.GetProperty("authoredRevision"))&&sample.Body.TransformRevision==U(expectedBody.GetProperty("transformRevision")));w.WriteString("sceneGeneration",sample.Body.SceneGeneration.ToString(CultureInfo.InvariantCulture));w.WriteString("objectGeneration",sample.Body.ObjectGeneration.ToString(CultureInfo.InvariantCulture));w.WriteString("authoredRevision",sample.Body.AuthoredRevision.ToString(CultureInfo.InvariantCulture));w.WriteString("componentGeneration",sample.Body.ComponentGeneration.ToString(CultureInfo.InvariantCulture));w.WriteString("transformRevision",sample.Body.TransformRevision.ToString(CultureInfo.InvariantCulture));}}
					w.WriteEndObject();++i;
				}
				w.WriteEndArray();
				if(domainSamples.Length>0){w.WriteString("domainPlanSha256",req.GetProperty("domainPlanSha256").GetString());w.WriteStartArray("domainRecords");int di=0;foreach(var point in domain.EnumerateArray()){var sample=domainSamples[di++];w.WriteStartObject();w.WritePropertyName("planned");point.WriteTo(w);w.WriteString("sampleStatus",sample.Status.ToString());w.WriteBoolean("wet",sample.IsWet);if(sample.IsWet){Span<byte> domainBody=new byte[16];BitConverter.TryWriteBytes(domainBody[..8],sample.Body.ObjectId.First);BitConverter.TryWriteBytes(domainBody[8..],sample.Body.ObjectId.Second);w.WriteString("bodyId",Convert.ToHexString(domainBody).ToLowerInvariant());w.WriteString("componentGeneration",sample.Body.ComponentGeneration.ToString(CultureInfo.InvariantCulture));w.WriteString("objectGeneration",sample.Body.ObjectGeneration.ToString(CultureInfo.InvariantCulture));w.WriteString("authoredRevision",sample.Body.AuthoredRevision.ToString(CultureInfo.InvariantCulture));w.WriteString("transformRevision",sample.Body.TransformRevision.ToString(CultureInfo.InvariantCulture));}w.WritePropertyName("sampleStamp");WriteStamp(w,sample.Publication);w.WriteString("evidenceKind","ActualManagedSurfaceDomainQueryNotNativeDepthParity");w.WriteEndObject();}w.WriteEndArray();}
				w.WriteEndObject();
			});
			_processed.Add(cohort);
			if(!req.TryGetProperty("finalCohort",out var final)||final.GetBoolean())Finish("Observed","Exact current-root query cohort archived; no quality gate implied",null);
		}
		catch(Exception e){Finish("Failed",e.Message,null);}
	}
	private void Finish(string status,string detail,object? unused)
	{
		if(_restoring)return;
		_terminalStatus=status;_terminalDetail=detail;
		if(_owned){Time.TimeScale=_oldScale;_restoring=true;_restoreClock.Restart();return;}
		_done=true;
		if(_root.Length>0&&Directory.Exists(_root))Write("water-visible-query-terminal.json",w=>{Header(w,status);w.WriteString("detail",detail);w.WriteBoolean("restorationVerified",false);w.WriteEndObject();});
	}
	public override void OnDestroy(){if(_owned){Time.TimeScale=_oldScale;_owned=false;}}
}
