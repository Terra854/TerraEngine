using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text.Json;
using TerraEngine;

// Private Water ingress draft derived from the installed temporal fixture protocol.
// Native completion, real samples, VRS and Water motion require separate evidence.
// Distinct environment avoids the canonical matrix's forced orthographic camera.
public sealed partial class WaterCombinedRouteFixture : Script
{
	private const GraphicsSettingId Aa = (GraphicsSettingId)64, Scale = (GraphicsSettingId)66,
		Upscaling = (GraphicsSettingId)89, Sharpness = (GraphicsSettingId)90;
	private CombinedController? _controller;
	public override void OnStart()
	{
		var root = Environment.GetEnvironmentVariable("TERRAENGINE_WATER_COMBINED_ROOT");
		if (string.IsNullOrWhiteSpace(root)) return;
		_controller = new CombinedController(root,
			Environment.GetEnvironmentVariable("TERRAENGINE_WATER_COMBINED_RUN_NONCE") ?? string.Empty,
			Environment.GetEnvironmentVariable("TERRAENGINE_WATER_COMBINED_HOST_TYPE") ?? string.Empty);
	}
	public override void OnUpdate() { _controller?.Tick(); }
	private static object Value(GraphicsSettingsSnapshot snapshot, GraphicsSettingId id) => snapshot.Values.Single(v => v.Id == id).Value;
	private static uint Unsigned(GraphicsSettingsSnapshot snapshot, GraphicsSettingId id) => Convert.ToUInt32(Value(snapshot, id), CultureInfo.InvariantCulture);
	private static bool SameLifetime(GraphicsSettingsSnapshot a, GraphicsSettingsSnapshot b) => a.Lifecycle.ProjectGeneration == b.Lifecycle.ProjectGeneration
		&& a.Lifecycle.PlaySessionGeneration == b.Lifecycle.PlaySessionGeneration && a.Lifecycle.RendererSessionGeneration == b.Lifecycle.RendererSessionGeneration;
	private static void Require(bool condition, string message) { if (!condition) throw new InvalidOperationException(message); }
	private static string Decimal(ulong value) => value.ToString(CultureInfo.InvariantCulture);
	private static void WriteExtent(Utf8JsonWriter writer, string name, uint width, uint height) { writer.WriteStartArray(name); writer.WriteNumberValue(width); writer.WriteNumberValue(height); writer.WriteEndArray(); }
	private static void WriteSnapshot(Utf8JsonWriter writer, string name, GraphicsSettingsSnapshot? snapshot)
	{
		if (snapshot is null) { writer.WriteNull(name); return; }
		writer.WriteStartObject(name); writer.WriteString("revision", Decimal(snapshot.Revision)); writer.WriteString("frameId", Decimal(snapshot.PublishedFrameId));
		writer.WriteString("project", Decimal(snapshot.Lifecycle.ProjectGeneration)); writer.WriteString("play", Decimal(snapshot.Lifecycle.PlaySessionGeneration));
		writer.WriteString("renderer", Decimal(snapshot.Lifecycle.RendererSessionGeneration)); writer.WriteString("backend", Decimal(snapshot.Lifecycle.BackendResourceGeneration));
		writer.WriteString("postProcessResourceGeneration", Decimal(snapshot.PostProcessResourceGeneration)); writer.WriteNumber("sampleCount", snapshot.SampleCount);
		WriteExtent(writer, "internalExtent", snapshot.InternalWidth, snapshot.InternalHeight); WriteExtent(writer, "outputExtent", snapshot.OutputWidth, snapshot.OutputHeight);
		foreach (var pair in new[] { ("aaMode", Aa), ("upscalingMode", Upscaling) }) {
			var field = snapshot.Values.FirstOrDefault(v => v.Id == pair.Item2);
			if (field.Value is uint value) writer.WriteNumber(pair.Item1, value); else writer.WriteNull(pair.Item1);
		}
		var scale = snapshot.Values.FirstOrDefault(v => v.Id == Scale); if (scale.Value is float scalar) writer.WriteNumber("internalScale", scalar); else writer.WriteNull("internalScale");
		writer.WriteEndObject();
	}
	private static void WriteReceipt(Utf8JsonWriter writer, GraphicsRequestReceipt receipt)
	{
		writer.WriteStartObject(); writer.WriteString("requestId", Decimal(receipt.RequestId)); writer.WriteString("state", receipt.State.ToString());
		writer.WriteString("reason", receipt.Reason.ToString()); writer.WriteString("detail", receipt.Detail);
		writer.WriteString("effectiveRevision", Decimal(receipt.EffectiveRevision)); writer.WriteString("appliedFrameId", Decimal(receipt.AppliedFrameId)); writer.WriteEndObject();
	}
	private sealed class CombinedController
	{
		private sealed record Row(string Id, uint Aa, uint Upscaling, bool Vrs);
		private static readonly Row[] Rows = MakeRows();
		private readonly string _directory, _nonce, _host, _bootId = Guid.NewGuid().ToString("N");
		private readonly List<JsonElement> _results = new();
		private GraphicsSettingsSnapshot? _active, _prior;
		private GraphicsRequestReceipt? _receipt;
		private int _index, _stableFrames;
		private ulong _id;
		private string _phase = "Baseline", _failure = string.Empty;
		private long _entered = Stopwatch.GetTimestamp();
		private bool _done;
		// Narrow controls only. The 24-row matrix and archived quality profile are not run.
		private static Row[] MakeRows() => new[] {
			new Row("native-off-rate-off", 0U, 0U, false),
			new Row("temporal-msaa4-rate-off", 4U, 1U, false),
			new Row("temporal-msaa4-rate-on", 4U, 1U, true)
		};

		public CombinedController(string directory, string nonce, string host)
		{
			_directory = Path.GetFullPath(directory); _nonce = nonce; _host = host;
			try {
				Require(Directory.Exists(_directory) && !string.IsNullOrWhiteSpace(nonce) && nonce.All(c => char.IsAsciiLetterOrDigit(c) || c == '-'), "Invalid matrix evidence root/nonce.");
				Require(host is "EditorGameView" or "ExportedRuntime", "Unknown matrix host type.");
				Publish();
			} catch (Exception error) { _failure = error.ToString(); _done = true; Publish(); }
		}
		private void Enter(string phase) { _phase = phase; _entered = Stopwatch.GetTimestamp(); Publish(); }
		public void Tick()
		{
			try {
				if (_done) return;
				_active = Graphics.ReadSettings().Snapshot;
				if (_active is null || _active.PublishedFrameId == 0) return;
				if (_phase == "Baseline") {
					if (++_stableFrames < 3) return;
					Publish();
					string start = Path.Combine(_directory, "water-combined-start.json");
					if (!File.Exists(start)) return;
					using var input = ReadSharedDocument(start);
					Require(input.RootElement.GetProperty("runNonce").GetString() == _nonce && input.RootElement.GetProperty("bootId").GetString() == _bootId, "Matrix start identity differs.");
					Enter("Apply"); return;
				}
				if (_phase == "Apply") {
					_prior = _active;
					var row = Rows[_index];
					_receipt = Graphics.ApplySettings(new[] { new GraphicsSettingValue(Aa, row.Aa),
						new GraphicsSettingValue(Upscaling, row.Upscaling), new GraphicsSettingValue(Scale, row.Upscaling == 0 ? 1F : 0.5F),
						new GraphicsSettingValue(Sharpness, 0F), new GraphicsSettingValue(GraphicsSettingId.VariableRateShading, row.Vrs) }, expectedRevision: _prior.Revision);
					_id = _receipt.RequestId; Require(_id != 0, "Matrix request has no native request ID."); Enter("Settle"); return;
				}
				if (_phase == "Settle") {
					_receipt = Graphics.ReadRequest(_id); if (_receipt is null) return;
					Require(_receipt.RequestId == _id, "Matrix native receipt correlation differs.");
					if (_receipt.State is GraphicsRequestState.Submitted or GraphicsRequestState.Accepted or GraphicsRequestState.PendingRebuild) {
						Require(Stopwatch.GetElapsedTime(_entered).TotalSeconds < 90, "Matrix native request did not settle."); return;
					}
					if (_receipt.State == GraphicsRequestState.Applied) {
						if (_active.Revision != _receipt.EffectiveRevision || _active.PublishedFrameId < _receipt.AppliedFrameId) return;
						var row = Rows[_index];
						Require(Unsigned(_active, Aa) == row.Aa && Unsigned(_active, Upscaling) == row.Upscaling
							&& (_active.Values.First(v => v.Id == GraphicsSettingId.VariableRateShading).Value is bool vrs) && vrs == row.Vrs,
							"Applied matrix values differ from requested tuple.");
						Require(_active.SampleCount == (row.Aa == 4 ? 4U : 1U), "Applied matrix sample count differs.");
						uint w = row.Upscaling == 0 ? _active.OutputWidth : Math.Max(1U, _active.OutputWidth / 2U);
						uint h = row.Upscaling == 0 ? _active.OutputHeight : Math.Max(1U, _active.OutputHeight / 2U);
						Require(_active.InternalWidth == w && _active.InternalHeight == h, "Matrix native/half per-axis floor extent differs.");
					} else if (_receipt.State == GraphicsRequestState.Rejected) {
						Require(_prior is not null && _active.Revision == _prior.Revision && SameLifetime(_prior, _active), "Rejected matrix request changed the prior publication.");
					}
					Require(_receipt.State is GraphicsRequestState.Applied or GraphicsRequestState.Rejected, "Scoped live request cancelled or requires restart.");
					Enter("NativeEvidence"); return;
				}
				if (_phase == "NativeEvidence") {
					string evidence = Path.Combine(_directory, "water-combined-native-" + Rows[_index].Id + ".json");
					JsonElement? native = null;
					if (File.Exists(evidence)) {
						using var document = ReadSharedDocument(evidence);
						var record = document.RootElement;
						Require(record.GetProperty("schemaVersion").GetInt32() == 1 && record.GetProperty("fixtureId").GetString() == "water-combined-native-v1"
							&& record.GetProperty("runNonce").GetString() == _nonce && record.GetProperty("bootId").GetString() == _bootId
							&& record.GetProperty("caseId").GetString() == Rows[_index].Id && record.GetProperty("hostType").GetString() == _host
							&& record.GetProperty("requestId").GetString() == Decimal(_id), "Matrix native evidence identity differs.");
						native = record.Clone();
					} else if (Stopwatch.GetElapsedTime(_entered).TotalSeconds < 30) return;
					using var bytes = new MemoryStream();
					using (var writer = new Utf8JsonWriter(bytes)) {
						writer.WriteStartObject(); WriteRow(writer, Rows[_index]);
						writer.WriteString("requestId", Decimal(_id)); writer.WritePropertyName("receipt"); WriteReceipt(writer, _receipt!);
						WriteMatrixSnapshot(writer, "effective", _active); WriteMatrixSnapshot(writer, "before", _prior);
						writer.WriteString("status", "Unverified"); writer.WriteString("reason", native is null ? "Native evidence was not published before the bounded checkpoint deadline." : "Managed publication observed; independent native/quality classification required.");
						writer.WriteString("nativeEvidenceFile", "water-combined-native-" + Rows[_index].Id + ".json");
						writer.WriteBoolean("nativeEvidenceObserved", native is not null); writer.WriteEndObject();
					}
					using (var row = JsonDocument.Parse(bytes.ToArray())) _results.Add(row.RootElement.Clone());
					_id = 0; _receipt = null;
					if (++_index == Rows.Length) { _phase = "Done"; _done = true; Publish(); } else Enter("Apply");
				}
			} catch (IOException) { /* Atomic publication may momentarily be shared. Retry without inventing an observation. */ }
			catch (JsonException) { /* Retry an in-progress external atomic publication. */ }
			catch (Exception error) { _failure = error.ToString(); _done = true; _phase = "Failed"; Publish(); }
		}
		private static void WriteMatrixSnapshot(Utf8JsonWriter writer, string name, GraphicsSettingsSnapshot? snapshot)
		{
			if (snapshot is null) { writer.WriteNull(name); return; }
			// Preserve the standalone snapshot wire shape and extend only this new
			// matrix family with the fields needed to prove exact VRS rollback.
			using var bytes = new MemoryStream();
			using (var copy = new Utf8JsonWriter(bytes)) { copy.WriteStartObject(); WriteSnapshot(copy, "snapshot", snapshot); copy.WriteEndObject(); }
			using var document = JsonDocument.Parse(bytes.ToArray());
			writer.WriteStartObject(name);
			foreach (var property in document.RootElement.GetProperty("snapshot").EnumerateObject()) property.WriteTo(writer);
			var vrs = snapshot.Values.FirstOrDefault(v => v.Id == GraphicsSettingId.VariableRateShading);
			if (vrs.Value is bool enabled) writer.WriteBoolean("vrsEnabled", enabled); else writer.WriteNull("vrsEnabled");
			var sharpness = snapshot.Values.FirstOrDefault(v => v.Id == Sharpness);
			if (sharpness.Value is float value) writer.WriteNumber("sharpness", value); else writer.WriteNull("sharpness");
			writer.WriteEndObject();
		}
		private static JsonDocument ReadSharedDocument(string file)
		{
			// The native writer atomically replaces complete observations. Sharing
			// deletion prevents this short read from blocking its publication edge.
			using var input = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
			return JsonDocument.Parse(input);
		}
		private static void WriteRow(Utf8JsonWriter writer, Row row)
		{
			writer.WriteString("caseId", row.Id); writer.WriteNumber("aaMode", row.Aa); writer.WriteNumber("upscalingMode", row.Upscaling);
			writer.WriteBoolean("vrsEnabled", row.Vrs); writer.WriteNumber("internalScale", row.Upscaling == 0 ? 1F : 0.5F); writer.WriteNumber("sharpness", 0F);
		}
		private void Publish()
		{
			using var bytes = new MemoryStream();
			using (var writer = new Utf8JsonWriter(bytes, new JsonWriterOptions { Indented = true })) {
				writer.WriteStartObject(); writer.WriteNumber("schemaVersion", 1); writer.WriteString("fixtureId", "water-combined-route-v1");
				writer.WriteString("runNonce", _nonce); writer.WriteString("bootId", _bootId); writer.WriteString("hostType", _host);
				writer.WriteString("phase", _phase); writer.WriteString("status", _failure.Length != 0 ? "Failed" : _done ? "Collected" : "Pending");
				writer.WriteString("failure", _failure); writer.WriteString("caseId", Rows[Math.Min(_index, Rows.Length - 1)].Id);
				writer.WriteString("requestId", Decimal(_id)); writer.WriteNumber("completedCaseCount", _results.Count);
				if (_receipt is null) writer.WriteNull("receipt"); else { writer.WritePropertyName("receipt"); WriteReceipt(writer, _receipt); }
				WriteMatrixSnapshot(writer, "effective", _active); WriteMatrixSnapshot(writer, "before", _prior);
				writer.WriteStartArray("cases"); foreach (var row in Rows) { writer.WriteStartObject(); WriteRow(writer, row); writer.WriteEndObject(); } writer.WriteEndArray();
				writer.WriteStartArray("attempts"); foreach (var result in _results) result.WriteTo(writer); writer.WriteEndArray(); writer.WriteEndObject();
			}
			string file = Path.Combine(_directory, "water-combined-observation.json"), temporary = file + "." + _bootId + ".tmp";
			File.WriteAllBytes(temporary, bytes.ToArray());
			// A Windows reader can be releasing the previous checkpoint as this
			// one finishes. Keep the completed bytes for a short bounded retry.
			for (int attempt = 0; ; ++attempt) {
				try { File.Move(temporary, file, true); return; }
				catch (UnauthorizedAccessException) when (attempt < 5) { System.Threading.Thread.Sleep(2); }
			}
		}
	}
}
