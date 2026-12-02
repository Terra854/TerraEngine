#requires -Version 7.4
# Offline Prepare clones genuinely imported original fixture inputs. Explicit Run
# alone launches normal exporter/player. Collection envelopes are never graded
# as native warm/measure phases, presentation timestamps, or residency proof.
[CmdletBinding()]
param([ValidateSet('Prepare','Run')][string]$Mode='Prepare',
	[ValidateSet('shore-oblique-breakers','shore-oblique-calm','shore-oblique-windy','shore-normal-control')][string]$CoastScenarioId='shore-oblique-breakers',
	[string]$InstallRoot='', [Parameter(Mandatory)][string]$WaterToolRoot,
	[string]$PoolPreparedPlan='', [string]$PoolPreparedPlanSha256='',
	[string]$CoastPreparedPlan='', [string]$CoastPreparedPlanSha256='',
	[Parameter(Mandatory)][string]$OutputDirectory,
	[string]$FrozenPlan='', [string]$FrozenPlanSha256='', [bool]$GpuTimingEnabled=$true,
	[string]$PresentMonExecutable='', [string]$PresentMonSha256='', [string]$PythonExecutable='', [switch]$Execute)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$nativeTraceLimit=512MB
$tools=(Resolve-Path -LiteralPath $WaterToolRoot).Path
Import-Module (Join-Path $tools 'WaterProbeFiles.psm1')
Import-Module (Join-Path $tools 'WaterProbeHosts.psm1')
Import-Module (Join-Path $tools 'WaterOwnedWindow.psm1')
Import-Module (Join-Path $tools 'WaterPerformanceReplay.psm1')
Import-Module (Join-Path $PSScriptRoot 'PresentMonDisplay.psm1')
Import-Module (Join-Path $tools 'WaterPoolReplay.psm1')
Import-Module (Join-Path $tools 'WaterControlImportPreparation.psm1')
function Need($v,[string]$why){if(!$v){throw $why}}
function Hash([string]$p){return (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant()}
function Pin([string]$p){return @{path=[IO.Path]::GetFullPath($p);sha256=(Hash $p)}}
function CheckPin($p){Need ((Test-Path -LiteralPath $p.path -PathType Leaf) -and (Hash $p.path) -ceq $p.sha256) ('Frozen input drift: '+$p.path)}
function Save([string]$p,$v){Write-WaterProbeJson $p $v}
function Disjoint([string]$a,[string]$b){
	$a=[IO.Path]::GetFullPath($a).TrimEnd('\','/');$b=[IO.Path]::GetFullPath($b).TrimEnd('\','/')
	Need ($a -ine $b -and !$a.StartsWith($b+'\',[StringComparison]::OrdinalIgnoreCase) -and !$b.StartsWith($a+'\',[StringComparison]::OrdinalIgnoreCase)) 'Source/install/output overlap'
}
function Pins([string]$root){
	$rows=@();foreach($f in Get-ChildItem -LiteralPath $root -Recurse -File){Assert-WaterProbeNoReparseAncestor $f.FullName;$rows+=,(Pin $f.FullName)};return ,$rows
}
function CheckClosure([string]$root,$expected){
	# Extra files are drift too: an unpinned script/DLL must not join the clone.
	$actual=Pins $root;Need ($actual.Count -eq $expected.Count) 'Frozen closure file count changed'
	foreach($p in $expected){CheckPin $p};$wanted=@($expected.path|Sort-Object);$found=@($actual.path|Sort-Object)
	Need (!@(Compare-Object $wanted $found -CaseSensitive).Count) 'Frozen closure paths changed'
}
function CloneFixture($prepared,[string]$name,[string]$root,[string]$install){
	Disjoint $prepared.project $root;Assert-WaterProbeNoReparseAncestor $prepared.project
	$project=Join-Path $root ('Projects/'+$name);$null=[IO.Directory]::CreateDirectory($project)
	foreach($relative in @('Assets','ProjectSettings','Build/Assets','game.json')){
		$p=Join-Path $prepared.project $relative;Need (Test-Path $p) ('Actual prepared input missing: '+$relative)
		foreach($f in Get-ChildItem -LiteralPath $p -Recurse -Force){Assert-WaterProbeNoReparseAncestor $f.FullName}
		$d=Join-Path $project $relative;$null=[IO.Directory]::CreateDirectory((Split-Path $d -Parent));Copy-Item -LiteralPath $p -Destination $d -Recurse
	}
	$refs=Join-Path $project 'Build/Assembly-CSharp/References';$scripts=Join-Path $project 'Assets/Scripts';$null=[IO.Directory]::CreateDirectory($refs);$null=[IO.Directory]::CreateDirectory($scripts)
	Copy-Item -LiteralPath (Join-Path $install 'Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj') -Destination $project
	Copy-Item -LiteralPath (Join-Path $install 'Tests/Fixtures/Water/EarlyRendererProbe/WaterRendererProbeScript.cs') -Destination $scripts
	foreach($p in @('Editor/Managed/TerraEngine.CSharp.dll','Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll')){Copy-Item -LiteralPath (Join-Path $install $p) -Destination $refs}
	$mapping=$null
	if($name -ceq 'Pool'){
		$on='Assets/Scenes/Plunge.tescene';$off=$on.Replace('.tescene','-Disabled.tescene');$expectedOn=@($prepared.variants|Where-Object variant -ceq 'enabled')[0].sceneSha256
	}else{
		# The requested acceptance scenario is still RecipeOnly. Use the exact
		# original oblique supporting route without changing authored controls.
		$manifestPath=Join-Path $prepared.fixture 'scene-manifest.json';CheckPin @{path=$manifestPath;sha256=$prepared.fixturePins.manifest.sha256}
		$manifest=Read-WaterProbeJson $manifestPath;$selected=@($manifest.scenarios|Where-Object {$_.scenario -ceq $CoastScenarioId})
		$enabled=@($selected|Where-Object {$_.disabled -is [bool] -and !$_.disabled});$disabledRows=@($selected|Where-Object {$_.disabled -is [bool] -and $_.disabled})
		Need ($enabled.Count -eq 1 -and $disabledRows.Count -eq 1) 'Exact original coastal authored pair absent'
		$on='Assets/'+$enabled[0].scene;$off='Assets/'+$disabledRows[0].scene
		$inventoryPath=Join-Path $prepared.fixture 'source-files.json';CheckPin @{path=$inventoryPath;sha256=$prepared.fixturePins.inventory.sha256};$inventory=Read-WaterProbeJson $inventoryPath
		$onPin=@($inventory.files|Where-Object path -ceq ('project/'+$on));$offPin=@($inventory.files|Where-Object path -ceq ('project/'+$off));Need ($onPin.Count -eq 1 -and $offPin.Count -eq 1) 'Authored scene inventory pin missing'
		$expectedOn=$onPin[0].sha256;Need ((Hash (Join-Path $project $off)) -ceq $offPin[0].sha256) 'Disabled authored scene drift'
		$mapping=@{requestedAcceptanceScenario='shore-oblique-breakers';actualAuthoredScenario=$CoastScenarioId;acceptance='Unverified';reason='Original authored coastal route; independent crest/foam/wind acceptance remains unverified';manifest=(Pin $manifestPath);inventory=(Pin $inventoryPath);enabled=$enabled[0];disabled=$disabledRows[0]}
	}
	Need ((Hash (Join-Path $project $on)) -ceq $expectedOn) 'Prepared scene differs from original pinned fixture'
	$expected=Read-WaterProbeJson (Join-Path $project $on);$disabled=Read-WaterProbeJson (Join-Path $project $off);$count=0
	foreach($obj in $expected.objects){if($obj.components.Contains('WaterBodyComponent')){Need ($obj.components.WaterBodyComponent.active -is [bool] -and $obj.components.WaterBodyComponent.active) 'Enabled Water inactive';$obj.components.WaterBodyComponent.active=$false;++$count}}
	Need ($count -gt 0) 'Fixture has no authored Water';$expected.name=$disabled.name
	Need ((Test-WaterPoolAuthoredSubset $expected $disabled) -and (Test-WaterPoolAuthoredSubset $disabled $expected)) 'On/off scenes differ beyond Water active/name'
	$cooked=Get-WaterControlCookedInputs -Project $project -WaterToolRoot $tools;Need ($cooked.grade -ceq 'ObservedActualCookedAssetFiles') 'Real imported/cooked asset closure missing'
	$variants=@();foreach($role in @('On','Off')){
		$scene=if($role -ceq 'On'){$on}else{$off};$id='water-perf-'+$name.ToLowerInvariant()+'-'+$role.ToLowerInvariant();$path=Join-Path $project ('BuildProfiles/'+$id+'.json')
		Save $path @{id=$id;name=$id;platform='windows';startupScene=$scene.Replace('Assets/','');includedScenes=@();enableManagedCompilation=$true;enableVulkanValidationLayers=$false;enableRenderDebugDiagnostics=$true;includeDebugSymbols=$true;stripNativeAotOutput=$false;tepakWorkerCount=1;compressionPreset='normal';additionalPublishArgs=''}
		$variants+=,@{role=$role;waterEnabled=($role -ceq 'On');scene=(Pin (Join-Path $project $scene));profile=(Pin $path)}
	}
	return @{fixture=$name;project=$project;variants=$variants;inputPins=(Pins $project);supportingMapping=$mapping;cooked=$cooked;cameraPolicy='Unmodified actual authored static camera, no invented scripted trajectory';waterPolicy='Unmodified authored stock Water inputs'}
}
function ExportVariant($plan,$fixture,$variant){
	CheckClosure $fixture.project $fixture.inputPins;foreach($p in $plan.installPins){CheckPin $p}
	$root=Join-Path $plan.root ('Packages/'+$fixture.fixture+'/'+$variant.role);Need (!(Test-Path $root)) 'Fresh package required';$package=Join-Path $root 'Package';$evidence=Join-Path $root 'Evidence'
	# Each normal export owns a disposable workspace, preserving the frozen
	# source closure if the stock exporter regenerates its managed project.
	$exportProject=Join-Path $root 'Project';$null=[IO.Directory]::CreateDirectory($root);Copy-Item -LiteralPath $fixture.project -Destination $exportProject -Recurse
	$exportProfile=Join-Path $exportProject ([IO.Path]::GetRelativePath($fixture.project,$variant.profile.path))
	$owner=Start-WaterHost (Join-Path $plan.install 'Editor/TerraEngine-Export.exe') @('--project',$exportProject,'--profile',$exportProfile,'--output',$package,'--evidence',$evidence,'--run-id',$plan.runNonce) (Join-Path $root 'Build')
	try{Need ($owner.process.WaitForExit(300000)) 'Normal exporter timeout'}finally{$closed=Close-WaterHost $owner}
	Need (!$closed.forced -and $closed.exitCode -eq 0) 'Normal exporter failed';$result=Read-WaterProbeJson (Join-Path $evidence 'export-result.json');$archive=[IO.Path]::GetFullPath($result.package.archivePath);$launcher=[IO.Path]::ChangeExtension($archive,'.exe')
	Need ($result.success -and [IO.Path]::GetDirectoryName($archive) -ieq $package -and (Test-Path $archive -PathType Leaf) -and (Test-Path $launcher -PathType Leaf)) 'Exact owned normal export package absent'
	return @{fixture=$fixture.fixture;role=$variant.role;waterEnabled=$variant.waterEnabled;startupScene=(Read-WaterProbeJson $variant.profile.path).startupScene;launcher=(Pin $launcher);archive=(Pin $archive);packagePins=(Pins $package);supportingMapping=$fixture.supportingMapping;exportResult=(Pin (Join-Path $evidence 'export-result.json'));process=$closed}
}
function RunOne($plan,$run,$package){
	CheckClosure ([IO.Path]::GetDirectoryName($package.archive.path)) $package.packagePins;foreach($p in $plan.installPins){CheckPin $p}
	CheckPin $plan.readinessModule
	$root=Join-Path $plan.root ('Runs/'+$run.runId);Need (!(Test-Path $root)) 'Fresh runtime evidence required'
	$envs=@{TERRAENGINE_WATER_PERFORMANCE_RUN_NONCE=$plan.runNonce;TERRAENGINE_WATER_PERFORMANCE_RUN_ID=$run.runId;TERRAENGINE_WATER_PERFORMANCE_BOOT_ID=$run.bootId;TERRAENGINE_WATER_NATIVE_ACCEPTANCE='1';TERRAENGINE_WATER_REFERENCE_UNCAPPED='1';TERRAENGINE_WATER_PERFORMANCE_GPU_TIMING=$(if($plan.gpuTimingEnabled){'1'}else{'0'});TERRAENGINE_WATER_VULKAN_UUID=$plan.adapterUuid;TERRAENGINE_WATER_OUTPUT_ROOT='';TERRAENGINE_WATER_DRY_NATIVE_OUTPUT='';TERRAENGINE_SUPPRESS_PROJECT_RECENTS='1'}
	foreach($k in @('TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_ROOT','TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_ROOT','TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_ROOT','TERRAENGINE_WATER_COMBINED_ROOT','TERRAENGINE_WATER_PREVIEW_PLAN','TERRAENGINE_WATER_PREVIEW_RUN_NONCE','TERRAENGINE_WATER_SAMPLE_ROOT','TERRAENGINE_WATER_POUR_CONTROL_ROOT','TERRAENGINE_WATER_FINE_SCOPE_SHA256','TERRAENGINE_WATER_EDGE_PIXELS')){$envs[$k]=''}
	$row=@{run=$run;status='Unverified';launcher=$package.launcher;archive=$package.archive;warmSecondsRequired=30;measureSecondsRequired=60;supportingMapping=$package.supportingMapping;gpuTimingEnabled=$plan.gpuTimingEnabled;referenceUncappedObserved=$false;actualNativeWarmupQualified=$false;actualResidencyQualified=$false;actualNativePhaseQualified=$false;actualPresentedIntervals=$null;cpuWaterCost=$null;allWaterGpuCost=$null;physicalAllocationBytes=$null;missing=@('Complete native asset/pipeline residency receipt','Native measured-phase boundary identity','Actual displayed timestamp producer','CPU preparation/command native-frame join','Complete Water ownership/elision ledger','Uncapped/present-mode native proof')}
	$presentCapture=$null;$start=[Diagnostics.Stopwatch]::GetTimestamp();$owner=Start-WaterHost $package.launcher.path @() $root $envs;$row.processId=[string]$owner.process.Id
	try{
		$row.windowReady=$false;$row.foregroundThroughout=$false;$row.clientExtentThroughout=$false;$window=[IntPtr]::Zero
		try{
			if(!('WaterPerfOwnedWindow' -as [type])){Add-Type -Path (Join-Path $PSScriptRoot 'OwnedWindow.cs')}
			$clock=[Diagnostics.Stopwatch]::StartNew()
			do{$owner.process.Refresh();$window=$owner.process.MainWindowHandle;if($window -ne [IntPtr]::Zero){break};Need (!$owner.process.HasExited) 'Runtime exited before window';Start-Sleep -Milliseconds 100}while($clock.Elapsed.TotalSeconds -lt 30)
			Need ($window -ne [IntPtr]::Zero) 'Owned runtime window unavailable'
			Set-WaterOwnedClientExtent -Process $owner.process -Width 1920 -Height 1080
			$owner.process.Refresh();$window=$owner.process.MainWindowHandle
			$null=[WaterPerfOwnedWindow]::Focus($window,$owner.process.Id);Start-Sleep -Milliseconds 500
			Need ([TerraEngineWaterTestWindow]::Matches($window,$owner.process.Id,1920,1080)) 'Actual client extent is not1080p'
			$row.windowReady=$true;$row.foregroundThroughout=[WaterPerfOwnedWindow]::IsForeground($window,$owner.process.Id);$row.clientExtentThroughout=$true
		}catch{$row.windowReadinessFailure=$_.Exception.Message;$row.missing+=,'Owned window readiness unavailable; raw PID support only'}
		Need (!$owner.process.HasExited) 'Owned runtime exited before raw support collection'
		$envelope=[Diagnostics.Stopwatch]::StartNew()
		# These host durations are collection lifetime only, never benchmark phases.
		$row.envelopePolicy='30s warm-control+60s capture-control; actual native residency/phase remains Unverified'
		$row.nativeWarmup=Wait-WaterPerformanceWarmup -Player $owner.process -TracePath (Join-Path $root 'stderr.log') -Expected @{runNonce=$plan.runNonce;runId=$run.runId;bootId=$run.bootId;startupScene=$package.startupScene;waterEnabled=$run.waterEnabled} -WaterToolRoot $plan.tools -ObserveHealth {if($row.windowReady){if(![WaterPerfOwnedWindow]::IsForeground($window,$owner.process.Id)){$row.foregroundThroughout=$false};if(![TerraEngineWaterTestWindow]::Matches($window,$owner.process.Id,1920,1080)){$row.clientExtentThroughout=$false}}}.GetNewClosure()
		$row.actualNativeWarmupQualified=$row.nativeWarmup.status -ceq 'ObservedNativeCompletedWarmup';$row.actualResidencyQualified=$row.actualNativeWarmupQualified
		$warmClock=[Diagnostics.Stopwatch]::StartNew()
		while(!$row.actualNativeWarmupQualified -and $warmClock.Elapsed.TotalSeconds -lt 30){Need (!$owner.process.HasExited) 'Player exited during warm-control envelope';if($row.windowReady -and ![WaterPerfOwnedWindow]::IsForeground($window,$owner.process.Id)){$row.foregroundThroughout=$false};if($row.windowReady -and ![TerraEngineWaterTestWindow]::Matches($window,$owner.process.Id,1920,1080)){$row.clientExtentThroughout=$false};Start-Sleep -Milliseconds 200}
		if($null -ne $plan.presentMon){
			foreach($pin in @($plan.presentMon.recorder,$plan.presentMon.python,$plan.presentMon.reader,$plan.presentMon.module)){CheckPin $pin}
			try{$presentCapture=Start-WaterPresentMonCapture -Player $owner.process -RecorderPin $plan.presentMon.recorder -Directory (Join-Path $root 'PresentMon') -Identity @{runNonce=$plan.runNonce;runId=$run.runId;bootId=$run.bootId} -WaterToolRoot $plan.tools}catch{$row.presentMonStartFailure=$_.Exception.Message;$row.missing+=,'Optional recorder failed to start; independent raw PID collection continues'}
		}
		$captureClock=[Diagnostics.Stopwatch]::StartNew();$limit=if($presentCapture){78}else{60}
		while($captureClock.Elapsed.TotalSeconds -lt $limit){
			Need (!$owner.process.HasExited) 'Runtime exited during collection'
			if($row.windowReady -and ![WaterPerfOwnedWindow]::IsForeground($window,$owner.process.Id)){$row.foregroundThroughout=$false}
			if($row.windowReady -and ![TerraEngineWaterTestWindow]::Matches($window,$owner.process.Id,1920,1080)){$row.clientExtentThroughout=$false}
			if($presentCapture -and $presentCapture.hostProcess.process.HasExited){
				if(!$presentCapture.timedExitObserved){$presentCapture.timedExitObserved=$true;$presentCapture.clock.Stop()}
				# A no-CSV/early recorder exit must not invent a60s recorder lifetime
				# or silently truncate the independent raw support envelope.
				if($captureClock.Elapsed.TotalSeconds -ge 60){break}
			}
			Start-Sleep -Milliseconds 200
		};if($presentCapture -and $presentCapture.hostProcess.process.HasExited -and !$presentCapture.timedExitObserved){$presentCapture.timedExitObserved=$true;$presentCapture.clock.Stop()};$row.hostEnvelopeSeconds=$envelope.Elapsed.TotalSeconds
	}catch{$row.failure=$_.Exception.Message}finally{
		# Closing only this owned player also allows --terminate_on_proc_exit to
		# release its owned recorder promptly after an aborted capture.
		$row.process=Close-WaterHost $owner
		if($presentCapture){
			try{$row.presentMonCapture=Complete-WaterPresentMonCapture -Capture $presentCapture;Save (Join-Path $root 'PresentMon/capture.json') $row.presentMonCapture}catch{$row.presentMonCleanupFailure=$_.Exception.Message}
		}
		$row.controllerStartTick=[string]$start;$row.controllerEndTick=[string][Diagnostics.Stopwatch]::GetTimestamp();$row.controllerFrequency=[string][Diagnostics.Stopwatch]::Frequency
	}
	if($row.Contains('presentMonCapture')){
		$receipt=Join-Path $root 'PresentMon/capture.json';$score=Join-Path $root 'PresentMon/display-score.json'
		& $plan.presentMon.python.path $plan.presentMon.reader.path --capture $receipt --capture-sha256 (Hash $receipt) --output $score | Out-Null
		$row.presentMonScorerExitCode=$LASTEXITCODE
		if(Test-Path $score){$row.presentMonDisplay=Read-WaterProbeJson $score;$row.presentMonDisplayArtifact=Pin $score}
	}
	$row.rawTrace=Pin (Join-Path $root 'stderr.log');$row.stdout=Pin (Join-Path $root 'stdout.log')
	$row.rawTraceBytes=[string](Get-Item -LiteralPath $row.rawTrace.path).Length
	$row.displayTiming=if($row.Contains('presentMonDisplay')){$row.presentMonDisplay}else{@{status='Unverified';reason='No qualified optional PresentMon CSV; queue acceptance is not displayed time'}};$row.gpuScope='Actual completed query receipts across entire boot, including cold work; no measured-window p95 assigned'
	if($null -ne $plan.presentMon -and [uint64]$row.rawTraceBytes -le $nativeTraceLimit){
		CheckPin $plan.nativeWindowScorer
		# A successful absolute QPC capture provides an independent display
		# window. Without it, the scorer can still use a completed native
		# 30s+60s cohort and expose its distinct, more limited scope.
		$windowScore=Join-Path $root 'native-window-score.json'
		$windowArgs=@('--trace',$row.rawTrace.path,'--trace-sha256',$row.rawTrace.sha256,
			'--run-nonce',$plan.runNonce,'--run-id',$run.runId,'--boot-id',$run.bootId,
			'--startup-scene',$package.startupScene,'--water',$(if($run.waterEnabled){'on'}else{'off'}),'--output',$windowScore)
		if($row.displayTiming.status -ceq 'ObservedProvisionalDisplayIntervals' -and $row.displayTiming.window.basis -ceq 'AbsoluteQPCMilliseconds'){
			$receiptPath=Join-Path $root 'PresentMon/capture.json'
			$windowArgs+=@('--capture',$receiptPath,'--capture-sha256',(Hash $receiptPath))
		}
		& $plan.presentMon.python.path $plan.nativeWindowScorer.path @windowArgs | Out-Null
		$row.nativeWindowScorerExitCode=$LASTEXITCODE
		if(Test-Path -LiteralPath $windowScore){
			$row.nativeWindowScore=Read-WaterProbeJson $windowScore
			$row.nativeWindowArtifact=Pin $windowScore
			$row.actualNativePhaseQualified=$row.nativeWindowScore['actualNativePhaseQualified'] -eq $true
			$row.waterPreparationCpuCost=$row.nativeWindowScore['cpuPreparationCost']
			$row.surfaceRecordCpuCost=$row.nativeWindowScore['surfaceRecordCpuCost']
			$row.scopedWaterPassElision=$row.nativeWindowScore['waterPassElision']
			$row.scopedWaterAuxiliaryElision=$row.nativeWindowScore['auxiliaryElision']
			if($row.nativeWindowScore['surfaceChainGpuCost']){
				$row.surfaceChainGpuCost=$row.nativeWindowScore['surfaceChainGpuCost']
				$row.gpuScope='Actual completed Water surface query joined to the qualified native cohort. Other Water stage coverage remains separate.'
			}
		}
	}
	# Preserve full immutable raw evidence; bounded inspection must not turn
	# truncated/dropped rows into a complete native collection claim.
	if([uint64]$row.rawTraceBytes -le $nativeTraceLimit){
		$trace=Read-WaterPoolTrace (Join-Path $root 'stderr.log');$admitted=@($trace|Where-Object kind -ceq 'view-admitted')
		$row.adapterRows=@($trace|Where-Object kind -ceq 'adapter-selected');$row.nativeAdmittedCount=$admitted.Count
		$row.referenceSwapchains=@($trace|Where-Object kind -ceq 'water-reference-swapchain');$row.referenceUncappedObserved=$false
		# Candidate swapchain creation can precede the backend generation bump.
		# Join its native handle to a later accepted present of the admitted view.
		$desired=@($admitted|Where-Object {$_.internalWidth -eq 1920 -and $_.internalHeight -eq 1080})
		if($desired.Count -and $row.referenceSwapchains.Count){
			$last=$desired[-1];$latest=$row.referenceSwapchains[-1]
			$present=@($trace|Where-Object {$_.kind -ceq 'runtime-present' -and $_.frame -eq $last.frame -and
				$_.renderer -eq $last.renderer -and $_.backend -eq $last.backend -and $_.presentationTarget -eq $last.presentationTarget -and $_.result -eq 0})
			$row.referenceUncappedObserved=($latest.width -eq 1920 -and $latest.height -eq 1080 -and $latest.immediate -is [bool] -and
				$latest.immediate -and $latest.presentMode -eq 0 -and $latest.renderer -eq $last.renderer -and
				$present.Count -eq 1 -and $latest.Contains('swapchain') -and $present[0].Contains('swapchain') -and
				$latest.swapchain -match '^[1-9][0-9]*$' -and $latest.swapchain -ceq $present[0].swapchain)
		}
		if(!$row.referenceUncappedObserved){$row.missing+=,'No exact later1920x1080 native immediate reference swapchain receipt';$row.displayTiming=@{status='Unverified';reason='Missing exact reference immediate swapchain receipt';rawPresentMon=$row.displayTiming}}

		$row.completedGpuStageCount=@($trace|Where-Object kind -ceq 'water-gpu-stage-completed').Count;$row.queuedPresentCount=@($trace|Where-Object kind -ceq 'runtime-present').Count
		$row.nativeRequestedTupleRows=@($admitted|Where-Object {$_.aaMode -eq 0 -and $_.upscalingMode -eq 0 -and !$_.opaqueRateAttachment -and $_.internalWidth -eq 1920 -and $_.internalHeight -eq 1080}).Count
		if(!$row.adapterRows.Count -or @($row.adapterRows|Where-Object deviceUuid -cne $plan.adapterUuid).Count){$row.missing+=,'Exact physical adapter not proved'}
	}else{$row.missing+=,'Raw trace exceeds bounded 512 MiB inspector; complete native raw bytes retained without sampling'}
	if($row.process.forced -or $row.process.exitCode -ne 0){$row.missing+=,'Owned runtime did not shut down normally'}
	if($row.Contains('foregroundThroughout') -and !$row.foregroundThroughout){$row.missing+=,'Foreground changed during collection'}
	if($row.Contains('clientExtentThroughout') -and !$row.clientExtentThroughout){$row.missing+=,'Client extent changed during collection'}
	# Remove only the evidence gaps that were qualified for this owned boot.
	if($row.actualNativeWarmupQualified){$row.missing=@($row.missing | Where-Object {$_ -cne 'Complete native asset/pipeline residency receipt'})}
	if($row.actualNativePhaseQualified){$row.missing=@($row.missing | Where-Object {$_ -cne 'Native measured-phase boundary identity'})}
	if($row.displayTiming.status -ceq 'ObservedProvisionalDisplayIntervals'){$row.missing=@($row.missing | Where-Object {$_ -cne 'Actual displayed timestamp producer'})}
	if($row.referenceUncappedObserved){$row.missing=@($row.missing | Where-Object {$_ -cne 'Uncapped/present-mode native proof'})}
	Save (Join-Path $root 'replay.json') $row;return $row
}
if($Mode -ceq 'Prepare'){
	Need (!$Execute) 'Prepare is offline';$install=(Resolve-Path -LiteralPath $InstallRoot).Path;$root=[IO.Path]::GetFullPath($OutputDirectory)
	foreach($p in @($install,$root,$PoolPreparedPlan,$CoastPreparedPlan)){Assert-WaterProbeNoReparseAncestor $p};Need (!(Test-Path $root)) 'Fresh output required';Disjoint $install $root
	CheckPin @{path=$PoolPreparedPlan;sha256=$PoolPreparedPlanSha256};CheckPin @{path=$CoastPreparedPlan;sha256=$CoastPreparedPlanSha256}
	$pool=Read-WaterProbeJson $PoolPreparedPlan;$coast=Read-WaterProbeJson $CoastPreparedPlan
	# The ordinary imports share one source installation. Benchmark the same
	# pinned scene and cooked asset bytes with a separately pinned player install.
	Need ($pool.fixtureId -ceq 'pool-plunge' -and $coast.fixtureId -ceq 'water-coast-wave-native-pilot-v1' -and $pool.install -ieq $coast.install -and $pool.adapterUuid -ceq $coast.adapterUuid) 'Original fixture preparation or adapter mismatch'
	$null=[IO.Directory]::CreateDirectory($root);$fixtures=@((CloneFixture $pool 'Pool' $root $install),(CloneFixture $coast 'Coast' $root $install));$runs=@()
	foreach($name in @('Pool','Coast')){foreach($pair in 1..3){$roles=if($pair%2){@('On','Off')}else{@('Off','On')};foreach($role in $roles){$runs+=,@{executionOrdinal=$runs.Count+1;fixture=$name;pair=$pair;role=$role;waterEnabled=($role -ceq 'On');runId=($name.ToLowerInvariant()+'-pair-'+$pair+'-'+$role.ToLowerInvariant());bootId=[guid]::NewGuid().ToString('N')}}}}
	$pins=@((Pin (Join-Path $tools 'WaterOwnedWindow.psm1')));foreach($p in @('Editor/TerraEngine-Export.exe','Editor/TerraEngine.dll','Editor/Managed/TerraEngine.CSharp.dll','Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll')){$pins+=,(Pin (Join-Path $install $p))};foreach($f in Get-ChildItem (Join-Path $install 'Editor/Shaders/Water') -Recurse -File){$pins+=,(Pin $f.FullName)}
	$presentMon=$null
	if($PresentMonExecutable){
		Need ($PresentMonSha256 -cmatch '^[0-9a-f]{64}$' -and $PythonExecutable) 'PresentMon requires explicit recorder SHA and Python executable'
		$profiles=@{'405e49dbb2b13a0a495224d0e4c7e680da3850aabda08c70b0011d86da78e520'='FrameView-v2.2';'d74183e7ae630f72cd3690be0373ecbfdc6cbb86578148aab8fa2a7166068f34'='Official2.4.1-v2'}
		Need ($profiles.ContainsKey($PresentMonSha256)) 'Unregistered recorder SHA; review the exact CSV/CLI profile first'
		$recorder=@{path=(Resolve-Path -LiteralPath $PresentMonExecutable).Path;sha256=$PresentMonSha256;profile=$profiles[$PresentMonSha256]};CheckPin $recorder
		$presentMon=@{recorder=$recorder;python=(Pin $PythonExecutable);reader=(Pin (Join-Path $PSScriptRoot 'presentmon_display.py'));module=(Pin (Join-Path $PSScriptRoot 'PresentMonDisplay.psm1'));requestedSeconds=62;targetMilliseconds=60000}
	}else{Need (!$PresentMonSha256 -and !$PythonExecutable) 'Optional recorder arguments require explicit executable'}
	$plan=@{schema='water-paired-replay-v3';coastScenario=$CoastScenarioId;readinessModule=(Pin (Join-Path $tools 'WaterPerformanceReplay.psm1'));nativeWindowScorer=(Pin (Join-Path $PSScriptRoot 'score_water_window.py'));presentMon=$presentMon;gpuTimingEnabled=$GpuTimingEnabled;status='UnverifiedOfflinePrepared';root=$root;tools=$tools;install=$install;installPins=$pins;runNonce=[guid]::NewGuid().ToString('N');adapterUuid=$pool.adapterUuid;preparedFixtureInstall=$pool.install;preparedPlans=@((Pin $PoolPreparedPlan),(Pin $CoastPreparedPlan));fixtures=$fixtures;runs=$runs;warmSeconds=30;measureSeconds=60;referenceUncappedRequested=$true;displayTiming=$(if($presentMon){'OptionalPinnedPresentMonUnverified'}else{'Unavailable'});policy='No benchmark pass without native residency/phase/display/owner evidence'}
	Save (Join-Path $root 'replay-plan.json') $plan;Write-Output @{status=$plan.status;plan=(Pin (Join-Path $root 'replay-plan.json'))};return
}
Need ($Execute -and $IsWindows -and $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -ceq '1') 'Run requires Execute and Windows native opt-in'
CheckPin @{path=$FrozenPlan;sha256=$FrozenPlanSha256};$plan=Read-WaterProbeJson $FrozenPlan
Need ($plan.schema -ceq 'water-paired-replay-v3' -and $plan.gpuTimingEnabled -is [bool] -and [IO.Path]::GetFullPath($OutputDirectory) -ieq $plan.root -and $plan.warmSeconds -eq 30 -and $plan.measureSeconds -eq 60 -and $plan.runs.Count -eq 12) 'Frozen replay policy/output mismatch'
Need (!$PSBoundParameters.ContainsKey('PresentMonExecutable') -and !$PSBoundParameters.ContainsKey('PresentMonSha256') -and !$PSBoundParameters.ContainsKey('PythonExecutable')) 'Recorder selection belongs to frozen Prepare, not Run'
if($PSBoundParameters.ContainsKey('GpuTimingEnabled')){Need ($GpuTimingEnabled -eq $plan.gpuTimingEnabled) 'GPU timing differs from frozen plan; prepare a new campaign'}
$packages=@();foreach($fixture in $plan.fixtures){foreach($variant in $fixture.variants){$packages+=,(ExportVariant $plan $fixture $variant)}};Save (Join-Path $plan.root 'packages.json') $packages
function DisplayPairs($rows){
	$out=@{};foreach($name in @('Pool','Coast')){
		$pairs=@();foreach($pair in 1..3){
			$on=@($rows|Where-Object {$_.run.fixture -ceq $name -and $_.run.pair -eq $pair -and $_.run.waterEnabled});$off=@($rows|Where-Object {$_.run.fixture -ceq $name -and $_.run.pair -eq $pair -and !$_.run.waterEnabled});$delta=$null
			if($on.Count -eq 1 -and $off.Count -eq 1 -and $on[0].displayTiming.status -ceq 'ObservedProvisionalDisplayIntervals' -and $off[0].displayTiming.status -ceq 'ObservedProvisionalDisplayIntervals'){
				$a=$on[0].displayTiming;$b=$off[0].displayTiming
				if(($a.displayConfiguration|ConvertTo-Json -Compress) -ceq ($b.displayConfiguration|ConvertTo-Json -Compress) -and $on[0].foregroundThroughout -and $off[0].foregroundThroughout -and $on[0].clientExtentThroughout -and $off[0].clientExtentThroughout -and $on[0].referenceUncappedObserved -and $off[0].referenceUncappedObserved -and $on[0].actualNativeWarmupQualified -and $off[0].actualNativeWarmupQualified -and $on[0].actualNativePhaseQualified -and $off[0].actualNativePhaseQualified -and $a.etwLossCountersQualified -and $b.etwLossCountersQualified -and !$on[0].process.forced -and !$off[0].process.forced -and $on[0].process.exitCode -eq 0 -and $off[0].process.exitCode -eq 0){$delta=[decimal]$a.presentedIntervalP95Ms-[decimal]$b.presentedIntervalP95Ms}
			};$pairs+=,@{pair=$pair;enabledMinusDisabledP95Ms=$delta}
		};$deltas=@($pairs|Where-Object {$null -ne $_.enabledMinusDisabledP95Ms}|ForEach-Object enabledMinusDisabledP95Ms|Sort-Object);$median=if($deltas.Count -eq 3){$deltas[1]}else{$null}
		$out[$name]=@{status=$(if($null -ne $median){'ProvisionalPresentMonPairs'}else{'Unverified'});pairs=$pairs;medianPairDeltaMs=$median;targetMs=$(if($name -ceq 'Pool'){1}else{3});referenceAcceptance='Unverified pending complete native stage and resource ownership evidence'}
	};return $out
}
$rows=@();foreach($run in $plan.runs){
	$package=@($packages|Where-Object {$_.fixture -ceq $run.fixture -and $_.waterEnabled -eq $run.waterEnabled});Need ($package.Count -eq 1) 'Ambiguous package';$rows+=,(RunOne $plan $run $package[0])
	Save (Join-Path $plan.root 'replay-summary.json') @{schema='water-paired-replay-result-v3';status='Unverified';runNonce=$plan.runNonce;runs=$rows;displayPairs=(DisplayPairs $rows);referenceAcceptance='Unverified'}
}
