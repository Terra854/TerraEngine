// Water.cs - allocation-free queries over the actual retained Water publication.
// Read a stamp once, then sample against that exact scene/revision/epoch/tick.
// Stale results are explicit; this facade never invents a configured world/time.
using System;
using System.Runtime.InteropServices;

namespace TerraEngine
{
	public enum WaterStatus : uint
	{
		Success=0, Unavailable=1, InvalidArgument=2, InvalidPosition=3,
		StaleScene=4, StaleEpoch=5, StalePublication=6, InvalidPublication=7, VersionMismatch=8
	}
	public enum WaterSampleDomain : uint { Surface=0, Volume=1 }
	[StructLayout(LayoutKind.Sequential,Pack=8)]
	public struct WaterPublicationStamp
	{
		public ulong SceneGeneration,PublicationRevision,Epoch,Tick;
		public double Seconds;
		public readonly bool IsValid => SceneGeneration!=0 && PublicationRevision!=0 && Epoch!=0 && double.IsFinite(Seconds) && Seconds>=0;
	}
	[StructLayout(LayoutKind.Sequential,Pack=8)]
	public struct WaterBodyId
	{
		// Raw native UUID bytes0..7/8..15, copied as two native-endian words.
		// Do not reinterpret these as Guid's formatted-field byte ordering.
		public ulong First,Second;
		public readonly bool IsValid => First!=0 || Second!=0;
	}
	[StructLayout(LayoutKind.Sequential,Pack=8)]
	public struct WaterBodyIdentity
	{
		public WaterBodyId ObjectId;
		public ulong SceneGeneration,ObjectGeneration,ComponentGeneration,AuthoredRevision,TransformRevision;
	}
	[StructLayout(LayoutKind.Sequential,Pack=8)]
	public struct WaterVector3d { public double X,Y,Z; }
	[StructLayout(LayoutKind.Sequential,Pack=8)]
	internal struct WaterAbiHeader
	{
		internal uint Version,Size;
		internal static unsafe WaterAbiHeader For<T>() where T:unmanaged => new() {Version=Water.AbiVersionConstant,Size=(uint)sizeof(T)};
	}
	[StructLayout(LayoutKind.Sequential,Pack=8)]
	internal struct NativeWaterPublicationSnapshot
	{
		internal WaterAbiHeader Header;
		internal WaterStatus Status;
		private uint _reserved;
		internal WaterPublicationStamp Stamp;
	}
	[StructLayout(LayoutKind.Sequential,Pack=8)]
	internal struct NativeWaterSampleQuery
	{
		internal WaterAbiHeader Header;
		internal WaterSampleDomain Domain;
		private uint _reserved;
		internal WorldPosition Position;
		internal WaterPublicationStamp Expected;
	}
	// Fixed256-byte copied output. Dry is Success/IsWet=false with no body or
	// surface. Numeric error codes retain the native geometry/world diagnostic;
	// no native pointer, string, JSON, managed Object or live registry is exposed.
	[StructLayout(LayoutKind.Sequential,Pack=8)]
	public struct WaterSample
	{
		private WaterAbiHeader _header;
		private WaterStatus _status;
		private uint _wet;
		private WaterSampleDomain _domain;
		private uint _disturbanceReason;
		public WaterPublicationStamp Publication;
		public WaterBodyIdentity Body;
		public WorldPosition SurfacePosition;
		public WaterVector3d Normal,SurfaceVelocityMetresPerSecond,MeanCurrentMetresPerSecond;
		public double BottomDepthMetres;
		private uint _geometryReason,_worldError;
		public readonly WaterStatus Status => _status;
		public readonly bool IsWet => _status==WaterStatus.Success && _wet==1;
		public readonly WaterSampleDomain Domain => _domain;
		public readonly uint GeometryReason => _geometryReason;
		public readonly uint DisturbanceReason => _disturbanceReason;
		public readonly uint WorldCoordinateError => _worldError;
		internal static WaterSample Empty() => new() {_header=WaterAbiHeader.For<WaterSample>()};
		internal void ApplyStatus(WaterStatus status) { _status=status; }
	}
	public static class Water
	{
		public const uint AbiVersionConstant=1;
		public static uint AbiVersion => InternalCalls.Native_Water_GetAbiVersion();
		public static WaterStatus ReadPublication(out WaterPublicationStamp stamp)
		{
			NativeWaterPublicationSnapshot native=new() {Header=WaterAbiHeader.For<NativeWaterPublicationSnapshot>()};
			WaterStatus status=InternalCalls.Native_Water_ReadPublication(ref native);
			stamp=native.Stamp;return status;
		}
		// The expected stamp is mandatory. A publication race reports stale and
		// returns the actual current stamp; callers may choose to read again.
		// Native dry is successful, but SurfacePosition/Body are valid only wet.
		public static WaterSample Sample(WorldPosition position,in WaterPublicationStamp expected,WaterSampleDomain domain=WaterSampleDomain.Surface)
		{
			NativeWaterSampleQuery query=new() {Header=WaterAbiHeader.For<NativeWaterSampleQuery>(),Position=position,Expected=expected,Domain=domain};
			WaterSample result=WaterSample.Empty();
			WaterStatus status=InternalCalls.Native_Water_Sample(ref query,ref result);
			result.ApplyStatus(status);return result;
		}
	}
}
