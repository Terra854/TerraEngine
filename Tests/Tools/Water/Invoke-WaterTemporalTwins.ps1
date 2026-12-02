#requires -Version 7.4
# Default prepares copied input only. Explicit -Run owns the two normal exports
# sequentially; invoke only after the parent has installed/frozen its build.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$OutputDirectory,
	[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,
	[string]$FixtureRoot='',[string]$ManagedFixture='',[switch]$HighContrastLocal,[string]$HighContrastRecipe='',[switch]$CandidateOnly,
	[ValidateRange(64,3600)][uint64]$StartTick=600,
	[ValidateRange(0,1000)][uint64]$MinimumRelativeWaterTick=80,
	[ValidateRange(0,1000)][uint64]$MaximumRelativeWaterTick=112,
	[ValidateRange(1,64)][int]$CaptureCount=16,
	[ValidateRange(0,63)][int]$SettledCaptureCount=0,
	[ValidateRange(1801,6000)][uint64]$SettledMinimumRelativeWaterTick=1864,
	[ValidateRange(1801,6000)][uint64]$SettledMaximumRelativeWaterTick=1896,
	[ValidateRange(1024,65533)][int]$Port=43820,[switch]$Run)
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterKinematicInteraction.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterTemporalFixture.psm1') -Force
if($HighContrastLocal -and !$HighContrastRecipe){$HighContrastRecipe=Join-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) 'Fixtures/Water/Graphics/temporal-high-contrast.json'}
$install=(Resolve-Path -LiteralPath $InstallRoot).Path;$root=[IO.Path]::GetFullPath($OutputDirectory)
Assert-WaterProbeNoReparseAncestor $root;if(Test-Path $root){throw 'Fresh twin experiment root required'}
if(!$FixtureRoot){$FixtureRoot=Join-Path $install 'Tests/Fixtures/Water/Interaction'}
if(!$ManagedFixture){$ManagedFixture=Join-Path $FixtureRoot 'WaterKinematicInteractionFixture.cs'}
if($MaximumRelativeWaterTick -lt $MinimumRelativeWaterTick){throw 'Fixed relative capture window is inverted'}
if($CaptureCount+$SettledCaptureCount -gt 64){throw 'Active+late captures exceed native64 process maximum'}
if($SettledMaximumRelativeWaterTick -lt $SettledMinimumRelativeWaterTick -or $SettledMinimumRelativeWaterTick -le $MaximumRelativeWaterTick){throw 'Separate ordered late capture window required'}
$experiment=[guid]::NewGuid().ToString('N');$null=[IO.Directory]::CreateDirectory($root);$plans=@()
foreach($role in @('Candidate','CurrentOnly')){
	$plan=New-WaterKinematicInteractionPlan -InstallRoot $install -FixtureRoot $FixtureRoot -WaterToolRoot $PSScriptRoot `
		-OutputDirectory (Join-Path $root $role) -AdapterUuid $AdapterUuid -ExpectedRouteSha256 '81c3ed5cb5ded9547a350df6daf0cf7dec3de303f33605b00e4f15054425d014' -ManagedFixture $ManagedFixture -ExperimentId $experiment
	if($HighContrastLocal){$plan=Set-WaterTemporalHighContrastFixture -Plan $plan -EventKind Wake -RecipePath $HighContrastRecipe}
	$plans+=,@{role=$role;plan=$plan}
}
# Scene/script/resource identities are equal by bytes, not caller labels.
$left=$plans[0].plan;$right=$plans[1].plan
foreach($path in @($left.inputs.path)){
	$a=@($left.inputs|Where-Object path -CEQ $path);$b=@($right.inputs|Where-Object path -CEQ $path)
	if($a.Count -ne 1 -or $b.Count -ne 1 -or $a[0].sha256 -cne $b[0].sha256){throw ('Twin authored/managed input mismatch '+$path)}
}
$summary=@{schemaVersion=1;fixtureId='water-temporal-twin-plan-v1';grade='Unverified';status='PreparedOnly';experimentId=$experiment;startTick=[string]$StartTick;minimumWaterTick=[string]($StartTick+$MinimumRelativeWaterTick);maximumWaterTick=[string]($StartTick+$MaximumRelativeWaterTick);eventKind='Wake';sourceId='e3000000000000000000000000000002';plans=$plans;nativeResults=@();captureCount=$CaptureCount;settledCaptureCount=$SettledCaptureCount;settledMinimumWaterTick=[string]($StartTick+$SettledMinimumRelativeWaterTick);settledMaximumWaterTick=[string]($StartTick+$SettledMaximumRelativeWaterTick);scope='Original provider route and fixed camera; actual late captures require independent ROI rest/comparability grading; no high-contrast receiver is claimed'}
Write-WaterProbeJson (Join-Path $root 'twins.json') $summary
if(!$Run){$summary;return}
if($env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -cne '1'){throw 'Explicit native acceptance opt-in required'}
# Same-command HDR has its own exact reference; a second boot is optional.
$runPlans=if($CandidateOnly){@($plans|Where-Object role -CEQ Candidate)}else{$plans}
foreach($entry in $runPlans){
	$plan=$entry.plan;$lane=@($plan.lanes|Where-Object hostType -CEQ 'ExportedRuntime')[0]
	# Environment values are inherited by the final owned host. Each lane keeps
	# its own nonce, SaveData, file and source/fence receipts despite one productID.
	$old=@{};foreach($key in @('TERRAENGINE_WATER_CAPTURE_PERMIT','TERRAENGINE_WATER_CAPTURE_RUN_NONCE','TERRAENGINE_WATER_EVENT_COVERAGE')){$old[$key]=[Environment]::GetEnvironmentVariable($key,'Process')}
	$job=$null
	try {
		$env:TERRAENGINE_WATER_CAPTURE_PERMIT=Join-Path $lane.root 'water-capture-permit.json';$env:TERRAENGINE_WATER_CAPTURE_RUN_NONCE=$plan.runNonce;$env:TERRAENGINE_WATER_EVENT_COVERAGE='1'
		$watchScript=(Resolve-Path (Join-Path $PSScriptRoot 'Watch-WaterTemporalCapture.ps1')).Path
		# Start-Job -FilePath loses PSScriptRoot/PSCommandPath. Invoke the real
		# absolute file inside the child session so its relative imports are real.
		$job=Start-Job -ScriptBlock {param($scriptFile,$lanePath,$nonce,$minimum,$maximum,$count,$lateCount,$lateMin,$lateMax)
			& $scriptFile -LaneRoot $lanePath -RunNonce $nonce -MinimumWaterTick $minimum -MaximumWaterTick $maximum -CaptureCount $count -SettledCaptureCount $lateCount -SettledMinimumWaterTick $lateMin -SettledMaximumWaterTick $lateMax -TimeoutSeconds 180 -HostType ExportedRuntime
		} -ArgumentList $watchScript,$lane.root,$plan.runNonce,($StartTick+$MinimumRelativeWaterTick),($StartTick+$MaximumRelativeWaterTick),$CaptureCount,$SettledCaptureCount,($StartTick+$SettledMinimumRelativeWaterTick),($StartTick+$SettledMaximumRelativeWaterTick)
		$ready=Join-Path $lane.root 'temporal-capture-watch-ready.json';$readyDeadline=[Diagnostics.Stopwatch]::StartNew()
		while(!(Test-Path -LiteralPath $ready)){
			if($job.State -in @('Failed','Stopped','Completed') -or $readyDeadline.Elapsed.TotalSeconds -gt 10){throw 'Capture file observer failed readiness before native launch'}
			Start-Sleep -Milliseconds 50
		}
		$readyRow=Read-WaterProbeJson $ready;if($readyRow.runNonce -cne $plan.runNonce -or $readyRow.scope -cne 'FileObserverOnly' -or $readyRow.scriptPath -ine $watchScript){throw 'Capture observer readiness identity mismatch'}
		$native=Invoke-WaterKinematicInteractionPilot -Plan $plan -HostType ExportedRuntime -Port $Port -TimeoutSeconds 180 -TemporalCoverage -PinnedStartTick $StartTick -CurrentOnlyReference:($entry.role -ceq 'CurrentOnly') -PostTerminalCaptureReceipt $(if($SettledCaptureCount){Join-Path $lane.root 'temporal-capture-watch.json'}else{''})
		$null=Wait-Job $job -Timeout 190
		$errors=@($job.ChildJobs|ForEach-Object {$_.Error}|ForEach-Object {$_.ToString()});$watch=@(Receive-Job $job -ErrorAction SilentlyContinue)
		$jobProof=@{state=[string]$job.State;errors=$errors;ready=$readyRow};Write-WaterProbeJson (Join-Path $lane.root 'temporal-capture-job.json') $jobProof
		$entryResult=@{role=$entry.role;native=$native;watch=$watch;job=$jobProof};$summary.nativeResults+=,$entryResult
		if($job.State -cne 'Completed' -or $errors.Count){throw 'Capture observer child failed; native run is not a collected temporal capture'}
		$watchPath=Join-Path $lane.root 'temporal-capture-watch.json';if(!(Test-Path -LiteralPath $watchPath)){throw 'Capture observer terminal missing'}
		$terminal=Read-WaterProbeJson $watchPath
		if($terminal.runNonce -cne $plan.runNonce -or $terminal.grade -cne 'ObservedCompletedCaptureReceiptsOnly' -or !$terminal.armed -or $terminal.accepted.Count -ne ($CaptureCount+$SettledCaptureCount) -or $terminal.completed.Count -ne ($CaptureCount+$SettledCaptureCount)){throw 'Exact intended active/late permit windows did not collect all actual accepted/completed images'}
		$permits=@{};foreach($permit in $terminal.permits){if($permits.ContainsKey([string]$permit.permitId)){throw 'Duplicate issued permit'};$permits[[string]$permit.permitId]=$permit}
		$accepted=@{};foreach($receipt in $terminal.accepted){
			if(!$receipt.accepted -or $receipt.runNonce -cne $plan.runNonce -or !$permits.ContainsKey([string]$receipt.permitId) -or $accepted.ContainsKey(([string]$receipt.permitId+':'+[string]$receipt.ordinal))){throw 'Duplicate, rejected or foreign submitted permit receipt'}
			$accepted[([string]$receipt.permitId+':'+[string]$receipt.ordinal)]=$receipt
		}
		$ordinals=[Collections.Generic.HashSet[string]]::new();foreach($color in $terminal.completed){
			$p=$color.capturePermit;if(!$p.queueAccepted -or $p.runNonce -cne $plan.runNonce -or !$permits.ContainsKey([string]$p.permitId) -or !$ordinals.Add(([string]$p.permitId+':'+[string]$p.ordinal))){throw 'Duplicate or foreign completed permit image'}
			if(!$accepted.ContainsKey(([string]$p.permitId+':'+[string]$p.ordinal))){throw 'Completed image has no submitted permit receipt'}
			foreach($key in @('project','play','renderer','backend','scene','cameraId','objectGeneration','componentGeneration','bindingGeneration','viewType','outputKind','outputId','viewLifetime','referenceViewId','frame','settingsRevision','waterEpoch','waterTick','waterRevision')){if([string]$accepted[([string]$p.permitId+':'+[string]$p.ordinal)].scope[$key] -cne [string]$color.captureProof.scope[$key]){throw ('Completed/submitted permit immutable owner differs '+$key)}}
			$tick=[uint64]$color.captureProof.scope.waterTick;$issued=$permits[[string]$p.permitId];if($tick -lt [uint64]$issued.minimumWaterTick -or $tick -gt [uint64]$issued.maximumWaterTick){throw 'Completed image escaped the immutable Water tick window'}
			$artifact=Get-WaterProbeArtifact $lane.root $color.path;if(!$artifact -or [long]$artifact.bytes -ne [long]$color.width*$color.height*4){throw 'Completed permit raw image missing or malformed'}
		}
		foreach($permit in $terminal.permits){foreach($ordinal in 0..([int]$permit.captureCount-1)){if(!$ordinals.Contains(([string]$permit.permitId+':'+[string]$ordinal))){throw 'Completed permit omitted an expected ordinal'}}}
		if($native.failure -or !$native.process -or $native.process.forced -or $native.process.exitCode -ne 0){throw 'Owned native route did not end normally'}
		$managedPath=Join-Path $lane.root $native.evidence.artifact.path;$managed=Read-WaterProbeJson $managedPath
		if($managed.status -cne 'Collected' -or [uint64]$managed.startProviderTick -ne $StartTick -or [uint64]$managed.requestedPinnedStartTick -ne $StartTick -or $managed.startTickPolicy -cne 'PinnedAbsoluteProviderTick'){throw 'Managed route did not use the actual pinned provider start'}
		Write-WaterProbeJson (Join-Path $root 'twins.json') $summary
	} catch {
		$summary.status='CaptureFailed';$summary.failure=$_.Exception.Message;Write-WaterProbeJson (Join-Path $root 'twins.json') $summary
		throw

	} finally {
		if($job){if($job.State -eq 'Running'){Stop-Job $job};Remove-Job $job -Force}
		foreach($key in $old.Keys){[Environment]::SetEnvironmentVariable($key,$old[$key],'Process')}
	}
}
$summary.status=if($CandidateOnly){'OwnedCandidateCaptured'}else{'OwnedTwinsCaptured'};Write-WaterProbeJson (Join-Path $root 'twins.json') $summary
$summary
