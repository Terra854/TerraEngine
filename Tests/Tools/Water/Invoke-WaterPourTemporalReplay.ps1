#requires -Version 7.4
# Default only prepares a derived copy. Explicit -Run owns one ordinary export.
# Actual Start/Flow/Stop authoring ACKs remain distinct from native Stream keys,
# HDR input equality, completed masks and later optical recovery.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$OutputDirectory,
	[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,
	[string]$FixtureRoot='',[string]$HighContrastRecipe='',[switch]$FrameSequence,[switch]$EndBurst,[switch]$MovingCamera,
	[ValidateSet('ManagedPoseObservation','WaterTick')][string]$CameraSchedule='ManagedPoseObservation',
	[string]$MovingCameraControllerPath='',[ValidateRange(2,64)][int]$CameraHoldWaterTicks=4,
	[ValidateRange(0.001,0.25)][double]$CameraDisplacementMetres=.10,
	[uint64]$MinimumWaterTick=20,[uint64]$MaximumWaterTick=60,[ValidateRange(1,64)][int]$CaptureCount=16,
	[uint64]$SettledMinimumWaterTick=300,[uint64]$SettledMaximumWaterTick=322,[ValidateRange(0,63)][int]$SettledCaptureCount=8,
	[ValidateRange(1024,65535)][int]$Port=43860,[switch]$Run)
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
if($MovingCamera){
	# The native anchored ring owns exactly one three-view recovery chain and
	# three same-jitter settled observations for each of its actual camera poses.
	if($PSBoundParameters.ContainsKey('CaptureCount') -and $CaptureCount -ne 3){throw 'MovingCamera requires exactly3 anchored recovery captures'}
	if($PSBoundParameters.ContainsKey('SettledCaptureCount') -and $SettledCaptureCount -ne 9){throw 'MovingCamera requires exactly9 anchored settled captures'}
	if($PSBoundParameters.ContainsKey('EndBurst') -and !$EndBurst){throw 'MovingCamera requires native EndBurst'}
	$CaptureCount=3;$SettledCaptureCount=9;$EndBurst=$true
	if(!$PSBoundParameters.ContainsKey('MinimumWaterTick')){$MinimumWaterTick=80}
	if(!$PSBoundParameters.ContainsKey('MaximumWaterTick')){$MaximumWaterTick=220}
	if(!$PSBoundParameters.ContainsKey('SettledMaximumWaterTick')){$SettledMaximumWaterTick=420}
}
Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterPourControl.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterTemporalFixture.psm1') -Force
$install=(Resolve-Path $InstallRoot).Path
if(!$FixtureRoot){$FixtureRoot=Join-Path $install 'Tests/Fixtures/Water/Pour'}
if(!$HighContrastRecipe){$HighContrastRecipe=Join-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) 'Fixtures/Water/Graphics/temporal-high-contrast.json'}
if($CaptureCount+$SettledCaptureCount -gt 64 -or $MaximumWaterTick -lt $MinimumWaterTick -or $MaximumWaterTick-$MinimumWaterTick -gt 4096 -or ($SettledCaptureCount -and ($SettledMinimumWaterTick -le $MaximumWaterTick -or $SettledMaximumWaterTick -lt $SettledMinimumWaterTick -or $SettledMaximumWaterTick-$SettledMinimumWaterTick -gt 4096))){throw 'Invalid native capture windows/budget'}
$p=New-WaterPourControlPlan -InstallRoot $install -FixtureRoot $FixtureRoot -WaterToolRoot $PSScriptRoot -OutputDirectory $OutputDirectory -AdapterUuid $AdapterUuid
$scene=Read-WaterProbeJson (Join-Path $p.project $p.scene);$c=@($scene.objects|Where-Object {$_.components.Contains('CameraComponent')});if($c.Count -ne 1){throw 'Original Pour fixed camera required'}
$id='e5900000000000000000000000000001';$c[0].components.CameraComponent.PostProcessProfileId=$id;Write-WaterProbeJson (Join-Path $p.project $p.scene) $scene
$profile=@{assetType='TerraEngine.PostProcessProfile';schemaVersion=1;assetId=$id;revision='1';name='Original Managed Pour Temporal';values=@(@{id=64;kind='unsigned32';value=4},@{id=89;kind='unsigned32';value=1},@{id=66;kind='scalar';value=.5},@{id=90;kind='scalar';value=0.0},@{id=13;kind='boolean';value=$false});overrideMask=@(13,64,66,89,90);customEffects=@();overrideCustomEffects=$false}
$profilePath=Join-Path $p.project 'Assets/WaterDynamicTemporal.tepostprofile';Write-WaterProbeJson $profilePath $profile
Write-WaterProbeJson ($profilePath+'.meta') @{guid=$id;importerName='PostProcessProfileImporter';sourcePath='WaterDynamicTemporal.tepostprofile';compiledPath='WaterDynamicTemporal.tepostprofile';lastModified=0;settings=@{}}
$p.dynamicProfileMetadataInitial=@{bytesBase64=[Convert]::ToBase64String([IO.File]::ReadAllBytes($profilePath+'.meta'))}
$p.inputs=@();foreach($f in Get-ChildItem $p.project -File -Recurse){$rel=[IO.Path]::GetRelativePath($p.project,$f.FullName).Replace('\','/');if($rel -match '^(Assets/|ProjectSettings/|BuildProfiles/|Build/Assembly-CSharp/References/)' -or $rel -eq 'game.json'){$p.inputs+=,(Get-WaterProbeArtifact $p.project $rel)}}
$p=Set-WaterTemporalHighContrastFixture $p Pour $HighContrastRecipe
if($MovingCamera){
	# Only the disposable camera gets a second script. The original source
	# controller, authored physics, Water geometry and graphics recipe are intact.
	if(!$MovingCameraControllerPath){$MovingCameraControllerPath=Join-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) 'Fixtures/Water/PourControl/WaterPourCameraReplayFixture.cs'}
	$controller=(Resolve-Path -LiteralPath $MovingCameraControllerPath).Path
	$scenePath=Join-Path $p.project $p.scene;$beforeScene=Get-WaterProbeArtifact $p.project $p.scene
	Copy-Item -LiteralPath $scenePath -Destination (Join-Path $p.root 'pour-camera-before.tescene')
	$scene=Read-WaterProbeJson $scenePath;$camera=@($scene.objects|Where-Object {$_.components.Contains('CameraComponent')})
	$source=@($scene.objects|Where-Object uuid -CEQ $p.sourceObjectId)
	if($camera.Count -ne 1 -or $source.Count -ne 1 -or $camera[0].components.Contains('Script')){throw 'Exact unbound authored Pour camera/source required'}
	$script=ConvertFrom-Json ($source[0].components.Script|ConvertTo-Json -Depth 30) -AsHashtable
	$bindings=@($script.BindingsJson|ConvertFrom-Json -AsHashtable)
	if($bindings.Count -ne 1){throw 'Known source Script binding template changed'}
	$bindings[0].className='WaterPourCameraReplayFixture';$bindings[0].bindingId='d6000000000000000000000000000302'
	$script.BindingsJson=ConvertTo-Json -InputObject $bindings -Depth 30 -Compress;$camera[0].components.Script=$script
	Write-WaterProbeJson $scenePath $scene
	$controllerRelative='Assets/Scripts/WaterPourCameraReplayFixture.cs';Copy-Item -LiteralPath $controller -Destination (Join-Path $p.project $controllerRelative)
	$origin=$camera[0].components.Transform.WorldPose.position
	if(@($origin.cell.Values|Where-Object {[string]$_ -cne '0'}).Count){throw 'Pinned Pour route uses exact zero-cell fixture coordinates'}
	$end=if($SettledCaptureCount){$SettledMaximumWaterTick}else{$MaximumWaterTick}
	$input=@{schemaVersion=1;fixtureId='water-pour-camera-replay-input-v1';cameraId=$camera[0].uuid;originOffsetMetres=$origin.offsetMetres;startWaterTick=[string]$MinimumWaterTick;endWaterTick=[string]$end;schedule=$CameraSchedule;holdWaterTicks=$CameraHoldWaterTicks;displacementMetres=$CameraDisplacementMetres;poseOffsetsMetres=@(0.0,$CameraDisplacementMetres,-$CameraDisplacementMetres);clock='ActualWaterPublicationBoundsAndReadableCanonicalCameraTransactions';scope='Repeated camera translation only; no simulation retiming or GPU consumption claim'}
	$inputRelative='WaterPourCameraReplay.json';Write-WaterProbeJson (Join-Path $p.project $inputRelative) $input
	$p.cameraReplay=@{grade='AuthoredInputOnly';input=Get-WaterProbeArtifact $p.project $inputRelative;controller=Get-WaterProbeArtifact $p.project $controllerRelative;beforeScene=$beforeScene;beforeBytes=Get-WaterProbeArtifact $p.root 'pour-camera-before.tescene';afterScene=Get-WaterProbeArtifact $p.project $p.scene;inputDefinition=$input;requiredDistinctNativePoseMatches=3;nativeConsumption='Unverified';movingRecovery='Unverified: retained frozen native anchor required'}
	# Extend the ordinary compile/import pin set, never silently replace source
	# fixture pins or relax the importer's generated-input policy.
	$p.inputs=@();foreach($f in Get-ChildItem $p.project -File -Recurse){$rel=[IO.Path]::GetRelativePath($p.project,$f.FullName).Replace('\','/');if($rel -match '^(Assets/|ProjectSettings/|BuildProfiles/|Build/Assembly-CSharp/References/)' -or $rel -cin @('game.json',$inputRelative)){$p.inputs+=,(Get-WaterProbeArtifact $p.project $rel)}}
}
Write-WaterProbeJson (Join-Path $p.root 'pour-control-plan.json') $p
$summary=@{schemaVersion=1;fixtureId='water-pour-temporal-plan-v1';grade='Unverified';status='PreparedOnly';plan=$p;sourceId='d6000000000000000000000000000003';minimumWaterTick=[string]$MinimumWaterTick;maximumWaterTick=[string]$MaximumWaterTick;settledMinimumWaterTick=[string]$SettledMinimumWaterTick;settledMaximumWaterTick=[string]$SettledMaximumWaterTick;boundarySamplingMode=$(if($EndBurst){'PermitAlignedRecordedEffectEndBurst'}elseif($FrameSequence){'PermitAlignedRenderFrames'}else{'InheritedDefault'});captureCount=$CaptureCount;settledCaptureCount=$SettledCaptureCount;movingCamera=[bool]$MovingCamera;scope='Actual copied source control; no absolute emission start ACK inferred'}
Write-WaterProbeJson (Join-Path $p.root 'pour-temporal.json') $summary
if(!$Run){return $summary}
if(!$IsWindows -or $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -cne '1'){throw 'Explicit native opt-in required'}
$lane=@($p.lanes|Where-Object hostType -CEQ ExportedRuntime)[0];$job=$null;$old=@{}
foreach($key in @('TERRAENGINE_WATER_TEMPORAL_ANCHOR_SOURCE_ID','TERRAENGINE_WATER_SOURCE_LIFETIME_WITNESS','TERRAENGINE_WATER_POUR_CAMERA_PLAN','TERRAENGINE_WATER_POUR_CAMERA_PLAN_SHA256','TERRAENGINE_WATER_CAPTURE_PERMIT','TERRAENGINE_WATER_CAPTURE_RUN_NONCE','TERRAENGINE_WATER_EVENT_COVERAGE','TERRAENGINE_WATER_COMPARE_CURRENT_ONLY','TERRAENGINE_WATER_TEMPORAL_BOUNDARY_PAIR','TERRAENGINE_WATER_TEMPORAL_BOUNDARY_FRAME_SEQUENCE','TERRAENGINE_WATER_TEMPORAL_BOUNDARY_END_BURST','TERRAENGINE_WATER_TEMPORAL_BOUNDARY_START_TICK','TERRAENGINE_WATER_TEMPORAL_BOUNDARY_END_TICK','TERRAENGINE_WATER_TEMPORAL_BOUNDARY_LATE_START_TICK','TERRAENGINE_WATER_TEMPORAL_BOUNDARY_LATE_END_TICK')){$old[$key]=[Environment]::GetEnvironmentVariable($key,'Process')}
try{
	if($MovingCamera){$env:TERRAENGINE_WATER_TEMPORAL_ANCHOR_SOURCE_ID=$p.sourceObjectId;$env:TERRAENGINE_WATER_SOURCE_LIFETIME_WITNESS='1';$env:TERRAENGINE_WATER_POUR_CAMERA_PLAN=Join-Path $p.project $p.cameraReplay.input.path;$env:TERRAENGINE_WATER_POUR_CAMERA_PLAN_SHA256=$p.cameraReplay.input.sha256}
	$env:TERRAENGINE_WATER_CAPTURE_PERMIT=Join-Path $lane.root 'water-capture-permit.json';$env:TERRAENGINE_WATER_CAPTURE_RUN_NONCE=$p.runNonce;$env:TERRAENGINE_WATER_EVENT_COVERAGE='1';$env:TERRAENGINE_WATER_COMPARE_CURRENT_ONLY='0'
	if($FrameSequence -or $EndBurst){
		# Sampling-only opt-in: native permits and actual recorded end-of-effect
		# packets determine captures. Scene, settings and provider clock are intact.
		$env:TERRAENGINE_WATER_TEMPORAL_BOUNDARY_PAIR='1';$env:TERRAENGINE_WATER_TEMPORAL_BOUNDARY_FRAME_SEQUENCE='1'
		$env:TERRAENGINE_WATER_TEMPORAL_BOUNDARY_END_BURST=if($EndBurst){'1'}else{'0'}
		$env:TERRAENGINE_WATER_TEMPORAL_BOUNDARY_START_TICK=[string]$MinimumWaterTick;$env:TERRAENGINE_WATER_TEMPORAL_BOUNDARY_END_TICK=[string]$MaximumWaterTick
		$env:TERRAENGINE_WATER_TEMPORAL_BOUNDARY_LATE_START_TICK=if($SettledCaptureCount){[string]$SettledMinimumWaterTick}else{$null}
		$env:TERRAENGINE_WATER_TEMPORAL_BOUNDARY_LATE_END_TICK=if($SettledCaptureCount){[string]$SettledMaximumWaterTick}else{$null}
	}
	$watch=(Resolve-Path (Join-Path $PSScriptRoot 'Watch-WaterTemporalCapture.ps1')).Path
	$job=Start-Job -ScriptBlock {param($s,$r,$n,$min,$max,$count,$late,$lmin,$lmax,$anchored)
		$watchInputs=@{LaneRoot=$r;RunNonce=$n;MinimumWaterTick=$min;MaximumWaterTick=$max;CaptureCount=$count;SettledCaptureCount=$late;SettledMinimumWaterTick=$lmin;SettledMaximumWaterTick=$lmax;TimeoutSeconds=180}
		if($anchored){$watchInputs.Anchored=$true}; & $s @watchInputs
	} -ArgumentList $watch,$lane.root,$p.runNonce,$MinimumWaterTick,$MaximumWaterTick,$CaptureCount,$SettledCaptureCount,$SettledMinimumWaterTick,$SettledMaximumWaterTick,([bool]$MovingCamera)
	$ready=Join-Path $lane.root 'temporal-capture-watch-ready.json';$clock=[Diagnostics.Stopwatch]::StartNew();while(!(Test-Path $ready)){if($job.State -ne 'Running' -or $clock.Elapsed.TotalSeconds -gt 10){throw 'File observer readiness failed'};Start-Sleep -Milliseconds 50}
	$r=Read-WaterProbeJson $ready;if($r.runNonce -cne $p.runNonce -or $r.scriptPath -ine $watch){throw 'Foreign file observer'}
	$terminal=Join-Path $lane.root 'temporal-capture-watch.json'
	$summary.native=Invoke-WaterPourControlPilot -Plan $p -HostType ExportedRuntime -Port $Port -TimeoutSeconds 180 -PostTerminalCaptureReceipt $terminal
	$null=Wait-Job $job -Timeout 190;$errors=@($job.ChildJobs|ForEach-Object {$_.Error});$null=Receive-Job $job -ErrorAction SilentlyContinue
	$summary.capture=Read-WaterProbeJson $terminal
	if($job.State -cne 'Completed' -or $errors.Count -or $summary.capture.grade -cne 'ObservedCompletedCaptureReceiptsOnly' -or $summary.capture.completed.Count -ne $CaptureCount+$SettledCaptureCount -or $summary.capture.accepted.Count -ne $summary.capture.completed.Count -or $summary.native.failure -or !$summary.native.process -or $summary.native.process.forced -or $summary.native.process.exitCode -ne 0){throw 'Actual Pour native capture route incomplete'}
	if($FrameSequence -or $EndBurst){
		# An older installation must not silently ignore the sampling request.
		# This is mode/readiness only; the offline scorer still requires exact
		# native owners, positive local coverage and accepted predecessors.
		$colorFrames=@{};foreach($c in $summary.capture.completed){$colorFrames[[string]$c.frame]=$true}
		$nativeModes=@();foreach($line in [IO.File]::ReadLines((Join-Path $lane.root 'stderr.log'))){
			if(!$line.StartsWith('WATER_NATIVE {',[StringComparison]::Ordinal) -or !$line.Contains('water-temporal-boundary-pair-completed')){continue}
			$row=ConvertFrom-Json $line.Substring(13) -AsHashtable -Depth 50
			if($row.Contains('samplingMode') -and $row.samplingMode -ceq 'PermitAlignedRenderFrames' -and (!$EndBurst -or ($row.Contains('endBurstEnabled') -and $row.endBurstEnabled)) -and $colorFrames.ContainsKey([string]$row.frame)){
				if($MovingCamera -and (!$row.Contains('anchoredCoverage') -or !$row.anchoredCoverage -or !$row.Contains('capturePermit') -or !$row.capturePermit -or !$row.capturePermit.queueAccepted -or $row.capturePermit.runNonce -cne $p.runNonce)){continue}
				$entry=@{frame=$row.frame;waterTick=$row.waterTick;samplingMode=$row.samplingMode;endBurstEnabled=$row.endBurstEnabled}
				if($MovingCamera){$entry.anchoredCoverage=$row.anchoredCoverage;$entry.capturePermit=$row.capturePermit}
				$nativeModes+=,$entry
			}
		}
		$summary.nativeSamplingModeReceipts=$nativeModes
		if($nativeModes.Count -lt 3){throw 'Installed native frame-sequence/end-burst sampling readiness was not observed; do not infer it from environment options'}
		if($MovingCamera){
			if(@($nativeModes.frame|Sort-Object -Unique).Count -ne 12 -or @($nativeModes|Where-Object {$_.anchoredCoverage.phase -ceq 'Recovery'}).Count -ne 3 -or @($nativeModes|Where-Object {$_.anchoredCoverage.phase -ceq 'Settled'}).Count -ne 9){throw 'Exact3 recovery/9 settled completed HDR anchor receipts unavailable'}
		}

	}
	if($MovingCamera){
		$copies=@();$cameraRoot=Join-Path $lane.root 'PourCamera'
		if(Test-Path $cameraRoot){foreach($file in Get-ChildItem $cameraRoot -File -Filter '*.json'){
			$v=Read-WaterProbeJson $file.FullName
			if($v.fixtureId -cne 'water-pour-camera-replay-managed-v1' -or $v.runNonce -cne $p.runNonce -or $v.hostType -cne 'ExportedRuntime' -or $v.inputSha256 -cne $p.cameraReplay.input.sha256){throw 'Foreign copied Pour camera observation'}
			if($v.status -ceq 'Failed'){throw ('Actual camera controller failed: '+$v.detail)}
			if($v.Contains('poseIndex')){$copies+=,$v}
		}}
		$nativePoseKeys=@($nativeModes|Where-Object {$_.anchoredCoverage.phase -ceq 'Recovery'}|ForEach-Object {$pose=$_.anchoredCoverage.pose;@{referenceCell=$pose.referenceCell;referenceOffsetMetres=$pose.referenceOffsetMetres;viewMatrixColumnMajor=$pose.viewMatrixColumnMajor}|ConvertTo-Json -Depth 8 -Compress}|Sort-Object -Unique)
		$summary.cameraReplay=@{grade='Unverified';managedObservationCount=$copies.Count;managedDistinctPoseIndices=@($copies|ForEach-Object {$_.poseIndex}|Sort-Object -Unique);requiredDistinctNativePoseMatches=3;nativeDistinctRecoveryPoses=$nativePoseKeys.Count;nativePoseKeys=$nativePoseKeys;motionSupport=$(if($nativePoseKeys.Count -ge 3){'ObservedThreeDistinctNativeRecoveryPoses'}else{'WeakerFewerThanThreeDistinctNativeRecoveryPoses'});detail='Native pose diversity alone is not optical recovery; require exact managed input and frozen-anchor/HDR/settled scoring'}
	}
	$summary.status='ObservedOwnedPourCaptureReceiptsOnly'
}catch{$summary.status='CaptureFailed';$summary.failure=$_.Exception.Message;throw}
finally{if($job){if($job.State -eq 'Running'){Stop-Job $job};Remove-Job $job -Force};foreach($key in $old.Keys){[Environment]::SetEnvironmentVariable($key,$old[$key],'Process')};Write-WaterProbeJson (Join-Path $p.root 'pour-temporal.json') $summary}
$summary
