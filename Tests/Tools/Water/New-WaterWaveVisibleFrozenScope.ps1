<#
Usage from repo root after the disposable normal Play controller reports Ready:
  ./New-WaterVisibleFrozenScope.ps1 -Root <lane> -FrozenScene <actual loaded Plunge clone> -CohortPrefix depth -CohortIndex 0 -Mode Arm
After actual native completed.json:
  ./New-WaterVisibleFrozenScope.ps1 <same arguments> -Mode Query
Use cohort1 for remaining36; no candidate image or favorable visibility filtering
enters this fixed100-point source-geometry plan. This tool does not launch apps.
#>
[CmdletBinding()]
param(
 [Parameter(Mandatory)][ValidateSet('shore-oblique-calm','shore-oblique-windy')][string]$WaveCase,
 [Parameter(Mandatory)][string]$Root,
 [Parameter(Mandatory)][string]$FrozenScene,
 [Parameter(Mandatory)][ValidatePattern('^[A-Za-z0-9-]{1,80}$')][string]$CohortPrefix,
 [ValidateSet(0,1)][int]$CohortIndex=0,
 [ValidateSet('Arm','Query')][string]$Mode='Arm',
 [switch]$FinalCohort
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
function Read-Bounded([string]$Path,[long]$Maximum) {
 if((Get-Item -LiteralPath $Path).Attributes -band [IO.FileAttributes]::ReparsePoint){throw 'Input is a reparse point'}
 $file=[IO.File]::Open($Path,[IO.FileMode]::Open,[IO.FileAccess]::Read,([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
 try{if($file.Length -gt $Maximum){throw 'Input exceeds bound'};$bytes=[byte[]]::new([int]$file.Length);$file.ReadExactly($bytes);return ,$bytes}finally{$file.Dispose()}
}
function Hash-Bytes([byte[]]$Bytes){return [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($Bytes)).ToLowerInvariant()}
function Json-Bytes($Value){return [Text.UTF8Encoding]::new($false).GetBytes(($Value|ConvertTo-Json -Depth 70 -Compress))}
function Read-Json([string]$Path,[long]$Maximum=1048576){return [Text.Encoding]::UTF8.GetString((Read-Bounded $Path $Maximum))|ConvertFrom-Json -Depth 70 -AsHashtable}
function Write-Atomic([string]$Name,[byte[]]$Bytes){
	$target=Join-Path $script:rootPath $Name
	$temp=$target+'.'+[Guid]::NewGuid().ToString('N')+'.tmp'
	[IO.File]::WriteAllBytes($temp,$Bytes)
	# A native or managed reader can still hold the prior cohort file open.
	# Retry the same complete bytes after Windows releases that short lease.
	for ($attempt=0; $attempt -lt 20; ++$attempt) {
		try { [IO.File]::Move($temp,$target,$true); return }
		catch {
			$failure=$_.Exception.InnerException
			if (!$failure -or ($failure.HResult -band 0xffff) -notin @(5,32,33) -or $attempt -eq 19) { throw }
			Start-Sleep -Milliseconds 50
		}
	}
}
$rootPath=[IO.Path]::GetFullPath($Root)
if(-not [IO.Path]::IsPathFullyQualified($Root) -or -not [IO.Directory]::Exists($rootPath)){throw 'Existing absolute lane root required'}
for($ancestor=[IO.DirectoryInfo]::new($rootPath);$null -ne $ancestor;$ancestor=$ancestor.Parent){if($ancestor.Attributes -band [IO.FileAttributes]::ReparsePoint){throw 'Lane root uses a reparse ancestor'}}
$cohort="$CohortPrefix-$CohortIndex"
$offer=Read-Json (Join-Path $rootPath 'water-visible-offer.json')
$ready=Read-Json (Join-Path $rootPath 'water-visible-query-ready.json')
if($offer.fixtureId -ne 'water-visible-depth-normal-offer-v1' -or $offer.status -ne 'UnverifiedOffer' -or $ready.fixtureId -ne 'water-visible-query-v1' -or $ready.status -ne 'Ready' -or $ready.actualTimeScale -ne 0 -or $ready.stableObservations -lt 3){throw 'Exact actual Runtime hold/offer is unavailable'}
$scope=$offer.scopeTemplate
if($scope.runNonce -ne $ready.runNonce -or $scope.bootId -ne $ready.bootId){throw 'Hold belongs to another run/boot'}
foreach($name in @('sceneGeneration','publicationRevision','epoch','tick','secondsBits')){if($scope.waterStamp[$name] -cne $ready.waterStamp[$name]){throw 'Actual native and managed Runtime stamps differ'}}
$sceneBytes=Read-Bounded $FrozenScene 16777216
if((Hash-Bytes $sceneBytes) -cne $scope.levelSha256){throw 'Actual loaded frozen scene input SHA differs'}
$scene=[Text.Encoding]::UTF8.GetString($sceneBytes)|ConvertFrom-Json -Depth 70 -AsHashtable
# Exact original Ocean recipe, not a Lake conversion or synthetic finite pool.
$waterId='e5200000000000000000000000000001';$cameraId='d3000000000000000000000000000003'
$body=@($scene.objects|Where-Object uuid -CEQ $waterId)
if($body.Count -ne 1 -or $scope.body.objectId -cne $waterId -or @($scene.objects|Where-Object uuid -CEQ $cameraId).Count -ne 1){throw 'Exact original CoastWave identity set is missing'}
$auth=$body[0].components.WaterBodyComponent;$geometry=$scope.renderedGeometry
if(-not $auth.active -or $auth.preset -ne 3 -or $auth.waves.still -or -not $auth.waves.swellEnabled -or $auth.waves.meanCurrentEnabled -or $auth.waves.windEnabled -ne ($WaveCase -ceq 'shore-oblique-windy') -or $auth.shoreDepthAsset -cne 'e5100000000000000000000000000001'){throw 'Pinned original Ocean wave/depth recipe differs'}
if($geometry.kind -cne 'Ocean' -or $geometry.preset -ne 3 -or $geometry.exclusions.Count -ne 1 -or $auth.ocean.exclusions.Count -ne 1 -or $geometry.vertexCount -le 0 -or $geometry.triangleCount -le 0){throw 'Actual original clipped Ocean draw is unavailable'}
if($null -eq $geometry.shoreDepth -or $geometry.shoreDepth.assetId -cne 'e5100000000000000000000000000001' -or [uint64]$geometry.shoreDepth.generation -eq 0 -or !$geometry.waveFieldPresent -or !$geometry.waveDisplacement){throw 'Actual retained sampled shore depth and moving wave field are required; uniform/still fallback cannot qualify'}
$exclusion=$geometry.exclusions[0]
if($exclusion.cutoutCount -ne 0 -or $exclusion.cutouts.Count -ne 0 -or $exclusion.outer.Count -ne 4){throw 'Ocean exclusion/cutouts differ; never discard holes'}
$invariant=[Globalization.CultureInfo]::InvariantCulture
$expectedCorners=@('0,-80','200,-80','200,80','0,80')
foreach($ring in @($exclusion.outer,$auth.ocean.exclusions[0])){foreach($point in $ring){$corner=([double]$point[0]).ToString('R',$invariant)+','+([double]$point[1]).ToString('R',$invariant);if($corner -cnotin $expectedCorners){throw 'Original Ocean exclusion differs'}}}
for($axis=0;$axis -lt 3;$axis++){if($exclusion.waterlineOrigin.cell[$axis] -cne '0' -or $exclusion.waterlineOrigin.offsetMetres[$axis] -ne 0 -or $geometry.seaLevel.cell[$axis] -cne '0' -or $geometry.seaLevel.offsetMetres[$axis] -ne 0){throw 'Native canonical Ocean/exclusion origin differs'}}
# Predetermined wet rectangle, chosen from authored coordinates only. Projection
# uses the actual native matrix; no image, query outcome or missing row selects it.
$plan=[ordered]@{schemaVersion=1;fixtureId='water-visible-coastwave-grid-v1';waveCase=$WaveCase;waterObjectId=$waterId;cameraObjectId=$cameraId;pointCount=100;selection='fixed-source-geometry-no-image-filter';points=@()}
for($row=0;$row -lt 10;$row++){for($column=0;$column -lt 10;$column++){$plan.points+=,@([Math]::Round(-18+16*$column/9,8),0.0,[Math]::Round(-6+12*$row/9,8))}}
# Domain queries are independent of native visible-surface correlation. Preserve
# wet, exact dry boundary and inland dry points; they are not GPU depth parity.
$domain=[ordered]@{schemaVersion=1;fixtureId='water-visible-coastwave-domain-v1';selection='fixed-authored-exclusion-margins-no-image-filter';points=@()}
foreach($z in @(-60,-40,-20,0,20,40,60)){foreach($x in @(-0.05,0.0,0.05)){$domain.points+=,@{id=('shore-'+$z+'-'+$x);position=@{cell=@('0','0','0');offsetMetres=@($x,0.0,$z)};expectedWet=($x -lt 0);domain='Surface';kind=$(if($x -lt 0){'wet-margin'}elseif($x -eq 0){'dry-boundary'}else{'dry-margin'})}}}
# Cover all four sides of the sole real exclusion, including exact dry
# boundaries. The shore cross-section above remains separately identifiable.
foreach($side in @('left','right','bottom','top')){foreach($along in @(0.25,0.5,0.75)){foreach($offset in @(-0.05,0.0,0.05)){
 $x=200*$along;$z=-80+160*$along
 switch($side){left{$x=$offset}right{$x=200+$offset}bottom{$z=-80+$offset}top{$z=80+$offset}}
 $wet=if($side -in @('left','bottom')){$offset -lt 0}else{$offset -gt 0}
 $domain.points+=,@{id=($side+'-'+$along+'-'+$offset);position=@{cell=@('0','0','0');offsetMetres=@($x,0.0,$z)};expectedWet=$wet;domain='Surface';kind=$(if($offset -eq 0){'dry-boundary'}elseif($wet){'wet-margin'}else{'dry-margin'})}
}}}
$domainBytes=Json-Bytes $domain;$domainHash=Hash-Bytes $domainBytes;$domainPath=Join-Path $rootPath 'water-visible-domain-plan.json'
if([IO.File]::Exists($domainPath)){if((Hash-Bytes (Read-Bounded $domainPath 16384)) -cne $domainHash){throw 'Immutable wet/dry plan changed'}}else{Write-Atomic 'water-visible-domain-plan.json' $domainBytes}
$planBytes=Json-Bytes $plan;$planHash=Hash-Bytes $planBytes
$planPath=Join-Path $rootPath 'water-visible-pixel-plan.json'
if([IO.File]::Exists($planPath)){if((Hash-Bytes (Read-Bounded $planPath 65536)) -cne $planHash){throw 'Fixed independent pixel plan changed'}}else{Write-Atomic 'water-visible-pixel-plan.json' $planBytes}
if($Mode -eq 'Arm'){
 if($CohortIndex -eq 1){
  $firstNative=Read-Json (Join-Path $rootPath ('water-visible-'+$CohortPrefix+'-0/completed.json'))
  $firstManaged=Read-Json (Join-Path $rootPath ('water-visible-query-'+$CohortPrefix+'-0.json'))
  if($firstNative.status -ne 'Completed' -or $firstManaged.status -ne 'Observed'){throw 'First fixed cohort has not actually completed native and managed observation'}
  foreach($name in @('rendererGeneration','backendGeneration','viewId','targetGeneration','rasterViewSha256')){if($firstNative.scope[$name] -cne $scope[$name]){throw 'The second cohort changed the exact frozen view/target'}}
  foreach($name in @('sceneGeneration','publicationRevision','epoch','tick','secondsBits')){if($firstNative.scope.waterStamp[$name] -cne $scope.waterStamp[$name]){throw 'The fixed100-point set changed actual Water root'}}
 }

 $matrix=[double[]]::new(16)
 for($i=0;$i -lt 16;$i++){$matrix[$i]=[BitConverter]::ToSingle([BitConverter]::GetBytes([uint32]$offer.currentRasterViewProjectionFloat32Bits[$i]),0);if(-not [double]::IsFinite($matrix[$i])){throw 'Native projection is nonfinite'}}
 $width=[int]$scope.extent[0];$height=[int]$scope.extent[1];$pixels=@();$unique=[Collections.Generic.HashSet[string]]::new()
 foreach($point in $plan.points){
  $local=[double[]]::new(4);$local[3]=1
  for($axis=0;$axis -lt 3;$axis++){$relative=-[decimal]::Parse($scope.reference.cell[$axis],$invariant)*65536+[decimal]$point[$axis]-[decimal]$scope.reference.offsetMetres[$axis];if([Math]::Abs($relative) -gt 8192){throw 'Fixed scene is not within actual reference range'};$local[$axis]=[double]$relative}
  $clip=[double[]]::new(4)
  for($r=0;$r -lt 4;$r++){for($c=0;$c -lt 4;$c++){$clip[$r]+=$matrix[$c*4+$r]*$local[$c]}}
  if($clip[3] -le 0 -or $clip[2] -lt 0 -or $clip[2] -gt $clip[3]){throw 'A predeclared point is outside actual native clip range; no point may be dropped'}
  $x=[int][Math]::Floor(($clip[0]/$clip[3]*0.5+0.5)*$width);$y=[int][Math]::Floor(($clip[1]/$clip[3]*0.5+0.5)*$height)
  if($x -lt 2 -or $y -lt 2 -or $x -ge $width-2 -or $y -ge $height-2 -or -not $unique.Add("$x,$y")){throw 'Fixed cohort has duplicate/outside/uneroded pixels; no favorable filtering is allowed'}
  $pixels+=,@([uint32]$x,[uint32]$y)
 }
 $first=if($CohortIndex -eq 0){0}else{64};$count=if($CohortIndex -eq 0){64}else{36}
 $scope.domainPlanSha256=$domainHash;$scope.domainPointCount=$domain.points.Count;$scope.cohortId=$cohort;$scope.pixels=@($pixels[$first..($first+$count-1)]);$scope.pixelPlanSha256=$planHash;$scope.pixelPlanFirst=$first;$scope.pixelPlanCount=$count
 $scopeBytes=Json-Bytes $scope;Write-Atomic 'water-visible-scope.json' $scopeBytes
 $arm=[ordered]@{schemaVersion=1;fixtureId='water-visible-depth-normal-arm-v1';runNonce=$scope.runNonce;bootId=$scope.bootId;hostType=$scope.hostType;scopeSha256=(Hash-Bytes $scopeBytes)}
 Write-Atomic 'water-visible-arm.json' (Json-Bytes $arm)
 [pscustomobject]@{status='ArmedFileOnly';cohortId=$cohort;count=$count;scopeSha256=$arm.scopeSha256;pixelPlanSha256=$planHash;nativeEvidence='Unverified'}
}else{
 $directory=Join-Path $rootPath ('water-visible-'+$cohort);$completedBytes=Read-Bounded (Join-Path $directory 'completed.json') 1048576;$completed=[Text.Encoding]::UTF8.GetString($completedBytes)|ConvertFrom-Json -Depth 70 -AsHashtable
 if($completed.status -ne 'Completed' -or $completed.scope.cohortId -cne $cohort -or $completed.scope.pixelPlanSha256 -cne $planHash -or $completed.scope.runNonce -cne $ready.runNonce -or $completed.scope.bootId -cne $ready.bootId){throw 'Exact native completed fixed cohort is unavailable'}
 $raw=Read-Bounded (Join-Path $directory 'records.bin') 6144
 if((Hash-Bytes $raw) -cne $completed.raw.sha256 -or $raw.Length -ne 96*$completed.records.Count){throw 'Native original-depth raw record integrity differs'}
 $request=[ordered]@{schemaVersion=1;runNonce=$ready.runNonce;bootId=$ready.bootId;cohortId=$cohort;nativeManifestSha256=(Hash-Bytes $completedBytes);domainPlanSha256=$domainHash;domainPoints=$domain.points;finalCohort=($FinalCohort.IsPresent -or $CohortIndex -eq 1)}
 Write-Atomic 'water-visible-query-request.json' (Json-Bytes $request)
 [pscustomobject]@{status='QueryRequested';cohortId=$cohort;nativeManifestSha256=$request.nativeManifestSha256;nativeEvidence='Unverified'}
}
