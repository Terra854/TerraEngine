// Copied authored-source requests. Scene commit is not a stream/emission ACK.
using System;
using System.Globalization;
using System.Buffers;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
namespace TerraEngine
{
	public enum WaterSourceRequestStatus : uint { Unavailable=0,Pending=1,Committed=2,Rejected=3,Cancelled=4,Expired=5 }
	public readonly record struct WaterSourceRequestReceipt(ulong RequestId,WaterSourceRequestStatus Status,string Detail);
	public sealed class WaterSourceSnapshot
	{
		internal readonly JsonElement Wire;
		internal WaterSourceSnapshot(JsonElement source) { Wire=source.Clone(); }
		public uint Entity=>Wire.GetProperty("entity").GetUInt32();
		public string ObjectId=>Wire.GetProperty("objectId").GetString()!;
		public ulong SceneGeneration=>ReadU64("sceneGeneration");
		public ulong ObjectGeneration=>ReadU64("objectGeneration");
		public ulong ComponentGeneration=>ReadU64("componentGeneration");
		public ulong PlaySessionGeneration=>ReadU64("playSessionGeneration");
		public ulong AuthoringLease=>ReadU64("authoringLease");
		public ulong SnapshotFrameId=>ReadU64("snapshotFrameId");
		// Object hierarchy state is a copied authoring observation, not emission readiness.
		public bool ActiveInHierarchy=>Wire.GetProperty("activeInHierarchy").GetBoolean();
		public bool EffectiveAuthoredActive=>ComponentActive&&ActiveInHierarchy;
		private ulong ReadU64(string key)=>ulong.Parse(Wire.GetProperty(key).GetString()!,CultureInfo.InvariantCulture);
		public bool ComponentActive=>Wire.GetProperty("authored").GetProperty("active").GetBoolean();
		public bool Enabled=>Wire.GetProperty("authored").GetProperty("enabled").GetBoolean();
		public double FlowCubicMetresPerSecond=>Wire.GetProperty("authored").GetProperty("volumeFlowCubicMetresPerSecond").GetDouble();
		public double SpeedMetresPerSecond=>Wire.GetProperty("authored").GetProperty("speedMetresPerSecond").GetDouble();
	}
	public static unsafe class WaterSources
	{
		[StructLayout(LayoutKind.Sequential,Pack=8)]private struct Admission {public uint Version,Size;public ulong RequestId;public WaterSourceRequestStatus Status;public uint Reserved;}
		private enum CopyStatus:uint {Success=0,BufferTooSmall=1,Unavailable=2,InvalidArgument=3}
		private delegate CopyStatus Copy(byte* data,uint capacity,out uint required);
		private static string? ReadCopied(Copy copy) {
			// Bounded copy retries tolerate a newer read snapshot; they never mutate.
			for(int attempt=0;attempt<3;attempt++){var first=copy(null,0,out uint required);if(first!=CopyStatus.BufferTooSmall&&first!=CopyStatus.Success)return null;if(required==0||required>65536)return null;byte[] bytes=new byte[required];fixed(byte* dst=bytes){var status=copy(dst,required,out uint actual);if(status==CopyStatus.BufferTooSmall)continue;if(status!=CopyStatus.Success||actual==0||actual>required||bytes[actual-1]!=0)return null;return Encoding.UTF8.GetString(bytes,0,checked((int)actual-1));}}return null;
		}
		public static WaterSourceSnapshot? Read(Object source) {
			ArgumentNullException.ThrowIfNull(source);try{string? json=ReadCopied((byte* p,uint n,out uint needed)=>Native_WaterSource_Read(source.ID,p,n,out needed));if(json is null)return null;using var doc=JsonDocument.Parse(json);var root=doc.RootElement;if(root.GetProperty("schemaVersion").GetUInt32()!=1)return null;var snapshot=new WaterSourceSnapshot(root.GetProperty("snapshot"));if(snapshot.Entity!=source.ID||snapshot.SceneGeneration==0||snapshot.ObjectGeneration==0||snapshot.ComponentGeneration==0||snapshot.AuthoringLease==0||snapshot.SnapshotFrameId==0)return null;return snapshot;}catch(Exception e) when(e is DllNotFoundException or EntryPointNotFoundException or BadImageFormatException or JsonException or FormatException or OverflowException or InvalidOperationException or System.Collections.Generic.KeyNotFoundException){return null;}
		}
		public static WaterSourceRequestReceipt Start(WaterSourceSnapshot baseline)=>Submit(baseline,"start",null);
		public static WaterSourceRequestReceipt Stop(WaterSourceSnapshot baseline)=>Submit(baseline,"stop",null);
		public static WaterSourceRequestReceipt SetFlow(WaterSourceSnapshot baseline,double cubicMetresPerSecond)=>Submit(baseline,"flow",cubicMetresPerSecond);
		private static WaterSourceRequestReceipt Submit(WaterSourceSnapshot baseline,string operation,double? flow) {
			ArgumentNullException.ThrowIfNull(baseline);if(flow.HasValue&&(!double.IsFinite(flow.Value)||flow.Value<0||flow.Value>1||(flow.Value>0&&baseline.SpeedMetresPerSecond<=0)))return new(0,WaterSourceRequestStatus.Rejected,"Invalid authored flow; native whole-candidate validation remains authoritative.");
			// Explicit writing keeps this path usable when NativeAOT disables reflection.
			var buffer=new ArrayBufferWriter<byte>();using(var writer=new Utf8JsonWriter(buffer)){writer.WriteStartObject();writer.WriteNumber("schemaVersion",1);writer.WriteString("operation",operation);writer.WritePropertyName("baseline");baseline.Wire.WriteTo(writer);if(flow.HasValue)writer.WriteNumber("flowCubicMetresPerSecond",flow.Value);else writer.WriteNull("flowCubicMetresPerSecond");writer.WriteEndObject();}
			if(buffer.WrittenCount>65536)return new(0,WaterSourceRequestStatus.Rejected,"Copied source request exceeds native byte bound.");byte[] bytes=buffer.WrittenSpan.ToArray();Admission receipt=new(){Version=1,Size=(uint)Marshal.SizeOf<Admission>()};
			try{fixed(byte* text=bytes){var status=Native_WaterSource_Submit(text,(uint)bytes.Length,ref receipt);if(status!=CopyStatus.Success||receipt.Version!=1||receipt.Size!=Marshal.SizeOf<Admission>()||receipt.Reserved!=0)return new(0,WaterSourceRequestStatus.Unavailable,"Native source authoring admission unavailable or invalid.");if(receipt.Status==WaterSourceRequestStatus.Rejected)return new(receipt.RequestId,receipt.Status,"Native rejected the complete authored request.");if(receipt.RequestId==0||receipt.Status!=WaterSourceRequestStatus.Pending)return new(0,WaterSourceRequestStatus.Unavailable,"Invalid native admission state.");return new(receipt.RequestId,receipt.Status,"Queued authored scene change; no stream or emission acceptance implied.");}}catch(Exception e) when(e is DllNotFoundException or EntryPointNotFoundException or BadImageFormatException){return new(0,WaterSourceRequestStatus.Unavailable,"Native WaterSource bridge not available.");}
		}
		public static WaterSourceRequestReceipt ReadRequest(ulong requestId) {
			if(requestId==0)return new(0,WaterSourceRequestStatus.Unavailable,"No native request ID.");try{string? json=ReadCopied((byte* p,uint n,out uint needed)=>Native_WaterSource_ReadReceipt(requestId,p,n,out needed));if(json is null)return new(requestId,WaterSourceRequestStatus.Unavailable,"Receipt missing; never assume completion.");using var doc=JsonDocument.Parse(json);var root=doc.RootElement;if(root.GetProperty("schemaVersion").GetUInt32()!=1||ulong.Parse(root.GetProperty("requestId").GetString()!,CultureInfo.InvariantCulture)!=requestId)return new(requestId,WaterSourceRequestStatus.Unavailable,"Receipt identity mismatch.");var status=root.GetProperty("status").GetString() switch {"Pending"=>WaterSourceRequestStatus.Pending,"Committed"=>WaterSourceRequestStatus.Committed,"Rejected"=>WaterSourceRequestStatus.Rejected,"Cancelled"=>WaterSourceRequestStatus.Cancelled,"Expired"=>WaterSourceRequestStatus.Expired,_=>WaterSourceRequestStatus.Unavailable};return new(requestId,status,root.GetProperty("detail").GetString()??string.Empty);}catch(Exception e) when(e is DllNotFoundException or EntryPointNotFoundException or BadImageFormatException or JsonException or FormatException or OverflowException or InvalidOperationException or System.Collections.Generic.KeyNotFoundException){return new(requestId,WaterSourceRequestStatus.Unavailable,"Native receipt bridge unavailable or malformed.");}
		}
		[DllImport("TerraEngine",CallingConvention=CallingConvention.Cdecl)]private static extern CopyStatus Native_WaterSource_Read(uint entity,byte* destination,uint capacity,out uint required);
		[DllImport("TerraEngine",CallingConvention=CallingConvention.Cdecl)]private static extern CopyStatus Native_WaterSource_Submit(byte* utf8,uint bytes,ref Admission receipt);
		[DllImport("TerraEngine",CallingConvention=CallingConvention.Cdecl)]private static extern CopyStatus Native_WaterSource_ReadReceipt(ulong requestId,byte* destination,uint capacity,out uint required);
	}
}
