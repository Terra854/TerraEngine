# CPU-only helpers on import. Native/UI operations live only in the wrapper's
# explicit Execute path. PNG decoding uses the Windows framework, not new deps.
Set-StrictMode -Version Latest
function Get-WaterCommissionVariantProof([string]$Project) {
	function Canonical($Value){
		if($Value -is [Collections.IDictionary]){$keys=[string[]]$Value.Keys;[Array]::Sort($keys,[StringComparer]::Ordinal);$copy=[ordered]@{};foreach($k in $keys){$copy[$k]=Canonical $Value[$k]};return $copy}
		if($Value -is [Collections.IEnumerable] -and $Value -isnot [string]){$copy=@();foreach($v in $Value){$copy+=,(Canonical $v)};return ,$copy};return $Value
	}
	function Same($A,$B){(ConvertTo-Json -InputObject (Canonical $A) -Depth 100 -Compress) -ceq (ConvertTo-Json -InputObject (Canonical $B) -Depth 100 -Compress)}
	$dir=Join-Path $Project 'Assets/Scenes';$body='be000000000000000000000000000001';$island='bc000000000000000000000000000002'
	$enabled=Read-WaterProbeJson (Join-Path $dir 'EarlyWater.tescene');$water=@($enabled.objects|Where-Object uuid -ceq $body)
	if($water.Count -ne 1 -or !$water[0].components.WaterBodyComponent.active -or !$water[0].components.WaterBodyComponent.boundary.cutouts.Count){throw 'Enabled source must contain the real active authored Water and cutout'}
	$disabled=Read-WaterProbeJson (Join-Path $dir 'EarlyWater-Disabled.tescene');$expected=Read-WaterProbeJson (Join-Path $dir 'EarlyWater.tescene');$expected.name=$disabled.name;($expected.objects|Where-Object uuid -ceq $body).components.WaterBodyComponent.active=$false
	if(!(Same $expected $disabled)){throw 'Disabled source differs beyond authored Water active/name'}
	$dry=Read-WaterProbeJson (Join-Path $dir 'OpaquePreparationOnly.tescene');$expected=Read-WaterProbeJson (Join-Path $dir 'EarlyWater.tescene');$expected.name=$dry.name;$expected.objects=@($expected.objects|Where-Object uuid -cne $body)
	if(!(Same $expected $dry)){throw 'No-Water reference changed opaque scene or camera'}
	$cutout=Read-WaterProbeJson (Join-Path $dir 'EarlyWater-CutoutWitness.tescene');$expected=Read-WaterProbeJson (Join-Path $dir 'EarlyWater.tescene');$expected.name=$cutout.name;($expected.objects|Where-Object uuid -ceq $island).components.Remove('MeshRenderComponent')
	if(!(Same $expected $cutout)){throw 'Bare-cutout source differs beyond island mesh removal/name'}
	return @{scope='Authored source relation only';enabledDisabled='Only Water active/name differ';disabledNoWater='Only Water object presence/name differ';cutout='Only island mesh presence/name differ';nativeConsumedBodyProof='Unverified'}
}
function Find-WaterCommissionPoseJoin($Trace,$Capture,[string]$PoseSequence,[uint32]$AaMode=0) {
	if(!$Capture.ContainsKey('backendTarget')){return $null}
	foreach($event in $Trace.events){foreach($sample in $event.samples){
		if(!$sample.sampledByAcceptedUiSubmit -or !$sample.content){continue};$c=$sample.content
		if([string]$c.frameId -cne [string]$Capture.frameId -or [string]$c.poseSequence -cne $PoseSequence -or [string]$c.targetGeneration -cne [string]$Capture.backendTarget.targetGeneration -or [string]$c.rendererSessionGeneration -cne [string]$Capture.backendTarget.rendererSessionGeneration -or [string]$c.settingsRevision -cne [string]$Capture.settingsRevision -or $c.outputWidth -ne $Capture.backendTarget.sourceWidth -or $c.outputHeight -ne $Capture.backendTarget.sourceHeight -or $c.aaMode -ne $AaMode -or $c.imageStage -cne $Capture.imageStage){continue}
		# This establishes exact submitted Scene content/pose. Preserve UI
		# completion independently; do not reuse one namespace as another.
		$complete=0UL;foreach($later in $Trace.events){if($later.lifecycle -and [string]$later.lifecycle.rendererSessionGeneration -ceq [string]$c.rendererSessionGeneration -and [string]$later.lifecycle.backendResourceGeneration -ceq [string]$c.backendResourceGeneration){$complete=[Math]::Max($complete,[uint64]$later.completedUiSubmissionSerial)}}
		return @{scope='ExactSceneTraceContent';eventSequence=$event.eventSequence;content=$c;uiSubmissionSerial=$event.submissionSerial;observedCompletedUiSubmissionSerial=[string]$complete;uiCompletionObserved=($event.submissionSerial -and $complete -ge [uint64]$event.submissionSerial);sampledDescriptorSession=$sample.descriptorSessionIdentity;sampledResourceGeneration=$sample.resourceGeneration}
	}}
	return $null
}
function Get-WaterCommissionProjection($State,[double[]]$Point,[int]$Width,[int]$Height) {
	if($State.projection -cne 'perspective'){return $null}
	$camera=$State.camera;$eye=@($camera.position.offsetMetres);$f=@($camera.forward);$up=@($camera.up)
	# The fixture stays in canonical cell zero. Never flatten arbitrary worlds.
	if(@($camera.position.cell.Values|Where-Object {[string]$_ -cne '0'}).Count){return $null}
	$r=@(($f[1]*$up[2]-$f[2]*$up[1]),($f[2]*$up[0]-$f[0]*$up[2]),($f[0]*$up[1]-$f[1]*$up[0]));$length=[Math]::Sqrt(($r|ForEach-Object {$_*$_}|Measure-Object -Sum).Sum)
	if($length -le 0){return $null};$r=@($r|ForEach-Object {$_/$length});$u=@(($r[1]*$f[2]-$r[2]*$f[1]),($r[2]*$f[0]-$r[0]*$f[2]),($r[0]*$f[1]-$r[1]*$f[0]));$d=0.0;$x=0.0;$y=0.0
	for($i=0;$i -lt 3;$i++){$v=$Point[$i]-$eye[$i];$d+=$v*$f[$i];$x+=$v*$r[$i];$y+=$v*$u[$i]}
	if($d -le 0){return $null};$tan=[Math]::Tan([double]$camera.fieldOfViewDegrees*[Math]::PI/360.0)
	$px=[int][Math]::Floor(($x/($d*$tan*($Width/[double]$Height))+1)*$Width/2);$py=[int][Math]::Floor((1-$y/($d*$tan))*$Height/2)
	if($px -lt 0 -or $px -ge $Width -or $py -lt 0 -or $py -ge $Height){return $null};return @($px,$py)
}
function Compare-WaterCommissionRgb([string]$Before,[string]$After,$BeforeState,$AfterState,$BeforeCapture,$AfterCapture,[object[]]$Marks) {
	# RGB metrics are observations only. They cannot certify Water ownership,
	# coverage/picking, temporal correctness or final product acceptance.
	foreach($key in @('projection','camera')){if((ConvertTo-Json $BeforeState[$key] -Depth 30 -Compress) -cne (ConvertTo-Json $AfterState[$key] -Depth 30 -Compress)){return @{status='Unverified';reason='Scene camera input changed'}}}
	if([string]$BeforeCapture.backendTarget.rendererSessionGeneration -cne [string]$AfterCapture.backendTarget.rendererSessionGeneration){return @{status='Unverified';reason='Renderer session changed'}}
	foreach($key in @('width','height','imageStage','sourceEncoding','deliveredEncoding')){if([string]$BeforeCapture[$key] -cne [string]$AfterCapture[$key]){return @{status='Unverified';reason="Capture $key differs"}}}
	if($BeforeCapture.backendTarget.sourceWidth -ne $AfterCapture.backendTarget.sourceWidth -or $BeforeCapture.backendTarget.sourceHeight -ne $AfterCapture.backendTarget.sourceHeight){return @{status='Unverified';reason='Native extent changed'}}
	try {Add-Type -AssemblyName System.Drawing.Common -ErrorAction Stop}catch{try{Add-Type -AssemblyName System.Drawing -ErrorAction Stop}catch{return @{status='Unverified';reason='Windows PNG decoder unavailable'}}}
	$a=$null;$b=$null
	try {
		$a=[Drawing.Bitmap]::new($Before);$b=[Drawing.Bitmap]::new($After)
		if($a.Width -ne $b.Width -or $a.Height -ne $b.Height -or $a.Width -ne $BeforeCapture.width -or $a.Height -ne $BeforeCapture.height){return @{status='Unverified';reason='PNG/native delivered dimensions differ'}}
		$changed=0L;$max=0;$sum=0L
		for($y=0;$y -lt $a.Height;$y++){for($x=0;$x -lt $a.Width;$x++){$ca=$a.GetPixel($x,$y);$cb=$b.GetPixel($x,$y);$dr=[Math]::Abs([int]$ca.R-[int]$cb.R);$dg=[Math]::Abs([int]$ca.G-[int]$cb.G);$db=[Math]::Abs([int]$ca.B-[int]$cb.B);$m=[Math]::Max($dr,[Math]::Max($dg,$db));if($m -gt 0){$changed++};$max=[Math]::Max($max,$m);$sum+=$dr+$dg+$db}}
		$points=@();foreach($mark in $Marks){$pixel=Get-WaterCommissionProjection $AfterState $mark.positionMetres $a.Width $a.Height
			if(!$pixel){$points+=@{id=$mark.id;status='Unverified';reason='Source mark outside current projection'};continue}
			$ca=$a.GetPixel($pixel[0],$pixel[1]);$cb=$b.GetPixel($pixel[0],$pixel[1]);$points+=@{id=$mark.id;worldPosition=$mark.positionMetres;pixel=$pixel;beforeRgb=@($ca.R,$ca.G,$ca.B);afterRgb=@($cb.R,$cb.G,$cb.B);rgbAbsoluteDelta=@([Math]::Abs([int]$ca.R-[int]$cb.R),[Math]::Abs([int]$ca.G-[int]$cb.G),[Math]::Abs([int]$ca.B-[int]$cb.B));scope='Camera-input projected RGB witness; no native pick claim'}
		}
		return @{status='Measured';scope='Commissioning RGB only';pixels=($a.Width*$a.Height);changedPixelCount=$changed;maximumAbsoluteRgbCodeDelta=$max;sumAbsoluteRgbCodeDelta=$sum;meanAbsoluteRgbCodeDelta=($sum/(3.0*$a.Width*$a.Height));points=$points;nativeWaterAcceptance='Unverified'}
	}finally{if($a){$a.Dispose()};if($b){$b.Dispose()}}
}
Export-ModuleMember -Function Get-WaterCommissionVariantProof,Find-WaterCommissionPoseJoin,Get-WaterCommissionProjection,Compare-WaterCommissionRgb
