using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text.Json;
using TerraEngine;

// Separate settings/UI precedence campaign. It records real managed receipts;
// a native protected editor/runtime observer supplies independently identified
// CTA/read-model evidence. No native response means Unverified, never a UI pass.
public sealed partial class GameViewGraphicsPrecedenceFixture : Script
{
	private const GraphicsSettingId Aa = GraphicsSettingId.AntiAliasingMode;
	private sealed record Step(string Id, string Action, GraphicsSettingValue[] Values, string Target = "Game", bool Invalid = false, bool NeedsMissingCamera = false);
	private readonly List<JsonElement> _attempts = new();
	private readonly string _boot = Guid.NewGuid().ToString("N");
	private string _root = string.Empty, _nonce = string.Empty, _host = string.Empty, _phase = "Ready", _failure = string.Empty;
	private Step[] _steps = Array.Empty<Step>();
	private int _index, _stable;
	private ulong _command, _request, _beforeImageCommand;
	private long _entered;
	private bool _configured, _done, _cameraMissing;
	private GraphicsSettingsSnapshot? _startup, _before, _after;
	private GraphicsSettingsSnapshot? _startupCandidate;
	private int _startupStable;
	private long _startupStableSince;
	private GraphicsRequestReceipt? _receipt;
	private GraphicsSettingsTarget _requestTarget;
	private JsonElement? _lastNative;
	private (TerraEngine.Object Object, bool OriginalActive)[] _cameras = Array.Empty<(TerraEngine.Object, bool)>();
	private bool _cameraRequestedActive, _cameraMutationObserved;

	private static GraphicsSettingValue[] Values(params GraphicsSettingValue[] fields) => fields;
	private static Step[] EditorSteps() => new[] {
		new Step("authored-startup", "baselineObserve", Values()),
		new Step("preview-explicit-off", "previewPatch", Values(new GraphicsSettingValue(Aa, 0U))),
		new Step("managed-accepted-aa", "managed", Values(new GraphicsSettingValue(Aa, 1U))),
		new Step("preview-before-same-value", "previewPatch", Values(new GraphicsSettingValue(Aa, 0U))),
		new Step("managed-same-value", "managed", Values(new GraphicsSettingValue(Aa, 1U))),
		new Step("preview-before-rejection", "previewPatch", Values(new GraphicsSettingValue(Aa, 0U))),
		new Step("managed-invalid-rejected", "managed", Values(new GraphicsSettingValue(Aa, 6U)), Invalid: true),
		new Step("managed-unrelated-camera", "managed", Values(new GraphicsSettingValue(Aa, 0U)), Target: "UnrelatedCamera"),
		new Step("compatible-preview", "previewPatch", Values(new GraphicsSettingValue(Aa, 0U), new GraphicsSettingValue(GraphicsSettingId.FixedExposureCompensation, .25F))),
		new Step("managed-compatible-survivor", "managed", Values(new GraphicsSettingValue(Aa, 1U))),
		new Step("coupled-preview", "previewPatch", Values(new GraphicsSettingValue(Aa, 0U), new GraphicsSettingValue(GraphicsSettingId.UpscalingMode, 1U), new GraphicsSettingValue(GraphicsSettingId.InternalResolutionScale, .5F), new GraphicsSettingValue(GraphicsSettingId.UpscalingSharpness, .3F))),
		new Step("managed-coupled-clear", "managed", Values(new GraphicsSettingValue(GraphicsSettingId.InternalResolutionScale, 1F))),
		new Step("editor-reclaim", "previewPatch", Values(new GraphicsSettingValue(Aa, 0U))),
		new Step("panel-close", "panelClose", Values()),
		new Step("managed-while-closed", "managed", Values(new GraphicsSettingValue(Aa, 0U))),
		new Step("panel-reopen", "panelOpen", Values()),
		new Step("camera-suspend", "displayedCameraSuspend", Values()),
		new Step("managed-without-preview-camera", "managed", Values(new GraphicsSettingValue(Aa, 1U)), NeedsMissingCamera: true),
		new Step("camera-restore", "displayedCameraRestore", Values())
	};
	private static Step[] ExportSteps() => new[] {
		new Step("export-authored-isolation", "baselineObserve", Values()),
		new Step("export-managed-accepted", "managed", Values(new GraphicsSettingValue(Aa, 1U))),
		new Step("export-managed-same-value", "managed", Values(new GraphicsSettingValue(Aa, 1U))),
		new Step("export-managed-invalid", "managed", Values(new GraphicsSettingValue(Aa, 6U)), Invalid: true)
	};

	public override void OnStart()
	{
		string? root = Environment.GetEnvironmentVariable("TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_ROOT");
		if (string.IsNullOrWhiteSpace(root)) return;
		try {
			_root = Path.GetFullPath(root); _nonce = Environment.GetEnvironmentVariable("TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_RUN_NONCE") ?? string.Empty;
			_host = Environment.GetEnvironmentVariable("TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_HOST_TYPE") ?? string.Empty;
			Require(Directory.Exists(_root) && _nonce.Length != 0 && _nonce.All(c => char.IsAsciiLetterOrDigit(c) || c == '-'), "Invalid precedence observation root/nonce.");
			Require(_host is "EditorGameView" or "ExportedRuntime", "Unknown precedence host.");
			_steps = _host == "EditorGameView" ? EditorSteps() : ExportSteps(); _configured = true; _entered = Stopwatch.GetTimestamp(); Publish();
		} catch (Exception error) { Fail(error); }
	}
	public override void OnUpdate()
	{
		if (!_configured) return;
		try {
			if (_done) return;
			var step = _steps[_index];
			if (_phase == "CameraMutation") {
				// Active writes came from a managed callback and enter the existing
				// protected scene mutation queue. Only real post-flush getters qualify.
				bool visible = _cameras.Length == 2 && _cameras.All(camera => camera.Object.Active == (_cameraRequestedActive ? camera.OriginalActive : false)
					&& camera.Object.ActiveInHierarchy == (_cameraRequestedActive ? camera.OriginalActive : false));
				if (!visible) { Require(Stopwatch.GetElapsedTime(_entered).TotalSeconds < 30, "Deferred camera activity mutation never became visible."); return; }
				if (_cameraRequestedActive) {
					// The mutation flush precedes renderer camera registration. Let
					// managed reads observe the rebound targets before pinning them.
					var elapsed = Stopwatch.GetElapsedTime(_entered);
					Require(elapsed.TotalSeconds < 30, "The restored cameras did not register managed graphics targets.");
					if (elapsed.TotalMilliseconds < 100 || CameraTargets().Length != 2) return;
				}
				_cameraMutationObserved = true; WriteCommand("baselineObserve"); Enter("NativeEvidence"); return;
			}
			_after = Graphics.ReadSettings().Snapshot;
			if (_after is null || _after.PublishedFrameId == 0) return;
			if (_startup is null) {
				if (_host == "ExportedRuntime" && !StableAuthoredStartup(_after)) return;
				_startup = _after; _stable = 0;
			}
			if (++_stable < 3) return;
			if (_phase == "Ready") {
				if (_host == "ExportedRuntime" && _index == 0 && (!SameStartupOwner(_startup, _after) || !AuthoredStartupTuple(_after))) {
					// Backend creation can replace the bootstrap settings owner. Never
					// send its stale first-frame stamp to the native startup observer.
					_startup = _startupCandidate = null; _startupStable = 0; _stable = 0; return;
				}
				_before = _after; _request = 0; _receipt = null; _requestTarget = default; _cameraMutationObserved = false; _beforeImageCommand = 0;
				if (step.Action is "displayedCameraSuspend" or "displayedCameraRestore") {
					_cameraRequestedActive = step.Action == "displayedCameraRestore";
					if (!_cameraRequestedActive) {
						var objects = new[] { TerraEngine.Object.Find("CameraA"), TerraEngine.Object.Find("CameraB") };
						if (objects.Any(camera => camera is null || !camera.Active || !camera.ActiveInHierarchy)) { Complete("Unverified", "Two active fixture cameras were not independently found.", false); return; }
						_cameras = objects.Select(camera => (camera!, camera!.Active)).ToArray();
					}
					if (_cameras.Length != 2) { Complete("Unverified", "No retained fixture camera identities to restore.", false); return; }
					foreach (var camera in _cameras) camera.Object.Active = _cameraRequestedActive ? camera.OriginalActive : false;
					Enter("CameraMutation"); return;
				}
				if (step.NeedsMissingCamera && !_cameraMissing) { Complete("Unverified", "Actual missing-camera state was not observed.", false); return; }
				if (step.Action == "managed") {
					if (step.Target == "UnrelatedCamera") {
						var cameras = CameraTargets(); string displayed = DisplayedCamera();
						var other = cameras.Where(target => target.CameraId != displayed).ToArray();
						if (displayed.Length == 0 || other.Length != 1) { Complete("Unverified", "Displayed/unrelated camera authority was not observed.", false); return; }
						_requestTarget = other[0];
					}
					if (step.Invalid) {
						// Pin a completed ordinary image before submitting the rejected
						// command. A settings read alone cannot prove image retention.
						WriteCommand("rejectionImageBefore"); _beforeImageCommand = _command; Enter("BeforeRejectedImage"); return;
					}
					IssueManaged(step); return;
				}
				WriteCommand(step.Action); Enter("NativeEvidence"); return;
			}
			if (_phase == "BeforeRejectedImage") {
				if (!CompletedRejectedImage("Before")) return;
				Require(_before is not null && SameStartupOwner(_before, _after), "Canonical owner changed while collecting the fixed-pose pre-rejection image.");
				IssueManaged(step); return;
			}
			if (_phase == "Settle") {
				_receipt = Graphics.ReadRequest(_request); if (_receipt is null) return;
				Require(_receipt.RequestId == _request, "Managed receipt lookup returned another request.");
				if (_receipt.State is GraphicsRequestState.Submitted or GraphicsRequestState.Accepted or GraphicsRequestState.PendingRebuild) {
					Require(Stopwatch.GetElapsedTime(_entered).TotalSeconds < 90, "Managed precedence request did not settle."); return;
				}
				if (step.Invalid) {
					Require(_receipt.State == GraphicsRequestState.Rejected && _receipt.Reason == GraphicsRequestReason.InvalidValue, "Invalid AA did not reject atomically with InvalidValue.");
					Require(_before is not null && _after.Revision == _before.Revision && Mode(_after) == Mode(_before), "Rejected C# request changed canonical Game settings.");
				} else if (_receipt.State != GraphicsRequestState.Applied) {
					Complete("Unverified", "Known request did not apply: " + _receipt.State + "/" + _receipt.Reason, false); return;
				} else {
					var targetSnapshot = Graphics.ReadSettings(_requestTarget).Snapshot;
					if (targetSnapshot is null || targetSnapshot.Revision != _receipt.EffectiveRevision || targetSnapshot.PublishedFrameId < _receipt.AppliedFrameId) return;
					Require(_receipt.AppliedFrameId != 0, "Applied C# request has no actual publication frame.");
				}
				WriteCommand("baselineObserve"); Enter("NativeEvidence"); return;
			}
			if (_phase == "NativeEvidence") {
				if (step.Invalid && !CompletedRejectedImage("After")) return;
				string path = Path.Combine(_root, "precedence-evidence-" + Decimal(_command) + ".json");
				if (!File.Exists(path)) {
					if (Stopwatch.GetElapsedTime(_entered).TotalSeconds < 10) return;
					Complete("Unverified", "Protected native CTA/read-model evidence is missing.", false); return;
				}
				using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
				using var document = JsonDocument.Parse(stream); var native = document.RootElement;
				Require(native.GetProperty("schemaVersion").GetInt32() == 1 && native.GetProperty("fixtureId").GetString() == "game-view-graphics-precedence-evidence-v1"
					&& native.GetProperty("runNonce").GetString() == _nonce && native.GetProperty("bootId").GetString() == _boot
					&& native.GetProperty("hostType").GetString() == _host && native.GetProperty("commandId").GetString() == Decimal(_command)
					&& native.GetProperty("caseId").GetString() == step.Id, "Native precedence evidence belongs to another command/boot.");
				// A waiting-camera read model has no render backend by design. It can
				// qualify these two UI/settings cases, never render-output evidence.
				bool waiting = native.TryGetProperty("after", out var nativeAfter) && nativeAfter.TryGetProperty("preview", out var nativePreview)
					&& nativePreview.TryGetProperty("status", out var previewStatus) && (previewStatus.ValueKind == JsonValueKind.String ? previewStatus.GetString() == "WaitingForCamera" : previewStatus.ValueKind == JsonValueKind.Number && previewStatus.GetUInt32() == 0);
				bool waitingCase = step.Id is "camera-suspend" or "managed-without-preview-camera";
				bool observed = native.TryGetProperty("status", out var status) && status.GetString() == "Observed"
					&& ((native.TryGetProperty("backendAvailable", out var backend) && backend.ValueKind == JsonValueKind.True) || (waitingCase && waiting));
				if (observed) {
					_lastNative = native.Clone();
					if (native.TryGetProperty("after", out var after) && after.TryGetProperty("preview", out var preview) && preview.TryGetProperty("status", out var state))
						_cameraMissing = state.ValueKind == JsonValueKind.String ? state.GetString() == "WaitingForCamera" : state.ValueKind == JsonValueKind.Number && state.GetUInt32() == 0U;
				}
				Complete("Unverified", observed ? "Actual native evidence collected; independent precedence assertions are required." : "Native backend/action was not observed.", observed);
			}
		} catch (IOException) { /* Atomic writer/read sharing is transient; retain the current phase. */ }
		catch (JsonException) { /* A partial external publication cannot satisfy evidence; retry boundedly. */ }
		catch (Exception error) { Fail(error); }
	}
	private static uint Mode(GraphicsSettingsSnapshot snapshot) => snapshot.Values.FirstOrDefault(v => v.Id == Aa).Value is uint mode ? mode : 0U;
	private void IssueManaged(Step step)
	{
		var targetSnapshot = Graphics.ReadSettings(_requestTarget).Snapshot;
		_receipt = Graphics.ApplySettings(step.Values, _requestTarget, targetSnapshot?.Revision ?? 0U); _request = _receipt.RequestId;
		Require(_request != 0, "Managed precedence request has no actual ID."); Enter("Settle");
	}
	private bool CompletedRejectedImage(string role)
	{
		Require(Stopwatch.GetElapsedTime(_entered).TotalSeconds < 30, "Completed normal-output rejected-request image was not observed for " + role + ".");
		string path = Path.Combine(_root, "precedence-image-" + Decimal(_command) + ".json");
		if (!File.Exists(path)) return false;
		using var input = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
		using var document = JsonDocument.Parse(input); var image = document.RootElement;
		Require(image.GetProperty("schemaVersion").GetInt32() == 1 && image.GetProperty("fixtureId").GetString() == "game-view-graphics-rejected-image-v1"
			&& image.GetProperty("runNonce").GetString() == _nonce && image.GetProperty("bootId").GetString() == _boot && image.GetProperty("hostType").GetString() == _host
			&& image.GetProperty("caseId").GetString() == _steps[_index].Id && image.GetProperty("commandId").GetString() == Decimal(_command)
			&& image.GetProperty("beforeCommandId").GetString() == Decimal(_beforeImageCommand) && image.GetProperty("role").GetString() == role
			&& image.GetProperty("status").GetString() == "Observed" && image.GetProperty("normalOutput").GetBoolean()
			&& image.GetProperty("imageStage").GetString() == "Composited" && image.GetProperty("byteCount").GetUInt64() != 0,
			"Rejected-request image acknowledgement belongs to another phase, owner or output.");
		return true;
	}
	private static bool SameStartupOwner(GraphicsSettingsSnapshot a, GraphicsSettingsSnapshot b) => a.Revision == b.Revision
		&& a.Lifecycle.ProjectGeneration == b.Lifecycle.ProjectGeneration && a.Lifecycle.PlaySessionGeneration == b.Lifecycle.PlaySessionGeneration
		&& a.Lifecycle.RendererSessionGeneration == b.Lifecycle.RendererSessionGeneration && a.Lifecycle.BackendResourceGeneration == b.Lifecycle.BackendResourceGeneration;
	private static bool AuthoredStartupTuple(GraphicsSettingsSnapshot snapshot)
	{
		// The disposable exported fixture authors native AA/Upscaling/VRS Off.
		// Missing or duplicate fields must not accidentally count as neutral.
		var expected = new[] { Aa, GraphicsSettingId.UpscalingMode, GraphicsSettingId.InternalResolutionScale, GraphicsSettingId.UpscalingSharpness, GraphicsSettingId.VariableRateShading };
		return expected.All(id => snapshot.Values.Count(field => field.Id == id) == 1)
			&& snapshot.Values.First(field => field.Id == Aa).Value is uint aa && aa == 0U
			&& snapshot.Values.First(field => field.Id == GraphicsSettingId.UpscalingMode).Value is uint upscale && upscale == 0U
			&& snapshot.Values.First(field => field.Id == GraphicsSettingId.InternalResolutionScale).Value is float scale && scale == 1F
			&& snapshot.Values.First(field => field.Id == GraphicsSettingId.UpscalingSharpness).Value is float sharpness && sharpness == 0F
			&& snapshot.Values.First(field => field.Id == GraphicsSettingId.VariableRateShading).Value is bool vrs && !vrs;
	}
	private bool StableAuthoredStartup(GraphicsSettingsSnapshot snapshot)
	{
		Require(Stopwatch.GetElapsedTime(_entered).TotalSeconds < 30, "The authored runtime startup settings did not reach a stable native lifecycle.");
		if (!AuthoredStartupTuple(snapshot) || snapshot.PublishedFrameId == 0 || snapshot.Lifecycle.ProjectGeneration == 0
			|| snapshot.Lifecycle.RendererSessionGeneration == 0 || snapshot.Lifecycle.BackendResourceGeneration == 0) {
			_startupCandidate = null; _startupStable = 0; return false;
		}
		if (_startupCandidate is null || !SameStartupOwner(_startupCandidate, snapshot)) {
			_startupCandidate = snapshot; _startupStable = 1; _startupStableSince = Stopwatch.GetTimestamp(); return false;
		}
		// This is only a bounded lead-in, not GPU evidence. The native observer
		// must still join this latest exact owner to an actual rendered frame.
		_startupCandidate = snapshot;
		return ++_startupStable >= 30 && Stopwatch.GetElapsedTime(_startupStableSince).TotalSeconds >= 1;
	}
	private static string Decimal(ulong value) => value.ToString(CultureInfo.InvariantCulture);
	private static void Require(bool condition, string message) { if (!condition) throw new InvalidOperationException(message); }
	private void Enter(string phase) { _phase = phase; _entered = Stopwatch.GetTimestamp(); Publish(); }
	private GraphicsSettingsTarget[] CameraTargets()
	{
		var targets = new List<GraphicsSettingsTarget>();
		foreach (string name in new[] { "CameraA", "CameraB" }) if (TerraEngine.Object.Find(name)?.GetComponent<Camera>() is { } camera) {
			var target = Graphics.ForCamera(camera); if (target.IsValid && target.IsCamera) targets.Add(target);
		}
		return targets.ToArray();
	}
	private string DisplayedCamera()
	{
		if (_lastNative is not { } native || !native.TryGetProperty("after", out var after) || !after.TryGetProperty("preview", out var preview)
			|| !preview.TryGetProperty("target", out var target) || target.ValueKind != JsonValueKind.Object || !target.TryGetProperty("camera", out var camera)) return string.Empty;
		return camera.GetProperty("cameraId").GetString() ?? string.Empty;
	}
	private static void WriteTarget(Utf8JsonWriter writer, GraphicsSettingsTarget target)
	{
		writer.WriteStartObject(); writer.WriteNumber("scope", target.IsCamera ? 1 : 0);
		if (!target.IsCamera) writer.WriteNull("camera"); else {
			writer.WriteStartObject("camera"); writer.WriteString("cameraId", target.CameraId); writer.WriteString("sceneGeneration", Decimal(target.SceneGeneration));
			writer.WriteString("objectLifetimeGeneration", Decimal(target.ObjectLifetimeGeneration)); writer.WriteString("componentGeneration", Decimal(target.ComponentGeneration)); writer.WriteString("bindingGeneration", Decimal(target.BindingGeneration)); writer.WriteEndObject();
		}
		if (!target.HasView) writer.WriteNull("view"); else { writer.WriteStartObject("view"); writer.WriteNumber("viewType", target.ViewType); writer.WriteNumber("outputKind", target.OutputKind); writer.WriteNumber("outputId", target.OutputId); writer.WriteString("lifetimeGeneration", Decimal(target.ViewLifetimeGeneration)); writer.WriteEndObject(); }
		writer.WriteEndObject();
	}
	private static void WriteValues(Utf8JsonWriter writer, string name, IEnumerable<GraphicsSettingValue> values)
	{
		writer.WriteStartArray(name); foreach (var field in values) { writer.WriteStartObject(); writer.WriteNumber("id", (uint)field.Id); writer.WritePropertyName("value");
			if (field.Value is uint integer) writer.WriteNumberValue(integer); else if (field.Value is float scalar) writer.WriteNumberValue(scalar); else if (field.Value is bool flag) writer.WriteBooleanValue(flag); else writer.WriteNullValue(); writer.WriteEndObject(); }
		writer.WriteEndArray();
	}
	private static void Snapshot(Utf8JsonWriter writer, string name, GraphicsSettingsSnapshot? snapshot)
	{
		if (snapshot is null) { writer.WriteNull(name); return; }
		writer.WriteStartObject(name); writer.WriteString("revision", Decimal(snapshot.Revision)); writer.WriteString("frameId", Decimal(snapshot.PublishedFrameId));
		writer.WriteString("project", Decimal(snapshot.Lifecycle.ProjectGeneration)); writer.WriteString("play", Decimal(snapshot.Lifecycle.PlaySessionGeneration)); writer.WriteString("renderer", Decimal(snapshot.Lifecycle.RendererSessionGeneration)); writer.WriteString("backend", Decimal(snapshot.Lifecycle.BackendResourceGeneration));
		WriteValues(writer, "values", snapshot.Values); writer.WriteEndObject();
	}
	private void WriteReceipt(Utf8JsonWriter writer, string name)
	{
		if (_receipt is null) { writer.WriteNull(name); return; }
		writer.WriteStartObject(name); writer.WriteString("requestId", Decimal(_receipt.RequestId)); writer.WriteString("state", _receipt.State.ToString()); writer.WriteString("reason", _receipt.Reason.ToString()); writer.WriteString("detail", _receipt.Detail);
		writer.WriteString("effectiveRevision", Decimal(_receipt.EffectiveRevision)); writer.WriteString("appliedFrameId", Decimal(_receipt.AppliedFrameId)); writer.WriteString("sequence", Decimal(_receipt.Sequence));
		writer.WriteStartArray("affectedSettings"); foreach (var id in _receipt.AffectedSettings) writer.WriteNumberValue((uint)id); writer.WriteEndArray();
		writer.WritePropertyName("target"); WriteTarget(writer, _requestTarget); writer.WriteEndObject();
	}
	private void WriteCommand(string action)
	{
		++_command; var step = _steps[_index];
		using var bytes = new MemoryStream();
		using (var writer = new Utf8JsonWriter(bytes, new JsonWriterOptions { Indented = true })) {
			writer.WriteStartObject(); Identity(writer, "game-view-graphics-precedence-command-v1"); writer.WriteString("commandId", Decimal(_command)); writer.WriteString("caseId", step.Id); writer.WriteString("action", action);
			WriteValues(writer, "values", step.Values); WriteReceipt(writer, "managedRequest");
			if (step.Invalid) {
				writer.WriteStartObject("imageRequest"); writer.WriteNumber("schemaVersion", 1); writer.WriteString("role", action == "rejectionImageBefore" ? "Before" : "After");
				writer.WriteString("beforeCommandId", Decimal(action == "rejectionImageBefore" ? _command : _beforeImageCommand)); Snapshot(writer, "expectedGame", _before); writer.WriteEndObject();
			}
			writer.WriteStartArray("cameraTargets"); foreach (var target in CameraTargets()) WriteTarget(writer, target); writer.WriteEndArray();
			if (_lastNative is { } native && native.TryGetProperty("after", out var after) && after.TryGetProperty("preview", out var preview)) {
				foreach (var pair in new[] { ("expectedPreviewRevision", "revision"), ("expectedLifecycle", "lifecycle"), ("expectedTarget", "target") }) if (preview.TryGetProperty(pair.Item2, out var token)) { writer.WritePropertyName(pair.Item1); token.WriteTo(writer); }
			}
			writer.WriteEndObject();
		}
		Atomic("precedence-command.json", bytes.ToArray());
	}
	private void Complete(string status, string reason, bool nativeObserved)
	{
		using var bytes = new MemoryStream();
		using (var writer = new Utf8JsonWriter(bytes)) {
			writer.WriteStartObject(); writer.WriteString("caseId", _steps[_index].Id); writer.WriteString("actor", _steps[_index].Action); writer.WriteString("status", status); writer.WriteString("reason", reason);
			writer.WriteString("commandId", Decimal(_command)); writer.WriteBoolean("nativeObserved", nativeObserved); writer.WriteString("nativeEvidenceFile", "precedence-evidence-" + Decimal(_command) + ".json");
			if (_steps[_index].Invalid) { writer.WriteString("rejectedImageBeforeCommandId", Decimal(_beforeImageCommand)); writer.WriteString("rejectedImageAfterCommandId", Decimal(_command)); }
			writer.WriteStartObject("cameraActivity"); writer.WriteString("api", "Object.Active/deferred-SetObjectActive"); writer.WriteBoolean("mutationObserved", _cameraMutationObserved); writer.WriteBoolean("requestedActive", _cameraRequestedActive);
			writer.WriteStartArray("objects"); foreach (var camera in _cameras) { writer.WriteStartObject(); writer.WriteNumber("objectId", camera.Object.ID); writer.WriteBoolean("originalActive", camera.OriginalActive); writer.WriteBoolean("active", camera.Object.Active); writer.WriteBoolean("activeInHierarchy", camera.Object.ActiveInHierarchy); writer.WriteEndObject(); } writer.WriteEndArray(); writer.WriteEndObject();
			WriteReceipt(writer, "managedRequest"); Snapshot(writer, "beforeGame", _before); Snapshot(writer, "afterGame", _after); writer.WriteEndObject();
		}
		using (var document = JsonDocument.Parse(bytes.ToArray())) _attempts.Add(document.RootElement.Clone());
		if (++_index == _steps.Length) { _done = true; _phase = "Done"; Publish(); } else Enter("Ready");
	}
	private void Identity(Utf8JsonWriter writer, string fixture)
	{
		writer.WriteNumber("schemaVersion", 1); writer.WriteString("fixtureId", fixture); writer.WriteString("runNonce", _nonce); writer.WriteString("bootId", _boot); writer.WriteString("hostType", _host);
	}
	private void Publish()
	{
		if (!_configured) return;
		using var bytes = new MemoryStream(); using (var writer = new Utf8JsonWriter(bytes, new JsonWriterOptions { Indented = true })) {
			writer.WriteStartObject(); Identity(writer, "game-view-graphics-precedence-v1"); writer.WriteString("status", _failure.Length != 0 ? "Failed" : _done ? "Collected" : "Pending"); writer.WriteString("phase", _phase); writer.WriteString("failure", _failure);
			writer.WriteString("commandId", Decimal(_command)); writer.WriteString("caseId", _steps.Length == 0 ? string.Empty : _steps[Math.Min(_index, _steps.Length - 1)].Id); WriteReceipt(writer, "managedRequest");
			Snapshot(writer, "startupGame", _startup); Snapshot(writer, "game", _after); writer.WriteStartArray("requiredCases"); foreach (var step in _steps) writer.WriteStringValue(step.Id); writer.WriteEndArray();
			writer.WriteStartArray("attempts"); foreach (var attempt in _attempts) attempt.WriteTo(writer); writer.WriteEndArray(); writer.WriteEndObject();
		} Atomic("precedence-observation.json", bytes.ToArray());
	}
	private void Atomic(string name, byte[] bytes)
	{
		string path = Path.Combine(_root, name), pending = path + "." + _boot + ".tmp";
		// Native and runner readers can briefly omit Windows delete sharing.
		// Retain the complete temporary generation while retrying replacement;
		// a persistent permission/path failure remains an explicit fixture error.
		const int attempts = 50;
		bool written = false;
		try {
			for (int attempt = 0; ; ++attempt) {
				try {
					if (!written) { File.WriteAllBytes(pending, bytes); written = true; }
					File.Move(pending, path, true); return;
				} catch (Exception error) when (error is IOException or UnauthorizedAccessException) {
					int nativeCode = error.HResult & 0xffff;
					bool sharing = nativeCode is 5 or 32 or 33;
					if (!sharing || attempt + 1 == attempts)
						throw new InvalidOperationException("Atomic precedence checkpoint publication failed for " + name + " after " + (attempt + 1) + " attempts.", error);
					// This bounded wait is limited to low-frequency validation IO.
					System.Threading.Thread.Sleep(10);
				}
			}
		} finally {
			// Remove only this boot's unpublished temporary. Cleanup must not hide
			// the original failure or turn a missing checkpoint into success.
			try { File.Delete(pending); }
			catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
		}
	}
	private void Fail(Exception error) { _failure = error.ToString(); _done = true; _phase = "Failed"; if (_configured) Publish(); }
}
