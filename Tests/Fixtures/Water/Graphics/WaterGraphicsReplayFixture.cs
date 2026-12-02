using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text.Json;
using TerraEngine;

// Independent opt-in recorder; the pinned graphics matrix is unchanged.
// Copied camera/Water/graphics observations do not prove GPU consumption.
public sealed partial class WaterGraphicsReplayFixture : Script
{
	private sealed record Step(string Id, double X, double Y, double Z);
	private string _root = "", _nonce = "", _host = "", _inputHash = "";
	private readonly string _boot = Guid.NewGuid().ToString("N");
	private readonly Stopwatch _clock = new();
	private readonly List<JsonElement> _rows = new();
	private Step[] _steps = Array.Empty<Step>();
	private TerraEngine.Object? _cameraObject;
	private Camera? _camera;
	private WorldPose _origin;
	private WorldPosition _samplePoint;
	private int _index;
	private bool _queued, _awaitAdvance, _finished, _validRoot;
	private ulong _lastTick, _epoch, _scene;
	public override void OnStart()
	{
		_root = Environment.GetEnvironmentVariable("TERRAENGINE_WATER_GRAPHICS_REPLAY_ROOT") ?? "";
		if (_root.Length == 0) return;
		try
		{
			_nonce = Environment.GetEnvironmentVariable("TERRAENGINE_WATER_GRAPHICS_REPLAY_RUN_NONCE") ?? "";
			_host = Environment.GetEnvironmentVariable("TERRAENGINE_WATER_GRAPHICS_REPLAY_HOST_TYPE") ?? "";
			Need(Path.IsPathFullyQualified(_root) && Directory.Exists(_root) && Guid.TryParseExact(_nonce, "N", out _), "Explicit existing replay root/nonce required");
			Need(_host is "EditorGameView" or "ExportedRuntime", "Unknown replay host");
			_validRoot = true;
			byte[] input = File.ReadAllBytes(Path.Combine(_root, "water-graphics-replay-input.json"));
			Need(input.Length <= 65536, "Replay input exceeds bound");
			_inputHash = Convert.ToHexString(SHA256.HashData(input)).ToLowerInvariant();
			using var doc = JsonDocument.Parse(input); var r = doc.RootElement;
			Need(r.GetProperty("schemaVersion").GetInt32() == 1 && r.GetProperty("fixtureId").GetString() == "water-graphics-replay-input-v1", "Wrong replay input schema");
			_cameraObject = TerraEngine.Object.Find(r.GetProperty("cameraName").GetString()!);
			_camera = _cameraObject?.GetComponent<Camera>();
			Need(_cameraObject is not null && _camera is not null, "Named authored camera unavailable");
			_origin = _cameraObject!.Transform.Pose;
			var point = r.GetProperty("samplePointMetres"); Need(point.GetArrayLength() == 3, "Three sample coordinates required");
			_samplePoint = new(new WorldCell(0, 0, 0), Finite(point[0]), Finite(point[1]), Finite(point[2]));
			_steps = r.GetProperty("steps").EnumerateArray().Select(s => {
				string id = s.GetProperty("id").GetString()!; var d = s.GetProperty("cameraOffsetMetres");
				Need(id.Length is > 0 and <= 64 && id.All(c => char.IsAsciiLetterOrDigit(c) || c == '-') && d.GetArrayLength() == 3, "Unsafe replay step");
				return new Step(id, Offset(d[0]), Offset(d[1]), Offset(d[2]));
			}).ToArray();
			Need(_steps.Length is >= 2 and <= 128 && _steps.Select(s => s.Id).Distinct().Count() == _steps.Length, "Bounded unique replay steps required");
			_clock.Start(); Publish("ready", "Pending", "");
		}
		catch (Exception error) { Finish("Failed", error.Message); }
	}
	public override void OnUpdate()
	{
		if (_root.Length == 0 || _finished || _cameraObject is null || _camera is null) return;
		try
		{
			if (_clock.Elapsed.TotalSeconds > 180) { Finish("Unverified", "No exact copied observation/independent advance before bounded deadline"); return; }
			if (_awaitAdvance)
			{
				// The parent collector issues this only after its own exact native
				// readback. Presence authenticates an advance, never a GPU pass.
				string path = Path.Combine(_root, $"water-graphics-replay-advance-{_boot}-{_index}.json");
				if (!File.Exists(path)) return;
				using var f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
				using var input = JsonDocument.Parse(f); var a = input.RootElement;
				Need(a.GetProperty("runNonce").GetString() == _nonce && a.GetProperty("bootId").GetString() == _boot && a.GetProperty("stepIndex").GetInt32() == _index, "Advance identity mismatch");
				_awaitAdvance = false; _queued = false;
				if (++_index == _steps.Length) { Finish("Collected", "Managed copies only; native/quality evidence must be joined independently"); return; }
			}
			var step = _steps[_index]; var desired = _origin.Position;
			desired.OffsetX += step.X; desired.OffsetY += step.Y; desired.OffsetZ += step.Z;
			if (!_queued)
			{
				// A fixed step queues no mutation. Moving steps use the normal
				// canonical deferred transaction, then wait for the real readback.
				if (!SamePosition(_cameraObject.Transform.Pose.Position, desired)) _cameraObject.Transform.Position = desired;
				_queued = true; return;
			}
			var pose = _cameraObject.Transform.Pose; if (!SamePosition(pose.Position, desired)) return;
			var settings = Graphics.ReadSettings(Graphics.ForCamera(_camera)).Snapshot;
			if (settings is null || !settings.Target.HasView || settings.PublishedFrameId == 0) return;
			if (Water.ReadPublication(out var water) != WaterStatus.Success || !water.IsValid) return;
			if (_scene != 0) Need(_scene == water.SceneGeneration && _epoch == water.Epoch, "Scene/Water epoch changed during replay");
			if (_rows.Count != 0 && water.Tick <= _lastTick) return;
			var sample = Water.Sample(_samplePoint, in water, WaterSampleDomain.Surface);
			if (sample.Status != WaterStatus.Success || !SameWater(water, sample.Publication)) return;
			var afterPose = _cameraObject.Transform.Pose;
			var afterSettings = Graphics.ReadSettings(Graphics.ForCamera(_camera)).Snapshot;
			if (Water.ReadPublication(out var afterWater) != WaterStatus.Success || !SameWater(water, afterWater)
				|| afterPose.TransformRevision != pose.TransformRevision || afterPose.CoordinateFrameRevision != pose.CoordinateFrameRevision
				|| afterSettings is null || !SameTarget(afterSettings.Target, settings.Target) || afterSettings.Revision != settings.Revision
				|| afterSettings.PublishedFrameId != settings.PublishedFrameId || !SamePosition(afterPose.Position, pose.Position)) return;
			_scene = water.SceneGeneration; _epoch = water.Epoch; _lastTick = water.Tick;
			using var bytes = new MemoryStream();
			using (var w = new Utf8JsonWriter(bytes))
			{
				w.WriteStartObject(); w.WriteString("stepId", step.Id); w.WriteNumber("stepIndex", _index);
				w.WriteString("routeClass", step.X == 0 && step.Y == 0 && step.Z == 0 ? "Fixed" : "Moving");
				w.WritePropertyName("cameraPosition"); Position(w, pose.Position); U(w, "transformRevision", pose.TransformRevision); U(w, "coordinateFrameRevision", pose.CoordinateFrameRevision);
				w.WritePropertyName("graphics"); Settings(w, settings); w.WritePropertyName("water"); Stamp(w, water);
				w.WritePropertyName("samplePoint"); Position(w, _samplePoint); w.WriteBoolean("wet", sample.IsWet);
				if (sample.IsWet) { w.WriteString("bodyId", Body(sample.Body.ObjectId)); U(w, "bodyObjectGeneration", sample.Body.ObjectGeneration); U(w, "bodyComponentGeneration", sample.Body.ComponentGeneration); U(w, "bodyAuthoredRevision", sample.Body.AuthoredRevision); U(w, "bodyTransformRevision", sample.Body.TransformRevision); }
				w.WriteNull("nativeConsumedFrame"); w.WriteNull("gpuCompletion"); w.WriteEndObject();
			}
			using (var row = JsonDocument.Parse(bytes.ToArray())) _rows.Add(row.RootElement.Clone());
			Publish("step-" + _index, "ObservedManagedCopies", "Exact copied owners; no native rendering claim"); _awaitAdvance = true;
		}
		catch (Exception error) { Finish("Failed", error.Message); }
	}
	private void Finish(string status, string detail)
	{
		_finished = true;
		// I/O failure leaves the terminal artifact absent, never a fabricated pass.
		if (_validRoot) try { Publish("terminal", status, detail); } catch (IOException) { } catch (UnauthorizedAccessException) { }
	}
	private void Publish(string suffix, string status, string detail)
	{
		using var bytes = new MemoryStream();
		using (var w = new Utf8JsonWriter(bytes, new JsonWriterOptions { Indented = true }))
		{
			w.WriteStartObject(); w.WriteNumber("schemaVersion", 1); w.WriteString("fixtureId", "water-graphics-replay-managed-v1");
			w.WriteString("runNonce", _nonce); w.WriteString("bootId", _boot); w.WriteString("hostType", _host); w.WriteString("inputSha256", _inputHash);
			w.WriteString("proofScope", "CopiedManagedOwners"); w.WriteString("status", status); w.WriteString("detail", detail);
			w.WriteStartArray("observations"); foreach (var row in _rows) row.WriteTo(w); w.WriteEndArray(); w.WriteEndObject();
		}
		// A destination is created once; readers never race an overwrite.
		string path = Path.Combine(_root, $"water-graphics-replay-{_boot}-{suffix}.json"), temporary = path + ".tmp";
		using (var stream = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.Read)) { stream.Write(bytes.ToArray()); stream.Flush(true); }
		File.Move(temporary, path, false);
	}
	private static void Need(bool value, string why) { if (!value) throw new InvalidOperationException(why); }
	private static double Finite(JsonElement value) { double x = value.GetDouble(); Need(double.IsFinite(x), "Nonfinite coordinate"); return x; }
	private static double Offset(JsonElement value) { double x = Finite(value); Need(Math.Abs(x) <= 32, "Route offset exceeds original fixture bound"); return x; }
	private static bool SamePosition(WorldPosition a, WorldPosition b) => a.Cell.X == b.Cell.X && a.Cell.Y == b.Cell.Y && a.Cell.Z == b.Cell.Z && a.OffsetX == b.OffsetX && a.OffsetY == b.OffsetY && a.OffsetZ == b.OffsetZ;
	private static bool SameTarget(GraphicsSettingsTarget a, GraphicsSettingsTarget b) => a.CameraId == b.CameraId && a.SceneGeneration == b.SceneGeneration && a.ObjectLifetimeGeneration == b.ObjectLifetimeGeneration && a.ComponentGeneration == b.ComponentGeneration && a.BindingGeneration == b.BindingGeneration && a.HasView == b.HasView && a.ViewType == b.ViewType && a.OutputKind == b.OutputKind && a.OutputId == b.OutputId && a.ViewLifetimeGeneration == b.ViewLifetimeGeneration;
	private static bool SameWater(WaterPublicationStamp a, WaterPublicationStamp b) => a.SceneGeneration == b.SceneGeneration && a.PublicationRevision == b.PublicationRevision && a.Epoch == b.Epoch && a.Tick == b.Tick && a.Seconds == b.Seconds;
	private static void U(Utf8JsonWriter w, string key, ulong value) => w.WriteString(key, value.ToString(CultureInfo.InvariantCulture));
	private static void Position(Utf8JsonWriter w, WorldPosition p) { w.WriteStartObject(); w.WriteStartArray("cell"); w.WriteNumberValue(p.Cell.X); w.WriteNumberValue(p.Cell.Y); w.WriteNumberValue(p.Cell.Z); w.WriteEndArray(); w.WriteStartArray("offsetMetres"); w.WriteNumberValue(p.OffsetX); w.WriteNumberValue(p.OffsetY); w.WriteNumberValue(p.OffsetZ); w.WriteEndArray(); w.WriteEndObject(); }
	private static void Stamp(Utf8JsonWriter w, WaterPublicationStamp s) { w.WriteStartObject(); U(w, "sceneGeneration", s.SceneGeneration); U(w, "revision", s.PublicationRevision); U(w, "epoch", s.Epoch); U(w, "tick", s.Tick); w.WriteNumber("seconds", s.Seconds); w.WriteEndObject(); }
	private static string Body(WaterBodyId id) { Span<byte> bytes = stackalloc byte[16]; BitConverter.TryWriteBytes(bytes[..8], id.First); BitConverter.TryWriteBytes(bytes[8..], id.Second); return Convert.ToHexString(bytes).ToLowerInvariant(); }
	private static void Settings(Utf8JsonWriter w, GraphicsSettingsSnapshot s)
	{
		w.WriteStartObject(); U(w, "revision", s.Revision); U(w, "frameId", s.PublishedFrameId); U(w, "project", s.Lifecycle.ProjectGeneration); U(w, "play", s.Lifecycle.PlaySessionGeneration); U(w, "renderer", s.Lifecycle.RendererSessionGeneration); U(w, "backend", s.Lifecycle.BackendResourceGeneration);
		w.WriteString("cameraId", s.Target.CameraId); U(w, "sceneGeneration", s.Target.SceneGeneration); U(w, "bindingGeneration", s.Target.BindingGeneration); U(w, "componentGeneration", s.Target.ComponentGeneration); U(w, "objectLifetimeGeneration", s.Target.ObjectLifetimeGeneration); U(w, "viewLifetimeGeneration", s.Target.ViewLifetimeGeneration); w.WriteNumber("outputKind", s.Target.OutputKind); w.WriteNumber("outputId", s.Target.OutputId); w.WriteNumber("viewType", s.Target.ViewType);
		w.WriteStartArray("internalExtent"); w.WriteNumberValue(s.InternalWidth); w.WriteNumberValue(s.InternalHeight); w.WriteEndArray(); w.WriteStartArray("outputExtent"); w.WriteNumberValue(s.OutputWidth); w.WriteNumberValue(s.OutputHeight); w.WriteEndArray(); w.WriteNumber("samples", s.SampleCount);
		w.WriteStartArray("values"); foreach (var f in s.Values) { w.WriteStartObject(); w.WriteNumber("id", (uint)f.Id); switch (f.Value) { case bool b: w.WriteBoolean("value", b); break; case uint u: w.WriteNumber("value", u); break; case ulong u: U(w, "value", u); break; case float v: w.WriteNumber("value", v); break; case string text: w.WriteString("value", text); break; default: w.WriteNull("value"); break; } w.WriteEndObject(); } w.WriteEndArray(); w.WriteEndObject();
	}
}
