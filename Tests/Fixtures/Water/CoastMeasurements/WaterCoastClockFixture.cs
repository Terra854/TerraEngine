using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Text.Json;
using TerraEngine;

// Disposable test controller: advance the real engine clock, then hold its
// actual immutable Water root for original-pass GPU measurement. No requested
// timestamp is ever published as an observed simulation timestamp.
public sealed partial class WaterCoastClockFixture : Script
{
	private string _root="",_run="",_boot="";
	private float _oldScale;
	private ulong _request;
	private double _target;
	private bool _owned,_advancing,_ready,_finishing;
	private int _stable;
	private WaterPublicationStamp _last,_owner;
	private readonly Stopwatch _watch=new();
	public override void OnStart()
	{
		_root=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_COAST_CLOCK_ROOT")??"";
		if(_root.Length==0)return;
		try
		{
			_run=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_VISIBLE_RUN_NONCE")??"";_boot=Environment.GetEnvironmentVariable("TERRAENGINE_WATER_VISIBLE_BOOT_ID")??"";
			if(!Path.IsPathFullyQualified(_root)||!Directory.Exists(_root)||_run.Length==0||_boot.Length==0)throw new InvalidOperationException("Missing explicit Coast clock lane");
			for(var p=new DirectoryInfo(_root);p!=null;p=p.Parent)if((p.Attributes&FileAttributes.ReparsePoint)!=0)throw new InvalidOperationException("Coast clock lane has a reparse ancestor");
			if(Water.AbiVersion!=Water.AbiVersionConstant)throw new InvalidOperationException("Native Water ABI mismatch");
			_oldScale=Time.Snapshot.TimeScale;Time.TimeScale=0;_owned=true;_watch.Start();
		}
		catch(Exception e){Fail(e.Message);}
	}
	private static bool Same(WaterPublicationStamp a,WaterPublicationStamp b)=>a.SceneGeneration==b.SceneGeneration&&a.PublicationRevision==b.PublicationRevision&&a.Epoch==b.Epoch&&a.Tick==b.Tick&&BitConverter.DoubleToUInt64Bits(a.Seconds)==BitConverter.DoubleToUInt64Bits(b.Seconds);
	private void Write(string file,string status,string detail="")
	{
		using var bytes=new MemoryStream();using(var w=new Utf8JsonWriter(bytes))
		{
			w.WriteStartObject();w.WriteNumber("schemaVersion",1);w.WriteString("fixtureId","water-coast-clock-v1");w.WriteString("runNonce",_run);w.WriteString("bootId",_boot);w.WriteString("requestId",_request.ToString(CultureInfo.InvariantCulture));w.WriteString("status",status);w.WriteString("detail",detail);w.WriteNumber("actualTimeScale",Time.Snapshot.TimeScale);w.WriteNumber("requestedTargetSeconds",_target);w.WriteNumber("actualSeconds",_last.Seconds);w.WriteNumber("stableObservations",_stable);
			w.WriteStartObject("waterStamp");w.WriteString("sceneGeneration",_last.SceneGeneration.ToString(CultureInfo.InvariantCulture));w.WriteString("publicationRevision",_last.PublicationRevision.ToString(CultureInfo.InvariantCulture));w.WriteString("epoch",_last.Epoch.ToString(CultureInfo.InvariantCulture));w.WriteString("tick",_last.Tick.ToString(CultureInfo.InvariantCulture));w.WriteString("secondsBits",BitConverter.DoubleToUInt64Bits(_last.Seconds).ToString(CultureInfo.InvariantCulture));w.WriteEndObject();w.WriteEndObject();
		}
		var path=Path.Combine(_root,file);var temp=path+"."+Guid.NewGuid().ToString("N")+".tmp";
		File.WriteAllBytes(temp,bytes.ToArray());
		// Readers can briefly hold the previous receipt across an atomic replace on Windows.
		// Retry the same completed bytes while the fixture remains paused.
		for(int attempt=0;;++attempt)
		{
			try { File.Move(temp,path,true);return; }
			catch(Exception error) when(attempt<19&&(error is IOException||error is UnauthorizedAccessException))
			{
				System.Threading.Thread.Sleep(10);
			}
		}
	}
	private void Fail(string detail)
	{
		if(_owned)Time.TimeScale=_oldScale;
		_owned=false;if(_root.Length>0&&Directory.Exists(_root))Write("water-coast-clock-terminal.json","Failed",detail);
	}
	public override void OnUpdate()
	{
		if(!_owned)return;
		try
		{
			if(_watch.Elapsed.TotalSeconds>600)throw new InvalidOperationException("Coast clock collection watchdog elapsed");
			if(_finishing){if(Time.Snapshot.TimeScale==_oldScale){Write("water-coast-clock-terminal.json","Restored");_owned=false;}return;}
			if(Water.ReadPublication(out var current)!=WaterStatus.Success||!current.IsValid)return;
			var probe=Water.Sample(new WorldPosition(new(0,0,0),-8,1,0),in current);
			if(probe.Status!=WaterStatus.Success||!probe.IsWet||!Same(probe.Publication,current)){_stable=0;return;}
			if(_owner.Epoch==0)_owner=current;
			if(current.Epoch!=_owner.Epoch||current.SceneGeneration!=_owner.SceneGeneration)throw new InvalidOperationException("Water owner changed during Coast clock collection");
			if(_advancing)
			{
				_last=current;if(current.Seconds>=_target){Time.TimeScale=0;_advancing=false;_stable=0;}return;
			}
			if(Time.Snapshot.TimeScale!=0){_stable=0;return;}
			_stable=Same(current,_last)?_stable+1:0;_last=current;
			if(_stable>=3&&!_ready){Write("water-coast-clock-ready.json","Held");_ready=true;}
			if(!_ready)return;
			var path=Path.Combine(_root,"water-coast-clock-request.json");if(!File.Exists(path))return;
			using var input=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete);if(input.Length>4096)throw new InvalidOperationException("Coast clock request exceeds bound");using var j=JsonDocument.Parse(input);var r=j.RootElement;
			if(r.GetProperty("schemaVersion").GetInt32()!=1||r.GetProperty("runNonce").GetString()!=_run||r.GetProperty("bootId").GetString()!=_boot)throw new InvalidOperationException("Coast clock request belongs to another lane");
			var id=ulong.Parse(r.GetProperty("requestId").GetString()!,CultureInfo.InvariantCulture);if(id<=_request)return;_request=id;
			if(r.GetProperty("action").GetString()=="finish"){Time.TimeScale=_oldScale;_finishing=true;return;}
			if(r.GetProperty("action").GetString()!="advance")throw new InvalidOperationException("Unknown Coast clock action");
			_target=r.GetProperty("targetSeconds").GetDouble();if(!double.IsFinite(_target)||_target<=_last.Seconds||_target>90)throw new InvalidOperationException("Coast clock target must advance actual time within90seconds");
			_ready=false;_stable=0;_advancing=true;Time.TimeScale=1;
		}
		catch(Exception e){Fail(e.Message);}
	}
	public override void OnDestroy(){if(_owned)Time.TimeScale=_oldScale;_owned=false;}
}
