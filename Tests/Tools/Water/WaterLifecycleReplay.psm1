#requires -Version 7.4
# Test-only composition. Planning and grading launch nothing. Invoke alone owns
# installed hosts. Completion, replacement and destruction remain distinct facts.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$script:WaterLifecycleModulePath=$PSCommandPath
function WL-Need($Value,[string]$Why){if(!$Value){throw $Why}}
function WL-Init([string]$Tools){
	$Tools=(Resolve-Path -LiteralPath $Tools).Path
	$script:WLFiles=Import-Module (Join-Path $Tools 'WaterProbeFiles.psm1') -PassThru
	$script:WLHosts=Import-Module (Join-Path $Tools 'WaterProbeHosts.psm1') -PassThru
	$script:WLPool=Import-Module (Join-Path $Tools 'WaterPoolReplay.psm1') -PassThru
	$script:WLCoast=Import-Module (Join-Path $Tools 'WaterCoastReplay.psm1') -PassThru
}
function WL-Read($Path){& $script:WLFiles {param($p) Read-WaterProbeJson $p} $Path}
function WL-Write($Path,$Value){& $script:WLFiles {param($p,$v) Write-WaterProbeJson $p $v} $Path $Value}
function WL-Pin($Root,$Relative){& $script:WLFiles {param($r,$p) Get-WaterProbeArtifact $r $p} $Root $Relative}
function WL-U($Value){
	# A JSON bool/float/string alias must not silently become an ownership epoch.
	WL-Need ($Value -is [string] -or $Value -is [int] -or $Value -is [long] -or $Value -is [uint] -or $Value -is [ulong] -or $Value -is [Numerics.BigInteger]) 'Nonintegral identity'
	$text=[string]$Value;WL-Need ($text -cmatch '^(0|[1-9][0-9]*)$') 'Invalid exact decimal identity';return [ulong]::Parse($text,[Globalization.CultureInfo]::InvariantCulture)
}
function WL-Bool($Value,[bool]$Expected){return $Value -is [bool] -and $Value -eq $Expected}
function WL-ExactlyOne($Rows,[string]$Why){$v=@($Rows);WL-Need ($v.Count -eq 1) $Why;return $v[0]}
function Get-WaterLifecycleIndependentEvidence {
	[CmdletBinding()]param([Parameter(Mandatory)]$Proof,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$ExpectedRunNonce)
	$r=@{grade='Unverified';scope='Dedicated real Vulkan probe: independent editor/readback offscreen destruction after accepted Water frames; not ordinary scene unload or all Water resources';orders=@();missing=@()}
	try{
		WL-Need ((WL-U $Proof.schemaVersion) -eq 1 -and $Proof.fixtureId -ceq 'water-independent-native-retirement-v1' -and $Proof.status -ceq 'Passed' -and (WL-Bool $Proof.nativeExecuted $true)) 'Actual native retirement proof missing'
		WL-Need ($Proof.adapter.deviceUuid -ceq $AdapterUuid -and (WL-U $Proof.validationErrors) -eq 0 -and (WL-U $Proof.backendErrors) -eq 0) 'Device/validation mismatch'
		WL-Need ($Proof.orders.Count -eq 2) 'Both release orders required'
		foreach($name in @('editor-first','readback-first')){
			$o=WL-ExactlyOne @($Proof.orders|Where-Object order -CEQ $name) 'Missing/duplicate release order'
			WL-Need ($o.status -ceq 'Passed') 'Release order failed'
			$old=WL-U $o.oldOffscreenGeneration;$new=WL-U $o.replacementOffscreenGeneration
			WL-Need ($old -gt 0 -and $new -gt $old) 'No actual replacement generation'
			$initial=$o.initial;$both=$o.bothHeld;$single=$o.independentHeld;$retired=$o.retired
			WL-Need ((WL-U $initial.renderer) -gt 0 -and (WL-U $initial.backend) -gt 0) 'Zero native renderer/backend lifetime'
			WL-Need ((WL-U $initial.currentOffscreenGeneration) -eq $old -and (WL-U $both.currentOffscreenGeneration) -eq $new -and (WL-U $initial.currentSceneImage) -gt 0 -and (WL-U $both.currentSceneImage) -gt 0 -and [string]$initial.currentSceneImage -cne [string]$both.currentSceneImage) 'Actual native image not replaced'
			foreach($s in @($both,$single,$retired)){WL-Need ((WL-U $s.renderer) -eq (WL-U $initial.renderer) -and (WL-U $s.backend) -eq (WL-U $initial.backend)) 'Snapshot crosses renderer/backend lifetime'}
			$water=WL-ExactlyOne @($initial.waterTargets|Where-Object {(WL-U $_.acceptedSourceGeneration) -eq $old -and [string]$_.borrowedImage -ceq [string]$initial.currentSceneImage}) 'Old native image lacks actual accepted Water owner'
			WL-Need ((WL-U $water.acceptedFrameId) -gt 0 -and (WL-U $water.waterTargetGeneration) -gt 0 -and (WL-U $water.waterPublicationRevision) -gt 0 -and (WL-U $water.waterEpoch) -gt 0 -and (WL-U $water.renderer) -eq (WL-U $initial.renderer) -and (WL-U $water.backend) -eq (WL-U $initial.backend) -and (WL-U $water.view) -gt 0) 'Accepted Water frame owner invalid'
			$newWater=WL-ExactlyOne @($both.waterTargets|Where-Object {(WL-U $_.acceptedSourceGeneration) -eq $new -and [string]$_.borrowedImage -ceq [string]$both.currentSceneImage}) 'New native image lacks accepted Water owner'
			WL-Need ((WL-U $newWater.renderer) -eq (WL-U $both.renderer) -and (WL-U $newWater.backend) -eq (WL-U $both.backend) -and (WL-U $newWater.view) -eq (WL-U $water.view)) 'Replacement accepted Water owner crosses native lifetime'
			$null=WL-U $water.waterTick;$null=WL-U $newWater.waterTick
			WL-Need ((WL-U $newWater.acceptedFrameId) -gt (WL-U $water.acceptedFrameId) -and (WL-U $newWater.waterTargetGeneration) -ne (WL-U $water.waterTargetGeneration)) 'No later replacement Water frame owner'
			$held=WL-ExactlyOne @($both.offscreen|Where-Object {(WL-U $_.offscreenGeneration) -eq $old -and [string]$_.image -ceq [string]$initial.currentSceneImage}) 'Exact old source missing while both borrowed'
			WL-Need ((WL-U $held.replacementGeneration) -eq $new -and (WL-Bool $held.editorHeld $true) -and (WL-Bool $held.colorReadbackHeld $true)) 'Independent native borrowers not both held'
			$one=WL-ExactlyOne @($single.offscreen|Where-Object {(WL-U $_.offscreenGeneration) -eq $old -and [string]$_.image -ceq [string]$initial.currentSceneImage}) 'Old source destroyed with independent borrower'
			if($name -ceq 'editor-first'){WL-Need ((WL-Bool $one.editorHeld $false) -and (WL-Bool $one.colorReadbackHeld $true)) 'Editor-first did not isolate real readback hold'}else{WL-Need ((WL-Bool $one.editorHeld $true) -and (WL-Bool $one.colorReadbackHeld $false)) 'Readback-first did not isolate real editor hold'}
			WL-Need (@($retired.offscreen|Where-Object {(WL-U $_.offscreenGeneration) -eq $old -or [string]$_.image -ceq [string]$initial.currentSceneImage}).Count -eq 0) 'Old source survives supposedly completed retirement'
			$blocked=$o.blockedReadback;$done=$o.retiredReadback;$operation=$ExpectedRunNonce+':'+$name
			WL-Need ($blocked.operationId -ceq $operation -and $done.operationId -ceq $operation) 'Actual native gated readback operation mismatch'
			WL-Need ((WL-Bool $blocked.hostReleased $false) -and (WL-Bool $blocked.sourceImageBlocked $true) -and (WL-Bool $blocked.sourceImageDestroyObserved $false) -and (WL-U $blocked.lastObservedFenceResult) -eq 1) 'No actual unsignaled native gate/readback hold'
			WL-Need ((WL-Bool $done.hostReleased $true) -and (WL-Bool $done.sourceImageBlocked $false) -and (WL-Bool $done.sourceImageDestroyObserved $true) -and (WL-Bool $done.sourceImageDestroyedBeforeRetirement $false) -and (WL-U $done.lastObservedFenceResult) -eq 0 -and (WL-U $done.terminalDeliveries) -eq 1 -and (WL-U $done.validationErrorsBefore) -eq 0 -and (WL-U $done.validationErrorsAfter) -eq 0) 'Actual fence/destruction/terminal proof missing'
			$readback=WL-ExactlyOne @($both.readbacks|Where-Object {$_.operationId -ceq $operation -and [string]$_.sourceImage -ceq [string]$initial.currentSceneImage}) 'Exact held image/readback join missing'
			WL-Need ((WL-U $readback.fence) -gt 0 -and (WL-Bool $readback.sourceHeld $true)) 'Native readback owner missing'
			WL-Need ((WL-U $o.actualSampledUiSerial) -gt 0 -and (WL-U $o.lastOldImageUiSerial) -ge (WL-U $o.actualSampledUiSerial) -and (WL-U $o.descriptorRetireAfterSerial) -ge (WL-U $o.lastOldImageUiSerial)) 'Native sampled editor serial proof missing'
			$r.orders+=,@{order=$name;oldSourceGeneration=[string]$old;newSourceGeneration=[string]$new;acceptedOldWater=$water;acceptedNewWater=$newWater;readbackOperation=$operation;grade='ObservedIndependentNativeBorrowerReleaseAndImageDestruction'}
		}
		$r.grade='ObservedIndependentNativeBorrowerReleaseAndImageDestruction'
	}catch{$r.missing+=,$_.Exception.Message};return $r
}
function Get-WaterLifecycleSceneEvidence {
	[CmdletBinding()]param([Parameter(Mandatory)]$Summary,[Parameter(Mandatory)][AllowEmptyCollection()][object[]]$Trace,[Parameter(Mandatory)][string]$WaterToolRoot,[Parameter(Mandatory)][string]$EvidenceRoot,[Parameter(Mandatory)][string]$ExpectedRunNonce,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,[int]$ValidationErrorCount=-1)
	WL-Init $WaterToolRoot
	$r=@{sceneReplacementGrade='Unverified';targetRetirementGrade='Unverified';resourceResidencyGrade='Unverified';staleAssetCompletionGrade='Unverified';staleSingleRequestGrade='Unverified';sceneOwners=@();captureWaitDiagnostics=@();retirement=$null;missing=@('Partial-residency/resource-provider retirement and stale completion have no installed observer in this lane','No Water.Sample MCP endpoint or stale request is invented')}
	try{
		WL-Need ($Summary.runNonce -ceq $ExpectedRunNonce -and $Summary.scenes.Count -eq 2) 'Exact two-scene run identity missing'
		$native=@()
		foreach($scene in $Summary.scenes){
			# Keep held-frame/fence progress as diagnostics only. It cannot replace
			# the exact artifact, sampled pose tuple or native completion below.
			if($scene -is [Collections.IDictionary] -and $scene.Contains('captureWait')){$r.captureWaitDiagnostics+=,@{scene=$scene.id;wait=$scene.captureWait}}
			# A timed-out image capture has no artifact. Keep its recorded cause
			# visible instead of losing it to StrictMode property access.
			if (!$scene.capture -or ($scene -is [Collections.IDictionary] -and !$scene.Contains('artifact'))) {
				throw ('Exact ordinary Scene capture unavailable for ' + $scene.id + ' (' + ($scene.missing -join '; ') + ')')
			}
			$pin=WL-Pin $EvidenceRoot $scene.artifact.path;WL-Need ($null -ne $pin -and $pin.sha256 -ceq $scene.artifact.sha256 -and $pin.bytes -ceq $scene.artifact.bytes) 'Exact original scene capture artifact changed/missing'
			$proof=& $script:WLCoast {param($t,$c,$p,$s,$u,$e) Get-WaterCoastNativeEvidence -Trace $t -Capture $c -PoseJoin $p -PoseSequence $s -AdapterUuid $u -ValidationErrorCount $e} $Trace $scene.capture $scene.poseJoin $scene.queuedPoseSequence $AdapterUuid $ValidationErrorCount
			WL-Need ($proof.grade -ceq 'ObservedNativeCoastViewSupport') ('Exact native Scene support missing: '+($proof.missing -join '; '))
			WL-Need ((WL-U $proof.completion.sceneGeneration) -gt 0) 'Native Water completion has no exact scene generation'
			$native+=,$proof;$r.sceneOwners+=,@{scene=$scene.scene;captureFrame=[string]$scene.capture.frameId;admission=$proof.admission;completion=$proof.completion;scope='Actual accepted/completed Water publication scene, not selected-body or resource-manager residency'}
		}
		$a=$native[0];$b=$native[1]
		WL-Need ((WL-U $b.completion.frame) -gt (WL-U $a.completion.frame) -and (WL-U $a.completion.sceneGeneration) -ne (WL-U $b.completion.sceneGeneration)) 'Scene changed by name only or old publication reused'
		foreach($key in @('renderer','backend','view')){WL-Need ([string]$a.admission[$key] -ceq [string]$b.admission[$key]) 'Different host/backend/view cannot prove same-host replacement'}
		$r.sceneReplacementGrade='ObservedSameHostDistinctSceneWaterPublicationCompletion'
		WL-Need ([string]$a.admission.waterTarget -cne [string]$b.admission.waterTarget) 'Native post target reused across scenes; publication replacement does not prove target destruction'
		$release=@($Trace|Where-Object {$_.kind -ceq 'water-retirement' -and [string]$_.renderer -ceq [string]$a.admission.renderer -and [string]$_.view -ceq [string]$a.admission.view -and [string]$_.waterTarget -ceq [string]$a.admission.waterTarget -and (WL-Bool $_.destroying $true)})
		WL-Need ($release.Count -eq 1) 'Exact old Water target authorized destruction receipt missing/ambiguous'
		$f=$release[0];foreach($key in @('recordedBorrowers','unfencedBorrowers','fencedBorrowers')){WL-Need ((WL-U $f[$key]) -eq 0) 'Native target destroyed with borrower'}
		foreach($key in @('targetFencePending','editorBorrower','readbackBorrower')){WL-Need (WL-Bool $f[$key] $false) 'Native target destroyed before independent borrower/fence release'}
		$r.targetRetirementGrade='ObservedNativeTargetRetirementPredicate';$r.retirement=$f
	}catch{$r.missing+=,$_.Exception.Message};return $r
}
function New-WaterLifecycleReplayPlan {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$FixtureRoot,[Parameter(Mandatory)][string]$WaterToolRoot,[Parameter(Mandatory)][string]$OutputDirectory,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid)
	WL-Init $WaterToolRoot
	$coast=& $script:WLCoast {param($i,$f,$t,$o,$u) New-WaterCoastWaveRunPlan -InstallRoot $i -FixtureRoot $f -WaterToolRoot $t -OutputDirectory $o -AdapterUuid $u -ScenarioId @('shore-oblique-calm','deep-long')} $InstallRoot $FixtureRoot $WaterToolRoot $OutputDirectory $AdapterUuid
	$probe=WL-Pin $coast.install 'Tests/Tools/Water/WaterRetirementFixture.exe'
	$helpers=@();foreach($name in @('WaterCoastReplay.psm1','WaterPoolReplay.psm1','WaterProbeFiles.psm1','WaterProbeHosts.psm1','WaterCommissioningSupport.psm1')){$helpers+=,(WL-Pin $WaterToolRoot $name)}
	$plan=@{sourceModule=@{path=$script:WaterLifecycleModulePath;sha256=(Get-FileHash -LiteralPath $script:WaterLifecycleModulePath -Algorithm SHA256).Hash.ToLowerInvariant()};schemaVersion=1;fixtureId='water-lifecycle-replay-plan-v1';grade='Unverified';runNonce=$coast.runNonce;adapterUuid=$AdapterUuid;root=$coast.root;install=$coast.install;tools=(Resolve-Path -LiteralPath $WaterToolRoot).Path;coastPlan=$coast;independentProbe=$probe;helperPins=$helpers;availability=@{ordinaryScene=$true;independentProbe=($null -ne $probe);staleSingleRequest=$false;partialResidency=$false;staleAssetCompletion=$false};scope='Two actual ordinary scene publications plus separate opt-in native independent borrower probe; no broad resource retirement claim'}
	WL-Write (Join-Path $plan.root 'lifecycle-plan.json') $plan;return $plan
}
function Invoke-WaterLifecycleReplay {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[ValidateRange(1024,65535)][int]$Port=43496,[switch]$SkipIndependentProbe)
	WL-Init $Plan.tools;WL-Need ($IsWindows -and $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -ceq '1') 'Explicit Windows native opt-in required'
	# Replaying a prepared lane must use the same evidence state machine. A
	# changed observer cannot silently inherit an earlier module's plan identity.
	WL-Need ($Plan.Contains('sourceModule') -and $Plan.sourceModule.path -ieq $script:WaterLifecycleModulePath -and $Plan.sourceModule.sha256 -ceq (Get-FileHash -LiteralPath $script:WaterLifecycleModulePath -Algorithm SHA256).Hash.ToLowerInvariant()) 'Lifecycle evidence module changed or unpinned; prepare a fresh plan'
	WL-Need (!(Test-Path (Join-Path $Plan.root 'lifecycle-start.json'))) 'Create-once lifecycle lane already attempted'
	foreach($pin in $Plan.helperPins){$now=WL-Pin $Plan.tools $pin.path;WL-Need ($null -ne $now -and $now.sha256 -ceq $pin.sha256) 'Frozen helper changed'}
	WL-Write (Join-Path $Plan.root 'lifecycle-start.json') @{runNonce=$Plan.runNonce;grade='Unverified'}
	$out=@{schemaVersion=1;fixtureId='water-lifecycle-replay-v1';grade='Unverified';runNonce=$Plan.runNonce;adapterUuid=$Plan.adapterUuid;ordinary=$null;independent=@{grade='Unverified';missing=@('Skipped or unavailable')};missing=@('T068 broad partial-residency/stale-completion/stale-request acceptance remains Unverified')}
	try{
		$summary=& $script:WLCoast {param($p,$t,$port) Invoke-WaterCoastReplay -Plan $p -WaterToolRoot $t -Port $port} $Plan.coastPlan $Plan.tools $Port
		$editorRoot=Join-Path $Plan.root 'Editor';$log=Join-Path $editorRoot 'stderr.log'
		$trace=& $script:WLPool {param($p) Read-WaterPoolTrace $p} $log
		$out.ordinary=Get-WaterLifecycleSceneEvidence -Summary $summary -Trace $trace -WaterToolRoot $Plan.tools -EvidenceRoot $editorRoot -ExpectedRunNonce $Plan.runNonce -AdapterUuid $Plan.adapterUuid -ValidationErrorCount $(if(Select-String -LiteralPath $log -SimpleMatch 'VUID-' -Quiet){1}else{0})
		# Host close is process hygiene only; it never upgrades either retirement
		# subgrade. Retained scene/fence/readback records carry those conclusions.
		$out.processClose=if($summary.Contains('close')){$summary.close}else{$null}
	}catch{$out.missing+=,'Ordinary scene lane: '+$_.Exception.Message}
	if(!$SkipIndependentProbe -and $null -ne $Plan.independentProbe){
		try{
			$now=WL-Pin $Plan.install $Plan.independentProbe.path;WL-Need ($null -ne $now -and $now.sha256 -ceq $Plan.independentProbe.sha256) 'Independent installed probe changed'
			$directory=Join-Path $Plan.root 'Independent';$null=[IO.Directory]::CreateDirectory($directory);$destination=Join-Path $directory 'retirement.json'
			$independentEnvironment=& $script:WLPool {param($p,$d) Get-WaterPoolEnvironment $p $d} $Plan $directory
			foreach($key in @('TERRAENGINE_WATER_PREVIEW_PLAN','TERRAENGINE_WATER_PREVIEW_RUN_NONCE','TERRAENGINE_WATER_PREVIEW_BODY_ID','TERRAENGINE_WATER_SAMPLE_ROOT')){$independentEnvironment[$key]=''}
			$probeOwner=& $script:WLHosts {param($p,$d,$dest,$e) Start-WaterHost (Join-Path $p.install $p.independentProbe.path) @('--install-root',$p.install,'--output',$dest,'--run-nonce',$p.runNonce,'--adapter-uuid',$p.adapterUuid) (Join-Path $d 'Process') $e} $Plan $directory $destination $independentEnvironment
			try{$finished=$probeOwner.process.WaitForExit(120000)}finally{$closed=& $script:WLHosts {param($h) Close-WaterHost $h} $probeOwner}
			WL-Need ($finished -and !$closed.forced -and $closed.exitCode -eq 0) 'Independent native probe did not complete normally'
			$out.independent=Get-WaterLifecycleIndependentEvidence -Proof (WL-Read $destination) -AdapterUuid $Plan.adapterUuid -ExpectedRunNonce $Plan.runNonce
			$out.independent.process=$closed;$out.independent.artifact=WL-Pin $Plan.root 'Independent/retirement.json'
		}catch{$out.independent=@{grade='Unverified';missing=@($_.Exception.Message)}}
	}
	WL-Write (Join-Path $Plan.root 'lifecycle-summary.json') $out;return $out
}
Export-ModuleMember -Function New-WaterLifecycleReplayPlan,Invoke-WaterLifecycleReplay,Get-WaterLifecycleSceneEvidence,Get-WaterLifecycleIndependentEvidence
