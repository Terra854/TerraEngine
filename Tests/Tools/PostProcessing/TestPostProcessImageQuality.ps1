#requires -Version 7.4
<# Offline native-capture image-quality scorer. Requires Windows and PowerShell
7.4+ (its bundled .NET runtime); uses the built-in Windows PNG decoder. It reads
phase-tagged captures and never launches or mutates an engine. See the committed
Tests/Fixtures/PostProcessing/MovingEdgesFixture.md for the complete input schema.

pwsh -NoProfile -File Tests/Tools/PostProcessing/TestPostProcessImageQuality.ps1 `
  -SelfTest -SelfTestOutput out/validation/post-processing/quality-selftest.json
pwsh -NoProfile -File Tests/Tools/PostProcessing/TestPostProcessImageQuality.ps1 `
  -Manifest <owned-captures>/manifest.json -Output <fresh-score.json> -Modes FXAA

Matrix scoring (one host/case; immutable input lives beside its host manifest):
pwsh -NoProfile -File Tests/Tools/PostProcessing/TestPostProcessImageQuality.ps1 `
  -GameViewGraphicsMatrixManifest <run>/manifest.json -CaseId native-fxaa-rate-off `
  -HostType EditorGameView -Output <lane>/quality-native-fxaa-rate-off.json
Exit2 means Unverified/missing evidence; a failed numeric/provenance gate exits1.
The new inner contract is documented beside Read-MatrixImage below. Current-only
masked comparisons use the same one-code1/255 allowance as reset comparisons.
This is an explicit matrix assumption; archived standalone thresholds are unchanged.

Prepare an independently hashed current-only native-driver plan (no images or acceptance):
pwsh -NoProfile -File Tests/Tools/PostProcessing/TestPostProcessImageQuality.ps1 `
  -PrepareCurrentOnlyPlan -Output <fresh-plan.json>
This adds a separate widened invalid-motion subcase and preserves archived bytes.

Score completed normal-host current-only or first-reset pairs (disocclusion, wide-motion, cut, resize, odd-resize):
pwsh -NoProfile -File Tests/Tools/PostProcessing/TestPostProcessImageQuality.ps1 `
  -NormalSequenceCandidateCollection <candidate>/collection.json `
  -NormalSequenceFreshCollection <independent-fresh>/collection.json -Output <fresh-score.json>
Both collections must be completed Invoke-GameViewTemporalSequence outputs from
one host/case/tuple/build. The native-v1 record pins plan admission and genuine
queue completion. Wide-motion additionally requires internal float4 W at32/33.
PassedNormalSequenceSubset certifies this pair only; full matrix gates remain.
For matched spatial effects with temporal reconstruction on both sides:
pwsh -NoProfile -File Tests/Tools/PostProcessing/TestPostProcessImageQuality.ps1 `
  -NormalSpatialCandidateCollection <AA-plus-upscaling>/collection.json `
  -NormalSpatialOffCollection <AA-Off-plus-upscaling>/collection.json -Output <fresh-score.json>
All184 accepted content phases and history/jitter schedule must match. Measured
phases64..183 use geometry-only eligible edges. PassedNormalSpatialChangesSubset
reports nonzero changes, with qualityStatus Unverified: no claim of improvement
without an independent native4x reference, nor byte-identical history images.

Use a fresh PowerShell process. Self-tests exercise numerical fixtures only;
neither numerical success nor image scores replace the native acceptance gates.
#>
[CmdletBinding(DefaultParameterSetName='Score')]
param(
	[Parameter(Mandatory,ParameterSetName='Score')][string]$Manifest,
	[Parameter(Mandatory,ParameterSetName='GameViewMatrix')][string]$GameViewGraphicsMatrixManifest,
	[Parameter(Mandatory,ParameterSetName='GameViewMatrix')][string]$CaseId,
	[Parameter(Mandatory,ParameterSetName='GameViewMatrix')][ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType,
	[Parameter(Mandatory,ParameterSetName='Score')][Parameter(Mandatory,ParameterSetName='GameViewMatrix')][Parameter(Mandatory,ParameterSetName='CurrentOnlyPlan')][Parameter(Mandatory,ParameterSetName='DisocclusionPair')][Parameter(Mandatory,ParameterSetName='NormalSequencePair')][Parameter(Mandatory,ParameterSetName='NormalSpatialPair')][string]$Output,
	[Parameter(Mandatory,ParameterSetName='CurrentOnlyPlan')][switch]$PrepareCurrentOnlyPlan,
	[Parameter(Mandatory,ParameterSetName='DisocclusionPair')][string]$DisocclusionPairManifest,
	[Parameter(Mandatory,ParameterSetName='NormalSequencePair')][string]$NormalSequenceCandidateCollection,
	[Parameter(Mandatory,ParameterSetName='NormalSequencePair')][string]$NormalSequenceFreshCollection,
	[Parameter(Mandatory,ParameterSetName='NormalSpatialPair')][string]$NormalSpatialCandidateCollection,
	[Parameter(Mandatory,ParameterSetName='NormalSpatialPair')][string]$NormalSpatialOffCollection,
	[Parameter(Mandatory,ParameterSetName='SelfTest')][switch]$SelfTest,
	[Parameter(ParameterSetName='SelfTest')][string]$SelfTestOutput,
	[Parameter(ParameterSetName='Score')][ValidateSet('FXAA','SMAA','CMAA2','MSAA','TAA','TemporalUpscale')]
	[string[]]$Modes=@('FXAA','SMAA','CMAA2','MSAA','TAA','TemporalUpscale')
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
if(!$IsWindows){throw 'This scorer uses the built-in Windows PNG decoder.'}
$frozenFixtureSha256='2ab4d4557f4f9a38069d21dfc314388248c153580bbd7d5662e32190caf60787'
$frozenFixturePath=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../Fixtures/PostProcessing/MovingEdgesPoses.json'))

# Pixel loops are typed .NET kernels. Native captures and reference arrays are
# immutable inputs. Only tiny result/provenance objects cross PowerShell.
$kernelSource=@'
using System;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using System.Security.Cryptography;
using System.Runtime.InteropServices;
using System.Collections.Generic;
namespace TerraEngine.Tests.PostProcessImageQuality
{
	public sealed class RgbImage
	{
		public int Width,Height;public double[] Rgb;
		public RgbImage(int width,int height,double[] rgb){Kernels.Need(width>0&&height>0&&rgb.Length==checked(width*height*3),"RGB extent mismatch");Kernels.Need(rgb.All(Kernels.Normalized),"Invalid normalized display-linear RGB");Width=width;Height=height;Rgb=rgb;}
	}
	public sealed class Frame
	{
		public string Sequence;public long Phase;public ulong Generation;public double[] Reference,Candidate;public byte[] Mask;
		public Frame(string sequence,long phase,ulong generation,double[] reference,byte[] mask,double[] candidate){Sequence=sequence;Phase=phase;Generation=generation;Reference=reference;Mask=mask;Candidate=candidate;}
	}
	public sealed class Score
	{
		public double EdgeAbsoluteErrorSum,EdgeMean,ShimmerAbsoluteChangeSum,ShimmerMean;public long EdgeSamples,ShimmerSamples;public string[] MaskSha256,ReferenceSha256;
	}
	public sealed class Comparison { public double EdgeRatioToOff;public double? ShimmerRatioToOff;public bool Passed; }
	public sealed class CurrentOnlyScore { public long Samples;public double MaximumLuminanceDifference,MeanLuminanceDifference;public bool Passed; }
	public sealed class ResetScore { public long Samples;public double MaximumLuminanceDifference;public double Limit=1.0/255;public bool Passed; }
	public static class Kernels
	{
		public static void Need(bool condition,string message){if(!condition)throw new InvalidDataException(message);}
		public static bool Normalized(double v){return !double.IsNaN(v)&&!double.IsInfinity(v)&&v>=0&&v<=1;}
		public static double Decode(double v){return v<=.04045?v/12.92:Math.Pow((v+.055)/1.055,2.4);}
		public static double Encode(double v){return v<=.0031308?v*12.92:1.055*Math.Pow(v,1.0/2.4)-.055;}
		public static string Hash(byte[] bytes){return Convert.ToHexString(SHA256.HashData(bytes)).ToLowerInvariant();}
		static string HashDoubles(double[] values){var bytes=new byte[checked(values.Length*8)];Buffer.BlockCopy(values,0,bytes,0,bytes.Length);if(!BitConverter.IsLittleEndian)for(int i=0;i<bytes.Length;i+=8)Array.Reverse(bytes,i,8);return Hash(bytes);}
		// Neumaier compensation keeps global sample-weighted reductions stable.
		struct Sum { double total,correction;public void Add(double v){double n=total+v;correction+=Math.Abs(total)>=Math.Abs(v)?(total-n)+v:(v-n)+total;total=n;}public double Value{get{return total+correction;}} }
		public static RgbImage Gray(int width,int height,double[] values){Need(values.Length==width*height,"Gray extent mismatch");var rgb=new double[values.Length*3];for(int i=0;i<values.Length;i++)for(int c=0;c<3;c++)rgb[i*3+c]=values[i];return new RgbImage(width,height,rgb);}
		public static double[] Luminance(RgbImage image){var a=new double[image.Width*image.Height];for(int i=0;i<a.Length;i++)a[i]=image.Rgb[i*3]*.2126+image.Rgb[i*3+1]*.7152+image.Rgb[i*3+2]*.0722;return a;}
		public static RgbImage Box4(RgbImage source)
		{
			// Decode first, then average each exact 4x4 RGB footprint. Luminance
			// conversion happens afterward; encoded-space filtering is never used.
			Need(source.Width%4==0&&source.Height%4==0,"Reference must be exactly 4x on each axis");int w=source.Width/4,h=source.Height/4;var rgb=new double[w*h*3];
			for(int y=0;y<h;y++)for(int x=0;x<w;x++)for(int c=0;c<3;c++){var sum=new Sum();for(int dy=0;dy<4;dy++)for(int dx=0;dx<4;dx++)sum.Add(source.Rgb[((y*4+dy)*source.Width+x*4+dx)*3+c]);rgb[(y*w+x)*3+c]=sum.Value/16;}return new RgbImage(w,h,rgb);
		}
		public static RgbImage Enlarge2(RgbImage source,int width,int height)
		{
			// Output pixel centers map to (x+.5)/2-.5 on the source grid.
			// Clamp the two source neighbors, without shifting either output image.
			Need(width==source.Width*2&&height==source.Height*2,"Temporal Off comparator must enlarge exactly 2x");var rgb=new double[width*height*3];
			for(int y=0;y<height;y++){double fy=(y+.5)*source.Height/height-.5;int y0=(int)Math.Floor(fy);double ty=fy-y0;int ya=Math.Clamp(y0,0,source.Height-1),yb=Math.Clamp(y0+1,0,source.Height-1);
				for(int x=0;x<width;x++){double fx=(x+.5)*source.Width/width-.5;int x0=(int)Math.Floor(fx);double tx=fx-x0;int xa=Math.Clamp(x0,0,source.Width-1),xb=Math.Clamp(x0+1,0,source.Width-1);
					for(int c=0;c<3;c++){double a=source.Rgb[(ya*source.Width+xa)*3+c]*(1-tx)+source.Rgb[(ya*source.Width+xb)*3+c]*tx,b=source.Rgb[(yb*source.Width+xa)*3+c]*(1-tx)+source.Rgb[(yb*source.Width+xb)*3+c]*tx;rgb[(y*width+x)*3+c]=a*(1-ty)+b*ty;}}}return new RgbImage(width,height,rgb);
		}
		public static byte[] EdgeMask(double[] reference,int width,int height,int[] crop)
		{
			// The seed uses four axial neighbors. Its dilation is a full 3x3
			// square clipped to the frozen crop, not a second axial-neighbor pass.
			Need(crop.Length==4&&reference.Length==width*height&&0<crop[0]&&crop[0]<crop[2]&&crop[2]<width&&0<crop[1]&&crop[1]<crop[3]&&crop[3]<height,"Invalid fixed interior crop");var seed=new byte[reference.Length];var mask=new byte[reference.Length];
			for(int y=crop[1];y<crop[3];y++)for(int x=crop[0];x<crop[2];x++){int i=y*width+x;if(Math.Abs(reference[i]-reference[i-1])>=.125||Math.Abs(reference[i]-reference[i+1])>=.125||Math.Abs(reference[i]-reference[i-width])>=.125||Math.Abs(reference[i]-reference[i+width])>=.125)seed[i]=1;}
			for(int y=crop[1];y<crop[3];y++)for(int x=crop[0];x<crop[2];x++)if(seed[y*width+x]!=0)for(int yy=Math.Max(crop[1],y-1);yy<Math.Min(crop[3],y+2);yy++)for(int xx=Math.Max(crop[0],x-1);xx<Math.Min(crop[2],x+2);xx++)mask[yy*width+xx]=1;
			Need(mask.Any(v=>v!=0),"Empty reference mask invalidates the frame");return mask;
		}
		public static Score Measure(Frame[] frames)
		{
			// Accumulate pixel samples globally rather than averaging frame means.
			// Shimmer subtracts each reference first and uses both masks' union.
			Need(frames.Length>=2,"Missing continuous frames");var keys=new HashSet<string>();int count=frames[0].Reference.Length;var edge=new Sum();var shimmer=new Sum();long ec=0,sc=0;var masks=new List<string>();var references=new List<string>();double[] previousError=null;Frame previous=null;
			foreach(var f in frames){Need(keys.Add(f.Sequence+"\0"+f.Phase+"\0"+f.Generation),"Duplicate phase/generation key");Need(f.Reference.Length==count&&f.Candidate.Length==count&&f.Mask.Length==count&&f.Mask.Any(v=>v!=0),"Incompatible common grid or empty mask");Need(f.Reference.All(Normalized)&&f.Candidate.All(Normalized)&&f.Mask.All(v=>v==0||v==1),"Invalid luminance or nonbinary mask");var error=new double[count];for(int i=0;i<count;i++){error[i]=f.Candidate[i]-f.Reference[i];if(f.Mask[i]!=0){edge.Add(Math.Abs(error[i]));ec++;}}masks.Add(Hash(f.Mask));references.Add(HashDoubles(f.Reference));
				if(previous!=null){Need(f.Sequence==previous.Sequence&&f.Generation==previous.Generation&&f.Phase==previous.Phase+1,"Nonadjacent phase or changed logical generation");for(int i=0;i<count;i++)if(f.Mask[i]!=0||previous.Mask[i]!=0){shimmer.Add(Math.Abs(error[i]-previousError[i]));sc++;}}previous=f;previousError=error;}
			return new Score{EdgeAbsoluteErrorSum=edge.Value,EdgeSamples=ec,EdgeMean=edge.Value/ec,ShimmerAbsoluteChangeSum=shimmer.Value,ShimmerSamples=sc,ShimmerMean=shimmer.Value/sc,MaskSha256=masks.ToArray(),ReferenceSha256=references.ToArray()};
		}
		public static Comparison Compare(Score candidate,Score off,bool temporal)
		{
			Need(candidate.MaskSha256.SequenceEqual(off.MaskSha256)&&candidate.ReferenceSha256.SequenceEqual(off.ReferenceSha256)&&candidate.EdgeSamples==off.EdgeSamples,"Candidate changed frozen reference/masks");Need(off.EdgeMean>0&&(!temporal||off.ShimmerMean>0),"Zero Off denominator invalidates fixture");double e=candidate.EdgeMean/off.EdgeMean;double? s=temporal?candidate.ShimmerMean/off.ShimmerMean:(double?)null;return new Comparison{EdgeRatioToOff=e,ShimmerRatioToOff=s,Passed=e<=.99&&(!temporal||s.Value<=.99)};
		}
		public static ResetScore FreshReset(RgbImage first,RgbImage fresh,int[] crop)
		{
			// Resets compare the maximum difference over every crop pixel, including
			// non-edge interiors. No registration, warp, or history approximation.
			Need(first.Width==fresh.Width&&first.Height==fresh.Height&&crop.Length==4&&0<=crop[0]&&crop[0]<crop[2]&&crop[2]<=first.Width&&0<=crop[1]&&crop[1]<crop[3]&&crop[3]<=first.Height,"Invalid reset/fresh extent/crop");var a=Luminance(first);var b=Luminance(fresh);double maximum=0;long samples=0;for(int y=crop[1];y<crop[3];y++)for(int x=crop[0];x<crop[2];x++){maximum=Math.Max(maximum,Math.Abs(a[y*first.Width+x]-b[y*first.Width+x]));samples++;}return new ResetScore{Samples=samples,MaximumLuminanceDifference=maximum,Passed=maximum<=1.0/255};
		}
		public static byte[] VisiblePolygon(int width,int height,double[][] polygons,double[] depths,int selected)
		{
			// Canonical unjittered geometry defines masks before reading candidates.
			Need(polygons.Length==depths.Length&&selected>=0&&selected<polygons.Length,"Missing visibility geometry");
			foreach(var polygon in polygons)Need(polygon.Length>=6&&polygon.Length%2==0&&polygon.All(double.IsFinite),"Invalid projected polygon");Need(depths.All(double.IsFinite),"Invalid projected depth");
			var mask=new byte[checked(width*height)];
			for(int y=0;y<height;y++)for(int x=0;x<width;x++){int visible=-1;double near=double.PositiveInfinity;
				for(int p=0;p<polygons.Length;p++){var v=polygons[p];bool inside=false;
					for(int a=0,b=v.Length-2;a<v.Length;b=a,a+=2)if((v[a+1]>y+.5)!=(v[b+1]>y+.5)&&(x+.5<(v[b]-v[a])*(y+.5-v[a+1])/(v[b+1]-v[a+1])+v[a]))inside=!inside;
					if(inside&&depths[p]<near){near=depths[p];visible=p;}}
				if(visible==selected)mask[y*width+x]=1;}return mask;
		}
		public static byte[] ValidityMask(byte[] previous,byte[] current,bool replacement,RgbImage reference,int[] crop)
		{
			int w=reference.Width,h=reference.Height;Need(previous.Length==w*h&&current.Length==w*h&&previous.All(v=>v<=1)&&current.All(v=>v<=1),"Invalid visibility mask");
			Need(crop.Length==4&&crop[0]>=2&&crop[1]>=2&&crop[2]<=w-2&&crop[3]<=h-2&&crop[0]<crop[2]&&crop[1]<crop[3],"Invalid validity crop");
			var baseMask=new byte[w*h];for(int i=0;i<baseMask.Length;i++)baseMask[i]=(byte)(replacement?current[i]:(previous[i]!=0&&current[i]==0?1:0));
			var l=Luminance(reference);var edges=new byte[w*h];for(int y=1;y<h-1;y++)for(int x=1;x<w-1;x++){int i=y*w+x;if(Math.Abs(l[i]-l[i-1])>=.125||Math.Abs(l[i]-l[i+1])>=.125||Math.Abs(l[i]-l[i-w])>=.125||Math.Abs(l[i]-l[i+w])>=.125)edges[i]=1;}
			var result=new byte[w*h];for(int y=crop[1];y<crop[3];y++)for(int x=crop[0];x<crop[2];x++){bool valid=true;for(int dy=-2;dy<=2;dy++)for(int dx=-2;dx<=2;dx++)if(baseMask[(y+dy)*w+x+dx]==0||edges[(y+dy)*w+x+dx]!=0)valid=false;if(valid)result[y*w+x]=1;}
			Need(result.Any(v=>v!=0),"Empty eroded validity domain invalidates the fixture");return result;
		}
		public static CurrentOnlyScore MaskedCurrentOnly(RgbImage candidate,RgbImage reference,byte[] mask)
		{
			Need(candidate.Width==reference.Width&&candidate.Height==reference.Height&&mask.Length==candidate.Width*candidate.Height&&mask.All(v=>v<=1),"Current-only grid mismatch");
			var a=Luminance(candidate);var b=Luminance(reference);long count=0;double max=0;var sum=new Sum();for(int i=0;i<mask.Length;i++)if(mask[i]!=0){count++;double error=Math.Abs(a[i]-b[i]);sum.Add(error);max=Math.Max(max,error);}
			Need(count>0,"Empty current-only mask");return new CurrentOnlyScore{Samples=count,MaximumLuminanceDifference=max,MeanLuminanceDifference=sum.Value/count,Passed=max<=1.0/255};
		}
		public static long ChangedCodes(RgbImage candidate,RgbImage off,byte[] mask,string encoding)
		{
			Need(candidate.Width==off.Width&&candidate.Height==off.Height&&mask.Length==candidate.Width*candidate.Height&&mask.Any(v=>v!=0)&&mask.All(v=>v<=1)&&(encoding=="srgb"||encoding=="linear"),"Changed-code grid/mask/transfer mismatch");
			long count=0;for(int i=0;i<mask.Length;i++)if(mask[i]!=0){bool changed=false;for(int c=0;c<3;c++){double a=candidate.Rgb[i*3+c],b=off.Rgb[i*3+c];if(encoding=="srgb"){a=Encode(a);b=Encode(b);}if(Math.Round(a*255,MidpointRounding.AwayFromZero)!=Math.Round(b*255,MidpointRounding.AwayFromZero))changed=true;}if(changed)count++;}return count;
		}

		// GDI+ is Windows' built-in decoder. Use the non-ICM entry after strict
		// PNG metadata/CRC preflight; no implicit profile/gamma conversion occurs.
		[StructLayout(LayoutKind.Sequential)]struct Startup{public uint Version;public IntPtr Callback;public int SuppressThread,SuppressCodecs;}
		[StructLayout(LayoutKind.Sequential)]struct Rect{public int X,Y,Width,Height;}
		[StructLayout(LayoutKind.Sequential)]struct BitmapData{public uint Width,Height;public int Stride,Format;public IntPtr Scan0;public UIntPtr Reserved;}
		[DllImport("gdiplus.dll",ExactSpelling=true)]static extern int GdiplusStartup(out UIntPtr token,ref Startup input,IntPtr output);
		[DllImport("gdiplus.dll",ExactSpelling=true)]static extern void GdiplusShutdown(UIntPtr token);
		[DllImport("gdiplus.dll",ExactSpelling=true,CharSet=CharSet.Unicode)]static extern int GdipCreateBitmapFromFile(string path,out IntPtr bitmap);
		[DllImport("gdiplus.dll",ExactSpelling=true)]static extern int GdipDisposeImage(IntPtr image);
		[DllImport("gdiplus.dll",ExactSpelling=true)]static extern int GdipBitmapLockBits(IntPtr bitmap,ref Rect rect,uint flags,int format,out BitmapData data);
		[DllImport("gdiplus.dll",ExactSpelling=true)]static extern int GdipBitmapUnlockBits(IntPtr bitmap,ref BitmapData data);
		static uint Be32(byte[] b,int i){return((uint)b[i]<<24)|((uint)b[i+1]<<16)|((uint)b[i+2]<<8)|b[i+3];}
		static uint Crc(byte[] b,int start,int length){uint c=0xffffffff;for(int i=start;i<start+length;i++){c^=b[i];for(int n=0;n<8;n++)c=(c&1)!=0?(c>>1)^0xedb88320:c>>1;}return~c;}
		static void Preflight(byte[] b,int width,int height,string encoding)
		{
			Need(b.Length>=8&&b.Take(8).SequenceEqual(new byte[]{137,80,78,71,13,10,26,10})&&(encoding=="srgb"||encoding=="linear"),"Unsupported PNG/transfer");bool header=false,ended=false;int offset=8;
			while(offset<b.Length){Need(offset<=b.Length-12,"Truncated PNG chunk");uint length=Be32(b,offset);Need(length<=int.MaxValue&&(long)offset+12+length<=b.Length,"Truncated PNG payload");int n=(int)length,end=offset+8+n;string kind=Encoding.ASCII.GetString(b,offset+4,4);Need(Crc(b,offset+4,n+4)==Be32(b,end),"PNG CRC mismatch");Need(header||kind=="IHDR","First PNG chunk must be IHDR");
				if(kind=="IHDR"){Need(!header&&n==13,"Duplicate/malformed PNG header");header=true;Need(Be32(b,offset+8)==width&&Be32(b,offset+12)==height,"PNG native extent mismatch");Need(b[offset+16]==8&&(b[offset+17]==2||b[offset+17]==6)&&b[offset+18]==0&&b[offset+19]==0&&b[offset+20]==0,"Unsupported PNG color/depth/interlace");}
				else if(kind=="iCCP")throw new InvalidDataException("Embedded ICC requires explicit common-space conversion");else if(kind=="sRGB")Need(encoding=="srgb","PNG transfer conflicts with native metadata");else if(kind=="gAMA")Need(n==4&&Be32(b,offset+8)==(encoding=="srgb"?45455u:100000u),"PNG gamma conflicts with native metadata");else if(kind=="IEND"){Need(end+4==b.Length,"Trailing PNG bytes");ended=true;break;}else if(kind!="IDAT"&&char.IsUpper(kind[0]))throw new InvalidDataException("Unsupported critical PNG chunk");offset=end+4;}
			Need(header&&ended,"Incomplete PNG");
		}
		public static RgbImage Load(string path,string format,string encoding,int width,int height,string expectedHash)
		{
			Need(width>0&&width<=2560&&height>0&&height<=1440,"Extent outside fixed protocol");
			// Hold a read-only share throughout hashing and native decode, so neither
			// replacement nor writing can change the file between those operations.
			using(var file=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read))
			{
				Need(file.Length<=128*1024*1024,"Capture exceeds fixed byte bound");var bytes=new byte[checked((int)file.Length)];file.ReadExactly(bytes);Need(Hash(bytes)==expectedHash,"Capture SHA mismatch");var rgb=new double[checked(width*height*3)];
				if(format=="RGBA32F"){Need(encoding=="linear"&&bytes.Length==checked(width*height*16),"RGBA32F extent/transfer mismatch");for(int i=0;i<width*height;i++){float alpha=BitConverter.ToSingle(bytes,i*16+12);Need(!float.IsNaN(alpha)&&Math.Abs(alpha-1)<=1e-6,"Opaque fixture needs alpha one");for(int c=0;c<3;c++)rgb[i*3+c]=BitConverter.ToSingle(bytes,i*16+c*4);}return new RgbImage(width,height,rgb);}
				Need(format=="PNG8","Unsupported lossless format");Preflight(bytes,width,height,encoding);var startup=new Startup{Version=1};UIntPtr token;Need(GdiplusStartup(out token,ref startup,IntPtr.Zero)==0,"Windows decoder startup failed");IntPtr bitmap=IntPtr.Zero;
				try{Need(GdipCreateBitmapFromFile(path,out bitmap)==0,"Windows PNG decoding failed");var rect=new Rect{Width=width,Height=height};BitmapData data;Need(GdipBitmapLockBits(bitmap,ref rect,1,2498570,out data)==0,"Windows PNG pixel access failed");
					try{var row=new byte[checked(width*4)];for(int y=0;y<height;y++){Marshal.Copy(IntPtr.Add(data.Scan0,checked(y*data.Stride)),row,0,row.Length);for(int x=0;x<width;x++){Need(row[x*4+3]==255,"Opaque fixture rejects translucent/premultiplied pixels");for(int c=0;c<3;c++){double v=row[x*4+2-c]/255.0;rgb[(y*width+x)*3+c]=encoding=="srgb"?Decode(v):v;}}}}
					finally{Need(GdipBitmapUnlockBits(bitmap,ref data)==0,"Windows PNG pixel release failed");}}
				finally{if(bitmap!=IntPtr.Zero)GdipDisposeImage(bitmap);GdiplusShutdown(token);}return new RgbImage(width,height,rgb);
			}
		}

		// Synthetic images below exercise numeric/decoder invariants only. They
		// cannot enter the native manifest gate or claim real AA quality.
		static void BeWrite(Stream s,uint v){s.WriteByte((byte)(v>>24));s.WriteByte((byte)(v>>16));s.WriteByte((byte)(v>>8));s.WriteByte((byte)v);}
		static void Chunk(Stream s,string kind,byte[] payload){BeWrite(s,(uint)payload.Length);var data=Encoding.ASCII.GetBytes(kind).Concat(payload).ToArray();s.Write(data);BeWrite(s,Crc(data,0,data.Length));}
		public static byte[] SyntheticPng(int width,int height,byte[] pixels,int filter)
		{
			Need(filter>=0&&filter<=4&&pixels.Length==width*height*4,"Synthetic PNG input mismatch");int stride=width*4;
			using(var raw=new MemoryStream()){for(int y=0;y<height;y++){raw.WriteByte((byte)filter);for(int i=0;i<stride;i++){int left=i>=4?pixels[y*stride+i-4]:0,up=y>0?pixels[(y-1)*stride+i]:0,ul=y>0&&i>=4?pixels[(y-1)*stride+i-4]:0;int p=left+up-ul,pa=Math.Abs(p-left),pb=Math.Abs(p-up),pc=Math.Abs(p-ul);int predictor=filter==1?left:filter==2?up:filter==3?(left+up)/2:filter==4?(pa<=pb&&pa<=pc?left:pb<=pc?up:ul):0;raw.WriteByte((byte)((pixels[y*stride+i]-predictor)&255));}}
				using(var compressed=new MemoryStream()){using(var z=new ZLibStream(compressed,CompressionLevel.Optimal,true))z.Write(raw.ToArray());using(var output=new MemoryStream()){output.Write(new byte[]{137,80,78,71,13,10,26,10});using(var header=new MemoryStream()){BeWrite(header,(uint)width);BeWrite(header,(uint)height);header.Write(new byte[]{8,6,0,0,0});Chunk(output,"IHDR",header.ToArray());}Chunk(output,"IDAT",compressed.ToArray());Chunk(output,"IEND",Array.Empty<byte>());return output.ToArray();}}}
		}
		public static byte[] SyntheticGamma(byte[] png,uint gamma)
		{
			// Numerical test helper: insert a correctly CRC-tagged gamma declaration
			// immediately after IHDR, so conflicting metadata is rejected explicitly.
			using(var output=new MemoryStream())
			{ output.Write(png,0,33);using(var payload=new MemoryStream()){BeWrite(payload,gamma);Chunk(output,"gAMA",payload.ToArray());}output.Write(png,33,png.Length-33);return output.ToArray(); }
		}
				// Correlate native bytes with the decoded normal PNG independently of
		// its file hash. Only declared modern linear/sRGB transfers are accepted.
		public static void VerifyNormalNative(byte[] raw,RgbImage png,int format,int sourceEncoding,int deliveredEncoding)
		{
			Need(sourceEncoding==1||sourceEncoding==2,"Normal sequence requires explicit color transfer");
			Need(deliveredEncoding==2,"Normal sequence PNG must declare sRGB delivery");
			int stride=format==37||format==43||format==44||format==50?4:format==97?8:format==109?16:0;
			Need(stride!=0&&raw.Length==checked(png.Width*png.Height*stride),"Native color byte format/extent differs");
			Need(!(sourceEncoding==1&&(format==43||format==50)),"sRGB stored pixels declared linear");
			for(int i=0;i<png.Width*png.Height;i++)for(int c=0;c<4;c++)
			{
				int channel=(format==44||format==50)&&c<3?2-c:c;float v=stride==4?raw[i*stride+channel]/255f:stride==8?(float)BitConverter.UInt16BitsToHalf(BitConverter.ToUInt16(raw,i*stride+c*2)):BitConverter.ToSingle(raw,i*stride+c*4);
				Need(float.IsFinite(v),"Nonfinite native normal color");v=Math.Clamp(v,0,1);
				if(c<3&&sourceEncoding==1)v=v<=.0031308f?12.92f*v:1.055f*MathF.Pow(v,1f/2.4f)-.055f;
				int expected=(int)Math.Clamp(v*255f+.5f,0,255);int actual=c==3?255:(int)Math.Round(Encode(png.Rgb[i*3+c])*255);
				Need(expected==actual,"Native bytes and decoded normal PNG differ");
			}
		}
		public static byte[] MotionInterior(byte[] coverage,int width,int height)
		{
			Need(coverage.Length==checked(width*height),"Motion coverage grid differs");
			var result=new byte[coverage.Length];
			// The frozen polygon is unjittered. Use its two-pixel interior so an
			// edge sample moved onto an adjacent surface cannot change ownership.
			for(int y=2;y<height-2;y++)for(int x=2;x<width-2;x++)
			{
				bool interior=true;
				for(int dy=-2;dy<=2&&interior;dy++)for(int dx=-2;dx<=2;dx++)
					if(coverage[(y+dy)*width+x+dx]==0){interior=false;break;}
				if(interior)result[y*width+x]=1;
			}
			return result;
		}
		public static long[] VerifyNormalMotion(byte[] raw,int width,int height,byte[] ribbon,byte[] thin,float thinDepth,bool replacement)
		{
			Need(raw.Length==checked(width*height*16)&&ribbon.Length==width*height&&thin.Length==width*height,"Motion internal grid/byte size differs");long rp=0,rv=0,tp=0,tv=0;
			for(int i=0;i<width*height;i++)
			{
				for(int c=0;c<4;c++)Need(float.IsFinite(BitConverter.ToSingle(raw,i*16+c*4)),"Nonfinite native motion component");
				float valid=BitConverter.ToSingle(raw,i*16+12);Need(valid==0||valid==1,"Motion validity W is not binary");
				if(ribbon[i]!=0){rp++;if(valid==1)rv++;if(replacement)Need(valid==0,"Replacement owner retained previous motion");}
				// The subpixel thin polygon has no eroded interior. Check the actual
				// previous projected depth to distinguish it from surrounding surfaces.
				if(thin[i]!=0){tp++;if(valid==1&&Math.Abs(BitConverter.ToSingle(raw,i*16+8)-thinDepth)<1e-5f)tv++;}
			}
			Need(rp>0&&tp>0&&tv>0&&(replacement||rv>0),"Missing nonempty native ribbon/thin motion or next-frame recovery");return new[]{rp,rv,tp,tv};
		}
				// Geometry-only edge eligibility avoids choosing favorable pixels from
		// either candidate image. Every visible object uses the same crop/kernel.
		public static byte[] GeometryEdges(byte[][] coverage,int width,int height,int[] crop)
		{
			Need(coverage.Length>0,"No frozen geometry coverage");var mask=new byte[checked(width*height)];
			foreach(var objectMask in coverage)
			{
				Need(objectMask.Length==mask.Length&&objectMask.All(v=>v<=1),"Invalid frozen geometry coverage");
				if(!objectMask.Any(v=>v!=0))continue;var luma=Array.ConvertAll(objectMask,v=>(double)v);byte[] edge;
				try{edge=EdgeMask(luma,width,height,crop);}catch(InvalidDataException e)when(e.Message=="Empty reference mask invalidates the frame"){continue;}
				for(int i=0;i<mask.Length;i++)mask[i]|=edge[i];
			}
			Need(mask.Any(v=>v!=0),"Empty frozen geometry edge domain");return mask;
		}
		public static long ChangedEligibleCodes(RgbImage a,RgbImage b,byte[] mask)
		{
			Need(a.Width==b.Width&&a.Height==b.Height&&mask.Length==a.Width*a.Height,"Spatial pair grid differs");long changed=0;
			for(int p=0;p<mask.Length;p++)if(mask[p]!=0)for(int c=0;c<3;c++)if((int)Math.Round(Encode(a.Rgb[p*3+c])*255)!=(int)Math.Round(Encode(b.Rgb[p*3+c])*255)){changed++;break;}return changed;
		}
		public static void CheckKnownCrc(){var bytes=Encoding.ASCII.GetBytes("123456789");Need(Crc(bytes,0,bytes.Length)==0xcbf43926,"CRC polynomial does not match its independent known vector");}
		public static RgbImage SyntheticRaster(int width,int height,int phase)
		{
			var v=new double[width*height];for(int y=0;y<height;y++)for(int x=0;x<width;x++){double xx=(x+.5)*64/width,yy=(y+.5)*36/height;double color=xx>19.375+.4375*yy+phase*.3125?.85:.04;double rail=39.125+phase*.375+yy*.125;if(rail<=xx&&xx<rail+.75)color=.01;v[y*width+x]=color;}return Gray(width,height,v);
		}
	}
}
'@
Add-Type -TypeDefinition $kernelSource
$K=[TerraEngine.Tests.PostProcessImageQuality.Kernels]

function Require-Aa([bool]$Condition,[string]$Message){if(!$Condition){throw [IO.InvalidDataException]::new($Message)}}
function Test-AaInteger($Value){return $Value -is [int] -or $Value -is [long] -or $Value -is [uint32] -or $Value -is [uint64]}
function Test-AaFlag($Value,[bool]$Expected){return $Value -is [bool] -and $Value -eq $Expected}
function Read-AaNativeIdentity($Record,$Expected,[hashtable]$NativeMap,[bool]$Capture=$true){
	Require-Aa ((Test-AaInteger $Record.phase) -and $Record.phase -ge 0 -and (Test-AaInteger $Record.viewGeneration) -and $Record.viewGeneration -gt 0) 'Missing typed phase/logical generation'
	Require-Aa ($Record.sequence -is [string] -and $Record.poseSha256 -is [string] -and $Record.sequence -ceq $Expected.sequence -and $Record.phase -eq $Expected.phase -and $Record.viewGeneration -eq $Expected.viewGeneration -and $Record.poseSha256 -ceq $Expected.poseSha256) 'Missing/mismatched frozen phase/generation/pose'
	if($Capture){Require-Aa ((Test-AaFlag $Record.nativeBackendReadback $true) -and (Test-AaFlag $Record.deterministicFallback $false)) 'Synthetic/fallback capture cannot qualify AA'}else{Require-Aa (Test-AaFlag $Record.nativeRenderAccepted $true) 'Missing accepted warmup receipt'}
	$identity=@($Record.nativeRendererSession,$Record.nativeViewId,$Record.nativeViewGeneration)
	foreach($v in $identity){$n=[uint64]0;Require-Aa ($v -is [string] -and $v -cmatch '^(0|[1-9][0-9]*)$' -and [uint64]::TryParse($v,[Globalization.NumberStyles]::None,[Globalization.CultureInfo]::InvariantCulture,[ref]$n)) 'Native identity is not canonical unsigned decimal'}
	Require-Aa ([uint64]$identity[0] -gt 0 -and [uint64]$identity[2] -gt 0) 'Native session/generation must be nonzero; output zero remains valid'
	$key=[string]$Record.viewGeneration
	if($NativeMap.ContainsKey($key)){Require-Aa (($NativeMap[$key]-join '|') -ceq ($identity-join '|')) 'Logical generation changed native identity'}else{foreach($prior in $NativeMap.Values){Require-Aa (($prior-join '|') -cne ($identity-join '|')) 'New logical view reused native identity'};$NativeMap[$key]=$identity}
	return ,$identity
}
function Resolve-AaInput([string]$Root,[string]$Relative){$path=[IO.Path]::GetFullPath((Join-Path $Root $Relative));Require-Aa ($path.StartsWith($Root.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) 'Input escapes owned evidence';return $path}
function Test-AaExtent($Value,[int[]]$Expected){return $Value -is [Array] -and $Value.Count -eq 2 -and (Test-AaInteger $Value[0]) -and (Test-AaInteger $Value[1]) -and $Value[0] -eq $Expected[0] -and $Value[1] -eq $Expected[1]}
function Read-AaImage([string]$Root,$Record,[int[]]$Extent){Require-Aa ((Test-AaExtent $Record.extent $Extent) -and $Record.colorSpace -is [string] -and $Record.signalDomain -is [string] -and $Record.colorSpace -ceq 'BT709' -and $Record.signalDomain -ceq 'display-referred') 'Incompatible native extent/domain/space';Require-Aa ($Record.file -is [string] -and $Record.format -is [string] -and $Record.encoding -is [string] -and $Record.sha256 -is [string] -and $Record.sha256 -cmatch '^[0-9a-f]{64}$') 'Missing typed immutable capture fields';return $K::Load((Resolve-AaInput $Root $Record.file),$Record.format,$Record.encoding,$Extent[0],$Extent[1],$Record.sha256)}
function Get-AaConfiguration([string]$Name){
	if($Name -ceq 'Reference4x'){return @{mode='Off';sampleCount=1;internalExtent=@(2560,1440);outputExtent=@(2560,1440)}}
	if($Name -ceq 'OffHalf'){return @{mode='Off';sampleCount=1;internalExtent=@(320,180);outputExtent=@(320,180)}}
	if($Name -ceq 'OffNative'){return @{mode='Off';sampleCount=1;internalExtent=@(640,360);outputExtent=@(640,360)}}
	return @{mode=$Name;sampleCount=$(if($Name -ceq 'MSAA'){4}else{1});internalExtent=$(if($Name -ceq 'TemporalUpscale'){@(320,180)}else{@(640,360)});outputExtent=@(640,360)}
}
function Test-AaConfiguration($Actual,$Expected){return $Actual -is [Collections.IDictionary] -and $Actual.Count -eq 4 -and $Actual.mode -is [string] -and $Actual.mode -ceq $Expected.mode -and (Test-AaInteger $Actual.sampleCount) -and $Actual.sampleCount -eq $Expected.sampleCount -and (Test-AaExtent $Actual.internalExtent $Expected.internalExtent) -and (Test-AaExtent $Actual.outputExtent $Expected.outputExtent)}
function Read-AaRun([string]$Name,$Run,$Fixture){
	$config=Get-AaConfiguration $Name;Require-Aa ((Test-AaConfiguration $Run.effective $config) -and $Run.controlsSha256 -is [string] -and $Run.controlsSha256 -ceq $Fixture.controlsSha256) 'Mode/sample/extents/unrelated controls changed';$map=@{}
	Require-Aa ($Run.warmupRenderReceipts.Count -eq 64) 'Missing fixed warmup receipts'
	for($i=0;$i -lt 64;$i++){$null=Read-AaNativeIdentity $Run.warmupRenderReceipts[$i] $Fixture.poses[$i] $map $false;Require-Aa (Test-AaConfiguration $Run.warmupRenderReceipts[$i].effective $config) 'Mode changed during warmup'}
	Require-Aa ($Run.frames.Count -eq 120) 'Missing/extra continuous captures';$records=@{}
	foreach($f in $Run.frames){Require-Aa ((Test-AaInteger $f.phase) -and $f.phase -ge 64 -and $f.phase -lt 184 -and !$records.ContainsKey([string]$f.phase)) 'Unexpected/duplicate phase';$null=Read-AaNativeIdentity $f $Fixture.poses[[int]$f.phase] $map;Require-Aa (Test-AaConfiguration $f.effective $config) 'Measured effective mode changed';$nativeFrame=[uint64]0;Require-Aa ($f.backendFrameId -is [string] -and $f.backendFrameId -cmatch '^[1-9][0-9]*$' -and [uint64]::TryParse($f.backendFrameId,[Globalization.NumberStyles]::None,[Globalization.CultureInfo]::InvariantCulture,[ref]$nativeFrame)) 'Missing full-width native frame ID';$records[[string]$f.phase]=$f}
	return @{configuration=$config;records=$records;actualNativeIdentities=$map}
}
function Read-AaResetPairs([string]$Root,$Pairs,$Fixture,[string[]]$Selected){
	$results=[Collections.Generic.List[object]]::new();$seen=@{}
	foreach($p in $Pairs){Require-Aa ($p.mode -cin @('TAA','TemporalUpscale') -and $p.mode -cin $Selected -and $p.reason -cin @('cut','resize')) 'Unexpected reset pair';$key=$p.mode+'|'+$p.reason;Require-Aa (!$seen.ContainsKey($key)) 'Duplicate reset pair';$seen[$key]=$true
		$spec=$Fixture.separateSequences[$p.reason];$expected=$spec.frames[[int]$spec.resetPhase];$map=@{};$firstId=Read-AaNativeIdentity $p.first $expected $map
		$freshExpected=@{sequence=$p.reason+'-fresh';phase=$expected.phase;viewGeneration=$spec.freshLogicalViewGeneration;poseSha256=$expected.poseSha256};$freshId=Read-AaNativeIdentity $p.fresh $freshExpected $map;Require-Aa (($firstId-join '|') -cne ($freshId-join '|')) 'Fresh replay reused actual native view'
		$resetConfig=Get-AaConfiguration $p.mode;$resetConfig.outputExtent=[int[]]$expected.pose.outputExtent
		if($p.mode -ceq 'TemporalUpscale'){
			Require-Aa ($resetConfig.outputExtent[0]%2 -eq 0 -and $resetConfig.outputExtent[1]%2 -eq 0) 'Reset extent cannot use the required half-resolution temporal input'
			$resetConfig.internalExtent=[int[]]@(($resetConfig.outputExtent[0]/2),($resetConfig.outputExtent[1]/2))
		}else{$resetConfig.internalExtent=[int[]]$resetConfig.outputExtent}
		Require-Aa ((Test-AaConfiguration $p.first.effective $resetConfig) -and (Test-AaConfiguration $p.fresh.effective $resetConfig)) 'Reset/fresh actual mode, sample count or extents changed'
		foreach($field in @('poseSha256','simulationStateSha256','effectiveSettingsSha256')){Require-Aa ($p.first[$field] -is [string] -and $p.fresh[$field] -is [string] -and $p.first[$field] -cmatch '^[0-9a-f]{64}$' -and $p.first[$field] -ceq $p.fresh[$field]) "Reset/fresh changed $field"}
		Require-Aa ((Test-AaExtent $p.first.extent $expected.pose.outputExtent) -and (Test-AaExtent $p.fresh.extent $expected.pose.outputExtent) -and (Test-AaFlag $p.first.firstEffectiveFrameAfterReset $true) -and (Test-AaInteger $p.fresh.acceptedViewFrameIndex) -and $p.fresh.acceptedViewFrameIndex -eq 0 -and (Test-AaInteger $p.first.jitterPhase) -and (Test-AaInteger $p.fresh.jitterPhase) -and $p.first.jitterPhase -eq 0 -and $p.fresh.jitterPhase -eq 0) 'Not matching first effective/jitter frames'
		$score=$K::FreshReset((Read-AaImage $Root $p.first $expected.pose.outputExtent),(Read-AaImage $Root $p.fresh $expected.pose.outputExtent),[int[]]$spec.crop);$results.Add(@{mode=$p.mode;reason=$p.reason;firstNativeIdentity=$firstId;freshNativeIdentity=$freshId;score=$score})}
	foreach($mode in $Selected){if($mode -cin @('TAA','TemporalUpscale')){foreach($reason in @('cut','resize')){Require-Aa ($seen.ContainsKey($mode+'|'+$reason)) 'Missing first/fresh cut or resize pair'}}};return ,$results.ToArray()
}
function Invoke-AaScore([string]$Path,[string[]]$Selected){
	Require-Aa ($Selected.Count -gt 0 -and @($Selected|Select-Object -Unique).Count -eq $Selected.Count) 'Missing/duplicate selected mode';$root=[IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($Path));$m=Get-Content -LiteralPath $Path -Raw|ConvertFrom-Json -AsHashtable
	Require-Aa ((Test-AaInteger $m.schemaVersion) -and $m.schemaVersion -eq 1 -and $m.evidenceKind -is [string] -and $m.evidenceKind -ceq 'NativeBackendReadback') 'Synthetic input cannot qualify native AA'
	Require-Aa ($m.fixtureFile -is [string] -and $m.fixtureSha256 -is [string]) 'Missing frozen fixture identity'
	$fixturePath=Resolve-AaInput $root $m.fixtureFile;Require-Aa ($m.fixtureSha256 -ceq $frozenFixtureSha256 -and (Get-FileHash -LiteralPath $fixturePath -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $frozenFixtureSha256) 'Frozen fixture hash changed';$f=Get-Content -LiteralPath $fixturePath -Raw|ConvertFrom-Json -AsHashtable
	Require-Aa ($f.schemaVersion -eq 1 -and $f.fixtureId -ceq 'moving-edges-v1' -and $f.status -ceq 'FrozenFixture' -and ($f.outputExtent-join ',') -ceq '640,360' -and $f.referenceScale -eq 4 -and $f.simulationHz -eq 60 -and $f.warmupCount -eq 64 -and ($f.continuousPhases-join ',') -ceq ((64..183)-join ',') -and ($f.crop-join ',') -ceq '48,32,592,328') 'Fixed quality protocol changed'
	$comparators=@('OffNative');if($Selected -ccontains 'TemporalUpscale'){$comparators+='OffHalf'};$runs=@{};$native=@{}
	foreach($name in @('Reference4x')+$comparators+$Selected){$run=Read-AaRun $name $m.runs[$name] $f;$runs[$name]=$run;$native[$name]=$run.actualNativeIdentities}
	# Prepare reference-only masks once, before loading candidate pixels.
	$reference=[Collections.Generic.List[object]]::new()
	foreach($phase in 64..183){$image=$K::Box4((Read-AaImage $root $runs.Reference4x.records[[string]$phase] @(2560,1440)));$luma=$K::Luminance($image);$mask=$K::EdgeMask($luma,640,360,[int[]]$f.crop);$reference.Add(@{phase=$phase;luma=$luma;mask=$mask})}
	$scores=@{}
	foreach($name in $comparators+$Selected){$run=$runs[$name];$frames=[Collections.Generic.List[TerraEngine.Tests.PostProcessImageQuality.Frame]]::new();foreach($ref in $reference){$image=Read-AaImage $root $run.records[[string]$ref.phase] $run.configuration.outputExtent;if($name -ceq 'OffHalf'){$image=$K::Enlarge2($image,640,360)};$frames.Add([TerraEngine.Tests.PostProcessImageQuality.Frame]::new('continuous',$ref.phase,1,$ref.luma,$ref.mask,$K::Luminance($image)))};$scores[$name]=$K::Measure($frames.ToArray())}
	$comparisons=@{};$passed=$true;foreach($name in $Selected){$off=if($name -ceq 'TemporalUpscale'){'OffHalf'}else{'OffNative'};$comparison=$K::Compare($scores[$name],$scores[$off],($name -cin @('TAA','TemporalUpscale')));$comparisons[$name]=@{comparator=$off;score=$comparison};$passed=$passed -and $comparison.Passed}
	$pairs=if($m.ContainsKey('resetPairs')){$m.resetPairs}else{@()};$resets=Read-AaResetPairs $root $pairs $f $Selected;foreach($r in $resets){$passed=$passed -and $r.score.Passed}
	return @{scope='PostProcessImageQualityScoring';host='PowerShell7-.NET-WindowsGDIPlus';rendererLaunchedByScorer=$false;status=$(if($passed){'PassedMeasuredSubset'}else{'FailedMeasuredSubset'});qualificationComplete=$false;qualificationPending=@('Native capture and effective-configuration validation','Separate native disocclusion and invalid-motion checks','Integrated engine/editor/export acceptance');fixtureSha256=$frozenFixtureSha256;actualNativeIdentities=$native;selectedModes=$Selected;rawScores=$scores;comparisons=$comparisons;resetPairs=$resets}
}
# Matrix input protocol (distinct from archived standalone manifests):
# matrix-quality-<caseId>.json, schema1, fixtureId game-view-graphics-quality-input-v1,
# runNonce/caseId/hostType/hostManifestSha256, sourceImage (image record), frames[].
# Each frame: sequence,sampleIndex,poseSha256,candidate,reference; continuous also off.
# Images reuse file/format/encoding/extent/colorSpace/signalDomain/sha256 and add
# nativePath/nativeSha256/imageStage. Native JSON uses the matrix native protocol
# and content{sequence,sampleIndex,poseSha256}, execution{historyValid,jitterPhase,
# historyOwner}; content.actualOwnerProofPath/Sha must identify the frozen owners.
# Continuous has candidate+off rows0..183 and reference4x rows64..183; cut,
# resize and odd-resize each have4candidate rows and a separate *-fresh row0.
# Disocclusion/invalid-motion retain all33/40candidate rows respectively and a
# current-only reference at16/32. oddResizePose{path,sha256} pins the complete
# independently derived odd pose record before capture. sourceImage is one exact
# decoded candidate image joined to the native normal-output case capture.
# Host manifests predeclare imageProbes.{eligible-coarse,hud}{poseSha256,
# outputExtent,crop}; supporting rows carry candidate+rate-Off reference images.
# Invalid-motion adds validity{file,sha256,extent,channel='previous-owner-validity',
# nativePath,nativeSha256}; bytes are actual uint8 0/1 readback on the output grid.
# Native captures must include the corresponding motion-validity row with exact
# frameId/raster targetGeneration/path/hash/completed/backendReadback fields.
# Both replacement32 and recovery33 need this readback. The frozen thin rigid
# surface is the independent positive validity witness; do not synthesize flags.
# The geometric mask is always independently derived from frozen geometry, not
# supplied by the candidate. Its eroded replacement interior can be empty for
# the frozen thin ribbon; that is Unverified, never a relaxed erosion.
function Read-MatrixJson([string]$Path){
	if(!(Test-Path -LiteralPath $Path -PathType Leaf)){throw [IO.FileNotFoundException]::new("Missing matrix artifact: $Path")}
	return Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json -AsHashtable
}
function Read-MatrixArtifact([string]$Root,[string]$Path,[string]$Hash){
	Require-Aa ($Hash -cmatch '^[0-9a-f]{64}$') 'Missing exact artifact hash'
	$full=Resolve-AaInput $Root $Path
	if(!(Test-Path -LiteralPath $full -PathType Leaf)){throw [IO.FileNotFoundException]::new("Missing matrix artifact: $Path")}
	Require-Aa ((Get-FileHash -LiteralPath $full -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $Hash) 'Matrix artifact hash changed'
	return $full
}
function Require-MatrixFields($Record,[string[]]$Fields){
	foreach($field in $Fields){if($Record -isnot [Collections.IDictionary] -or !$Record.Contains($field) -or $null -eq $Record[$field]){throw [IO.FileNotFoundException]::new("Missing matrix observation field: $field")}}
}
function Test-MatrixUint64($Value){
	if(!(Test-AaInteger $Value) -and $Value -isnot [string]){return $false}
	$text=[string]$Value;$number=[uint64]0
	return $text -cmatch '^(0|[1-9][0-9]*)$' -and [uint64]::TryParse($text,[Globalization.NumberStyles]::None,[Globalization.CultureInfo]::InvariantCulture,[ref]$number)
}
function Read-MatrixImage([string]$Root,$Record,$Expected,$Case,[string]$Role){
	Require-MatrixFields $Record @('file','format','encoding','extent','colorSpace','signalDomain','sha256','nativePath','nativeSha256','imageStage')
	$n=Read-MatrixJson (Read-MatrixArtifact $Root $Record.nativePath $Record.nativeSha256)
	Require-MatrixFields $n @('schemaVersion','fixtureId','runNonce','caseId','hostType','hostManifestSha256','content','owner','configuration','execution','submission','captures','normalOutput')
	Require-MatrixFields $n.content @('graphicsProfileId','graphicsProfileSha256','poseFileSha256','archiveControlsSha256','poseSha256','sequence','sampleIndex','actualOwnerProofPath','actualOwnerProofSha256')
	Require-MatrixFields $n.execution @('meshTaskDrawCount','indexedDrawCount','coverageSamples')
	Require-MatrixFields $n.configuration @('aaMode','upscalingMode','vrsEnabled','sharpness','internalExtent','outputExtent')
	Require-MatrixFields $n.submission @('accepted','completed','serial','completionSerial','commandSerial')
	Require-Aa ($n.schemaVersion -eq 1 -and $n.fixtureId -ceq 'game-view-graphics-native-v1' -and $n.runNonce -ceq $script:matrixContext.runNonce -and $n.caseId -ceq $Case.caseId -and $n.hostType -ceq $Case.hostType -and $n.hostManifestSha256 -ceq $script:matrixContext.hostManifestSha256) 'Image native host/case identity differs'
	foreach($field in @('frameId','settingsRevision','publicationIndex','renderer','backend','viewLifetime','outputKind','outputId','physicalPassGeneration','rasterTargetGeneration','processingTargetGeneration','displayTargetGeneration')){Require-MatrixFields $n.owner @($field);Require-Aa (Test-MatrixUint64 $n.owner[$field]) "Missing/lossy native owner $field"}
	foreach($field in @('serial','completionSerial','commandSerial')){Require-Aa (Test-MatrixUint64 $n.submission[$field]) "Missing/lossy native submission $field"}
	Require-MatrixFields $n.owner @('cameraId');Require-Aa ($n.owner.cameraId -is [string] -and $n.owner.cameraId -match '^[0-9a-f]{32}$' -and $n.owner.cameraId -notmatch '^0{32}$') 'Missing real authored camera identity'
	Require-Aa ((Test-AaInteger $n.content.sampleIndex) -and (Test-AaInteger $n.execution.coverageSamples) -and (Test-AaInteger $n.configuration.aaMode) -and (Test-AaInteger $n.configuration.upscalingMode) -and (Test-MatrixUint64 $n.execution.meshTaskDrawCount) -and (Test-MatrixUint64 $n.execution.indexedDrawCount)) 'Untyped native sample/configuration/commands'
	Require-Aa ($n.content.graphicsProfileId -ceq 'game-view-mesh-controls-v1' -and $n.content.graphicsProfileSha256 -ceq '1abdc2f497c0473fc69ce1b5beccd499c161b1d5a1907f5a15d99e0642fc5c4b' -and $n.content.poseFileSha256 -ceq $frozenFixtureSha256 -and $n.content.archiveControlsSha256 -ceq 'accb2c06ee36ef9be41698252b2d3e744a89b7dd6828d38cd303be68ab055936') 'Matrix graphics profile/route differs from frozen mesh controls'
	Require-Aa ($n.content.poseSha256 -ceq $Expected.poseSha256 -and $n.content.sequence -ceq $Expected.sequence -and $n.content.sampleIndex -eq $Expected.sampleIndex) 'Native sample does not match frozen geometry/pose'
	$null=Read-MatrixArtifact $Root $n.content.actualOwnerProofPath $n.content.actualOwnerProofSha256
	Require-Aa ((Test-AaFlag $n.normalOutput $true) -and (Test-AaFlag $n.submission.accepted $true) -and (Test-AaFlag $n.submission.completed $true) -and [uint64]$n.submission.serial -gt 0 -and [uint64]$n.submission.completionSerial -ge [uint64]$n.submission.serial -and [uint64]$n.execution.meshTaskDrawCount -gt 0 -and [uint64]$n.execution.indexedDrawCount -eq 0) 'No completed normal-output mesh execution'
	$kind=if($Case.hostType -ceq 'EditorGameView'){0}else{2};Require-Aa ($n.owner.outputKind -eq $kind -and [uint64]$n.owner.frameId -gt 0 -and [uint64]$n.owner.renderer -gt 0 -and [uint64]$n.owner.backend -gt 0 -and [uint64]$n.owner.viewLifetime -gt 0 -and [uint64]$n.owner.physicalPassGeneration -gt 0) 'Missing exact native output owner'
	if($Case.hostType -ceq 'EditorGameView'){Require-MatrixFields $n @('display');Require-MatrixFields $n.display @('sampledGeneration','contentSerial','submitSerial','completionSerial');Require-Aa ([uint64]$n.display.sampledGeneration -eq [uint64]$n.owner.displayTargetGeneration -and [uint64]$n.display.contentSerial -gt 0 -and [uint64]$n.display.submitSerial -gt 0 -and [uint64]$n.display.completionSerial -ge [uint64]$n.display.submitSerial) 'Editor did not sample this image owner'}
	$aa=if($Role -cin @('off','reference4x')){0}else{$Case.requested.aaMode};$up=if($Role -ceq 'reference4x'){0}else{$Case.requested.upscalingMode};$rate=if($Role -cin @('reference4x','rateoff')){$false}else{$Case.requested.vrsEnabled}
	$extent=[int[]]$Expected.extent;if($Role -ceq 'reference4x'){$extent=[int[]]@(($extent[0]*4),($extent[1]*4))}
	$internal=if($up -eq 1){[int[]]@([Math]::Max(1,[Math]::Floor($extent[0]/2)),[Math]::Max(1,[Math]::Floor($extent[1]/2)))}else{$extent}
	Require-Aa ($n.configuration.aaMode -eq $aa -and $n.configuration.upscalingMode -eq $up -and (Test-AaFlag $n.configuration.vrsEnabled $rate) -and $n.configuration.sharpness -eq $Case.requested.sharpness -and (Test-AaExtent $n.configuration.internalExtent $internal) -and (Test-AaExtent $n.configuration.outputExtent $extent) -and $n.execution.coverageSamples -eq $(if($aa -eq 4){4}else{1})) 'Actual physical tuple or paired control differs'
	if($aa -eq 4){Require-MatrixFields $n.execution @('depthResolveMode','identityResolveMode','motionDepthSample');Require-Aa ($n.execution.depthResolveMode -ceq 'SampleZero' -and $n.execution.identityResolveMode -ceq 'SampleZero' -and $n.execution.motionDepthSample -eq 0) 'Four-sample motion/depth association is unproven'}
	Require-Aa ($Record.imageStage -cin @('processed','composited','legacy')) 'Raw cannot substitute for output-domain image scoring'
	$captures=@($n.captures | Where-Object { $_.stage -ceq $Record.imageStage -and $_.sha256 -ceq $Record.sha256 });Require-Aa ($captures.Count -eq 1) 'Capture is absent/duplicated in completed native result';$cap=$captures[0];Require-MatrixFields $cap @('completed','backendReadback','deterministicFallback','frameId','settingsRevision','targetGeneration','processingTargetGeneration','deliveredEncoding','extent','path')
	Require-Aa ((Test-AaFlag $cap.backendReadback $true) -and (Test-AaFlag $cap.completed $true) -and (Test-AaFlag $cap.deterministicFallback $false) -and [string]$cap.frameId -ceq [string]$n.owner.frameId -and [string]$cap.settingsRevision -ceq [string]$n.owner.settingsRevision -and [string]$cap.targetGeneration -ceq [string]$n.owner.displayTargetGeneration -and [string]$cap.processingTargetGeneration -ceq [string]$n.owner.processingTargetGeneration -and $cap.deliveredEncoding -ceq $Record.encoding -and (Test-AaExtent $cap.extent $extent)) 'Capture transfer/frame/target/completion differs'
	Require-Aa ((Resolve-AaInput $Root $cap.path) -ceq (Resolve-AaInput $Root $Record.file)) 'Capture path differs from actual readback'
	$decoded=Read-AaImage $Root $Record $extent
	if($Role -ceq 'candidate'){$script:matrixVerifiedCandidates[($Record.file+'|'+$Record.sha256+'|'+$Record.nativePath+'|'+$Record.nativeSha256)]=$true}
	return @{image=$decoded;native=$n;record=$Record}
}
function Get-MatrixCoverage($Pose,[int[]]$Extent,[string]$Name){
	$polygons=[Collections.Generic.List[double[]]]::new();$depths=[Collections.Generic.List[double]]::new();$selected=-1;$scale=$Extent[1]/[double]$Pose.verticalSpanWorldUnits
	foreach($geometry in $Pose.geometry){if($geometry.id -ceq $Name){$selected=$polygons.Count};$vertices=[Collections.Generic.List[double]]::new();foreach($v in $geometry.verticesTicks){$vertices.Add($Extent[0]/2+($v[0]/4096.0-320-$Pose.cameraPositionTicks[0]/4096.0)*$scale);$vertices.Add($Extent[1]/2-(180-$v[1]/4096.0-$Pose.cameraPositionTicks[1]/4096.0)*$scale)};$polygons.Add($vertices.ToArray());$depths.Add([double]$geometry.depth)}
	return ,$K::VisiblePolygon($Extent[0],$Extent[1],$polygons.ToArray(),$depths.ToArray(),$selected)
}
function Read-MatrixValidity([string]$Root,$Row,$Candidate,[byte[]]$Ribbon,[byte[]]$Thin,[bool]$Replacement){
	Require-MatrixFields $Row @('validity');$v=$Row.validity;Require-MatrixFields $v @('channel','extent','nativePath','nativeSha256','file','sha256');Require-Aa ($v.channel -ceq 'previous-owner-validity' -and (Test-AaExtent $v.extent @(640,360)) -and $v.nativePath -ceq $Row.candidate.nativePath -and $v.nativeSha256 -ceq $Row.candidate.nativeSha256) 'Invalid motion lacks correlated validity readback'
	$captures=@($Candidate.native.captures | Where-Object { $_.stage -ceq 'motion-validity' -and $_.sha256 -ceq $v.sha256 -and $_.path -ceq $v.file });Require-Aa ($captures.Count -eq 1) 'Native result omitted exact validity readback'
	$cap=$captures[0];Require-Aa ((Test-AaFlag $cap.completed $true) -and (Test-AaFlag $cap.backendReadback $true) -and (Test-AaFlag $cap.deterministicFallback $false) -and [string]$cap.frameId -ceq [string]$Candidate.native.owner.frameId -and [string]$cap.targetGeneration -ceq [string]$Candidate.native.owner.rasterTargetGeneration) 'Validity readback has another frame/target'
	$bytes=[IO.File]::ReadAllBytes((Read-MatrixArtifact $Root $v.file $v.sha256));Require-Aa ($bytes.Length -eq 640*360) 'Validity readback extent mismatch';$ribbonCount=0;$thinCount=0;$validThinCount=0;$validRibbonCount=0
	for($p=0;$p -lt $bytes.Length;$p++){Require-Aa ($bytes[$p] -in @(0,1)) 'Validity readback is not binary';if($Ribbon[$p]){$ribbonCount++;if($bytes[$p]){$validRibbonCount++};if($Replacement){Require-Aa ($bytes[$p] -eq 0) 'Replacement owner inherited previous motion'}};if($Thin[$p]){$thinCount++;if($bytes[$p]){$validThinCount++}}}
	Require-Aa ($ribbonCount -gt 0 -and $thinCount -gt 0 -and $validThinCount -gt 0 -and ($Replacement -or $validRibbonCount -gt 0)) 'Empty thin/custom positive motion witness or missing recovery'
}
function Get-MatrixRow($Input,[string]$Sequence,[int]$Index){$rows=@($Input.frames | Where-Object { $_.sequence -ceq $Sequence -and $_.sampleIndex -eq $Index });if(!$rows.Count){throw [IO.FileNotFoundException]::new("Missing matrix sample $Sequence/$Index")};Require-Aa ($rows.Count -eq 1) "Missing/duplicate matrix sample $Sequence/$Index";return $rows[0]}
function Invoke-GameViewMatrixScore([string]$Path,[string]$SelectedCase,[string]$SelectedHost){
	$root=[IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($Path));$manifest=Read-MatrixJson $Path
	Require-Aa ($manifest.schemaVersion -eq 1 -and $manifest.fixtureId -ceq 'game-view-graphics-matrix-v1' -and $manifest.poseFileSha256 -ceq $frozenFixtureSha256 -and $manifest.graphicsProfileId -ceq 'game-view-mesh-controls-v1' -and $manifest.graphicsProfileSha256 -ceq '1abdc2f497c0473fc69ce1b5beccd499c161b1d5a1907f5a15d99e0642fc5c4b') 'Matrix manifest identity differs'
	$hostRef=$manifest.hostManifests[$SelectedHost];$hostPath=Read-MatrixArtifact $root $hostRef.path $hostRef.sha256;$hostManifest=Read-MatrixJson $hostPath;$lane=[IO.Path]::GetDirectoryName($hostPath)
	$script:matrixContext=@{runNonce=$manifest.runNonce;hostManifestSha256=$hostRef.sha256};$script:matrixVerifiedCandidates=@{}
	$result=@{schemaVersion=1;fixtureId='game-view-graphics-matrix-v1';scorerVersion='game-view-graphics-quality-v1';runNonce=$manifest.runNonce;caseId=$SelectedCase;hostType=$SelectedHost;hostManifestSha256=$hostRef.sha256;sourceImageSha256=$null;status='Unverified';sequences=@();spatialChangedCodeCount=0;rendererLaunchedByScorer=$false;qualificationComplete=$false;currentOnlyAllowance='Maximum normalized linear BT709 luminance1/255 over independently eroded/excluded crop (same one-code reset allowance)'}
	try{
		Require-Aa ($hostManifest.schemaVersion -eq 1 -and $hostManifest.fixtureId -ceq 'game-view-graphics-matrix-v1' -and $hostManifest.runNonce -ceq $manifest.runNonce -and $hostManifest.hostType -ceq $SelectedHost) 'Host manifest identity differs'
		$cases=@($hostManifest.cases | Where-Object { $_.caseId -ceq $SelectedCase });Require-Aa ($cases.Count -eq 1) 'Missing/duplicate host case';$case=$cases[0];$case.hostType=$SelectedHost
		$inputPath=Join-Path $lane ('matrix-quality-'+$SelectedCase+'.json');$input=Read-MatrixJson $inputPath
		Require-Aa ($input.schemaVersion -eq 1 -and $input.fixtureId -ceq 'game-view-graphics-quality-input-v1' -and $input.runNonce -ceq $manifest.runNonce -and $input.caseId -ceq $SelectedCase -and $input.hostType -ceq $SelectedHost -and $input.hostManifestSha256 -ceq $hostRef.sha256) 'Quality input identity differs'
		Require-MatrixFields $input @('sourceImage','frames');Require-MatrixFields $input.sourceImage @('file','sha256','nativePath','nativeSha256');$result.sourceImageSha256=$input.sourceImage.sha256
		$result.inputManifestSha256=(Get-FileHash -LiteralPath $inputPath -Algorithm SHA256).Hash.ToLowerInvariant()
		Require-Aa ((Get-FileHash -LiteralPath $frozenFixturePath -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $frozenFixtureSha256) 'Frozen poses changed';$fixture=Read-MatrixJson $frozenFixturePath
		if($case.expectedOutcome -cne 'Supported'){throw [IO.FileNotFoundException]::new('This case has no predeclared supported expectation')}
		$keys=@{};foreach($row in $input.frames){Require-MatrixFields $row @('sequence','sampleIndex','poseSha256','candidate');Require-Aa (Test-AaInteger $row.sampleIndex) 'Untyped matrix sample index';$key=$row.sequence+'|'+$row.sampleIndex;Require-Aa (!$keys.ContainsKey($key)) 'Duplicate matrix frame key';$keys[$key]=$true}
		$continuous=[Collections.Generic.List[TerraEngine.Tests.PostProcessImageQuality.Frame]]::new();$offFrames=[Collections.Generic.List[TerraEngine.Tests.PostProcessImageQuality.Frame]]::new();$sequences=[Collections.Generic.List[object]]::new();$lastFrame=$null;$lastNative=$null;$lastOffNative=$null;$firstContinuous=$null
		foreach($i in 0..183){$pose=$fixture.poses[$i];$row=Get-MatrixRow $input 'continuous' $i;$expected=@{sequence='continuous';sampleIndex=$i;poseSha256=$pose.poseSha256;extent=@(640,360)};Require-Aa ($row.poseSha256 -ceq $pose.poseSha256) 'Continuous pose hash changed';$candidate=Read-MatrixImage $lane $row.candidate $expected $case 'candidate'
			if($lastNative){Require-MatrixFields $candidate.native.execution @('previousFrameId');Require-Aa ([string]$candidate.native.execution.previousFrameId -ceq [string]$lastNative.owner.frameId -and [string]$candidate.native.owner.viewLifetime -ceq [string]$lastNative.owner.viewLifetime -and [string]$candidate.native.owner.cameraId -ceq [string]$lastNative.owner.cameraId) 'Continuous accepted predecessor/owner changed'};$lastNative=$candidate.native
			$off=Read-MatrixImage $lane $row.off $expected $case 'off'
			if($lastOffNative){Require-MatrixFields $off.native.execution @('previousFrameId');Require-Aa ([string]$off.native.execution.previousFrameId -ceq [string]$lastOffNative.owner.frameId -and [string]$off.native.owner.viewLifetime -ceq [string]$lastOffNative.owner.viewLifetime -and [string]$off.native.owner.cameraId -ceq [string]$lastOffNative.owner.cameraId) 'Paired Off predecessor/owner changed'};$lastOffNative=$off.native
			if($case.requested.aaMode -in @(1,2,3)){
				Require-MatrixFields $candidate.native.execution @('historyOwner','jitterPhase');Require-MatrixFields $off.native.execution @('historyOwner','jitterPhase')
				Require-Aa ($candidate.native.execution.jitterPhase -eq $off.native.execution.jitterPhase -and $(if($case.requested.upscalingMode -eq 1){[string]$candidate.native.execution.historyOwner -cne [string]$off.native.execution.historyOwner}else{[string]$candidate.native.owner.viewLifetime -cne [string]$off.native.owner.viewLifetime})) 'Spatial pair did not preserve matched independent histories/jitter'
			}
			if($i -lt 64){continue};$reference=Read-MatrixImage $lane $row.reference $expected $case 'reference4x';Require-Aa ($candidate.record.imageStage -ceq $reference.record.imageStage -and $candidate.record.imageStage -ceq $off.record.imageStage) 'Continuous comparison mixed image stages';$referenceImage=$K::Box4($reference.image);$luma=$K::Luminance($referenceImage);$mask=$K::EdgeMask($luma,640,360,[int[]]@(48,32,592,328));$continuous.Add((New-AaFrame $i $luma ($K::Luminance($candidate.image)) $mask));$offFrames.Add((New-AaFrame $i $luma ($K::Luminance($off.image)) $mask))
			if($case.requested.aaMode -in @(1,2,3)){Require-Aa ($candidate.record.encoding -ceq $off.record.encoding -and $candidate.record.imageStage -ceq $off.record.imageStage -and $candidate.native.execution.spatialFilterMode -eq $case.requested.aaMode -and $candidate.native.execution.spatialFilterCount -eq 1) 'Spatial filter execution/transfer differs';$result.spatialChangedCodeCount+=$K::ChangedCodes($candidate.image,$off.image,$mask,$candidate.record.encoding)}
			if(!$firstContinuous){$firstContinuous=$row};$lastFrame=$row
		}
		$measurement=$K::Measure($continuous.ToArray());$control=$K::Measure($offFrames.ToArray());$result.continuousMetrics=@{candidate=$measurement;off=$control};if($case.requested.aaMode -in @(1,2,3) -and $result.spatialChangedCodeCount -eq 0){$result.status='Failed';$result.reason='Spatial filtering changed no eligible quantized edge pixel'}
		# Combined tuples are separately attributed; do not impose archived standalone
		# quality ratios or claim improvement from a changed spatial enum alone.
		$sequences.Add(@{name='continuous';status='Passed';candidatePath=$firstContinuous.candidate.file;candidateSha256=$firstContinuous.candidate.sha256;referencePath=$firstContinuous.reference.file;referenceSha256=$firstContinuous.reference.sha256;scoredSamples=120})
		foreach($name in @('cut','resize','odd-resize')){
			if($name -ceq 'odd-resize'){Require-MatrixFields $input @('oddResizePose');Require-MatrixFields $input.oddResizePose @('path','sha256');$pose=Read-MatrixJson (Read-MatrixArtifact $lane $input.oddResizePose.path $input.oddResizePose.sha256);$canonical=$fixture.poses[0].pose | ConvertTo-Json -Depth 30 -Compress;$expectedPose=$fixture.poses[0].pose.Clone();$expectedPose.outputExtent=@(641,361);Require-Aa (($pose.pose | ConvertTo-Json -Depth 30 -Compress) -ceq ($expectedPose | ConvertTo-Json -Depth 30 -Compress)) 'Odd resize changed world/camera controls';$extent=@(641,361);$crop=@(48,32,592,328);$hash=$input.oddResizePose.sha256}else{$pose=$fixture.separateSequences[$name].frames[0];$extent=$pose.pose.outputExtent;$crop=$fixture.separateSequences[$name].crop;$hash=$pose.poseSha256}
			$first=$null;$fresh=$null;$pair=$null;foreach($i in 0..3){$row=Get-MatrixRow $input $name $i;$expected=@{sequence=$name;sampleIndex=$i;poseSha256=$(if($name -ceq 'odd-resize'){$hash}else{$fixture.separateSequences[$name].frames[$i].poseSha256});extent=$extent};$current=Read-MatrixImage $lane $row.candidate $expected $case 'candidate';if($i -eq 0){$first=$current;$pair=$row}}
			$freshRow=Get-MatrixRow $input ($name+'-fresh') 0;$expected=@{sequence=$name+'-fresh';sampleIndex=0;poseSha256=$hash;extent=$extent};$fresh=Read-MatrixImage $lane $freshRow.candidate $expected $case 'candidate'
			Require-MatrixFields $first.native.execution @('historyValid','jitterPhase','historyOwner','firstEffectiveFrameAfterReset')
			Require-MatrixFields $fresh.native.execution @('historyValid','jitterPhase','historyOwner','acceptedViewFrameIndex')
			Require-Aa ((Test-AaInteger $first.native.execution.jitterPhase) -and (Test-AaInteger $fresh.native.execution.jitterPhase) -and (Test-AaFlag $first.native.execution.firstEffectiveFrameAfterReset $true) -and (Test-AaInteger $fresh.native.execution.acceptedViewFrameIndex) -and $fresh.native.execution.acceptedViewFrameIndex -eq 0 -and (Test-MatrixUint64 $first.native.execution.historyOwner) -and [uint64]$first.native.execution.historyOwner -gt 0 -and (Test-MatrixUint64 $fresh.native.execution.historyOwner) -and [uint64]$fresh.native.execution.historyOwner -gt 0) 'Reset/fresh is not the first qualified native history/jitter state'
			Require-Aa ((Test-AaFlag $first.native.execution.historyValid $false) -and (Test-AaFlag $fresh.native.execution.historyValid $false) -and $first.native.execution.jitterPhase -eq 0 -and $fresh.native.execution.jitterPhase -eq 0 -and [string]$first.native.execution.historyOwner -cne [string]$fresh.native.execution.historyOwner -and $first.record.imageStage -ceq $fresh.record.imageStage) 'Reset/fresh did not use independent matching first histories'
			$score=$K::FreshReset($first.image,$fresh.image,[int[]]$crop);$status=if($score.Passed){'Passed'}else{'Failed'}
			foreach($label in @($name,($name+'-fresh'))){$sequences.Add(@{name=$label;status=$status;candidatePath=$pair.candidate.file;candidateSha256=$pair.candidate.sha256;referencePath=$freshRow.candidate.file;referenceSha256=$freshRow.candidate.sha256;maximumLinearLuminanceDelta=$score.MaximumLuminanceDifference;samples=$score.Samples})}
		}
		foreach($name in @('disocclusion','invalid-motion')){
			$spec=$fixture.separateSequences[$name];$index=if($name -ceq 'disocclusion'){[int]$spec.revealPhase}else{[int]$spec.replacementPhase};$witness=$null
			foreach($i in 0..($spec.frames.Count-1)){$row=Get-MatrixRow $input $name $i;$pose=$spec.frames[$i];$expected=@{sequence=$name;sampleIndex=$i;poseSha256=$pose.poseSha256;extent=@(640,360)};$current=Read-MatrixImage $lane $row.candidate $expected $case 'candidate';if($i -eq $index){$witness=@{row=$row;candidate=$current;expected=$expected}}}
			$reference=Read-MatrixImage $lane $witness.row.reference $witness.expected $case 'candidate';Require-MatrixFields $reference.native.execution @('historyValid','historyOwner');Require-MatrixFields $witness.candidate.native.execution @('historyOwner');Require-Aa ((Test-AaFlag $reference.native.execution.historyValid $false) -and [string]$reference.native.execution.historyOwner -cne [string]$witness.candidate.native.execution.historyOwner) 'Current-only reference reused active history'
			$replacement=$name -ceq 'invalid-motion';$object=if($replacement){'replacement-ribbon'}else{'occluder'};$prior=Get-MatrixCoverage $spec.frames[$index-1].pose @(640,360) $object;$now=Get-MatrixCoverage $spec.frames[$index].pose @(640,360) $object
			if($replacement){
				$thin=Get-MatrixCoverage $spec.frames[$index].pose @(640,360) 'thin-rigid-foreground';Read-MatrixValidity $lane $witness.row $witness.candidate $now $thin $true
				$next=Get-MatrixRow $input $name ($index+1);$nextPose=$spec.frames[$index+1];$nextExpected=@{sequence=$name;sampleIndex=$index+1;poseSha256=$nextPose.poseSha256;extent=@(640,360)};$nextCandidate=Read-MatrixImage $lane $next.candidate $nextExpected $case 'candidate'
				Read-MatrixValidity $lane $next $nextCandidate (Get-MatrixCoverage $nextPose.pose @(640,360) 'replacement-ribbon') (Get-MatrixCoverage $nextPose.pose @(640,360) 'thin-rigid-foreground') $false
			}
			$mask=$K::ValidityMask($prior,$now,$replacement,$reference.image,[int[]]@(48,32,592,328))
			$score=$K::MaskedCurrentOnly($witness.candidate.image,$reference.image,$mask);$sequences.Add(@{name=$name;status=$(if($score.Passed){'Passed'}else{'Failed'});candidatePath=$witness.row.candidate.file;candidateSha256=$witness.row.candidate.sha256;referencePath=$witness.row.reference.file;referenceSha256=$witness.row.reference.sha256;maximumLinearLuminanceDelta=$score.MaximumLuminanceDifference;samples=$score.Samples;meanLinearLuminanceDelta=$score.MeanLuminanceDifference;maskSha256=$K::Hash($mask)})
		}
		# Probe crops must be pinned in the immutable host manifest before capture.
		# They cannot be chosen from a favorable candidate after seeing its pixels.
		foreach($name in @('eligible-coarse','hud')){
			if(!$hostManifest.ContainsKey('imageProbes') -or !$hostManifest.imageProbes.ContainsKey($name)){throw [IO.FileNotFoundException]::new("Missing predeclared supporting $name probe")}
			$probe=$hostManifest.imageProbes[$name];Require-MatrixFields $probe @('poseSha256','outputExtent','crop');Require-Aa ($probe.poseSha256 -ceq $fixture.poses[0].poseSha256 -and ($probe.outputExtent -join ',') -ceq '640,360') 'Supporting probe changed frozen pose or extent'
			$row=Get-MatrixRow $input $name 0;$expected=@{sequence=$name;sampleIndex=0;poseSha256=$fixture.poses[0].poseSha256;extent=@(640,360)}
			$candidate=Read-MatrixImage $lane $row.candidate $expected $case 'candidate';$reference=Read-MatrixImage $lane $row.reference $expected $case 'rateoff'
			Require-Aa ($candidate.record.imageStage -ceq $reference.record.imageStage) 'Supporting stage differs'
			if($name -ceq 'eligible-coarse'){
				$coverage=Get-MatrixCoverage $fixture.poses[0].pose @(640,360) 'slanted-panel';$mask=$K::ValidityMask($coverage,$coverage,$true,$reference.image,[int[]]$probe.crop)
				Require-MatrixFields $candidate.native.execution @('observedEligibleFragments','observedSensitiveCoarseFragments','observedCoarseFragments')
				Require-Aa ([uint64]$candidate.native.execution.observedEligibleFragments -gt 0 -and [uint64]$candidate.native.execution.observedSensitiveCoarseFragments -eq 0) 'No eligible scene or fine sensitive fragment evidence'
				if($case.requested.vrsEnabled){Require-Aa ([uint64]$candidate.native.execution.observedCoarseFragments -gt 0) 'Accepted VRS did not produce an eligible coarse fragment'}
				$score=$K::MaskedCurrentOnly($candidate.image,$reference.image,$mask)
			}else{
				Require-MatrixFields $candidate.native.execution @('hudFragmentRate','hudPixelBounds')
				Require-Aa ($candidate.record.imageStage -ceq 'composited' -and $candidate.native.execution.hudFragmentRate -eq 0 -and ($candidate.native.execution.hudPixelBounds -join ',') -ceq ($probe.crop -join ',') -and ($probe.crop[2] -le 48 -or $probe.crop[0] -ge 592 -or $probe.crop[3] -le 32 -or $probe.crop[1] -ge 328)) 'HUD lacks fine-rate exact predeclared output bounds outside scored crop'
				$score=$K::FreshReset($candidate.image,$reference.image,[int[]]$probe.crop)
			}
			$sequences.Add(@{name=$name;status=$(if($score.Passed){'Passed'}else{'Failed'});candidatePath=$row.candidate.file;candidateSha256=$row.candidate.sha256;referencePath=$row.reference.file;referenceSha256=$row.reference.sha256;maximumLinearLuminanceDelta=$score.MaximumLuminanceDifference;samples=$score.Samples})
		}
		$sourceKey=$input.sourceImage.file+'|'+$input.sourceImage.sha256+'|'+$input.sourceImage.nativePath+'|'+$input.sourceImage.nativeSha256;Require-Aa ($script:matrixVerifiedCandidates.ContainsKey($sourceKey)) 'Primary native source image was not independently decoded and joined'
		$result.sequences=$sequences.ToArray()
		$result.status=if(@($sequences | Where-Object status -CEQ 'Failed').Count -or ($case.requested.aaMode -in @(1,2,3) -and $result.spatialChangedCodeCount -eq 0)){'Failed'}else{'Passed'}
	}catch [IO.FileNotFoundException]{$result.reason=$_.Exception.Message}
	catch{
		$failure=$_.Exception;while($failure.InnerException){$failure=$failure.InnerException}
		if($failure -is [IO.InvalidDataException] -and $failure.Message -notmatch 'Empty eroded validity domain'){$result.status='Failed'}
		$result.reason=$failure.Message
	}
	if(Get-Variable -Name sequences -Scope Local -ErrorAction SilentlyContinue){$result.sequences=$sequences.ToArray();if(@($sequences | Where-Object status -CEQ 'Failed').Count){$result.status='Failed'}}
	return $result
}

# Supporting collector proof stays separate from normal installed matrix evidence.
# Every image is joined to the collector's exact accepted geometry and command.
function Invoke-DisocclusionPairScore([string]$Path) {
	$root=[IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($Path));$m=Read-MatrixJson $Path
	Require-Aa ($m.schemaVersion -eq 1 -and $m.fixtureId -ceq 'game-view-disocclusion-pair-v1') 'Disocclusion pair schema differs'
	$f=Read-MatrixJson $frozenFixturePath;$spec=$f.separateSequences.disocclusion;$runs=@{}
	foreach($role in @('candidate','reference')) {
		$r=$m[$role];$bytes=Read-MatrixArtifact $root $r.path $r.sha256
		$c=Read-MatrixJson (Resolve-AaInput $root $r.path)
		Require-Aa ($c.fixtureSha256 -ceq $frozenFixtureSha256 -and $c.disocclusionControlsVerified -eq $true -and $c.temporalResetSequence.name -ceq 'disocclusion') 'Collector fixture/control identity differs'
		$expected=if($role -ceq 'candidate'){33}else{1}
		Require-Aa ($c.frames.Count -eq $expected -and $c.temporalResetSequence.role -ceq $(if($role -ceq 'candidate'){'reset'}else{'fresh'})) 'Collector role/count differs'
		$folder=[IO.Path]::GetDirectoryName((Resolve-AaInput $root $r.path));$selected=$null
		for($i=0;$i -lt $c.frames.Count;++$i) {
			$row=$c.frames[$i];$phase=if($role -ceq 'candidate'){$i}else{16};$proof=$row.preparedState
			Require-Aa ($row.sequence -ceq 'disocclusion' -and $row.phase -eq $phase -and $row.poseSha256 -ceq $spec.frames[$phase].poseSha256 -and $row.nativeRenderAccepted -eq $true) 'Wrong/missing exact frozen phase'
			Require-Aa ($proof.nativeMotionDrawCount -eq 5 -and $proof.geometry.Count -eq 5 -and @($proof.geometry|Where-Object name -CEQ occluder).Count -eq 1 -and [string]$proof.nativeTemporalRecordingId -ceq [string]$row.backendFrameId) 'Missing genuine fifth geometry or exact temporal command'
			foreach($stage in @('raw','processed')) {
				$cap=$row[$stage]
				Require-Aa ($cap.nativeBackendReadback -eq $true -and $cap.deterministicFallback -eq $false -and [string]$cap.backendFrameId -ceq [string]$row.backendFrameId -and [string]$cap.settingsRevision -ceq [string]$proof.settingsRevision) 'Readback does not own exact accepted phase'
				# Decode/hash every retained image before accepting the complete run.
				Require-Aa ([uint64]$cap.sourceTargetGeneration -gt 0 -and (Test-AaExtent $cap.extent $(if($stage -ceq 'raw'){$row.effective.internalExtent}else{$row.effective.outputExtent}))) 'Native stage target/extent differs from accepted configuration'
				$image=Read-AaImage $folder $cap $cap.extent
				if($phase -eq 16 -and $stage -ceq 'processed'){$selected=@{row=$row;image=$image;folder=$folder;record=$cap}}
			}
		}
		$runs[$role]=@{collection=$c;selected=$selected}
	}
	$a=$runs.candidate.selected;$b=$runs.reference.selected
	foreach($field in @('poseSha256','simulationStateSha256','effectiveSettingsSha256')) {Require-Aa ($a.row[$field] -is [string] -and $a.row[$field] -cmatch '^[0-9a-f]{64}$' -and $a.row[$field] -ceq $b.row[$field]) "Same-phase current-only changed/missed $field"}
	Require-Aa ([uint64]$a.row.preparedState.nativeTemporalPreviousFrameId -gt 0 -and $b.row.preparedState.nativeTemporalPreviousFrameId -ceq '0' -and $b.row.preparedState.nativeTemporalJitterPhase -eq 0 -and $b.row.usesFirstSettingsActivationFrame -eq $true) 'Reference was not exact first native history-free activation'
	$ownerA=@($a.row.nativeRendererSession,$a.row.nativeViewId,$a.row.nativeViewGeneration)-join ':';$ownerB=@($b.row.nativeRendererSession,$b.row.nativeViewId,$b.row.nativeViewGeneration)-join ':'
	Require-Aa ($ownerA -cne $ownerB) 'Current-only reference reused native history owner'
	Require-Aa ((Test-AaExtent $a.record.extent @(640,360)) -and (Test-AaExtent $b.record.extent @(640,360))) 'Current-only output grid differs'
	$prior=Get-MatrixCoverage $spec.frames[15].pose @(640,360) 'occluder';$now=Get-MatrixCoverage $spec.frames[16].pose @(640,360) 'occluder'
	$mask=$K::ValidityMask($prior,$now,$false,$b.image,[int[]]@(48,32,592,328));$score=$K::MaskedCurrentOnly($a.image,$b.image,$mask)
	return @{schemaVersion=1;fixtureId='game-view-disocclusion-score-v1';status=$(if($score.Passed){'PassedSupportingSubset'}else{'FailedSupportingSubset'});qualificationComplete=$false;normalInstalledOutputGateSatisfied=$false;
		phase=16;sourceFixtureSha256=$frozenFixtureSha256;samples=$score.Samples;maximumLinearLuminanceDelta=$score.MaximumLuminanceDifference;meanLinearLuminanceDelta=$score.MeanLuminanceDifference;maskSha256=$K::Hash($mask);
		candidateImageSha256=$a.record.sha256;referenceImageSha256=$b.record.sha256;candidateNativeOwner=$ownerA;referenceNativeOwner=$ownerB;
		reason='Independent native collector current-only subset; normal installed host and full matrix joins remain separate'}
}
# A new, explicitly versioned subcase supplies an acceptance-ready domain.
# It never replaces archived moving-edge bytes or turns geometric preflight into
# native image evidence. The normal phase driver must instantiate every row.
# Normal sequence collections are a separate protocol from dedicated captures.
# A Completed native record pins the exact plan, tuple and retained queue/fence;
# the scorer joins its immutable images without generating any renderer evidence.
# A backend refresh is not another managed write. Admit only the explicit
# resize bridge, retaining the original receipt and complete canonical intent.
function Assert-NormalBackendRebase($Native,$Previous,$Original,$Observed,[string]$Sequence,[bool]$Fresh,[bool]$Warm,[int]$Index){
	$changed=$null -ne $Previous -and [string]$Native.backend -cne [string]$Previous.backend
	if(!$Native.Contains('backendRebase')){Require-Aa (!$changed) 'Backend changed without an explicit canonical rebase bridge';return $false}
	$b=$Native.backendRebase
	Require-MatrixFields $b @('active','originalBackend','currentBackend','originalRevision','currentRevision','originalAppliedFrameId','currentPublishedFrameId','fullValuesEqual','originalValues','currentValues','originalTarget','currentTarget','originalSampleCount','currentSampleCount','originalCustomPostProcessStages','currentCustomPostProcessStages')
	Require-Aa ($b.Contains('originalPreset') -and $b.Contains('currentPreset')) 'Canonical bridge omitted nullable preset fields'
	foreach($key in @('originalBackend','currentBackend','originalRevision','currentRevision','originalAppliedFrameId','currentPublishedFrameId')){Require-Aa ((Test-MatrixUint64 $b[$key]) -and [uint64]$b[$key] -gt 0) "Malformed canonical bridge $key"}
	Require-Aa ($b.active -is [bool] -and (Test-AaFlag $b.fullValuesEqual $true) -and [string]$b.currentBackend -ceq [string]$Native.backend -and [string]$b.originalRevision -ceq [string]$Observed.receipt.effectiveRevision -and [string]$b.originalRevision -ceq [string]$Native.effectiveRevision -and [string]$b.originalAppliedFrameId -ceq [string]$Native.canonicalAppliedFrameId -and [uint64]$b.originalAppliedFrameId -ge [uint64]$Observed.receipt.appliedFrameId -and [uint64]$b.currentPublishedFrameId -ge [uint64]$b.originalAppliedFrameId -and [uint64]$b.currentPublishedFrameId -le [uint64]$Native.frameId) 'Canonical backend bridge lost original receipt or current publication'
	# Compare explicit complete roots, including neutral/null preset and target.
	foreach($suffix in @('Target','Preset','SampleCount','CustomPostProcessStages','Values')){Require-Aa (($b['original'+$suffix]|ConvertTo-Json -Depth 40 -Compress) -ceq ($b['current'+$suffix]|ConvertTo-Json -Depth 40 -Compress)) "Canonical backend bridge changed $suffix"}
	Require-Aa ($b.originalTarget.scope -eq 0 -and $null -eq $b.originalTarget.camera -and $null -eq $b.originalTarget.view -and (Test-AaInteger $b.originalSampleCount) -and $b.originalSampleCount -in @(1,4) -and (Test-AaInteger $b.originalCustomPostProcessStages) -and $b.originalCustomPostProcessStages -ge 0 -and @($b.originalValues).Count -gt 0) 'Canonical backend bridge has invalid Game scope or complete root'
	$ids=@{};foreach($value in $b.originalValues){Require-MatrixFields $value @('id','kind','value');Require-Aa ((Test-AaInteger $value.id) -and $value.id -ge 0 -and !$ids.ContainsKey([string]$value.id) -and (Test-AaInteger $value.kind) -and $value.kind -in @(0,1,2,3,4,5)) 'Invalid or duplicate canonical bridge value';$ids[[string]$value.id]=$true
		$typed=switch([int]$value.kind){0 {$value.value -is [bool]} 1 {(Test-AaInteger $value.value) -and $value.value -ge 0 -and $value.value -le [uint32]::MaxValue} 2 {Test-MatrixUint64 $value.value} 3 {$value.value -is [ValueType] -and $value.value -isnot [bool] -and [double]::IsFinite([double]$value.value)} 4 {$value.value -is [string]} 5 {$value.value -is [string] -and $value.value -cmatch '^[0-9a-f]{32}$'}}
		Require-Aa $typed 'Canonical backend bridge lost a typed setting value'
	}
	if($null -ne $Original){
		$originalBackend=if($Original.Contains('backendRebase')){$Original.backendRebase.originalBackend}else{$Original.backend}
		Require-Aa ([string]$b.originalBackend -ceq [string]$originalBackend -and [string]$Native.lifecycle.projectGeneration -ceq [string]$Original.lifecycle.projectGeneration -and [string]$Native.lifecycle.playSessionGeneration -ceq [string]$Original.lifecycle.playSessionGeneration -and [string]$Native.renderer -ceq [string]$Original.renderer -and ($Native.camera|ConvertTo-Json -Compress) -ceq ($Original.camera|ConvertTo-Json -Compress)) 'Canonical backend bridge changed stable lifecycle or camera'
		Require-Aa ([string]$Native.effectiveRevision -ceq [string]$Original.effectiveRevision -and [string]$Native.graphicsRequestId -ceq [string]$Original.graphicsRequestId -and [string]$Native.canonicalAppliedFrameId -ceq [string]$Original.canonicalAppliedFrameId) 'Canonical bridge replaced the original managed receipt between frames'
		if($Original.Contains('backendRebase')){Require-Aa (($b.originalValues|ConvertTo-Json -Depth 40 -Compress) -ceq ($Original.backendRebase.originalValues|ConvertTo-Json -Depth 40 -Compress)) 'Canonical rebase changed the original complete values between frames'}
	}
	if($b.active){
		Require-Aa ($Sequence -cin @('resize','odd-resize') -and [uint64]$b.currentBackend -gt [uint64]$b.originalBackend -and [uint64]$b.currentRevision -gt [uint64]$b.originalRevision) 'Backend rebase is not a monotonic resize refresh'
		if($changed){Require-Aa (!$Fresh -and !$Warm -and $Index -eq 0 -and $Native.resetKind -ceq 'Resize' -and (Test-AaFlag $Native.nativeResetVerified $true) -and [uint64]$Native.backend -gt [uint64]$Previous.backend) 'Backend changed outside the first verified native resize'}
	}else{Require-Aa (!$changed -and [string]$b.currentBackend -ceq [string]$b.originalBackend -and [string]$b.currentRevision -ceq [string]$b.originalRevision) 'Inactive bridge changed canonical backend or revision'}
	return $changed
}
function Read-NormalSequenceCollection([string]$Path,[bool]$Fresh){
	$full=[IO.Path]::GetFullPath($Path);$root=[IO.Path]::GetDirectoryName($full);$c=Read-MatrixJson $full
	Require-MatrixFields $c @('schemaVersion','fixtureId','collectionStatus','runNonce','hostType','caseId','planSha256','nativeEvidence','hostLifecycle','executableSha256')
	Require-Aa ($c.schemaVersion -eq 1 -and $c.fixtureId -ceq 'game-view-temporal-sequence-collection-v1') 'Normal collection protocol differs'
	if($c.collectionStatus -cne 'CollectedNormalSequence'){throw [IO.FileNotFoundException]::new('Normal collection is not completed')}
	Require-Aa ($c.hostLifecycle.forcedTermination -eq $false -and $c.hostLifecycle.exitCode -eq 0) 'Normal host did not exit cleanly'
	Require-Aa ($c.hostType -cin @('EditorGameView','ExportedRuntime') -and $c.runNonce -cmatch '^[A-Za-z0-9-]{1,80}$' -and $c.caseId -cmatch '^[A-Za-z0-9-]{1,80}$' -and $c.executableSha256 -cmatch '^[0-9a-f]{64}$') 'Normal collection host/case/executable identity differs'
	$planPath=Read-MatrixArtifact $root 'evidence/sequence-plan.json' $c.planSha256;$plan=Read-MatrixJson $planPath;$lane=[IO.Path]::GetDirectoryName($planPath)
	Require-MatrixFields $plan @('schemaVersion','fixtureId','runNonce','hostType','caseId','sourceFixtureSha256','sequence','requiresIndependentBoot','requested','commonControls','steps','cameraObjectId','derivedRecipe')
	Require-Aa ($plan.schemaVersion -eq 1 -and $plan.fixtureId -ceq 'game-view-temporal-sequence-plan-v1' -and $plan.runNonce -ceq $c.runNonce -and $plan.caseId -ceq $c.caseId -and $plan.hostType -ceq $c.hostType -and $plan.sourceFixtureSha256 -ceq $frozenFixtureSha256) 'Normal plan/collection identity differs'
	$sequence=$plan.sequence.Replace('-fresh','');Require-Aa ($sequence -cin @('disocclusion','invalid-motion-wide','cut','resize','odd-resize','continuous') -and $plan.sequence -ceq ($sequence+$(if($Fresh){'-fresh'}else{''})) -and $plan.requiresIndependentBoot -eq $Fresh) 'Unsupported normal pair sequence/role'
	Require-Aa ($plan.requested.aaMode -in @(0,1,2,3,4,5) -and $plan.requested.upscalingMode -in @(0,1) -and $plan.requested.sharpness -eq 0 -and ($plan.requested.aaMode -eq 5 -or $plan.requested.upscalingMode -eq 1) -and $plan.requested.internalScale -eq $(if($plan.requested.upscalingMode){.5}else{1.0})) 'Normal temporal tuple is invalid'
	Require-Aa ($plan.commonControls.fixedExposureEV -eq 0 -and $plan.commonControls.exposureMode -eq 1 -and $plan.commonControls.toneMode -eq 0 -and !$plan.commonControls.bloom -and !$plan.commonControls.grading -and !$plan.commonControls.grain -and !$plan.commonControls.overlays -and !$plan.commonControls.indexedOverride) 'Normal comparison controls differ'
	$fixture=Read-MatrixJson $frozenFixturePath;Require-Aa ((Get-FileHash $frozenFixturePath -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $frozenFixtureSha256) 'Frozen geometry source changed'
		$reset=$sequence -cin @('cut','resize','odd-resize')
	$phase=if($sequence -ceq 'disocclusion'){16}elseif($sequence -ceq 'invalid-motion-wide'){32}elseif($sequence -ceq 'continuous'){64}else{0}
	$source=if($sequence -ceq 'invalid-motion-wide'){'invalid-motion'}elseif($sequence -ceq 'odd-resize'){'resize'}else{$sequence}
	$spec=if($source -ceq 'continuous'){@{frames=$fixture.poses}}else{$fixture.separateSequences[$source]}
	Require-Aa (@($plan.steps).Count -eq $(if($Fresh){1}elseif($reset){64+@($spec.frames).Count}else{@($spec.frames).Count}) -and @($c.nativeEvidence).Count -eq @($plan.steps).Count) 'Normal sequence omitted/added permits'
	$observedPath=Join-Path $lane 'sequence-observation.json';$observed=Read-MatrixJson $observedPath
	Require-MatrixFields $observed @('schemaVersion','fixtureId','runNonce','bootId','hostType','caseId','planSha256','status','completedStepCount','requiredStepCount','receipt','observations')
	Require-Aa ($observed.schemaVersion -eq 1 -and $observed.fixtureId -ceq 'game-view-temporal-sequence-v1' -and $observed.status -ceq 'Collected' -and $observed.runNonce -ceq $c.runNonce -and $observed.hostType -ceq $c.hostType -and $observed.caseId -ceq $c.caseId -and $observed.planSha256 -ceq $c.planSha256 -and $observed.completedStepCount -eq @($plan.steps).Count -and $observed.requiredStepCount -eq @($plan.steps).Count -and @($observed.observations).Count -eq @($plan.steps).Count -and $observed.receipt.state -ceq 'Applied') 'Managed completion does not join exact normal plan'
	$rows=@{};$boot=$null;$previous=$null;$originalNative=$null
	foreach($step in $plan.steps){
		$warm=$reset -and !$Fresh -and $rows.Count -lt 64
		$index=if($Fresh){$phase}elseif($warm){$rows.Count}elseif($reset){$rows.Count-64}else{$rows.Count}
		$sourceFrame=if($warm){$fixture.poses[$index]}else{$spec.frames[$index]}
		$rowKey=if($warm){'warmup-'+$index}else{[string]$index}
		Require-Aa ($step.sampleIndex -eq $index -and [string]$step.permitId -ceq [string]($rows.Count+1) -and $step.sourcePoseSha256 -ceq $sourceFrame.poseSha256 -and $step.sequence -ceq $(if($warm){'continuous'}else{$plan.sequence})) 'Normal sequence skipped/reordered frozen phase'
		Require-Aa ($step.poseCanonicalJson -is [string] -and $K::Hash([Text.Encoding]::UTF8.GetBytes($step.poseCanonicalJson)) -ceq $step.poseSha256) 'Normal canonical pose hash differs'
		# Independently derive the only authorized geometry change, preserving
		# source phases/camera/animation; a plan cannot silently change the mask.
		$expectedPose=($sourceFrame.pose|ConvertTo-Json -Depth 60 -Compress)|ConvertFrom-Json -AsHashtable
		if($sequence -ceq 'invalid-motion-wide'){foreach($g in $expectedPose.geometry){if($g.id -cin @('deforming-ribbon','replacement-ribbon')){for($v=0;$v -lt 4;$v++){$g.verticesTicks[$v][1]+=$(if($v -in @(0,3)){-32768}else{32768})}}}}
		if($sequence -ceq 'odd-resize' -and !$warm){$expectedPose.outputExtent=@(641,361)}
		Require-Aa (($expectedPose|ConvertTo-Json -Depth 60 -Compress) -ceq $step.poseCanonicalJson) 'Normal pose changed the frozen or separately widened recipe'
		Require-Aa ($step.poseCanonicalJson -ceq ($step.pose|ConvertTo-Json -Depth 60 -Compress) -and (Test-AaExtent $step.outputExtent $expectedPose.outputExtent)) 'Normal pose payload/grid differs'
		Require-Aa ($step.replaceRibbon -eq ($sequence -ceq 'invalid-motion-wide' -and $index -eq 32) -and $step.action -ceq $(if($sequence -ceq 'invalid-motion-wide' -and $index -eq 32){'replace-render-owner'}elseif($Fresh){'fresh'}else{'render'})) 'Normal fresh/replacement action differs'
		$records=@($c.nativeEvidence|Where-Object {[string]$_.permitId -ceq [string]$step.permitId});Require-Aa ($records.Count -eq 1) 'Missing/duplicate normal permit record'
		$entry=$records[0];$nativePath=Read-MatrixArtifact $root $entry.path $entry.sha256;Require-Aa ([IO.Path]::GetDirectoryName($nativePath) -ceq $lane -and [IO.Path]::GetFileName($nativePath) -ceq ('sequence-native-'+$step.permitId+'.json')) 'Normal native record escaped its lane/permit'
		$n=Read-MatrixJson $nativePath
		Require-MatrixFields $n @('schemaVersion','fixtureId','runNonce','bootId','hostType','caseId','planSha256','permitId','status','accepted','completed','effectiveRevision','graphicsRequestId','frameId','settingsRevision','sequence','sampleIndex','poseSha256','internalExtent','outputExtent','renderer','backend','lifecycle','camera','view','poseProof','submission','captures','temporalRecordingId','temporalPreviousFrameId','historyValid','nativeJitterPhase','presentationTargetGeneration','rasterTargetGeneration','physicalPassGeneration','recordedMotionDrawCount','viewLifetime','editorUiSubmission')
		Require-Aa ($n.schemaVersion -eq 1 -and $n.fixtureId -ceq 'game-view-temporal-sequence-native-v1' -and $n.runNonce -ceq $c.runNonce -and $n.hostType -ceq $c.hostType -and $n.caseId -ceq $c.caseId -and $n.planSha256 -ceq $c.planSha256 -and [string]$n.permitId -ceq [string]$step.permitId -and $n.sequence -ceq $step.sequence -and $n.sampleIndex -eq $index -and $n.poseSha256 -ceq $step.poseSha256) 'Completed normal record belongs to another host/phase/plan'
		Require-Aa ($n.bootId -ceq $observed.bootId -and ($n|ConvertTo-Json -Depth 80 -Compress) -ceq ($observed.observations[$rows.Count]|ConvertTo-Json -Depth 80 -Compress)) 'Managed completed observation differs from immutable native record'
		if(!$boot){$boot=$n.bootId};Require-Aa ($n.bootId -ceq $boot -and $boot -cmatch '^[A-Za-z0-9-]{1,80}$') 'Normal host restarted within a sequence'
		Require-Aa ($n.status -ceq 'Completed' -and (Test-AaFlag $n.accepted $true) -and (Test-AaFlag $n.completed $true)) 'Normal step is not actually completed'
		foreach($key in @('frameId','settingsRevision','effectiveRevision','graphicsRequestId','renderer','backend','temporalRecordingId','viewLifetime','presentationTargetGeneration','rasterTargetGeneration','physicalPassGeneration')){Require-Aa ((Test-MatrixUint64 $n[$key]) -and [uint64]$n[$key] -gt 0) "Missing normal owner $key"}
		Require-MatrixFields $n @('canonicalAppliedFrameId')
		Require-Aa ([uint64]$n.canonicalAppliedFrameId -gt 0 -and [uint64]$n.canonicalAppliedFrameId -le [uint64]$n.frameId -and [string]$n.effectiveRevision -ceq [string]$observed.receipt.effectiveRevision -and [string]$n.graphicsRequestId -ceq [string]$observed.graphicsRequestId) 'The canonical managed receipt is absent or belongs to another replay'
		Require-Aa ([string]$n.lifecycle.rendererSessionGeneration -ceq [string]$n.renderer -and [string]$n.lifecycle.backendResourceGeneration -ceq [string]$n.backend -and $n.camera.cameraId -ceq $plan.cameraObjectId -and [string]$n.view.lifetimeGeneration -ceq [string]$n.viewLifetime -and $n.view.viewType -eq 0 -and $n.view.outputKind -eq $(if($c.hostType -ceq 'EditorGameView'){0}else{2})) 'Normal view/camera lifecycle differs'
		Require-Aa ($n.submission.accepted -eq $true -and $n.submission.completed -eq $true -and [uint64]$n.submission.submitSerial -gt 0 -and [uint64]$n.submission.fenceEpoch -gt 0 -and [uint64]$n.submission.command -gt 0 -and [uint64]$n.submission.fence -gt 0 -and $n.poseProof.ready -eq $true -and [uint64]$n.poseProof.poseGeneration -gt 0 -and $n.poseProof.resolvedTick -eq $step.simulationTick -and $n.recordedMotionDrawCount -gt 0) 'Normal geometry/animation/queue proof is missing'
		if($c.hostType -ceq 'EditorGameView'){Require-Aa ([uint64]$n.editorUiSubmission -gt 0) 'Normal editor output has no real UI submission'}else{Require-Aa ([uint64]$n.editorUiSubmission -eq 0) 'Runtime attributed an editor UI submission'}
		$extent=[int[]]$expectedPose.outputExtent;$internal=if($plan.requested.upscalingMode){@([Math]::Max(1,[Math]::Floor($extent[0]/2)),[Math]::Max(1,[Math]::Floor($extent[1]/2)))}else{$extent};Require-Aa ((Test-AaExtent $n.internalExtent $internal) -and (Test-AaExtent $n.outputExtent $extent)) 'Normal render/output extents differ from tuple'
		if($Fresh){Require-Aa ([uint64]$n.temporalPreviousFrameId -eq 0 -and !$n.historyValid -and $n.nativeJitterPhase -eq 0) 'Fresh comparator reused history or nonzero jitter'}elseif($reset -and !$warm -and $index -eq 0){Require-Aa ([uint64]$n.temporalPreviousFrameId -eq 0 -and !$n.historyValid -and $n.nativeJitterPhase -eq 0) 'First native reset frame reused history/jitter';Require-Aa ($null -ne $previous -and $previous.historyValid -and [uint64]$previous.temporalPreviousFrameId -gt 0) 'Reset did not follow actual warm native history'}elseif(!$warm -and $index -eq $phase){Require-Aa ([uint64]$n.temporalPreviousFrameId -gt 0 -and $n.historyValid) 'Candidate did not actually accumulate history'}
		$backendChanged=Assert-NormalBackendRebase $n $previous $originalNative $observed $sequence $Fresh $warm $index
		if($null -eq $originalNative){$originalNative=$n}
		if($null -ne $previous){Require-Aa ([uint64]$n.frameId -gt [uint64]$previous.frameId -and (($reset -and !$warm -and $index -eq 0) -or [string]$n.view.lifetimeGeneration -ceq [string]$previous.view.lifetimeGeneration) -and [string]$n.renderer -ceq [string]$previous.renderer -and ($backendChanged -or [string]$n.backend -ceq [string]$previous.backend)) 'Normal accepted frame order/owner changed'}
		$images=@{}
		foreach($cap in $n.captures){
			Require-Aa ($cap.stage -cin @('composited','motion-validity') -and !$images.ContainsKey($cap.stage) -and $cap.completed -eq $true -and $cap.backendReadback -eq $true -and $cap.deterministicFallback -eq $false -and [string]$cap.frameId -ceq [string]$n.frameId -and [string]$cap.settingsRevision -ceq [string]$n.settingsRevision) 'Normal capture stage/frame/revision differs'
			$rawPath=Read-MatrixArtifact $lane $cap.nativePath $cap.nativeSha256
			if($cap.stage -ceq 'composited'){
				Require-Aa (!$cap.rawMotion -and [string]$cap.targetGeneration -ceq [string]$n.presentationTargetGeneration -and (Test-AaExtent $cap.extent $extent)) 'Normal composited target differs'
				$imagePath=Read-MatrixArtifact $lane $cap.path $cap.sha256;$image=$K::Load($imagePath,'PNG8','srgb',$extent[0],$extent[1],$cap.sha256)
				$K::VerifyNormalNative([IO.File]::ReadAllBytes($rawPath),$image,[int]$cap.nativeFormat,[int]$cap.sourceEncoding,[int]$cap.deliveredEncoding)
				$images[$cap.stage]=@{image=$image;record=$cap;path=$imagePath}
			}else{$images[$cap.stage]=@{record=$cap;path=$rawPath}}
		}
		Require-Aa ($images.ContainsKey('composited') -or (($warm -or ($sequence -ceq 'continuous' -and $index -lt 64)) -and @($step.captureStages).Count -eq 0 -and @($n.captures).Count -eq 0)) 'Requested normal output image is absent'
		$rows[$rowKey]=@{native=$n;step=$step;images=$images;nativeSha256=$entry.sha256};$previous=$n
	}
	return @{collection=$c;observationSha256=(Get-FileHash $observedPath -Algorithm SHA256).Hash.ToLowerInvariant();collectionSha256=(Get-FileHash $full -Algorithm SHA256).Hash.ToLowerInvariant();plan=$plan;bootId=$boot;rows=$rows;sequence=$sequence;phase=$phase;reset=$reset}
}
function Assert-NormalSpatialPhasePair($x,$y,$PreviousX,$PreviousY,[int]$phase){
	Require-Aa ($x.step.poseSha256 -ceq $y.step.poseSha256 -and $x.native.poseSha256 -ceq $y.native.poseSha256 -and $x.step.simulationTick -eq $y.step.simulationTick -and $x.native.nativeJitterPhase -eq $y.native.nativeJitterPhase -and $x.native.historyValid -eq $y.native.historyValid) 'Spatial pair changed accepted pose/tick/history phase'
	if($phase -eq 0){Require-Aa (!$x.native.historyValid -and [uint64]$x.native.temporalPreviousFrameId -eq 0 -and !$y.native.historyValid -and [uint64]$y.native.temporalPreviousFrameId -eq 0 -and $x.native.nativeJitterPhase -eq 0) 'Spatial pair did not start from matched empty native history'}else{
		Require-Aa ($x.native.historyValid -and $y.native.historyValid -and [string]$x.native.temporalPreviousFrameId -ceq [string]$PreviousX.native.frameId -and [string]$y.native.temporalPreviousFrameId -ceq [string]$PreviousY.native.frameId) 'Spatial pair history is not the exact preceding accepted content phase'
	}
}
function Invoke-NormalSpatialPairScore([string]$Candidate,[string]$Off){
	$a=Read-NormalSequenceCollection $Candidate $false;$b=Read-NormalSequenceCollection $Off $false
	Require-Aa ($a.sequence -ceq 'continuous' -and $b.sequence -ceq 'continuous' -and $a.collection.hostType -ceq $b.collection.hostType -and $a.collection.executableSha256 -ceq $b.collection.executableSha256 -and $a.bootId -cne $b.bootId) 'Spatial pair requires independent normal boots of the same host/build and frozen continuous sequence'
	Require-Aa ($a.plan.requested.aaMode -in @(1,2,3) -and $b.plan.requested.aaMode -eq 0 -and $a.plan.requested.upscalingMode -eq 1 -and $b.plan.requested.upscalingMode -eq 1) 'Spatial candidate/Off must both use temporal reconstruction'
	foreach($field in @('upscalingMode','internalScale','vrsEnabled','sharpness')){Require-Aa ($a.plan.requested[$field] -ceq $b.plan.requested[$field]) 'Spatial pair changed a non-AA control'}
	$labels=@('off','fxaa','smaa','cmaa2');$suffix=if($a.plan.requested.vrsEnabled){'on'}else{'off'}
	Require-Aa ($a.collection.caseId -ceq ('temporal-'+$labels[[int]$a.plan.requested.aaMode]+'-rate-'+$suffix) -and $b.collection.caseId -ceq ('temporal-off-rate-'+$suffix)) 'Spatial case labels do not name actual independent tuple'
	$frames=[Collections.Generic.List[TerraEngine.Tests.PostProcessImageQuality.Frame]]::new();$changed=[long]0;$nativePairs=@();$poseHashes=@()
	foreach($phase in 0..183){
		$x=$a.rows[[string]$phase];$y=$b.rows[[string]$phase]
		$phaseIndex=$phase
		$priorPhase=[string]($phaseIndex - 1)
		Assert-NormalSpatialPhasePair $x $y $(if($phase){$a.rows[$priorPhase]}else{$null}) $(if($phase){$b.rows[$priorPhase]}else{$null}) $phase
		$poseHashes+=@($x.step.poseSha256)
		if($phase -lt 64){continue}
		$coverage=[Collections.Generic.List[byte[]]]::new();foreach($geometry in $x.step.pose.geometry){$coverage.Add((Get-MatrixCoverage $x.step.pose @(640,360) $geometry.id))}
		$mask=$K::GeometryEdges($coverage.ToArray(),640,360,[int[]]@(48,32,592,328));$ca=$x.images.composited.image;$of=$y.images.composited.image
		$changed+=$K::ChangedEligibleCodes($ca,$of,$mask)
		$frames.Add((New-AaFrame $phase ($K::Luminance($of)) ($K::Luminance($ca)) $mask))
		$nativePairs+=@{phase=$phase;poseSha256=$x.step.poseSha256;candidateNativeSha256=$x.nativeSha256;offNativeSha256=$y.nativeSha256;candidateImageSha256=$x.images.composited.record.sha256;offImageSha256=$y.images.composited.record.sha256;maskSha256=$K::Hash($mask)}
	}
	# Reuse the archived scorer's measured sums; Score is its result DTO, not a kernel method.
	$score=$K::Measure($frames.ToArray())
	return @{schemaVersion=1;fixtureId='game-view-normal-spatial-pair-score-v1';scorerVersion='normal-spatial-changes-v1';status=$(if($changed -gt 0){'PassedNormalSpatialChangesSubset'}else{'Failed'});qualityStatus='Unverified';qualificationComplete=$false;normalInstalledOutputGateSatisfied=$true;
		hostType=$a.collection.hostType;candidateCaseId=$a.collection.caseId;offCaseId=$b.collection.caseId;candidateRunNonce=$a.collection.runNonce;offRunNonce=$b.collection.runNonce;candidateBootId=$a.bootId;offBootId=$b.bootId;
		candidateCollectionSha256=$a.collectionSha256;offCollectionSha256=$b.collectionSha256;candidatePlanSha256=$a.collection.planSha256;offPlanSha256=$b.collection.planSha256;candidateObservationSha256=$a.observationSha256;offObservationSha256=$b.observationSha256;
		acceptedMatchedContentPhases=184;measuredPhases=120;firstMeasuredPhase=64;lastMeasuredPhase=183;eligibleSamples=$score.EdgeSamples;changedEligibleCodeSamples=$changed;meanEligibleLinearLuminanceChange=$score.EdgeMean;temporalDifferenceSamples=$score.ShimmerSamples;meanTemporalChangeInFilterDifference=$score.ShimmerMean;frames=$nativePairs;
		historyScope='Identical accepted frozen content recipe, exact predecessor phase chain, tuple excluding AA, and jitter schedule; no claim of byte-identical GPU history buffers';
		reason='Measured nonzero spatial AA effects versus AA Off with the same temporal reconstruction and accepted content schedule. Eligible edges derive only from frozen geometry. No independent4x reference exists here, so these changes do not prove edge-error or shimmer improvement.'}
}

function Invoke-NormalSequencePairScore([string]$Candidate,[string]$Fresh){
	$a=Read-NormalSequenceCollection $Candidate $false;$b=Read-NormalSequenceCollection $Fresh $true
	Require-Aa ($a.collection.hostType -ceq $b.collection.hostType -and $a.collection.caseId -ceq $b.collection.caseId -and $a.collection.executableSha256 -ceq $b.collection.executableSha256 -and $a.sequence -ceq $b.sequence -and $a.bootId -cne $b.bootId) 'Normal pair host/case/build/independent boot differs'
	foreach($key in @('aaMode','upscalingMode','internalScale','vrsEnabled','sharpness')){Require-Aa ($a.plan.requested[$key] -ceq $b.plan.requested[$key]) 'Normal pair requested tuple differs'}
	$index=$a.phase;$x=$a.rows[[string]$index];$y=$b.rows[[string]$index];Require-Aa ($x.step.poseSha256 -ceq $y.step.poseSha256 -and $x.native.poseSha256 -ceq $y.native.poseSha256) 'Normal pair compared different poses'
	$reference=$y.images.composited.image;$candidateImage=$x.images.composited.image
	if($a.reset){
		Require-MatrixFields $x.native @('resetKind','nativeResetVerified');Require-MatrixFields $y.native @('resetKind')
		$resetKind=if($a.sequence -ceq 'cut'){'CameraCut'}else{'Resize'}
		Require-Aa ($x.step.resetKind -ceq $resetKind -and $x.native.resetKind -ceq $resetKind -and (Test-AaFlag $x.native.nativeResetVerified $true) -and $y.step.resetKind -ceq 'None' -and $y.native.resetKind -ceq 'None') 'First native reset was not independently verified'
		$warm=$a.rows['warmup-63'];Require-Aa ($null -ne $warm -and $warm.native.historyValid -and [uint64]$warm.native.temporalPreviousFrameId -gt 0 -and [uint64]$warm.native.frameId -lt [uint64]$x.native.frameId) 'Reset lacks exact accepted warmed predecessor'
		if($a.sequence -cne 'cut'){Require-Aa (!(Test-AaExtent $warm.native.outputExtent $x.native.outputExtent) -and [string]$warm.native.rasterTargetGeneration -cne [string]$x.native.rasterTargetGeneration) 'Resize did not replace the actual raster target'}
		$fixture=Read-MatrixJson $frozenFixturePath;$crop=if($a.sequence -ceq 'resize'){[int[]]$fixture.separateSequences.resize.crop}else{[int[]]@(48,32,592,328)}
		$score=$K::FreshReset($candidateImage,$reference,$crop)
		return @{schemaVersion=1;fixtureId='game-view-normal-sequence-score-v1';scorerVersion='normal-sequence-quality-v1';status=$(if($score.Passed){'PassedNormalSequenceSubset'}else{'Failed'});qualificationComplete=$false;normalInstalledOutputGateSatisfied=$true;
			hostType=$a.collection.hostType;caseId=$a.collection.caseId;sequence=$a.sequence;phase=0;measurementKind='FirstNativeResetVsFresh';resetKind=$resetKind;nativeResetVerified=$true;crop=$crop;outputExtent=$x.native.outputExtent;internalExtent=$x.native.internalExtent;
			candidateRunNonce=$a.collection.runNonce;freshRunNonce=$b.collection.runNonce;candidateBootId=$a.bootId;freshBootId=$b.bootId;candidateObservationSha256=$a.observationSha256;freshObservationSha256=$b.observationSha256;
			candidateCollectionSha256=$a.collectionSha256;freshCollectionSha256=$b.collectionSha256;candidatePlanSha256=$a.collection.planSha256;freshPlanSha256=$b.collection.planSha256;poseSha256=$x.step.poseSha256;
			samples=$score.Samples;maximumLinearLuminanceDelta=$score.MaximumLuminanceDifference;limit=(1.0/255);candidateImageSha256=$x.images.composited.record.sha256;referenceImageSha256=$y.images.composited.record.sha256;candidateNativeSha256=$x.nativeSha256;referenceNativeSha256=$y.nativeSha256;
			reason='First completed actual reset frame after64 accepted warm phases versus a separately launched same-pose history-free frame; full native fixed crop maximum1/255. Full matrix acceptance remains separate.'}
	}
	if($a.sequence -ceq 'disocclusion'){$prior=Get-MatrixCoverage $a.rows['15'].step.pose @(640,360) 'occluder';$now=Get-MatrixCoverage $x.step.pose @(640,360) 'occluder';$replacement=$false}else{$prior=Get-MatrixCoverage $x.step.pose @(640,360) 'replacement-ribbon';$now=$prior;$replacement=$true}
	$motionChecks=@()
	if($a.sequence -ceq 'invalid-motion-wide'){
		foreach($phase in @(32,33)){
			$row=$a.rows[[string]$phase];if(!$row.images.ContainsKey('motion-validity')){throw [IO.FileNotFoundException]::new('Native internal motion-validity capture is missing')}
			$cap=$row.images['motion-validity'].record;$n=$row.native
			Require-MatrixFields $cap @('rawMotion','binaryValidityW','sampleZeroMotion','domain','componentType','nativeFormat','extent','targetGeneration')
			Require-Aa ($cap.rawMotion -eq $true -and $cap.binaryValidityW -eq $true -and $cap.sampleZeroMotion -eq ($a.plan.requested.aaMode -eq 4) -and $cap.domain -ceq 'native-internal-resolution' -and $cap.componentType -ceq 'float32-le' -and $cap.nativeFormat -eq 109 -and (Test-AaExtent $cap.extent $n.internalExtent) -and [string]$cap.targetGeneration -ceq [string]$n.rasterTargetGeneration) 'Native motion is not the exact internal float4 with required sample-zero resolve'
			$ribbon=Get-MatrixCoverage $row.step.pose $n.internalExtent 'replacement-ribbon';$thin=Get-MatrixCoverage $row.step.pose $n.internalExtent 'thin-rigid-foreground'
			$ribbon=$K::MotionInterior($ribbon,$n.internalExtent[0],$n.internalExtent[1])
			# Use the frozen near/far projection and previous pose's rigid plane.
			$phaseIndex=$phase
			$priorPhase=[string]($phaseIndex - 1)
			$previousPose=$a.rows[$priorPhase].step.pose
			$previousThin=$previousPose.geometry | Where-Object id -CEQ 'thin-rigid-foreground'
			$previousZ=-1.0-$previousThin.depth-$previousPose.cameraPositionTicks[2]/4096.0
			$thinDepth=[float]($previousZ*$a.plan.projectionFloat32[10]+$a.plan.projectionFloat32[14])
			$counts=$K::VerifyNormalMotion([IO.File]::ReadAllBytes($row.images['motion-validity'].path),$n.internalExtent[0],$n.internalExtent[1],$ribbon,$thin,$thinDepth,($phase -eq 32))
			$motionChecks+=@{phase=$phase;sampleZeroMotion=$cap.sampleZeroMotion;internalExtent=$n.internalExtent;nativeSha256=$cap.nativeSha256;ribbonSamples=$counts[0];validRibbonSamples=$counts[1];thinSamples=$counts[2];validThinSamples=$counts[3]}
		}
	}
	$mask=$K::ValidityMask($prior,$now,$replacement,$reference,[int[]]@(48,32,592,328));$score=$K::MaskedCurrentOnly($candidateImage,$reference,$mask)
	return @{schemaVersion=1;fixtureId='game-view-normal-sequence-score-v1';scorerVersion='normal-sequence-quality-v1';status=$(if($score.Passed){'PassedNormalSequenceSubset'}else{'Failed'});qualificationComplete=$false;normalInstalledOutputGateSatisfied=$true;
		hostType=$a.collection.hostType;caseId=$a.collection.caseId;sequence=$a.sequence;phase=$index;motionChecks=$motionChecks;candidateRunNonce=$a.collection.runNonce;freshRunNonce=$b.collection.runNonce;candidateBootId=$a.bootId;freshBootId=$b.bootId;
		candidateObservationSha256=$a.observationSha256;freshObservationSha256=$b.observationSha256;candidateCollectionSha256=$a.collectionSha256;freshCollectionSha256=$b.collectionSha256;candidatePlanSha256=$a.collection.planSha256;freshPlanSha256=$b.collection.planSha256;poseSha256=$x.step.poseSha256;
		samples=$score.Samples;maskSha256=$K::Hash($mask);maximumLinearLuminanceDelta=$score.MaximumLuminanceDifference;meanLinearLuminanceDelta=$score.MeanLuminanceDifference;limit=(1.0/255);
		candidateImageSha256=$x.images.composited.record.sha256;referenceImageSha256=$y.images.composited.record.sha256;candidateNativeSha256=$x.nativeSha256;referenceNativeSha256=$y.nativeSha256;
		reason='Completed ordinary host outputs and fresh independent boot, fixed nonempty two-pixel-eroded geometry/edge exclusion, current-only comparison. Tuple authority is native-v1 admission against exact pinned plan; full matrix acceptance remains separate.'}
}

function New-GameViewCurrentOnlyPlan {
	Require-Aa ((Get-FileHash $frozenFixturePath -Algorithm SHA256).Hash -ieq $frozenFixtureSha256) 'Frozen source changed'
	$fixture=Read-MatrixJson $frozenFixturePath
	$flat=$K::Gray(640,360,[double[]]::new(640*360));$crop=[int[]]@(48,32,592,328)
	$sequences=@();$archivedBlocker=$null
	foreach($name in @('disocclusion','invalid-motion')) {
		$spec=$fixture.separateSequences[$name];$index=if($name -ceq 'disocclusion'){16}else{32}
		# Round-trip preserves source order and flags, while keeping derived edits
		# in an isolated value rather than modifying the frozen in-memory source.
		$frames=($spec.frames|ConvertTo-Json -Depth 80 -Compress)|ConvertFrom-Json -AsHashtable
		if($name -ceq 'invalid-motion') {
			$original=Get-MatrixCoverage $spec.frames[32].pose @(640,360) 'replacement-ribbon'
			try{$null=$K::ValidityMask($original,$original,$true,$flat,$crop);throw 'Original empty-domain assumption changed'}catch{
				$failure=$_.Exception;while($failure.InnerException){$failure=$failure.InnerException}
				if($failure.Message -notlike '*Empty eroded validity domain invalidates the fixture*'){throw}
				$archivedBlocker=@{sequence=$name;visiblePixels=@($original|Where-Object {$_ -eq 1}).Count;erodedPixels=0;reason='Frozen approximately one-pixel ribbon cannot contain a two-pixel-eroded interior';originalFixtureUnchanged=$true}
			}
			foreach($frame in $frames) {
				foreach($geometry in $frame.pose.geometry) {
					if($geometry.id -cin @('deforming-ribbon','replacement-ribbon')) {
						for($v=0;$v -lt 4;++$v) {
							$delta=if($v -in @(0,3)){-32768}else{32768}
							$geometry.verticesTicks[$v][1]=[long]$geometry.verticesTicks[$v][1]+$delta
						}
					}
				}
			}
		}
		$derivedName=if($name -ceq 'invalid-motion'){'invalid-motion-wide-v1'}else{'disocclusion-original-v1'}
		$records=@()
		foreach($frame in $frames) {
			$canonical=$frame.pose|ConvertTo-Json -Depth 80 -Compress
			$poseBytes=[Text.Encoding]::UTF8.GetBytes($canonical)
			$records+= [ordered]@{sampleIndex=[int]$frame.phase;sourcePoseSha256=$spec.frames[[int]$frame.phase].poseSha256;poseSha256=$K::Hash($poseBytes);pose=$frame.pose;
				requirements=@{normalOutput=$true;exactAcceptedOwnerProof=$true;motionValidityReadback=($name -ceq 'invalid-motion' -and $frame.phase -in @(32,33));replaceRealOwner=($name -ceq 'invalid-motion' -and $frame.phase -eq 32)}}
		}
		$object=if($name -ceq 'invalid-motion'){'replacement-ribbon'}else{'occluder'}
		$now=Get-MatrixCoverage $frames[$index].pose @(640,360) $object
		$prior=if($name -ceq 'invalid-motion'){$now}else{Get-MatrixCoverage $frames[$index-1].pose @(640,360) $object}
		$mask=$K::ValidityMask($prior,$now,($name -ceq 'invalid-motion'),$flat,$crop)
		$sequences+= [ordered]@{name=$derivedName;sourceSequence=$name;frames=$records;currentOnlySampleIndex=$index;
			geometricUpperBound=@{samples=@($mask|Where-Object {$_ -eq 1}).Count;maskSha256=$K::Hash($mask);referenceEdgesExcluded=$false};
			currentOnlyReference=@{poseSha256=$records[$index].poseSha256;settings='exact-candidate-tuple';independentNativeView=$true;historyValid=$false;jitterPhase=0;stage='same-normal-output';resetBeforeFirstImage=$true};
			imageAcceptance=@{erodePixels=2;excludeReferenceEdgeDilationPixels=2;maximumLinearLuminanceDelta=(1.0/255);crop=$crop;requireNonemptyActualReferenceMask=$true}}
	}
	return [ordered]@{schemaVersion=1;fixtureId='game-view-current-only-plan-v1';status='Unverified';qualificationComplete=$false;nativeRendererExecuted=$false;
		sourceFixtureSha256=$frozenFixtureSha256;outputExtent=@(640,360);ticksPerLogicalPixel=4096;
		derivedRecipe=@{invalidMotionRibbonExpandYTicks=32768;originalPackageAndBaselinesUnchanged=$true;poseHashEncoding='ordered-powershell-json-utf8-no-newline';version=1};
		archivedInvalidMotionBlocker=$archivedBlocker;sequences=$sequences;
		nativeHook=@{input='sequence/sampleIndex/poseSha256/full pose';apply='canonical camera plus exact rigid/deformed geometry and real owner replacement at32';
			output='same accepted normal Game output, stage/extents/renderer/backend/view/settings/frame/owner proof';
			validity='actual native previous-owner-validity bytes at32 and33, exact same frame/target as normal image';
			currentOnly='independent native history owner at16/32, historyValid=false jitterPhase=0, same tuple/pose/stage';
			ack='only after native image+motion-validity readback completion; retain all33/40 candidate frames'};
		reason='Geometry preflight only; native synchronized captures, validity, current-only reference and strict scoring remain required'}
}
function Write-AaFresh([string]$Path,$Value){$full=[IO.Path]::GetFullPath($Path);$null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($full));$bytes=[Text.UTF8Encoding]::new($false).GetBytes(($Value|ConvertTo-Json -Depth 80)+"`n");$file=[IO.File]::Open($full,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);try{$file.Write($bytes);$file.Flush($true)}finally{$file.Dispose()}}

function Assert-AaNear([double]$A,[double]$B,[double]$Epsilon=1e-12){Require-Aa ([Math]::Abs($A-$B) -le $Epsilon) "Numerical mismatch: $A vs $B"}
function Reject-Aa([scriptblock]$Body){$rejected=$false;try{$null=& $Body}catch{$root=$_.Exception;while($root.InnerException){$root=$root.InnerException};if($root -is [IO.InvalidDataException]){$rejected=$true}else{throw}};Require-Aa $rejected 'Invalid fixture was accepted'}
function New-AaFrame([long]$Phase,[double[]]$Reference,[double[]]$Candidate,[byte[]]$Mask,[ulong]$Generation=1){return [TerraEngine.Tests.PostProcessImageQuality.Frame]::new('continuous',$Phase,$Generation,$Reference,$Mask,$Candidate)}

if($PSCmdlet.ParameterSetName -ceq 'NormalSpatialPair'){
	Require-Aa (!(Test-Path -LiteralPath $Output)) 'Normal spatial score output must be fresh'
	try{$result=Invoke-NormalSpatialPairScore $NormalSpatialCandidateCollection $NormalSpatialOffCollection}catch{
		$failure=$_.Exception;while($failure.InnerException){$failure=$failure.InnerException}
		$result=@{schemaVersion=1;fixtureId='game-view-normal-spatial-pair-score-v1';scorerVersion='normal-spatial-changes-v1';status=$(if($failure -is [IO.InvalidDataException]){'Failed'}else{'Unverified'});qualityStatus='Unverified';qualificationComplete=$false;normalInstalledOutputGateSatisfied=$false;reason=$failure.Message}
	}
	Write-AaFresh $Output $result;$result|ConvertTo-Json -Depth 16
	if($result.status -ceq 'Unverified'){exit 2};if($result.status -cne 'PassedNormalSpatialChangesSubset'){exit 1}
}elseif($PSCmdlet.ParameterSetName -ceq 'NormalSequencePair'){
	Require-Aa (!(Test-Path -LiteralPath $Output)) 'Normal pair score output must be fresh'
	try{$result=Invoke-NormalSequencePairScore $NormalSequenceCandidateCollection $NormalSequenceFreshCollection}catch{
		$failure=$_.Exception;while($failure.InnerException){$failure=$failure.InnerException}
		$result=@{schemaVersion=1;fixtureId='game-view-normal-sequence-score-v1';scorerVersion='normal-sequence-quality-v1';status=$(if($failure -is [IO.InvalidDataException]){'Failed'}else{'Unverified'});qualificationComplete=$false;normalInstalledOutputGateSatisfied=$false;reason=$failure.Message;hostType=$null;caseId=$null;candidateRunNonce=$null;freshRunNonce=$null}
		try{$attempt=Read-MatrixJson $NormalSequenceCandidateCollection;$result.hostType=$attempt.hostType;$result.caseId=$attempt.caseId;$result.candidateRunNonce=$attempt.runNonce}catch{};try{$result.freshRunNonce=(Read-MatrixJson $NormalSequenceFreshCollection).runNonce}catch{}
	}
	Write-AaFresh $Output $result;$result|ConvertTo-Json -Depth 12
	if($result.status -ceq 'Unverified'){exit 2};if($result.status -cne 'PassedNormalSequenceSubset'){exit 1}
}elseif($PSCmdlet.ParameterSetName -ceq 'DisocclusionPair'){
	Require-Aa (!(Test-Path -LiteralPath $Output)) 'Pair score output must be fresh'
	$result=Invoke-DisocclusionPairScore $DisocclusionPairManifest;Write-AaFresh $Output $result;$result|ConvertTo-Json -Depth 12
	if($result.status -cne 'PassedSupportingSubset'){throw 'Supporting disocclusion numeric gate failed.'}
}elseif($PrepareCurrentOnlyPlan){
	Require-Aa (!(Test-Path -LiteralPath $Output)) 'Plan output must be fresh'
	$result=New-GameViewCurrentOnlyPlan;Write-AaFresh $Output $result
	[pscustomobject]@{fixtureId=$result.fixtureId;status=$result.status;archivedInvalidMotionBlocker=$result.archivedInvalidMotionBlocker;geometricDomains=@($result.sequences|ForEach-Object {@{name=$_.name;samples=$_.geometricUpperBound.samples}})}|ConvertTo-Json -Depth 8
}elseif($SelfTest){
	# Keep generated decoder images outside source/install trees by default.
	$workingParent=if($SelfTestOutput){[IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($SelfTestOutput))}else{[IO.Path]::GetTempPath()}
	$directory=Join-Path $workingParent ('quality-selftest-'+[Guid]::NewGuid().ToString('N'));$null=[IO.Directory]::CreateDirectory($directory)
	$checks=[Collections.Generic.List[object]]::new()
	function Check-Aa([string]$Name,[scriptblock]$Body){try{$null=& $Body;$checks.Add(@{name=$Name;passed=$true;error=$null})}catch{$checks.Add(@{name=$Name;passed=$false;error=$_.Exception.ToString()})}}
	Check-Aa 'srgb_exact_piecewise_conversion' {
		Assert-AaNear ($K::Decode(0)) 0;Assert-AaNear ($K::Decode(1)) 1;Assert-AaNear ($K::Decode(.5)) .21404114048223255
		foreach($v in @(0,.001,.0031308,.18,.5,1)){Assert-AaNear ($K::Decode($K::Encode($v))) $v 1e-7}
	}
	Check-Aa 'png_all_row_filters_and_no_premultiply' {
		$K::CheckKnownCrc()
		# Asymmetric rows catch bottom-up stride mistakes as well as BGR swaps.
		[byte[]]$pixels=@(20,80,150,255,200,35,65,255,100,90,200,255,210,10,40,255,15,140,99,255,61,72,83,255,9,250,31,255,33,66,199,255,240,120,3,255);$path=Join-Path $directory 'filters.png'
		foreach($filter in 0..4){$data=$K::SyntheticPng(3,3,$pixels,$filter);[IO.File]::WriteAllBytes($path,$data);$image=$K::Load($path,'PNG8','srgb',3,3,$K::Hash($data));$i=0;for($p=0;$p -lt $pixels.Length;$p++){if($p%4 -ne 3){Assert-AaNear $image.Rgb[$i] ($K::Decode($pixels[$p]/255.0));$i++}}}
		$data=[IO.File]::ReadAllBytes($path);$data[$data.Length-5]=$data[$data.Length-5] -bxor 1;[IO.File]::WriteAllBytes($path,$data);Reject-Aa {$K::Load($path,'PNG8','srgb',3,3,$K::Hash($data))}
	}
	Check-Aa 'box_average_is_linear_not_encoded' {
		[double[]]$values=for($y=0;$y -lt 8;$y++){for($x=0;$x -lt 8;$x++){($x+$y)%2}}
		$box=$K::Box4($K::Gray(8,8,$values));foreach($v in $box.Rgb){Assert-AaNear $v .5};Require-Aa ([Math]::Abs($box.Rgb[0]-$K::Decode(.5)) -gt .1) 'Encoded-space box averaging passed'
	}
	Check-Aa 'bilinear_uses_pixel_centers_and_clamped_edges' {
		$result=$K::Enlarge2($K::Gray(2,1,[double[]]@(0,1)),4,2);$expected=@(0,.25,.75,1,0,.25,.75,1);for($i=0;$i -lt 8;$i++){Assert-AaNear $result.Rgb[$i*3] $expected[$i]}
	}
	Check-Aa 'fixed_crop_axial_threshold_and_square_dilation' {
		[double[]]$values=for($y=0;$y -lt 8;$y++){for($x=0;$x -lt 8;$x++){if($x -ge 4){1}else{0}}};$mask=$K::EdgeMask($values,8,8,[int[]]@(1,1,7,7));Require-Aa (($mask|Measure-Object -Sum).Sum -eq 24) 'Crop/full-square dilation changed'
		[double[]]$point=[double[]]::new(81);$point[40]=1;$dilated=$K::EdgeMask($point,9,9,[int[]]@(1,1,8,8));Require-Aa (($dilated|Measure-Object -Sum).Sum -eq 21) 'Square dilation became an axial cross'
		Reject-Aa {$K::EdgeMask([double[]]::new(64),8,8,[int[]]@(1,1,7,7))}
	}
	Check-Aa 'global_sample_weighting_is_not_frame_mean_weighting' {
		$score=$K::Measure([TerraEngine.Tests.PostProcessImageQuality.Frame[]]@((New-AaFrame 0 @(0,0,0,0) @(.1,0,0,0) @(1,0,0,0)),(New-AaFrame 1 @(0,0,0,0) @(.3,.3,.3,0) @(1,1,1,0))))
		Require-Aa ($score.EdgeSamples -eq 4) 'Wrong sample count';Assert-AaNear $score.EdgeMean .25
	}
	Check-Aa 'shimmer_uses_signed_error_and_union_masks' {
		$a=$K::Measure([TerraEngine.Tests.PostProcessImageQuality.Frame[]]@((New-AaFrame 0 @(.5) @(.6) @(1)),(New-AaFrame 1 @(.5) @(.4) @(1))));Assert-AaNear $a.ShimmerMean .2
		$b=$K::Measure([TerraEngine.Tests.PostProcessImageQuality.Frame[]]@((New-AaFrame 0 @(.5,.5) @(.6,.7) @(1,0)),(New-AaFrame 1 @(.5,.5) @(.2,.9) @(0,1))));Require-Aa ($b.ShimmerSamples -eq 2) 'Wrong union count';Assert-AaNear $b.ShimmerMean .3
	}
	Check-Aa 'reference_subtraction_cancels_real_motion' {
		$a=$K::Measure([TerraEngine.Tests.PostProcessImageQuality.Frame[]]@((New-AaFrame 0 @(.2) @(.22) @(1)),(New-AaFrame 1 @(.8) @(.82) @(1))));Require-Aa ($a.ShimmerMean -lt 1e-15) 'Desired motion was counted as shimmer'
	}
	Check-Aa 'duplicate_missing_and_wrong_generation_pairs_reject' {
		$first=New-AaFrame 0 @(0) @(.1) @(1);foreach($next in @($first,(New-AaFrame 2 @(0) @(.1) @(1)),(New-AaFrame 1 @(0) @(.1) @(1) 2))){Reject-Aa {$K::Measure([TerraEngine.Tests.PostProcessImageQuality.Frame[]]@($first,$next))}}
	}
	Check-Aa 'zero_off_denominator_and_changed_masks_are_invalid' {
		$a=$K::Measure([TerraEngine.Tests.PostProcessImageQuality.Frame[]]@((New-AaFrame 0 @(0) @(0) @(1)),(New-AaFrame 1 @(0) @(0) @(1))));Reject-Aa {$K::Compare($a,$a,$true)}
		$a.EdgeMean=1;$a.ShimmerMean=1;$b=[TerraEngine.Tests.PostProcessImageQuality.Score]::new();$b.MaskSha256=@('different');$b.ReferenceSha256=$a.ReferenceSha256;$b.EdgeSamples=$a.EdgeSamples;Reject-Aa {$K::Compare($b,$a,$false)};$b.MaskSha256=$a.MaskSha256;$b.ReferenceSha256=@('different');Reject-Aa {$K::Compare($b,$a,$false)}
	}
	Check-Aa 'exact_one_percent_threshold' {
		$a=[TerraEngine.Tests.PostProcessImageQuality.Score]::new();$a.MaskSha256=@('mask');$a.ReferenceSha256=@('reference');$a.EdgeSamples=1;$a.EdgeMean=1;$a.ShimmerMean=1
		$b=[TerraEngine.Tests.PostProcessImageQuality.Score]::new();$b.MaskSha256=$a.MaskSha256;$b.ReferenceSha256=$a.ReferenceSha256;$b.EdgeSamples=1;$b.EdgeMean=.99;$b.ShimmerMean=.99
		Require-Aa ($K::Compare($b,$a,$true).Passed) 'Exact1percent rejected';$b.EdgeMean=.99000001;Require-Aa (!$K::Compare($b,$a,$true).Passed) 'Weakened1percent threshold'
	}
	Check-Aa 'reset_checks_worst_pixel_over_entire_crop' {
		$a=$K::Gray(8,8,[double[]]::new(64));$values=[double[]]::new(64);$values[27]=.99/255;Require-Aa ($K::FreshReset($a,$K::Gray(8,8,$values),[int[]]@(1,1,7,7)).Passed) 'Valid reset rejected'
		$values[27]=1.01/255;$result=$K::FreshReset($a,$K::Gray(8,8,$values),[int[]]@(1,1,7,7));Require-Aa ($result.Samples -eq 36 -and !$result.Passed) 'Reset used mean error or an edge-only crop'
	}
	Check-Aa 'native_ids_preserved_separate_from_logical_pairing' {
		$expected=@{sequence='continuous';phase=64;viewGeneration=1;poseSha256='pose'};$native=@{sequence='continuous';phase=64;viewGeneration=1;poseSha256='pose';nativeBackendReadback=$true;deterministicFallback=$false;nativeRendererSession='19';nativeViewId='0';nativeViewGeneration='18446744073709551599'};$map=@{};$identity=Read-AaNativeIdentity $native $expected $map
		Require-Aa ($identity[2] -ceq '18446744073709551599' -and $native.nativeViewGeneration -ceq $identity[2]) 'Actual native ID was rewritten'
		foreach($mutation in @(@{nativeViewGeneration='22'},@{viewGeneration=$true},@{viewGeneration=2},@{nativeViewGeneration='18446744073709551616'},@{deterministicFallback=$true},@{poseSha256=$true},@{nativeBackendReadback='true'})){$bad=$native.Clone();foreach($key in $mutation.Keys){$bad[$key]=$mutation[$key]};Reject-Aa {Read-AaNativeIdentity $bad $expected $map}}
		Require-Aa (!(Test-AaConfiguration @{mode='FXAA';sampleCount=1;internalExtent=@('640','360');outputExtent=@(640,360)} (Get-AaConfiguration 'FXAA'))) 'String extents bypassed actual native configuration'
		$badManifest=Join-Path $directory 'boolean-evidence-kind.json';[IO.File]::WriteAllText($badManifest,'{"schemaVersion":1,"evidenceKind":true}')
		Reject-Aa {Invoke-AaScore $badManifest @('FXAA')}
		$partialRun=@{effective=(Get-AaConfiguration 'FXAA');controlsSha256='control';warmupRenderReceipts=@();frames=@()}
		Reject-Aa {Read-AaRun 'FXAA' $partialRun @{controlsSha256='control';poses=@()}}
		$none=@();Reject-Aa {Read-AaResetPairs $directory $none @{} @('TAA')}
	}
	Check-Aa 'synthetic_reference_candidate_proves_metric_only' {
		$off=[Collections.Generic.List[TerraEngine.Tests.PostProcessImageQuality.Frame]]::new();$ideal=[Collections.Generic.List[TerraEngine.Tests.PostProcessImageQuality.Frame]]::new();$half=[Collections.Generic.List[TerraEngine.Tests.PostProcessImageQuality.Frame]]::new()
		foreach($phase in 0..7){$luma=$K::Luminance($K::Box4($K::SyntheticRaster(256,144,$phase)));$mask=$K::EdgeMask($luma,64,36,[int[]]@(4,3,60,33));$off.Add((New-AaFrame $phase $luma ($K::Luminance($K::SyntheticRaster(64,36,$phase))) $mask));$ideal.Add((New-AaFrame $phase $luma $luma $mask));$half.Add((New-AaFrame $phase $luma ($K::Luminance($K::Enlarge2($K::SyntheticRaster(32,18,$phase),64,36))) $mask))}
		$a=$K::Measure($ideal.ToArray());$b=$K::Measure($off.ToArray());$c=$K::Measure($half.ToArray());Require-Aa ($b.EdgeMean -gt 0 -and $b.ShimmerMean -gt 0 -and $K::Compare($a,$b,$true).Passed -and $K::Compare($a,$c,$true).Passed) 'Synthetic metric arithmetic failed'
	}
	Check-Aa 'invalid_luminance_grid_or_mask_cannot_score' {
		$first=New-AaFrame 0 @(.5,.5) @(.6,.6) @(1,0)
		foreach($bad in @((New-AaFrame 1 @(.5) @(.6) @(1)),(New-AaFrame 1 @(.5,.5) @([double]::NaN,.6) @(1,0)),(New-AaFrame 1 @(.5,.5) @(1.1,.6) @(1,0)),(New-AaFrame 1 @(.5,.5) @(.6,.6) @(255,0)),(New-AaFrame 1 @(.5,.5) @(.6,.6) @(0,0)))){Reject-Aa {$K::Measure([TerraEngine.Tests.PostProcessImageQuality.Frame[]]@($first,$bad))}}
	}
	Check-Aa 'frozen_pose_revision_and_motion_are_deterministic' {
		Require-Aa ((Get-FileHash -LiteralPath $frozenFixturePath -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $frozenFixtureSha256) 'Frozen pose revision changed';$fixture=Get-Content -LiteralPath $frozenFixturePath -Raw|ConvertFrom-Json -AsHashtable
		Require-Aa (($fixture.continuousPhases-join ',') -ceq ((64..183)-join ',') -and $fixture.poses[64].pose.cameraPositionTicks[0]-$fixture.poses[63].pose.cameraPositionTicks[0] -eq 512) 'Frozen motion changed'
		Require-Aa (($fixture.poses[63].pose.geometry[2].verticesTicks|ConvertTo-Json -Compress) -cne ($fixture.poses[64].pose.geometry[2].verticesTicks|ConvertTo-Json -Compress)) 'Animated ribbon was static'
		Require-Aa (Test-AaFlag $fixture.separateSequences.'invalid-motion'.frames[32].pose.geometry[2].previousOwnerUnavailable $true) 'Replacement frame must have no previous native owner'
		Require-Aa (!$fixture.separateSequences.'invalid-motion'.frames[33].pose.geometry[2].ContainsKey('previousOwnerUnavailable')) 'Replacement must acquire normal previous-owner history on its next frame'
	}
	Check-Aa 'png_conflicting_transfer_or_alpha_is_invalid' {
		$path=Join-Path $directory 'invalid.png';$data=$K::SyntheticPng(1,1,[byte[]]@(20,30,40,128),0);[IO.File]::WriteAllBytes($path,$data);Reject-Aa {$K::Load($path,'PNG8','srgb',1,1,$K::Hash($data))}
		$data=$K::SyntheticPng(1,1,[byte[]]@(20,30,40,255),0);[IO.File]::WriteAllBytes($path,$data);Reject-Aa {$K::Load($path,'PNG8','unknown',1,1,$K::Hash($data))}
		$wrong=$K::SyntheticGamma($data,100000);[IO.File]::WriteAllBytes($path,$wrong);Reject-Aa {$K::Load($path,'PNG8','srgb',1,1,$K::Hash($wrong))}
		$matching=$K::SyntheticGamma($data,45455);[IO.File]::WriteAllBytes($path,$matching);$image=$K::Load($path,'PNG8','srgb',1,1,$K::Hash($matching));Assert-AaNear $image.Rgb[0] ($K::Decode(20/255.0))
	}
	Check-Aa 'matrix_erodes_visibility_and_excludes_reference_edges' {
		$previous=[byte[]]::new(400);$current=[byte[]]::new(400);for($y=3;$y -lt 17;$y++){for($x=3;$x -lt 17;$x++){$previous[$y*20+$x]=1}}
		$flat=$K::Gray(20,20,[double[]]::new(400));$mask=$K::ValidityMask($previous,$current,$false,$flat,[int[]]@(2,2,18,18));Require-Aa (@($mask | Where-Object {$_ -eq 1}).Count -eq 100) 'Two-pixel square erosion changed'
		$values=[double[]]::new(400);for($y=0;$y -lt 20;$y++){for($x=10;$x -lt 20;$x++){$values[$y*20+$x]=1}};$edgeMask=$K::ValidityMask($previous,$current,$false,$K::Gray(20,20,$values),[int[]]@(2,2,18,18));Require-Aa ($edgeMask[10*20+9] -eq 0 -and $edgeMask[10*20+6] -eq 1) 'Reference edges were not dilated by two'
	}
	Check-Aa 'matrix_current_only_uses_worst_pixel_and_nonempty_domain' {
		$reference=$K::Gray(8,8,[double[]]::new(64));$values=[double[]]::new(64);$mask=[byte[]]::new(64);$mask[27]=1;$values[27]=1/255.0
		$score=$K::MaskedCurrentOnly($K::Gray(8,8,$values),$reference,$mask);Require-Aa ($score.Passed -and $score.Samples -eq 1) 'Exact one-code masked bound rejected'
		$values[27]=1.01/255;Require-Aa (!$K::MaskedCurrentOnly($K::Gray(8,8,$values),$reference,$mask).Passed) 'Masked maximum bound weakened';Reject-Aa {$K::MaskedCurrentOnly($reference,$reference,[byte[]]::new(64))}
	}
	Check-Aa 'matrix_changed_code_is_quantized_on_frozen_edge_domain' {
		$a=$K::Gray(2,1,[double[]]@(0,0));$mask=[byte[]]@(1,0)
		Require-Aa ($K::ChangedCodes($a,$K::Gray(2,1,[double[]]@((.49/255),1)),$mask,'linear') -eq 0) 'Sub-code/off-mask changes counted'
		Require-Aa ($K::ChangedCodes($a,$K::Gray(2,1,[double[]]@((1/255),0)),$mask,'linear') -eq 1) 'Real changed edge code ignored'
		Require-Aa ($K::ChangedCodes($a,$K::Gray(2,1,[double[]]@(($K::Decode(1/255.0)),0)),$mask,'srgb') -eq 1) 'Delivered transfer was ignored'
	}
	Check-Aa 'matrix_frozen_thin_replacement_has_no_eroded_interior' {
		$f=Read-MatrixJson $frozenFixturePath;$pose=$f.separateSequences.'invalid-motion'.frames[32].pose
		$mask=Get-MatrixCoverage $pose @(640,360) 'replacement-ribbon';Require-Aa (@($mask | Where-Object {$_ -eq 1}).Count -gt 0) 'Frozen ribbon has no coverage at all'
		Reject-Aa {$K::ValidityMask($mask,$mask,$true,$K::Gray(640,360,[double[]]::new(640*360)),[int[]]@(48,32,592,328))}
	}
	Check-Aa 'current_only_plan_has_nonempty_separate_wide_domain' {
		$plan=New-GameViewCurrentOnlyPlan
		Require-Aa ($plan.status -ceq 'Unverified' -and !$plan.nativeRendererExecuted -and $plan.archivedInvalidMotionBlocker.erodedPixels -eq 0) 'Geometry plan invented native success'
		Require-Aa ($plan.sequences[0].frames.Count -eq 33 -and $plan.sequences[0].geometricUpperBound.samples -gt 0 -and $plan.sequences[1].frames.Count -eq 40 -and $plan.sequences[1].geometricUpperBound.samples -gt 0) 'New independent current-only domain is empty'
		Require-Aa ($plan.sequences[1].frames[32].pose.geometry[2].previousOwnerUnavailable -eq $true -and $plan.sequences[1].frames[33].requirements.motionValidityReadback -eq $true) 'Real replacement/recovery requirements were lost'
	}
	Check-Aa 'matrix_native_identifiers_reject_bool_float_and_noncanonical_uint64' {
		foreach($bad in @($true,1.0,'01','18446744073709551616','-1','1.0')){Require-Aa (!(Test-MatrixUint64 $bad)) 'Lossy native identifier accepted'}
		Require-Aa ((Test-MatrixUint64 '18446744073709551615') -and (Test-MatrixUint64 ([uint64]7))) 'Exact native uint64 rejected'
		$missing=$false;try{Require-MatrixFields @{} @('owner')}catch [IO.FileNotFoundException]{$missing=$true};Require-Aa $missing 'Missing native proof was treated as successful'
	}
	Check-Aa 'matrix_rejects_wrong_host_profile_target_and_artifact_hash' {
		$proof=Join-Path $directory 'matrix-owners.json';[IO.File]::WriteAllText($proof,'{}');$proofHash=(Get-FileHash -LiteralPath $proof -Algorithm SHA256).Hash.ToLowerInvariant()
		$script:matrixContext=@{runNonce='selftest-only';hostManifestSha256=('a'*64)}
		$n=@{schemaVersion=1;fixtureId='game-view-graphics-native-v1';runNonce='selftest-only';caseId='case';hostType='EditorGameView';hostManifestSha256=('a'*64);normalOutput=$true
			content=@{graphicsProfileId='game-view-mesh-controls-v1';graphicsProfileSha256='1abdc2f497c0473fc69ce1b5beccd499c161b1d5a1907f5a15d99e0642fc5c4b';poseFileSha256=$frozenFixtureSha256;archiveControlsSha256='accb2c06ee36ef9be41698252b2d3e744a89b7dd6828d38cd303be68ab055936';poseSha256='pose';sequence='continuous';sampleIndex=0;actualOwnerProofPath='matrix-owners.json';actualOwnerProofSha256=$proofHash}
			owner=@{cameraId=('1'*32);frameId='1';settingsRevision='1';publicationIndex=0;renderer='1';backend='1';viewLifetime='1';outputKind=0;outputId=2;physicalPassGeneration='1';rasterTargetGeneration='1';processingTargetGeneration='1';displayTargetGeneration='1'}
			configuration=@{aaMode=0;upscalingMode=0;vrsEnabled=$false;sharpness=0;internalExtent=@(8,8);outputExtent=@(8,8)};execution=@{meshTaskDrawCount=1;indexedDrawCount=0;coverageSamples=1};submission=@{accepted=$true;completed=$true;serial='1';completionSerial='1';commandSerial='1'};captures=@()}
		$case=@{caseId='case';hostType='EditorGameView';requested=@{aaMode=0;upscalingMode=0;vrsEnabled=$false;sharpness=0}};$expected=@{sequence='continuous';sampleIndex=0;poseSha256='pose';extent=@(8,8)}
		foreach($change in @('host','profile','target')){
			$bad=$n | ConvertTo-Json -Depth 12 | ConvertFrom-Json -AsHashtable
			switch($change){host{$bad.runNonce='another-run'} profile{$bad.content.graphicsProfileSha256=('b'*64)} target{$bad.owner.outputKind=2}}
			$nativePath=Join-Path $directory ('native-'+$change+'.json');[IO.File]::WriteAllText($nativePath,($bad | ConvertTo-Json -Depth 12));$hash=(Get-FileHash -LiteralPath $nativePath -Algorithm SHA256).Hash.ToLowerInvariant()
			$image=@{file='not-captured.png';format='PNG8';encoding='srgb';extent=@(8,8);colorSpace='BT709';signalDomain='display-referred';sha256=('c'*64);nativePath=('native-'+$change+'.json');nativeSha256=$hash;imageStage='processed'}
			Reject-Aa {Read-MatrixImage $directory $image $expected $case 'candidate'}
			$image.nativeSha256=('0'*64);Reject-Aa {Read-MatrixImage $directory $image $expected $case 'candidate'}
		}
		# Decoder/provenance regression only: these generated pixels never enter
		# a complete matrix manifest or claim that an engine executed.
		$png=$K::SyntheticPng(8,8,[byte[]](0..63 | ForEach-Object {40;40;40;255}),0);$imagePath=Join-Path $directory 'matrix-pixels.png';[IO.File]::WriteAllBytes($imagePath,$png);$pngHash=$K::Hash($png)
		$n.display=@{sampledGeneration='1';contentSerial='1';submitSerial='1';completionSerial='1'}
		$n.captures=@(@{stage='processed';sha256=$pngHash;path='matrix-pixels.png';completed=$true;backendReadback=$true;deterministicFallback=$false;frameId='1';settingsRevision='1';targetGeneration='1';processingTargetGeneration='1';deliveredEncoding='srgb';extent=@(8,8)})
		$nativePath=Join-Path $directory 'native-decoder-only.json';[IO.File]::WriteAllText($nativePath,($n | ConvertTo-Json -Depth 12))
		$image=@{file='matrix-pixels.png';format='PNG8';encoding='srgb';extent=@(8,8);colorSpace='BT709';signalDomain='display-referred';sha256=$pngHash;nativePath='native-decoder-only.json';nativeSha256=(Get-FileHash -LiteralPath $nativePath -Algorithm SHA256).Hash.ToLowerInvariant();imageStage='processed'}
		$script:matrixVerifiedCandidates=@{};$decoded=Read-MatrixImage $directory $image $expected $case 'candidate';Require-Aa ($decoded.image.Width -eq 8 -and $script:matrixVerifiedCandidates.Count -eq 1) 'Exact typed decoder/owner join failed'
		foreach($field in @('frameId','targetGeneration','processingTargetGeneration')){
			$bad=$n | ConvertTo-Json -Depth 12 | ConvertFrom-Json -AsHashtable;$bad.captures[0][$field]='2';[IO.File]::WriteAllText($nativePath,($bad | ConvertTo-Json -Depth 12));$image.nativeSha256=(Get-FileHash -LiteralPath $nativePath -Algorithm SHA256).Hash.ToLowerInvariant();Reject-Aa {Read-MatrixImage $directory $image $expected $case 'candidate'}
		}

	}
	Check-Aa 'matrix_missing_input_stays_unverified_with_exact_host_identity' {
		$lane=Join-Path $directory 'matrix-lane';$null=[IO.Directory]::CreateDirectory($lane)
		$case=@{caseId='native-off-rate-off';expectedOutcome='Supported'};$laneManifest=@{schemaVersion=1;fixtureId='game-view-graphics-matrix-v1';runNonce='selftest-only';hostType='EditorGameView';cases=@($case)}
		$hostPath=Join-Path $lane 'host-manifest.json';[IO.File]::WriteAllText($hostPath,($laneManifest | ConvertTo-Json -Depth 8));$hash=(Get-FileHash -LiteralPath $hostPath -Algorithm SHA256).Hash.ToLowerInvariant()
		$m=@{schemaVersion=1;fixtureId='game-view-graphics-matrix-v1';runNonce='selftest-only';poseFileSha256=$frozenFixtureSha256;graphicsProfileId='game-view-mesh-controls-v1';graphicsProfileSha256='1abdc2f497c0473fc69ce1b5beccd499c161b1d5a1907f5a15d99e0642fc5c4b';hostManifests=@{EditorGameView=@{path='matrix-lane/host-manifest.json';sha256=$hash}}}
		$path=Join-Path $directory 'matrix-manifest.json';[IO.File]::WriteAllText($path,($m | ConvertTo-Json -Depth 10));$r=Invoke-GameViewMatrixScore $path $case.caseId 'EditorGameView'
		Require-Aa ($r.status -ceq 'Unverified' -and $r.runNonce -ceq 'selftest-only' -and $r.caseId -ceq $case.caseId -and $r.hostManifestSha256 -ceq $hash -and $r.hostType -ceq 'EditorGameView') 'Missing evidence lost identity or falsely passed'
		[IO.File]::AppendAllText($hostPath,' ');Reject-Aa {Read-MatrixArtifact $directory 'matrix-lane/host-manifest.json' $hash}
	}
	Check-Aa 'normal_reset_odd_extent_uses_full_frozen_crop_and_one_code_bound' {
		$black=$K::Gray(641,361,[double[]]::new(641*361));$values=[double[]]::new(641*361);$values[40*641+60]=1.0/255
		$score=$K::FreshReset($K::Gray(641,361,$values),$black,[int[]]@(48,32,592,328));Require-Aa ($score.Passed -and $score.Samples -eq 544*296) 'Odd-grid fixed reset crop/limit changed'
		$values[40*641+60]=1.01/255;Require-Aa (!$K::FreshReset($K::Gray(641,361,$values),$black,[int[]]@(48,32,592,328)).Passed) 'Reset one-code maximum weakened'
		Reject-Aa {$K::FreshReset($K::Gray(640,360,[double[]]::new(640*360)),$black,[int[]]@(48,32,592,328))}
	}
	Check-Aa 'normal_spatial_geometry_domain_and_matched_history_are_independent' {
		$coverage=[byte[]]::new(16*12);for($y=0;$y -lt 12;$y++){for($x=8;$x -lt 16;$x++){$coverage[$y*16+$x]=1}}
		$objects=[Collections.Generic.List[byte[]]]::new();$objects.Add($coverage);$mask=$K::GeometryEdges($objects.ToArray(),16,12,[int[]]@(2,2,14,10));Require-Aa (@($mask|Where-Object {$_ -eq 1}).Count -gt 0) 'Empty geometry edge mask'
		$a=$K::Gray(16,12,[double[]]::new(16*12));$v=[double[]]::new(16*12);$v[5*16+7]=$K::Decode(1/255.0);$b=$K::Gray(16,12,$v);Require-Aa ($K::ChangedEligibleCodes($a,$b,$mask) -eq 1) 'Eligible encoded change count changed'
		$x=@{step=@{poseSha256='pose';simulationTick=1};native=@{poseSha256='pose';nativeJitterPhase=1;historyValid=$true;temporalPreviousFrameId='17'}}
		$y=@{step=@{poseSha256='pose';simulationTick=1};native=@{poseSha256='pose';nativeJitterPhase=1;historyValid=$true;temporalPreviousFrameId='27'}}
		Assert-NormalSpatialPhasePair $x $y @{native=@{frameId='17'}} @{native=@{frameId='27'}} 1
		$y.native.nativeJitterPhase=2;Reject-Aa {Assert-NormalSpatialPhasePair $x $y @{native=@{frameId='17'}} @{native=@{frameId='27'}} 1};$y.native.nativeJitterPhase=1
		Reject-Aa {Assert-NormalSpatialPhasePair $x $y @{native=@{frameId='18'}} @{native=@{frameId='27'}} 1}
	}
	Check-Aa 'normal_backend_resize_bridge_preserves_original_authority' {
		$o=@{receipt=@{effectiveRevision='2';appliedFrameId='8'}}
		$old=@{backend='3';renderer='5';effectiveRevision='2';graphicsRequestId='1';canonicalAppliedFrameId='8';camera=@{cameraId='camera'};lifecycle=@{projectGeneration='1';playSessionGeneration='2'}}
		$n=@{backend='4';renderer='5';effectiveRevision='2';graphicsRequestId='1';canonicalAppliedFrameId='8';frameId='20';resetKind='Resize';nativeResetVerified=$true;camera=$old.camera;lifecycle=$old.lifecycle}
		$b=@{active=$true;originalBackend='3';currentBackend='4';originalRevision='2';currentRevision='6';originalAppliedFrameId='8';currentPublishedFrameId='19';fullValuesEqual=$true;originalValues=@(@{id=1;kind=0;value=$false});currentValues=@(@{id=1;kind=0;value=$false});originalTarget=@{scope=0;camera=$null;view=$null};currentTarget=@{scope=0;camera=$null;view=$null};originalPreset=$null;currentPreset=$null;originalSampleCount=1;currentSampleCount=1;originalCustomPostProcessStages=0;currentCustomPostProcessStages=0}
		$n.backendRebase=$b
		Require-Aa (Assert-NormalBackendRebase $n $old $old $o 'resize' $false $false 0) 'Real first resize bridge rejected'
		$b.currentValues[0].value=$true;Reject-Aa {Assert-NormalBackendRebase $n $old $old $o 'resize' $false $false 0};$b.currentValues[0].value=$false
		Reject-Aa {Assert-NormalBackendRebase $n $old $old $o 'continuous' $false $false 0}
		Reject-Aa {Assert-NormalBackendRebase $n $old $old $o 'resize' $false $false 1}
		$b.originalRevision='7';Reject-Aa {Assert-NormalBackendRebase $n $old $old $o 'resize' $false $false 0};$b.originalRevision='2'
		$b.currentPublishedFrameId='21';Reject-Aa {Assert-NormalBackendRebase $n $old $old $o 'resize' $false $false 0};$b.currentPublishedFrameId='19'
		$n.Remove('backendRebase');Reject-Aa {Assert-NormalBackendRebase $n $old $old $o 'resize' $false $false 0}
		$n.backend='3';Require-Aa (!(Assert-NormalBackendRebase $n $old $old $o 'resize' $false $false 0)) 'Archived stable-backend evidence changed'
	}
	Check-Aa 'normal_sequence_missing_completion_is_unverified_wrong_schema_rejected' {
		$path=Join-Path $directory 'normal-metadata-negative.json'
		$record=@{schemaVersion=1;fixtureId='game-view-temporal-sequence-collection-v1';collectionStatus='PreparedOnly';runNonce='numerical-only';hostType='EditorGameView';caseId='case';planSha256=('a'*64);nativeEvidence=@();hostLifecycle=@{forcedTermination=$false;exitCode=0};executableSha256=('b'*64)}
		[IO.File]::WriteAllText($path,($record|ConvertTo-Json -Depth 8))
		$missing=$false;try{Read-NormalSequenceCollection $path $false}catch [IO.FileNotFoundException]{$missing=$true};Require-Aa $missing 'Uncompleted collection did not remain unverified'
		$record.fixtureId='wrong-protocol';[IO.File]::WriteAllText($path,($record|ConvertTo-Json -Depth 8));Reject-Aa {Read-NormalSequenceCollection $path $false}
	}
	Check-Aa 'normal_sequence_native_color_requires_exact_swizzle_transfer_and_bytes' {
		$raw=[byte[]]@(30,20,10,255);$rgb=[double[]]@(($K::Decode(10/255.0)),($K::Decode(20/255.0)),($K::Decode(30/255.0)))
		$image=[TerraEngine.Tests.PostProcessImageQuality.RgbImage]::new(1,1,$rgb)
		$K::VerifyNormalNative($raw,$image,50,2,2);Reject-Aa {$K::VerifyNormalNative($raw,$image,43,2,2)};Reject-Aa {$K::VerifyNormalNative($raw,$image,50,1,2)}
		$raw=[byte[]]@(128,128,128,255);$image=$K::Gray(1,1,[double[]]@(($K::Decode(188/255.0))));$K::VerifyNormalNative($raw,$image,37,1,2)
		$raw=[byte[]](0..3|ForEach-Object {[BitConverter]::GetBytes([float]$(if($_ -eq 3){1}else{.25}))});$image=$K::Gray(1,1,[double[]]@(($K::Decode(137/255.0))));$K::VerifyNormalNative($raw,$image,109,1,2)
		Reject-Aa {$K::VerifyNormalNative($raw[0..14],$image,109,1,2)}
	}
	Check-Aa 'normal_sequence_internal_motion_requires_replacement_invalidity_and_recovery' {
		$raw=[byte[]]::new(4*4*16);$ribbon=[byte[]]::new(16);$thin=[byte[]]::new(16);$ribbon[5]=1;$thin[10]=1
		[Array]::Copy([BitConverter]::GetBytes([float]1),0,$raw,10*16+12,4)
		Reject-Aa {$K::VerifyNormalMotion($raw,4,4,$ribbon,$thin,0.25,$true)}
		[Array]::Copy([BitConverter]::GetBytes([float]0.25),0,$raw,10*16+8,4)
		$c=$K::VerifyNormalMotion($raw,4,4,$ribbon,$thin,0.25,$true);Require-Aa ($c[0] -eq 1 -and $c[1] -eq 0 -and $c[3] -eq 1) 'Motion witness counts changed'
		Reject-Aa {$K::VerifyNormalMotion($raw,4,4,$ribbon,$thin,0.25,$false)}
		[Array]::Copy([BitConverter]::GetBytes([float]1),0,$raw,5*16+12,4);$null=$K::VerifyNormalMotion($raw,4,4,$ribbon,$thin,0.25,$false)
		Reject-Aa {$K::VerifyNormalMotion($raw,4,4,$ribbon,$thin,0.25,$true)}
		[Array]::Copy([BitConverter]::GetBytes([float]0.5),0,$raw,5*16+12,4);Reject-Aa {$K::VerifyNormalMotion($raw,4,4,$ribbon,$thin,0.25,$false)}
		Reject-Aa {$K::VerifyNormalMotion($raw,8,3,$ribbon,$thin,0.25,$false)}
		$coverage=[byte[]]::new(49);foreach($y in 1..5){foreach($x in 1..5){$coverage[$y*7+$x]=1}}
		$interior=$K::MotionInterior($coverage,7,7)
		Require-Aa ($interior[24] -eq 1 -and @($interior | Where-Object {$_ -eq 1}).Count -eq 1) 'Only the two-pixel interior may prove ribbon ownership'
	}
	$failures=@($checks|Where-Object {!$_.passed});$result=@{scope='NumericalSyntheticFixtureOnly';host='PowerShell7-.NET-WindowsGDIPlus';powerShellVersion=$PSVersionTable.PSVersion.ToString();dotNetVersion=[Environment]::Version.ToString();workingDirectory=$directory;nativeRendererExecuted=$false;testsRun=$checks.Count;failures=$failures.Count;passed=($failures.Count -eq 0);checks=$checks.ToArray()}
	$path=if($SelfTestOutput){$SelfTestOutput}else{Join-Path $directory 'numerical-selftest.json'};Write-AaFresh $path $result
	$result|ConvertTo-Json -Depth 8
	if($failures.Count){throw 'Image-quality numerical tests failed.'}
}elseif($PSCmdlet.ParameterSetName -ceq 'GameViewMatrix'){
	Require-Aa (!(Test-Path -LiteralPath $Output)) 'Score output must be fresh'
	try{$result=Invoke-GameViewMatrixScore $GameViewGraphicsMatrixManifest $CaseId $HostType}catch{
		$failure=$_.Exception;while($failure.InnerException){$failure=$failure.InnerException}
		$result=@{schemaVersion=1;fixtureId='game-view-graphics-matrix-v1';scorerVersion='game-view-graphics-quality-v1';runNonce=$null;caseId=$CaseId;hostType=$HostType;hostManifestSha256=$null;sourceImageSha256=$null;status=$(if($failure -is [IO.InvalidDataException]){'Failed'}else{'Unverified'});sequences=@();spatialChangedCodeCount=0;qualificationComplete=$false;reason=$failure.Message}
		# Retain every available immutable identity even if a later artifact fails
		# its hash check. This records the attempted lane without inventing facts.
		try{$attempt=Read-MatrixJson $GameViewGraphicsMatrixManifest;$result.runNonce=$attempt.runNonce;$result.hostManifestSha256=$attempt.hostManifests[$HostType].sha256}catch{}
	}
	Write-AaFresh $Output $result;$result | ConvertTo-Json -Depth 80
	if($result.status -ceq 'Failed'){throw 'Game View matrix image checks failed.'}
	if($result.status -ceq 'Unverified'){exit 2}
}else{
	Require-Aa (!(Test-Path -LiteralPath $Output)) 'Score output must be fresh'
	try{$result=Invoke-AaScore $Manifest $Modes}catch{$result=@{scope='PostProcessImageQualityScoring';status='Invalid';qualificationComplete=$false;reason=$_.Exception.Message}}
	Write-AaFresh $Output $result
	if($result.status -cne 'PassedMeasuredSubset'){throw "Image scoring failed/invalid: $($result|ConvertTo-Json -Depth 4 -Compress)"}
	$result|ConvertTo-Json -Depth 80
}
