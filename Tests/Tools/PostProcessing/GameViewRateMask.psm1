# Independent geometric mask for the frozen moving-edges witness. This module
# consumes no rendered image. Native projection/geometry acceptance is owned by
# the calling fixture. Omit -NativeProjectionVerified for offline derivation;
# the native binder must compare these expected facts before enabling a witness.
Set-StrictMode -Version Latest

function Get-GameViewRateMask {
	[CmdletBinding()]
	param(
		[Parameter(Mandatory)][string]$FixturePath,
		[Parameter(Mandatory)][ValidateRange(0,2147483647)][int]$Phase,
		[Parameter(Mandatory)][ValidateRange(1,16384)][int]$RasterWidth,
		[Parameter(Mandatory)][ValidateRange(1,16384)][int]$RasterHeight,
		[Parameter(Mandatory)][ValidateRange(1,16384)][int]$OutputWidth,
		[Parameter(Mandatory)][ValidateRange(1,16384)][int]$OutputHeight,
		[Parameter(Mandatory)][double[]]$ProjectionMatrixFloat32,
		[Parameter(Mandatory)][long[]]$CameraPositionTicks,
		[switch]$NativeProjectionVerified,
		[switch]$SweptForeground
	)
	if ([long]$RasterWidth*$RasterHeight -gt 16777216) { throw 'Mask exceeds the bounded 16M-pixel fixture limit.' }
	$bytes = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $FixturePath).Path)
	$fixture = [Text.Encoding]::UTF8.GetString($bytes) | ConvertFrom-Json
	if ($fixture.fixtureId -ne 'moving-edges-v1' -or $fixture.status -ne 'FrozenFixture') { throw 'Expected the frozen moving-edges-v1 recipe.' }
	$matches = @($fixture.poses | Where-Object phase -eq $Phase)
	if ($matches.Count -ne 1) { throw 'Phase must name exactly one frozen continuous pose.' }
	$row = $matches[0]; $pose = $row.pose
	if ($pose.projection -ne 'orthographic' -or $pose.verticalSpanWorldUnits -ne 360 -or
		$OutputWidth -ne $pose.outputExtent[0] -or $OutputHeight -ne $pose.outputExtent[1]) { throw 'Output or projection differs from frozen pose.' }
	if ($CameraPositionTicks.Count -ne 3 -or $CameraPositionTicks[2] -ne 0) { throw 'Expected the frozen three-axis camera with zero Z displacement.' }
	for ($i=0; $i -lt 3; ++$i) { if ($CameraPositionTicks[$i] -ne $pose.cameraPositionTicks[$i]) { throw 'Native camera differs from frozen pose.' } }
	# GLM column-major RH_ZO orthographic matrix, with the Vulkan Y flip.
	$expected = [double[]]@((2.0/640),0,0,0, 0,(-2.0/360),0,0, 0,0,(1.0/(0.1-16)),0, 0,0,(0.1/(0.1-16)),1)
	if ($ProjectionMatrixFloat32.Count -ne 16) { throw 'Projection needs 16 column-major elements.' }
	for ($i=0; $i -lt 16; ++$i) {
		$v=$ProjectionMatrixFloat32[$i]
		if ([double]::IsNaN($v) -or [double]::IsInfinity($v) -or [Math]::Abs($v-[double][float]$expected[$i]) -gt 1e-9) { throw "Native projection element $i differs from frozen float32 projection." }
	}
	$geometry=@($pose.geometry)
	$panel=@($geometry | Where-Object id -eq 'slanted-panel')
	if ($panel.Count -ne 1 -or $panel[0].depth -ne 3) { throw 'Frozen slanted panel is missing or has changed depth.' }
	# All nearer polygons, including animated ribbons, are independently excluded.
	# Reject unknown/rear geometry rather than silently inventing visibility.
	foreach ($g in $geometry) {
		if ($g.id -notin @('slanted-panel','thin-rigid-foreground','deforming-ribbon','replacement-ribbon','occluder') -or
			$g.verticesTicks.Count -ne 4 -or ($g.id -ne 'slanted-panel' -and $g.depth -ge 3)) { throw 'Unexpected frozen geometry.' }
	}
	if (-not ('TerraGameViewRateMaskV2' -as [type])) {
		# The bounded polygon loop runs as CPU code to avoid a PowerShell callback
		# per pixel. It neither imports graphics APIs nor samples candidate pixels.
		Add-Type -TypeDefinition @"
using System;
public static class TerraGameViewRateMaskV2 {
 public static uint[] Build(int w,int h,int ow,int oh,double[][] polygons,double[] window) {
  uint[] words=new uint[((long)w*h+31)/32];
  // A full raster pixel footprint must remain outside every excluded edge.
  // Distances use output-pixel units, including anisotropic raster scaling.
  // The additional half pixel covers the bounded native output jitter.
  double radius=2.0+0.5+0.5*Math.Sqrt(Math.Pow((double)ow/w,2)+Math.Pow((double)oh/h,2));
  for(int y=0;y<h;y++)for(int x=0;x<w;x++) {
   double px=(x+0.5)*ow/w,py=(y+0.5)*oh/h;
   if(px<=radius||py<=radius||ow-px<=radius||oh-py<=radius)continue;
   if(window.Length!=0&&(px<window[0]||py<window[1]||px>=window[2]||py>=window[3]))continue;
   bool eligible=Inside(polygons[0],px,py)&&Distance(polygons[0],px,py)>radius;
   for(int i=1;eligible&&i<polygons.Length;i++)
    if(Inside(polygons[i],px,py)||Distance(polygons[i],px,py)<=radius)eligible=false;
   if(eligible){long bit=(long)y*w+x;words[bit/32]|=1u<<(int)(bit%32);}
  }
  return words;
 }
 static bool Inside(double[] p,double x,double y) {
  bool hit=false;for(int i=0,j=p.Length-2;i<p.Length;j=i,i+=2)
   if((p[i+1]>y)!=(p[j+1]>y)&&x<(p[j]-p[i])*(y-p[i+1])/(p[j+1]-p[i+1])+p[i])hit=!hit;
  return hit;
 }
 static double Distance(double[] p,double x,double y) {
  double best=double.PositiveInfinity;for(int i=0,j=p.Length-2;i<p.Length;j=i,i+=2){
   double dx=p[i]-p[j],dy=p[i+1]-p[j+1],den=dx*dx+dy*dy;
   double t=den==0?0:Math.Max(0,Math.Min(1,((x-p[j])*dx+(y-p[j+1])*dy)/den));
   double ax=x-p[j]-t*dx,ay=y-p[j+1]-t*dy;best=Math.Min(best,ax*ax+ay*ay);
  }return Math.Sqrt(best);
 }
}
"@
	}
	# Swept bounds are deliberately conservative: all declared nearer polygons
	# across the frozen recipe, with a fixed phase0 camera, not an animated replay.
	$blockers=@($geometry | Where-Object id -ne 'slanted-panel')
	if ($SweptForeground) {
		function Collect-NearGeometry($node) {
			if ($null -eq $node) { return }
			if ($node -is [pscustomobject]) {
				if ($node.PSObject.Properties['geometry']) { foreach ($g in $node.geometry) { if ($g.depth -lt 3) { $g } } }
				foreach ($property in $node.PSObject.Properties) { Collect-NearGeometry $property.Value }
			} elseif ($node -is [array]) { foreach ($item in $node) { Collect-NearGeometry $item } }
		}
		$near=@(Collect-NearGeometry $fixture); $blockers=@()
		foreach ($group in ($near | Group-Object id | Sort-Object Name)) {
			$vertices=@($group.Group | ForEach-Object { foreach ($v in $_.verticesTicks) { ,$v } })
			$xs=@($vertices | ForEach-Object { [double]$_[0] }); $ys=@($vertices | ForEach-Object { [double]$_[1] })
			$loX=($xs|Measure-Object -Minimum).Minimum; $hiX=($xs|Measure-Object -Maximum).Maximum
			$loY=($ys|Measure-Object -Minimum).Minimum; $hiY=($ys|Measure-Object -Maximum).Maximum
			$blockers+= [pscustomobject]@{ id=$group.Name; depth=0; verticesTicks=@(@($loX,$loY),@($hiX,$loY),@($hiX,$hiY),@($loX,$hiY)) }
		}
	}
	$ordered=@($panel[0])+$blockers
	$polygons=[Collections.Generic.List[double[]]]::new()
	foreach ($g in $ordered) {
		$p=[Collections.Generic.List[double]]::new()
		foreach ($v in $g.verticesTicks) {
			if ($v.Count -ne 2) { throw 'Malformed frozen vertex.' }
			$p.Add((([double]$v[0]-$CameraPositionTicks[0])/4096.0)*$OutputWidth/640.0)
			$p.Add((([double]$v[1]+$CameraPositionTicks[1])/4096.0)*$OutputHeight/360.0)
		}
		$polygons.Add($p.ToArray())
	}
	# The normal-host witness samples the right side of the panel. All frozen
	# near polygons lie left of this window, including their swept camera range.
	# The full polygon check still erodes and excludes blocked pixels in it.
	[double[]]$window=@()
	if($SweptForeground){$window=@(552,48,616,312)}
	$words=[TerraGameViewRateMaskV2]::Build($RasterWidth,$RasterHeight,$OutputWidth,$OutputHeight,$polygons.ToArray(),$window)
	$packed=[byte[]]::new($words.Length*4); $count=0L
	for ($i=0; $i -lt $words.Length; ++$i) {
		# Explicit little-endian encoding is the Vulkan uint ABI, independent of
		# JSON's signed integer conversions or the host BitConverter endianness.
		$word=[uint32]$words[$i]
		for ($b=0;$b -lt 4;++$b) { $packed[$i*4+$b]=[byte](($word -shr ($b*8)) -band 255) }
		while ($word) { $word=$word -band ($word-1); ++$count }
	}
	if (!$count) { throw 'Frozen geometric exclusions leave no eligible pixels.' }
	$hash={param([byte[]]$data) ([Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($data))).ToLowerInvariant()}
	$input=[ordered]@{ schemaVersion=1; fixtureSha256=(& $hash $bytes); phase=$Phase; poseSha256=$row.poseSha256;
		rasterExtent=@($RasterWidth,$RasterHeight); outputExtent=@($OutputWidth,$OutputHeight);
		projectionMatrixFloat32=$ProjectionMatrixFloat32; cameraPositionTicks=$CameraPositionTicks;
		erodeOutputPixels=2; referenceEdgeDilationOutputPixels=2; fullRasterFootprint=$true; jitterPaddingOutputPixels=0.5;
		sweptForeground=[bool]$SweptForeground; eligibleOutputWindow=$window; geometry=$ordered }
	$inputJson=$input | ConvertTo-Json -Depth 20 -Compress
	[pscustomobject]@{ schemaVersion=1; inputSha256=(& $hash ([Text.Encoding]::UTF8.GetBytes($inputJson)));
		input=$input; maskSha256=(& $hash $packed); rasterWidth=$RasterWidth; rasterHeight=$RasterHeight;
		outputWidth=$OutputWidth; outputHeight=$OutputHeight; eligiblePixelCount=$count;
		wordCount=$words.Length; words=[uint32[]]$words; packedLittleEndian=$packed;
		expectedProjectionMatrixFloat32=[float[]]$expected; expectedCameraPositionTicks=[long[]]$pose.cameraPositionTicks;
		projectionEvidenceSource=$(if ($NativeProjectionVerified) { 'caller-native-values-matched-frozen' } else { 'offline-canonical-values-only' });
		gpuObservation=$false; requiresNativeFrozenGeometryProof=$true }
}
Export-ModuleMember -Function Get-GameViewRateMask
