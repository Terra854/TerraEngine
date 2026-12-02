using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;
using TerraEngine;

// Optional copied-fixture controller. Position writes use the ordinary deferred
// Transform transaction; these readbacks never claim that a GPU consumed them.
public sealed partial class WaterPourCameraReplayFixture : Script
{
	private readonly string _boot = Guid.NewGuid().ToString("N");
	private readonly Stopwatch _deadline = new();
	private string _root = "", _nonce = "", _host = "", _hash = "", _cameraId = "";
	private Camera? _camera;
	private WorldPosition _origin;
	private ulong _start, _end, _scene, _epoch, _lastTick;
	private uint _hold;
	private double _displacement;
	private bool _managedSchedule;
	private ulong _observationSequence, _motionSequence;
	private bool _ready, _done, _hasTick;
	private GraphicsSettingsTarget? _target;

	public override void OnStart()
	{
		string path = Environment.GetEnvironmentVariable("TERRAENGINE_WATER_POUR_CAMERA_PLAN") ?? "";
		if (path.Length == 0) return; // Existing fixed-camera mode has no work.
		try
		{
			_root = Environment.GetEnvironmentVariable("TERRAENGINE_WATER_POUR_CONTROL_ROOT") ?? "";
			_nonce = Environment.GetEnvironmentVariable("TERRAENGINE_WATER_POUR_CONTROL_RUN_NONCE") ?? "";
			_host = Environment.GetEnvironmentVariable("TERRAENGINE_WATER_POUR_CONTROL_HOST_TYPE") ?? "";
			Need(Path.IsPathFullyQualified(path) && Path.IsPathFullyQualified(_root) && Directory.Exists(_root)
				&& Guid.TryParseExact(_nonce, "N", out _) && _host is "EditorGameView" or "ExportedRuntime", "Explicit owned Pour identity required");
			_root = Path.Combine(_root, "PourCamera"); Directory.CreateDirectory(_root); _ready = true;
			byte[] bytes = File.ReadAllBytes(path); Need(bytes.Length <= 16384, "Camera plan exceeds bound");
			_hash = Convert.ToHexString(SHA256.HashData(bytes)).ToLowerInvariant();
			Need(_hash == Environment.GetEnvironmentVariable("TERRAENGINE_WATER_POUR_CAMERA_PLAN_SHA256"), "Camera plan bytes differ from pinned input");
			using var doc = JsonDocument.Parse(bytes); var r = doc.RootElement;
			Need(r.GetProperty("schemaVersion").GetInt32() == 1 && r.GetProperty("fixtureId").GetString() == "water-pour-camera-replay-input-v1", "Unknown camera plan");
			_cameraId = r.GetProperty("cameraId").GetString()!;
			_start = ulong.Parse(r.GetProperty("startWaterTick").GetString()!, CultureInfo.InvariantCulture);
			_end = ulong.Parse(r.GetProperty("endWaterTick").GetString()!, CultureInfo.InvariantCulture);
			string schedule = r.GetProperty("schedule").GetString()!;
			Need(schedule is "WaterTick" or "ManagedPoseObservation", "Unknown camera schedule"); _managedSchedule = schedule == "ManagedPoseObservation";
			_hold = r.GetProperty("holdWaterTicks").GetUInt32(); _displacement = r.GetProperty("displacementMetres").GetDouble();
			Need(_start >= 1 && _end > _start && _end - _start <= 4096 && _hold is >= 2 and <= 64
				&& double.IsFinite(_displacement) && _displacement is > 0 and <= .25, "Unbounded camera route");
			var p = r.GetProperty("originOffsetMetres"); Need(p.GetArrayLength() == 3, "Camera origin requires XYZ");
			_origin = new WorldPosition(new WorldCell(0, 0, 0), p[0].GetDouble(), p[1].GetDouble(), p[2].GetDouble());
			Need(double.IsFinite(_origin.OffsetX) && double.IsFinite(_origin.OffsetY) && double.IsFinite(_origin.OffsetZ), "Nonfinite camera origin");
			_camera = Object.GetComponent<Camera>(); Need(_camera is not null, "Controller must be attached to authored camera");
			Need(SamePosition(Object.Transform.Pose.Position, _origin), "Actual authored camera origin differs");
			_deadline.Start();
		}
		catch (Exception error) { Finish("Failed", error.Message); }
	}

	// The three exact poses repeat in active and settled windows. A skipped
	// provider tick is never filled in with an invented camera observation.
	private static int PoseIndex(ulong tick, ulong start, uint hold) => tick < start ? 0 : (int)(((tick - start) / hold) % 3);
	private WorldPosition CameraPosition(int index)
	{
		var position = _origin;
		position.OffsetX += index == 1 ? _displacement : index == 2 ? -_displacement : 0;
		return position;
	}

	public override void OnUpdate()
	{
		if (!_ready || _done || _camera is null) return;
		try
		{
			if (_deadline.Elapsed.TotalSeconds > 120) { Finish("Unverified", "Camera route deadline"); return; }
			if (Water.ReadPublication(out var water) != WaterStatus.Success || !water.IsValid) return;
			var settings = Graphics.ReadSettings(Graphics.ForCamera(_camera)).Snapshot;
			if (settings is null || !settings.Target.HasView || settings.PublishedFrameId == 0
				|| (_host == "EditorGameView" && settings.Lifecycle.PlaySessionGeneration == 0)) return;
			Need(settings.Target.CameraId == _cameraId, "Different authored camera");
			if (_scene != 0) Need(_scene == water.SceneGeneration && _epoch == water.Epoch && SameTarget(_target!.Value, settings.Target), "Water/camera lifetime changed");
			else { _scene = water.SceneGeneration; _epoch = water.Epoch; _target = settings.Target; }
			if (water.Tick > _end) { Finish("ObservedManagedCopies", "Route ended; native consumption remains independent"); return; }
			bool moving = water.Tick >= _start;
			int index = _managedSchedule && moving ? (int)(_motionSequence % 3) : PoseIndex(water.Tick, _start, _hold);
			var desired = CameraPosition(index);
			var pose = Object.Transform.Pose;
			if (!SamePosition(pose.Position, desired)) { Object.Transform.Position = desired; return; }
			if ((!_managedSchedule || !moving) && _hasTick && water.Tick <= _lastTick) return;
			Need(_observationSequence < 8192, "Camera observation bound exceeded");
			var afterPose = Object.Transform.Pose; var afterSettings = Graphics.ReadSettings(Graphics.ForCamera(_camera)).Snapshot;
			if (Water.ReadPublication(out var afterWater) != WaterStatus.Success || !SameWater(water, afterWater)
				|| afterPose.TransformRevision != pose.TransformRevision || afterPose.CoordinateFrameRevision != pose.CoordinateFrameRevision
				|| !SamePosition(afterPose.Position, desired) || afterSettings is null || !SameTarget(settings.Target, afterSettings.Target)
				|| settings.Revision != afterSettings.Revision || settings.PublishedFrameId != afterSettings.PublishedFrameId) return;
			Publish("observation-" + _observationSequence, "ObservedManagedCopies", "", w => {
				w.WriteString("schedule", _managedSchedule ? "ManagedPoseObservation" : "WaterTick"); U(w, "observationSequence", _observationSequence); U(w, "motionSequence", _motionSequence);
				w.WriteNumber("poseIndex", index); U(w, "waterSceneGeneration", water.SceneGeneration); U(w, "waterEpoch", water.Epoch);
				U(w, "waterTick", water.Tick); U(w, "waterRevision", water.PublicationRevision); w.WriteNumber("waterSeconds", water.Seconds);
				w.WriteStartArray("cameraOffsetMetres"); w.WriteNumberValue(pose.Position.OffsetX); w.WriteNumberValue(pose.Position.OffsetY); w.WriteNumberValue(pose.Position.OffsetZ); w.WriteEndArray();
				U(w, "transformRevision", pose.TransformRevision); U(w, "coordinateFrameRevision", pose.CoordinateFrameRevision);
				w.WriteString("cameraId", settings.Target.CameraId); U(w, "cameraSceneGeneration", settings.Target.SceneGeneration);
				U(w, "objectGeneration", settings.Target.ObjectLifetimeGeneration); U(w, "componentGeneration", settings.Target.ComponentGeneration);
				U(w, "bindingGeneration", settings.Target.BindingGeneration); U(w, "viewLifetime", settings.Target.ViewLifetimeGeneration);
				w.WriteNumber("viewType", settings.Target.ViewType); w.WriteNumber("outputKind", settings.Target.OutputKind); w.WriteNumber("outputId", settings.Target.OutputId);
				U(w, "settingsRevision", settings.Revision); U(w, "settingsFrame", settings.PublishedFrameId);
				U(w, "project", settings.Lifecycle.ProjectGeneration); U(w, "play", settings.Lifecycle.PlaySessionGeneration);
				U(w, "renderer", settings.Lifecycle.RendererSessionGeneration); U(w, "backend", settings.Lifecycle.BackendResourceGeneration);
				w.WriteNumber("samples", settings.SampleCount); w.WriteStartArray("internalExtent"); w.WriteNumberValue(settings.InternalWidth); w.WriteNumberValue(settings.InternalHeight); w.WriteEndArray();
				w.WriteStartArray("outputExtent"); w.WriteNumberValue(settings.OutputWidth); w.WriteNumberValue(settings.OutputHeight); w.WriteEndArray();
				w.WriteNull("nativeConsumedFrame"); w.WriteNull("gpuCompletion");
			}); _lastTick = water.Tick; _hasTick = true; _observationSequence++;
			if (_managedSchedule && moving && water.Tick < _end)
			{
				// Queue the next deferred pose after archiving the one just
				// observed. Waiting for another callback can repeat the same
				// position in adjacent renders. Native receipts still decide
				// which committed camera each accepted frame actually used.
				_motionSequence++;
				Object.Transform.Position = CameraPosition((int)(_motionSequence % 3));
			}
		}
		catch (Exception error) { Finish("Failed", error.Message); }
	}
	private void Finish(string status, string detail)
	{
		_done = true;
		if (_ready) try { Publish("terminal", status, detail, null); } catch (IOException) { } catch (UnauthorizedAccessException) { }
	}
	private void Publish(string suffix, string status, string detail, Action<Utf8JsonWriter>? fields)
	{
		using var bytes = new MemoryStream();
		using (var w = new Utf8JsonWriter(bytes)) {
			w.WriteStartObject(); w.WriteNumber("schemaVersion", 1); w.WriteString("fixtureId", "water-pour-camera-replay-managed-v1");
			w.WriteString("runNonce", _nonce); w.WriteString("bootId", _boot); w.WriteString("hostType", _host); w.WriteString("inputSha256", _hash);
			w.WriteString("status", status); w.WriteString("detail", detail); w.WriteString("proofScope", "CopiedManagedOwners"); fields?.Invoke(w); w.WriteEndObject();
		}
		string path = Path.Combine(_root, $"water-pour-camera-{_boot}-{suffix}.json"), temporary = path + ".tmp";
		using (var stream = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.Read)) { stream.Write(bytes.ToArray()); stream.Flush(true); }
		File.Move(temporary, path, false); // No reader can race a checkpoint overwrite.
	}
	private static void Need(bool ok, string why) { if (!ok) throw new InvalidOperationException(why); }
	private static bool SamePosition(WorldPosition a, WorldPosition b) => a.Cell.X == b.Cell.X && a.Cell.Y == b.Cell.Y && a.Cell.Z == b.Cell.Z && a.OffsetX == b.OffsetX && a.OffsetY == b.OffsetY && a.OffsetZ == b.OffsetZ;
	private static bool SameWater(WaterPublicationStamp a, WaterPublicationStamp b) => a.SceneGeneration == b.SceneGeneration && a.PublicationRevision == b.PublicationRevision && a.Epoch == b.Epoch && a.Tick == b.Tick && a.Seconds == b.Seconds;
	private static bool SameTarget(GraphicsSettingsTarget a, GraphicsSettingsTarget b) => a.CameraId == b.CameraId && a.SceneGeneration == b.SceneGeneration && a.ObjectLifetimeGeneration == b.ObjectLifetimeGeneration && a.ComponentGeneration == b.ComponentGeneration && a.BindingGeneration == b.BindingGeneration && a.HasView == b.HasView && a.ViewType == b.ViewType && a.OutputKind == b.OutputKind && a.OutputId == b.OutputId && a.ViewLifetimeGeneration == b.ViewLifetimeGeneration;
	private static void U(Utf8JsonWriter w, string name, ulong value) => w.WriteString(name, value.ToString(CultureInfo.InvariantCulture));
}
