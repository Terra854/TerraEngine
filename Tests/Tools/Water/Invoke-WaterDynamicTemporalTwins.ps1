#requires -Version 7.4
<#
Prepare-only by default. Explicit -Run owns two sequential ordinary exports of
original dynamic dive geometry; it never drives a physics body or invents a
contact start receipt. Actual Contact keys, Water phase and jitter are paired by
Invoke-WaterTemporalReplay afterwards, so failed equality remains Unverified.
#>
[CmdletBinding()]
param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$OutputDirectory,
	[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,
	[string]$FixtureRoot='',[string]$ManagedFixture='',[switch]$HighContrastLocal,[string]$HighContrastRecipe='',[switch]$CandidateOnly,
	[ValidateSet('dive-force-release-slow','dive-force-release-fast')][string]$Scene='dive-force-release-slow',
	[ValidateRange(0,100000)][uint64]$MinimumWaterTick=130,[ValidateRange(0,100000)][uint64]$MaximumWaterTick=250,
	[ValidateRange(1,64)][int]$CaptureCount=48,[ValidateRange(0,63)][int]$SettledCaptureCount=16,
	[uint64]$SettledMinimumWaterTick=800,[uint64]$SettledMaximumWaterTick=864,
	[ValidateRange(1024,65535)][int]$Port=43850,[switch]$Run)
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterProbeHosts.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterKinematicInteraction.psm1') -Force
$prep=Import-Module (Join-Path $PSScriptRoot 'WaterControlImportPreparation.psm1') -PassThru
$pool=Import-Module (Join-Path $PSScriptRoot 'WaterPoolReplay.psm1') -PassThru
Import-Module (Join-Path $PSScriptRoot 'WaterTemporalFixture.psm1') -Force
if($HighContrastLocal -and !$HighContrastRecipe){$HighContrastRecipe=Join-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) 'Fixtures/Water/Graphics/temporal-high-contrast.json'}
$install=(Resolve-Path $InstallRoot).Path;$root=[IO.Path]::GetFullPath($OutputDirectory)
if(Test-Path $root){throw 'Fresh dynamic temporal root required'}
Assert-WaterProbeNoReparseAncestor $root
if(!$FixtureRoot){$FixtureRoot=Join-Path $install 'Tests/Fixtures/Water/Interaction'}
if(!$ManagedFixture){$ManagedFixture=Join-Path $FixtureRoot 'WaterKinematicInteractionFixture.cs'}
if($CaptureCount+$SettledCaptureCount -gt 64 -or $MaximumWaterTick -lt $MinimumWaterTick -or $MaximumWaterTick-$MinimumWaterTick -gt 4096){throw 'Invalid native capture budget/window'}
if($SettledCaptureCount -and ($SettledMinimumWaterTick -le $MaximumWaterTick -or $SettledMaximumWaterTick -lt $SettledMinimumWaterTick -or $SettledMaximumWaterTick-$SettledMinimumWaterTick -gt 4096)){throw 'Separate bounded late window required'}
$null=[IO.Directory]::CreateDirectory($root);$experiment=[guid]::NewGuid().ToString('N');$plans=@()
foreach($role in 'Candidate','CurrentOnly'){
	# Reuse the checked original asset/installed closure and stock managed build
	# template. The copied controller class remains unbound and never executes.
	$p=New-WaterKinematicInteractionPlan -InstallRoot $install -FixtureRoot $FixtureRoot -WaterToolRoot $PSScriptRoot -OutputDirectory (Join-Path $root $role) -AdapterUuid $AdapterUuid -ExpectedRouteSha256 '81c3ed5cb5ded9547a350df6daf0cf7dec3de303f33605b00e4f15054425d014' -ManagedFixture $ManagedFixture -ExperimentId $experiment
	$scenePath="Assets/Scenes/$Scene.tescene";$native=Read-WaterProbeJson (Join-Path $p.project $scenePath)
	$actor=@($native.objects|Where-Object uuid -CEQ 'e3000000000000000000000000000002')
	if($actor.Count -ne 1 -or $actor[0].components.RigidBodyComponent.motionType -cne 'Dynamic' -or !$actor[0].components.WaterInteractionComponent.surfaceContactEnabled){throw 'Original dynamic contact actor missing'}
	$original=Read-WaterProbeJson (Join-Path $p.project 'Assets/Scenes/InteractionPool.tescene');$camera=@($original.objects|Where-Object {$_.components.Contains('CameraComponent')})
	if($camera.Count -ne 1){throw 'Original fixed camera missing'}
	$id='e5900000000000000000000000000001';$camera[0].components.CameraComponent.PostProcessProfileId=$id;$native.objects+=,$camera[0]
	if(@($native.objects|Where-Object {$_.components.Contains('Script')}).Count){throw 'Original dynamic scene unexpectedly has managed callbacks'}
	$p.scene='Assets/Scenes/WaterDynamicTemporal.tescene';Write-WaterProbeJson (Join-Path $p.project $p.scene) $native
	$profile=@{assetType='TerraEngine.PostProcessProfile';schemaVersion=1;assetId=$id;revision='1';name='Original Dynamic Water Temporal';values=@(@{id=64;kind='unsigned32';value=4},@{id=89;kind='unsigned32';value=1},@{id=66;kind='scalar';value=.5},@{id=90;kind='scalar';value=0.0},@{id=13;kind='boolean';value=$false});overrideMask=@(13,64,66,89,90);customEffects=@();overrideCustomEffects=$false}
	$profilePath=Join-Path $p.project 'Assets/WaterDynamicTemporal.tepostprofile';Write-WaterProbeJson $profilePath $profile
	Write-WaterProbeJson ($profilePath+'.meta') @{guid=$id;importerName='PostProcessProfileImporter';sourcePath='WaterDynamicTemporal.tepostprofile';compiledPath='WaterDynamicTemporal.tepostprofile';lastModified=0;settings=@{}}
	$game=Read-WaterProbeJson (Join-Path $p.project 'game.json');$game.startupScene='Scenes/WaterDynamicTemporal.tescene';Write-WaterProbeJson (Join-Path $p.project 'game.json') $game
	$build=Read-WaterProbeJson $p.profile;$build.startupScene=$game.startupScene;$build.includedScenes=@($game.startupScene);Write-WaterProbeJson $p.profile $build
	$p.originalDynamicScene=Get-WaterProbeArtifact $p.project $scenePath;$p.dynamicScene=$Scene;$p.inputs=@()
	foreach($f in Get-ChildItem $p.project -File -Recurse){$rel=[IO.Path]::GetRelativePath($p.project,$f.FullName).Replace('\','/');if($rel -match '^(Assets/|ProjectSettings/|BuildProfiles/|Build/Assembly-CSharp/References/)' -or $rel -eq 'game.json'){$p.inputs+=,(Get-WaterProbeArtifact $p.project $rel)}}
	$p.dynamicProfileMetadataInitial=@{bytesBase64=[Convert]::ToBase64String([IO.File]::ReadAllBytes($profilePath+'.meta'))}
	Write-WaterProbeJson (Join-Path $p.root 'kinematic-plan.json') $p
	if($HighContrastLocal){$p=Set-WaterTemporalHighContrastFixture -Plan $p -EventKind Splash -RecipePath $HighContrastRecipe}
	$plans+=,@{role=$role;plan=$p}
}
foreach($pin in $plans[0].plan.inputs){$other=@($plans[1].plan.inputs|Where-Object path -CEQ $pin.path);if($other.Count -ne 1 -or $other[0].sha256 -cne $pin.sha256){throw 'Dynamic twin copied input mismatch'}}
$summary=@{schemaVersion=1;fixtureId='water-dynamic-temporal-twins-v1';grade='Unverified';status='PreparedOnly';scene=$Scene;eventKind='Splash';sourceId='e3000000000000000000000000000002';minimumWaterTick=[string]$MinimumWaterTick;maximumWaterTick=[string]$MaximumWaterTick;captureCount=$CaptureCount;settledCaptureCount=$SettledCaptureCount;plans=$plans;runs=@();scope='Original dynamic initial state; no scripted retiming or claimed same-event match'}
Write-WaterProbeJson (Join-Path $root 'dynamic-temporal-twins.json') $summary
if(!$Run){return $summary}
if(!$IsWindows -or $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -cne '1'){throw 'Explicit installed Windows native opt-in required'}
# Same-command HDR has its own exact reference; a second boot is optional.
$runPlans=if($CandidateOnly){@($plans|Where-Object role -CEQ Candidate)}else{$plans}
foreach($entry in $runPlans){
	$p=$entry.plan;$lane=@($p.lanes|Where-Object hostType -CEQ ExportedRuntime)[0];$owner=$null;$export=$null;$job=$null;$laneResult=@{role=$entry.role;grade='Unverified';failure=$null};$summary.runs+=,$laneResult
	try{
		$laneResult.compile=Test-WaterKinematicInteractionCompile $p
		$laneResult.preparation=& $prep {param($p,$port) Invoke-WaterControlImportPreparation -Plan $p -Port $port} $p $Port
		$laneResult.preparationNormalization=Resolve-WaterTemporalImportNormalization $p $laneResult.preparation
		Write-WaterProbeJson (Join-Path $p.root 'dynamic-profile-import-normalization.json') $laneResult.preparationNormalization
		$package=Join-Path $p.root 'Package';$exportRoot=Join-Path $p.root 'Export'
		$export=Start-WaterHost (Join-Path $install 'Editor/TerraEngine-Export.exe') @('--project',$p.project,'--profile',$p.profile,'--output',$package,'--evidence',$exportRoot,'--run-id',$p.runNonce) (Join-Path $p.root 'ExportProcess')
		$ended=$export.process.WaitForExit(180000);$laneResult.export=Close-WaterHost $export;$export=$null
		if(!$ended -or $laneResult.export.forced -or $laneResult.export.exitCode -ne 0){throw 'Ordinary export failed'}
		$receipt=Read-WaterProbeJson (Join-Path $exportRoot 'export-result.json');$archive=[IO.Path]::GetFullPath([string]$receipt.package.archivePath);$launcher=[IO.Path]::ChangeExtension($archive,'.exe')
		if(!$receipt.success -or [IO.Path]::GetDirectoryName($launcher) -ine $package -or !(Test-Path $launcher)){throw 'Owned exported launcher missing'}
		$watchScript=(Resolve-Path (Join-Path $PSScriptRoot 'Watch-WaterTemporalCapture.ps1')).Path
		$job=Start-Job -ScriptBlock {param($s,$r,$n,$min,$max,$count,$late,$lmin,$lmax)& $s -LaneRoot $r -RunNonce $n -MinimumWaterTick $min -MaximumWaterTick $max -CaptureCount $count -SettledCaptureCount $late -SettledMinimumWaterTick $lmin -SettledMaximumWaterTick $lmax -TimeoutSeconds 180} -ArgumentList $watchScript,$lane.root,$p.runNonce,$MinimumWaterTick,$MaximumWaterTick,$CaptureCount,$SettledCaptureCount,$SettledMinimumWaterTick,$SettledMaximumWaterTick
		$ready=Join-Path $lane.root 'temporal-capture-watch-ready.json';$clock=[Diagnostics.Stopwatch]::StartNew();while(!(Test-Path $ready)){if($job.State -ne 'Running' -or $clock.Elapsed.TotalSeconds -gt 10){throw 'Capture observer readiness failed'};Start-Sleep -Milliseconds 50}
		$r=Read-WaterProbeJson $ready;if($r.runNonce -cne $p.runNonce -or $r.scriptPath -ine $watchScript){throw 'Foreign capture observer'}
		$envs=& $pool {param($p,$r) Get-WaterPoolEnvironment $p $r} $p $lane.root
		$envs.TERRAENGINE_WATER_CAPTURE_PERMIT=Join-Path $lane.root 'water-capture-permit.json';$envs.TERRAENGINE_WATER_CAPTURE_RUN_NONCE=$p.runNonce;$envs.TERRAENGINE_WATER_EVENT_COVERAGE='1';$envs.TERRAENGINE_WATER_COMPARE_CURRENT_ONLY=if($entry.role -ceq 'CurrentOnly'){'1'}else{'0'}
		# Start-WaterHost inherits the parent environment. Leave optional native
		# boundary-pair/sampling controls untouched; this lane never enables them.
		$owner=Start-WaterHost $launcher @() $lane.root $envs
		Write-WaterProbeJson (Join-Path $lane.root 'owned-host-start.json') @{runNonce=$p.runNonce;hostType='ExportedRuntime';processId=$owner.process.Id;processStartUtc=$owner.process.StartTime.ToUniversalTime().ToString('O')}
		$terminal=Join-Path $lane.root 'temporal-capture-watch.json'
		$null=& $pool {param($o,$path) Wait-WaterPoolCondition $o.process 'actual dynamic capture completions' {if(Test-Path $path){Get-Content $path -Raw|ConvertFrom-Json -AsHashtable}} 190} $owner $terminal
		$null=Wait-Job $job -Timeout 5;$errors=@($job.ChildJobs|ForEach-Object {$_.Error});$null=Receive-Job $job -ErrorAction SilentlyContinue
		$watch=Read-WaterProbeJson $terminal;$laneResult.watch=$watch
		if($job.State -cne 'Completed' -or $errors.Count -or $watch.grade -cne 'ObservedCompletedCaptureReceiptsOnly' -or $watch.completed.Count -ne ($CaptureCount+$SettledCaptureCount) -or $watch.accepted.Count -ne $watch.completed.Count){throw 'Actual dynamic captures incomplete'}
		# Full owner/hash/event validation is performed by the existing offline
		# native lane reader. Count readiness is not temporal quality acceptance.
		foreach($c in $watch.completed){$artifact=Get-WaterProbeArtifact $lane.root $c.path;if(!$artifact -or [long]$artifact.bytes -ne [long]$c.width*$c.height*4){throw 'Native completed color bytes missing'}}
		$laneResult.grade='ObservedCaptureReceiptSubsetOnly'
	}catch{$laneResult.failure=$_.Exception.Message;$summary.status='CaptureFailed';throw}
	finally{
		if($owner){$laneResult.process=Close-WaterHost $owner};if($export){$laneResult.export=Close-WaterHost $export}
		if($job){if($job.State -eq 'Running'){Stop-Job $job};Remove-Job $job -Force}
		Write-WaterProbeJson (Join-Path $root 'dynamic-temporal-twins.json') $summary
	}
	if($laneResult.process.forced -or $laneResult.process.exitCode -ne 0){throw 'Dynamic owned runtime did not close normally'}
}
$summary.status=if($CandidateOnly){'OwnedDynamicCandidateReceiptsCollected'}else{'OwnedDynamicCaptureReceiptsCollected'};Write-WaterProbeJson (Join-Path $root 'dynamic-temporal-twins.json') $summary
$summary
