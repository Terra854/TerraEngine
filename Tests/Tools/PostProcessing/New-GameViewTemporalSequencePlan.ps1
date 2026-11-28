#requires -Version 7.4
<# Prepare immutable normal-host replay inputs; this never launches an engine.
Each plan owns one case/sequence. Use a separate native boot for *-fresh runs.
Native pose application and accepted/completed capture receipts are mandatory;
plan generation and managed receipts cannot qualify a rendered frame.
For a matched reconstructed-history spatial comparison, generate independent
continuous plans with -UpscalingMode 1 -AaMode 0 and candidate -AaMode 1/2/3.
They retain the same frozen world poses and accepted-step schedule; this does
not assert byte-identical pre-AA history pixels or an absolute quality gain.
#>
[CmdletBinding()]
param(
	[Parameter(Mandatory)][string]$OutputDirectory,
	[Parameter(Mandatory)][ValidateSet('continuous','cut','cut-fresh','resize','resize-fresh','odd-resize','odd-resize-fresh','disocclusion','disocclusion-fresh','invalid-motion-wide','invalid-motion-wide-fresh')][string]$Sequence,
	[Parameter(Mandatory)][ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType,
	[Parameter(Mandatory)][string]$CaseId,
	[uint32]$AaMode=5,[ValidateRange(0,1)][uint32]$UpscalingMode=0,[switch]$Vrs,
	[string]$RunNonce=([guid]::NewGuid().ToString('N')),
	[string]$FixturePath=(Join-Path $PSScriptRoot '../../Fixtures/PostProcessing/MovingEdgesPoses.json'),
	[string]$CameraObjectId='73000000000000000000000000000001'
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
if(Test-Path -LiteralPath $OutputDirectory){throw 'Replay root must be fresh.'}
if($RunNonce -cnotmatch '^[A-Za-z0-9-]{1,80}$' -or $CaseId -cnotmatch '^[A-Za-z0-9-]{1,80}$' -or $CameraObjectId -cnotmatch '^[0-9a-f]{32}$'){throw 'Invalid replay identity.'}
if($AaMode-gt5){throw 'Unknown AA mode.'}
$fixtureBytes=[IO.File]::ReadAllBytes((Resolve-Path $FixturePath).Path)
function Hash([byte[]]$Bytes){[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($Bytes)).ToLowerInvariant()}
$fixtureHash=Hash $fixtureBytes
if($fixtureHash-cne'2ab4d4557f4f9a38069d21dfc314388248c153580bbd7d5662e32190caf60787'){throw 'Frozen source bytes changed.'}
$f=[Text.Encoding]::UTF8.GetString($fixtureBytes)|ConvertFrom-Json -AsHashtable
$root=[IO.Path]::GetFullPath($OutputDirectory);$null=[IO.Directory]::CreateDirectory($root)
$fresh=$Sequence.EndsWith('-fresh',[StringComparison]::Ordinal)
$wide=$Sequence.StartsWith('invalid-motion-wide',[StringComparison]::Ordinal)
$source=if($wide){'invalid-motion'}elseif($Sequence.StartsWith('odd-resize')){'resize'}else{$Sequence.Replace('-fresh','')}
$referenceGeometry=$f.poses[0].pose.geometry
if($source-in@('disocclusion','invalid-motion')){$referenceGeometry=$f.separateSequences[$source].frames[0].pose.geometry}
$records=[Collections.Generic.List[object]]::new()
if($source-eq'continuous'){foreach($r in $f.poses){$records.Add(@{row=$r;capture=($r.phase-ge64);sequence='continuous';action='render'})}}
else{
	if(!$fresh -and $source-in@('cut','resize')){foreach($r in $f.poses[0..63]){$records.Add(@{row=$r;capture=$false;sequence='continuous';action='render'})}}
	$rows=$f.separateSequences[$source].frames
	if($fresh){$index=if($source-eq'disocclusion'){16}elseif($wide){32}else{0};$rows=@($rows[$index])}
	foreach($r in $rows){$records.Add(@{row=$r;capture=$true;sequence=$Sequence;action=$(if($wide-and$r.phase-eq32){'replace-render-owner'}elseif($fresh){'fresh'}else{'render'})})}
}
$steps=@();$permit=0L
foreach($record in $records){
	$row=$record.row;$pose=($row.pose|ConvertTo-Json -Depth 50 -Compress)|ConvertFrom-Json -AsHashtable
	if($wide){foreach($g in $pose.geometry){if($g.id-in@('deforming-ribbon','replacement-ribbon')){for($v=0;$v-lt4;++$v){$g.verticesTicks[$v][1]+=$(if($v-in@(0,3)){-32768}else{32768})}}}}
	if($Sequence.StartsWith('odd-resize') -and $record.sequence-ne'continuous'){$pose.outputExtent=@(641,361)}
	$canonical=$pose|ConvertTo-Json -Depth 50 -Compress;$sha=Hash ([Text.Encoding]::UTF8.GetBytes($canonical))
	$stages=[string[]]@();if($record.capture){$stages=@('composited')}
	if($wide-and$row.phase-in@(32,33)){$stages+=@('motion-validity')}
	# This is an expected event label, never a native reset command. The real
	# camera jump or accepted resized target must independently reset history.
	$resetKind=if(!$fresh-and$row.phase-eq0-and$record.sequence-eq'cut'){'CameraCut'}elseif(!$fresh-and$row.phase-eq0-and$record.sequence-in@('resize','odd-resize')){'Resize'}else{'None'}
	$steps+= [ordered]@{resetKind=$resetKind;permitId=[string](++$permit);sequence=$record.sequence;sampleIndex=[int]$row.phase;sourcePoseSha256=$row.poseSha256;
		poseSha256=$sha;poseCanonicalJson=$canonical;pose=$pose;outputExtent=$pose.outputExtent;action=$record.action;captureStages=$stages;
		replaceRibbon=($wide-and$row.phase-eq32);simulationTick=[long]$pose.simulationStep}
}
# Widened input is a separate asset recipe, never a replacement for the original.
if($wide){$referenceGeometry=($referenceGeometry|ConvertTo-Json -Depth 50 -Compress)|ConvertFrom-Json -AsHashtable;foreach($g in $referenceGeometry){if($g.id-eq'deforming-ribbon'){for($v=0;$v-lt4;++$v){$g.verticesTicks[$v][1]+=$(if($v-in@(0,3)){-32768}else{32768})}}}}
$projection=@((2.0/640),0,0,0,0,(-2.0/360),0,0,0,0,(1.0/(0.1-16)),0,0,0,(0.1/(0.1-16)),1)|ForEach-Object{[double][float]$_}
$plan=[ordered]@{schemaVersion=1;fixtureId='game-view-temporal-sequence-plan-v1';runNonce=$RunNonce;hostType=$HostType;caseId=$CaseId;
	sourceFixtureSha256=$fixtureHash;sequence=$Sequence;requiresIndependentBoot=$fresh;cameraObjectId=$CameraObjectId;projectionFloat32=$projection;
	requested=[ordered]@{aaMode=$AaMode;upscalingMode=$UpscalingMode;internalScale=$(if($UpscalingMode){0.5}else{1.0});vrsEnabled=[bool]$Vrs;sharpness=0.0};
	commonControls=[ordered]@{fixedExposureEV=0;exposureMode=1;toneMode=0;bloom=$false;grading=$false;grain=$false;overlays=$false;indexedOverride=$false};
	referenceGeometry=$referenceGeometry;derivedRecipe=$(if($wide){'widen-ribbon-y-by-32768-ticks-v1'}elseif($Sequence.StartsWith('odd-resize')){'odd-output-641x361-v1'}else{'unchanged-frozen-poses-v1'});
	steps=$steps;nativeEvidenceRequired=$true;qualificationComplete=$false}
$path=Join-Path $root 'sequence-plan.json';[IO.File]::WriteAllText($path,($plan|ConvertTo-Json -Depth 80)+"`n",[Text.UTF8Encoding]::new($false))
[pscustomobject]@{path=$path;sha256=(Get-FileHash $path -Algorithm SHA256).Hash.ToLowerInvariant();steps=$steps.Count;sequence=$Sequence;status='PreparedInputsOnly';nativeRendererExecuted=$false}|ConvertTo-Json|Set-Content (Join-Path $root 'sequence-plan-identity.json')
Get-Content (Join-Path $root 'sequence-plan-identity.json')
