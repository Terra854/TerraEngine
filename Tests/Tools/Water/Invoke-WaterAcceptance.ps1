#requires -Version 7.4
<#
Run the Water acceptance probes against a Testing installation.
Provide a fresh evidence path and a device UUID from the native Vulkan inventory.
The summary distinguishes measured native receipts from incomplete qualification.
#>
[CmdletBinding()]
param(
	[Parameter(Mandatory)][string]$InstallRoot,
	[Parameter(Mandatory)][string]$OutputDirectory,
	[ValidateSet('Foundation', 'Commissioning', 'ScenePicking', 'Pool', 'PoolPreview', 'Coast', 'CoastWave',
		'Performance', 'ManagedSampling', 'BodyControl', 'PourControl', 'InteractionTurning', 'InteractionRetirement',
		'Lifecycle', 'Authoring', 'Qualification', 'Replay')][string]$Lane = 'Foundation',
	[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,
	[string]$ExpectedAdapterName = 'NVIDIA GeForce RTX 4080 Laptop GPU',
	[string]$PoolFixture = 'pool-plunge',
	[ValidateSet('lake-island','river-curved','ocean-horizon-exclusion')][string]$CoastScene,
	[string]$CoastWaveScenario = 'shore-oblique-calm',
	[switch]$CoastWaveDisabled,
	[ValidateSet('EditorGameView','ExportedRuntime')][string]$ManagedHost = 'EditorGameView',
	[switch]$AllAuthoredScenes,
	[string[]]$GraphicsCaseId = @(),
	[string]$GraphicsCacheRoot,
	[string]$GraphicsEdgePixels,
	[string]$PerformancePoolPlan, [string]$PerformancePoolPlanSha256,
	[string]$PerformanceCoastPlan, [string]$PerformanceCoastPlanSha256,
	[string]$PerformancePresentMon, [string]$PerformancePresentMonSha256, [string]$PerformancePython,
	[ValidatePattern('^[0-9a-f]{64}$')][string]$InteractionRouteSha256 = '81c3ed5cb5ded9547a350df6daf0cf7dec3de303f33605b00e4f15054425d014',
	[switch]$InteractionTemporalCoverage,
	[ValidateSet('Smoke', 'WallReflection')][string]$PoolPreviewScenario = 'Smoke',
	[ValidateRange(1024,65533)][int]$Port = 43228
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (!$IsWindows -or $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -cne '1') {
	throw 'Run against the Windows Testing install with TERRAENGINE_WATER_NATIVE_ACCEPTANCE=1.'
}
Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterProbeHosts.psm1') -Force
$install = (Resolve-Path -LiteralPath $InstallRoot).Path
$work = [IO.Path]::GetFullPath($OutputDirectory)
$waterFixtures = Join-Path $install 'Tests/Fixtures/Water'
if ($Lane -eq 'Performance') {
	# Only the explicit performance lane invokes paired normal exports; all
	# native displayed/residency/reference evidence remains independently gated.
	Import-Module (Join-Path $PSScriptRoot 'WaterPerformanceReplay.psm1')
	$inputs = @{InstallRoot=$install; WaterToolRoot=$PSScriptRoot; OutputDirectory=$work; AdapterUuid=$AdapterUuid;
		PoolPreparedPlan=$PerformancePoolPlan; PoolPreparedPlanSha256=$PerformancePoolPlanSha256;
		CoastPreparedPlan=$PerformanceCoastPlan; CoastPreparedPlanSha256=$PerformanceCoastPlanSha256}
	if ($PerformancePresentMon) { $inputs.PresentMonExecutable=$PerformancePresentMon; $inputs.PresentMonSha256=$PerformancePresentMonSha256; $inputs.PythonExecutable=$PerformancePython }
	$plan = New-WaterPerformanceRunPlan @inputs
	Invoke-WaterPerformanceReplay -Plan $plan -WaterToolRoot $PSScriptRoot -OutputDirectory $work
	Write-Output (Join-Path $work 'replay-summary.json')
	return
}
if ($Lane -in @('Qualification','Replay')) {
	# The matrix reuses one ordinary export for the exact selected build. Each
	# lane still starts a fresh application and keeps its own completed receipts.
	Import-Module (Join-Path $PSScriptRoot 'WaterGraphicsBatch.psm1')
	if (!$GraphicsCacheRoot) { $GraphicsCacheRoot = Join-Path (Split-Path -Parent $work) 'graphics-export-cache' }
	$planInputs = @{InstallRoot=$install; FixtureRoot=(Join-Path $waterFixtures 'Graphics'); WaterToolRoot=$PSScriptRoot;
		OutputDirectory=$work; CacheRoot=$GraphicsCacheRoot; AdapterUuid=$AdapterUuid;
		CaseId=$GraphicsCaseId; AllCases=($GraphicsCaseId.Count -eq 0)}
	if ($GraphicsEdgePixels) { $planInputs.EdgeSamples = Read-WaterProbeJson $GraphicsEdgePixels }
	$plan = New-WaterGraphicsBatchPlan @planInputs
	$qualificationModule = Join-Path $PSScriptRoot 'WaterQualification.psm1'
	$batchInputs = @{Plan=$plan; Port=$Port}
	if (Test-Path -LiteralPath $qualificationModule) { $batchInputs.QualificationModulePath = $qualificationModule }
	$batch = Invoke-WaterGraphicsBatch @batchInputs
	Write-Output (Join-Path $work 'batch-summary.json')
	if ($Lane -eq 'Replay') {
		Import-Module (Join-Path $PSScriptRoot 'WaterReplay.psm1')
		$replay = Get-WaterReplay -RunRoot $work -RunNonce $plan.runNonce -AdapterUuid $AdapterUuid `
			-ProbeFilesModule (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1') -Qualification $batch.qualification
		$replayPath = Join-Path $work 'replay-summary.json'
		Write-WaterProbeJson $replayPath $replay
		Write-Output $replayPath
	}
	return
}
if ($Lane -in @('ManagedSampling','BodyControl','PourControl','InteractionTurning','InteractionRetirement','Lifecycle','Authoring')) {
	# These lanes run in disposable project copies and retain the host's actual
	# receipt separately from visual, physics, and manual authoring grades.
	$planInputs = @{InstallRoot=$install; WaterToolRoot=$PSScriptRoot; OutputDirectory=$work}
	if ($Lane -ne 'Authoring') { $planInputs.AdapterUuid = $AdapterUuid }
	switch ($Lane) {
		'ManagedSampling' {
			Import-Module (Join-Path $PSScriptRoot 'WaterManagedSampling.psm1')
			$plan = New-WaterManagedSamplingPlan @planInputs -FixtureRoot (Join-Path $waterFixtures 'CoastWaveScenes') `
				-CoastModule (Join-Path $PSScriptRoot 'WaterCoastReplay.psm1')
			$null = Invoke-WaterManagedSamplingPilot -Plan $plan -HostType $ManagedHost -Port $Port
			Write-Output (Join-Path $work "$ManagedHost/pilot-result.json")
		}
		'PourControl' {
			Import-Module (Join-Path $PSScriptRoot 'WaterPourControl.psm1')
			$plan = New-WaterPourControlPlan @planInputs -FixtureRoot (Join-Path $waterFixtures 'Pour')
			$null = Invoke-WaterPourControlPilot -Plan $plan -HostType $ManagedHost -Port $Port
			Write-Output (Join-Path $work "$ManagedHost/pilot-result.json")
		}
		'BodyControl' {
			Import-Module (Join-Path $PSScriptRoot 'WaterBodiesControl.psm1')
			$plan = New-WaterBodiesControlPlan @planInputs -FixtureRoot (Join-Path $waterFixtures 'Pool')
			$null = Invoke-WaterBodiesControlPilot -Plan $plan -HostType $ManagedHost -Port $Port
			Write-Output (Join-Path $work "$ManagedHost/pilot-result.json")
		}
		'InteractionTurning' {
			Import-Module (Join-Path $PSScriptRoot 'WaterKinematicInteraction.psm1')
			$fixture = Join-Path $waterFixtures 'Interaction'
			$plan = New-WaterKinematicInteractionPlan @planInputs -FixtureRoot $fixture `
				-ExpectedRouteSha256 $InteractionRouteSha256 -ManagedFixture (Join-Path $fixture 'WaterKinematicInteractionFixture.cs')
			$null = Test-WaterKinematicInteractionCompile -Plan $plan
			$null = Invoke-WaterKinematicInteractionPilot -Plan $plan -HostType $ManagedHost -Port $Port -TemporalCoverage:$InteractionTemporalCoverage
			Write-Output (Join-Path $work "$ManagedHost/pilot-result.json")
		}
		'InteractionRetirement' {
			Import-Module (Join-Path $PSScriptRoot 'WaterInteractionRetirementReplay.psm1')
			$null = Invoke-WaterInteractionRetirementReplay @planInputs -FixtureRoot (Join-Path $waterFixtures 'Interaction') -Port $Port
			Write-Output (Join-Path $work 'retirement-summary.json')
		}
		'Lifecycle' {
			Import-Module (Join-Path $PSScriptRoot 'WaterLifecycleReplay.psm1')
			$plan = New-WaterLifecycleReplayPlan @planInputs -FixtureRoot (Join-Path $waterFixtures 'CoastWaveScenes')
			$null = Invoke-WaterLifecycleReplay -Plan $plan -Port $Port
			Write-Output (Join-Path $work 'lifecycle-summary.json')
		}
		'Authoring' {
			Import-Module (Join-Path $PSScriptRoot 'WaterAuthoringReopen.psm1')
			$families = [ordered]@{}
			foreach ($name in @('Pool','Coast','CoastWave','Pour','Interaction')) {
				$fixtureDirectory = if ($name -ceq 'CoastWave') { 'CoastWaveScenes' } else { $name }
				$families[$name] = Join-Path $waterFixtures $fixtureDirectory
			}
			$plan = New-WaterAuthoringReopenPlan @planInputs -FixtureRoots $families -AllScenes:$AllAuthoredScenes
			$null = Invoke-WaterAuthoringReopenReplay -Plan $plan -Port $Port
			Write-Output (Join-Path $work 'authoring-summary.json')
		}
	}
	return
}
if ($Lane -eq 'CoastWave') {
	Import-Module (Join-Path $PSScriptRoot 'WaterCoastReplay.psm1')
	$fixtures = Join-Path $install 'Tests/Fixtures/Water/CoastWaveScenes'
	$plan = New-WaterCoastWaveRunPlan -InstallRoot $install -OutputDirectory $work -AdapterUuid $AdapterUuid -WaterToolRoot $PSScriptRoot -FixtureRoot $fixtures -ScenarioId $CoastWaveScenario -Disabled:$CoastWaveDisabled
	$null = Invoke-WaterCoastReplay -Plan $plan -WaterToolRoot $PSScriptRoot -Port $Port
	Write-Output (Join-Path $work 'coast-pilot-summary.json')
	return
}
if ($Lane -eq 'Coast') {
	Import-Module (Join-Path $PSScriptRoot 'WaterCoastReplay.psm1')
	$plan = New-WaterCoastRunPlan -InstallRoot $install -OutputDirectory $work -AdapterUuid $AdapterUuid -WaterToolRoot $PSScriptRoot -FixtureRoot (Join-Path $install 'Tests/Fixtures/Water/Coast')
	# A single selection opens a fresh host. The default route exercises scene
	# replacement and retains separate evidence for each authored scene.
	$selection = @{}
	if ($CoastScene) { $selection.SceneId = $CoastScene }
	$null = Invoke-WaterCoastReplay -Plan $plan -WaterToolRoot $PSScriptRoot -Port $Port @selection
	Write-Output (Join-Path $work 'coast-pilot-summary.json')
	return
}
if ($Lane -eq 'PoolPreview') {
	Import-Module (Join-Path $PSScriptRoot 'WaterPoolReplay.psm1')
	Import-Module (Join-Path $PSScriptRoot 'WaterPoolPreviewReplay.psm1')
	$plan = New-WaterPoolRunPlan -InstallRoot $install -OutputDirectory $work -AdapterUuid $AdapterUuid -FixtureId $PoolFixture
	$result = Invoke-WaterPoolPreviewReplay -Plan $plan -WaterToolRoot $PSScriptRoot -Port $Port -ScenarioMode $PoolPreviewScenario
	# The replay returns supporting evidence for the one preview event. Its
	# separately recorded optical quality and display fields remain explicit.
	$summaryPath = Join-Path $work 'summary.json'
	Write-WaterProbeJson $summaryPath $result
	Write-Output $summaryPath
	return
}
if ($Lane -eq 'Pool') {
	Import-Module (Join-Path $PSScriptRoot 'WaterPoolReplay.psm1') -Force
	$plan = New-WaterPoolRunPlan -InstallRoot $install -OutputDirectory $work -AdapterUuid $AdapterUuid -FixtureId $PoolFixture
	$pool = @{schemaVersion = 1; lane = $Lane; fixtureId = $plan.fixtureId; adapterUuid = $plan.adapterUuid
		grade = 'Unverified'; probes = @{}}
	try {
		$session = Invoke-WaterPoolEditorSetup -Plan $plan -Port $Port
		try {
			$pool.probes.authoredComponent = $session.codec
			$null = Invoke-WaterPoolCameraRoute -Plan $plan -Session $session
		}
		finally { $pool.probes.editorProcess = Close-WaterPoolEditor $session }
	}
	catch { $pool.probes.editorFailure = $_.Exception.Message }
	try {
		Import-Module (Join-Path $PSScriptRoot 'WaterPoolOpticalEvidence.psm1') -Force
		$fixtureRoot = Join-Path $install 'Tests/Fixtures/Water/Pool'
		$pool.probes.finiteVolume = Get-WaterPoolOpticalEvidence -RunRoot $work -FixtureRoot $fixtureRoot `
			-OutputRelative 'pool-optical-support.json'
	}
	catch { $pool.probes.finiteVolumeFailure = $_.Exception.Message }
	try { $pool.probes.export = Invoke-WaterPoolExportPair -Plan $plan }
	catch { $pool.probes.exportFailure = $_.Exception.Message }
	$pool.probes.behavior = Get-WaterPoolBehaviorStatus -Plan $plan
	$summaryPath = Join-Path $work 'summary.json'
	Write-WaterProbeJson $summaryPath $pool
	Write-Output $summaryPath
	return
}
$source = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../../Fixtures/Water/EarlyRendererProbe/Project')).Path
Assert-WaterProbeNoReparseAncestor $work
foreach ($directory in @($install, $source)) {
	Assert-WaterProbeNoReparseAncestor $directory
	if ($work -ieq $directory -or
		$work.StartsWith($directory.TrimEnd('\','/') + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
		throw 'Evidence must be outside the installation and fixture source.'
	}
}
if (Test-Path -LiteralPath $work) { throw 'OutputDirectory must be fresh.' }
$null = [IO.Directory]::CreateDirectory($work)
$shell = Join-Path $PSHOME 'pwsh.exe'
$previousUuid = $env:TERRAENGINE_WATER_VULKAN_UUID
$previousEdgePlan = $env:TERRAENGINE_WATER_EDGE_PIXELS
$requestedEdgePlan = $previousEdgePlan
if (!$previousEdgePlan) {
	$edgePlan = Join-Path (Split-Path -Parent $source) 'scene-edge-candidates.json'
	$requestedEdgePlan = Read-WaterProbeJson $edgePlan | ConvertTo-Json -Depth 6 -Compress
}
$env:TERRAENGINE_WATER_VULKAN_UUID = $AdapterUuid.ToLowerInvariant()
$env:TERRAENGINE_WATER_EDGE_PIXELS = $requestedEdgePlan
$summary = [ordered]@{
	schemaVersion = 1
	lane = $Lane
	adapterUuid = $env:TERRAENGINE_WATER_VULKAN_UUID
	grade = 'Unverified'
	probes = [ordered]@{}
	missing = @()
}

function Read-NativeTrace([string]$Path) {
	foreach ($line in Get-Content -LiteralPath $Path) {
		# A live process may still be writing its final trace row.
		if ($line.StartsWith('WATER_NATIVE {', [StringComparison]::Ordinal) -and $line.EndsWith('}')) {
			ConvertFrom-Json -InputObject $line.Substring(13) -AsHashtable
		}
	}
}

function Read-QualifiedTrace([string]$Path) {
	$trace = @(Read-NativeTrace $Path)
	$devices = @($trace | Where-Object {$_.kind -ceq 'adapter-selected'})
	if (!$devices.Count -or @($devices | Where-Object {$_.deviceUuid -cne $summary.adapterUuid -or
		$_.adapter -cne $ExpectedAdapterName}).Count) {
		throw 'The owned native trace did not record the requested Vulkan device.'
	}
	return $trace
}

function Get-CompletedWaterView($Trace, $Frame) {
	# Only the native target ledger can qualify completion. A queued view or
	# completed output copy from a different view cannot settle this draw.
	@($Trace | Where-Object {
		$_.kind -ceq 'water-completed' -and $_.frame -eq $Frame.frame -and
		$_.renderer -eq $Frame.renderer -and $_.backend -eq $Frame.backend -and
		$_.view -eq $Frame.view -and $_.sourceTarget -eq $Frame.sourceTarget -and
		$_.waterTarget -eq $Frame.waterTarget -and $_.waterRevision -eq $Frame.waterRevision -and
		$_.waterEpoch -eq $Frame.waterEpoch -and $_.waterTick -eq $Frame.waterTick -and
		$_.triangles -eq $Frame.waterTriangles -and $_.samples -eq $Frame.samples -and
		$_.useEpoch -gt 0 -and $_.observedEpoch -ge $_.useEpoch
	})
}

function Invoke-WaterNormalExport([string]$Project) {
	$exportRoot = Join-Path $work 'export'
	$package = Join-Path $exportRoot 'Package'
	$exportEvidence = Join-Path $exportRoot 'Evidence'
	$profile = Join-Path $Project 'BuildProfiles/water-native.json'
	$row = @{path = 'export'; status = 'Unverified'; frames = @()}
	$summary.probes.export = $row
	# Use the same installed managed project and references used by the
	# ordinary graphics export fixtures. The launcher loads its real AOT DLL.
	$scripts = Join-Path $Project 'Assets/Scripts'
	$refs = Join-Path $Project 'Build/Assembly-CSharp/References'
	$null = [IO.Directory]::CreateDirectory($scripts)
	$null = [IO.Directory]::CreateDirectory($refs)
	Copy-Item -LiteralPath (Join-Path $install 'Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj') -Destination $Project
	Copy-Item -LiteralPath (Join-Path (Split-Path -Parent $source) 'WaterRendererProbeScript.cs') -Destination $scripts
	Copy-Item -LiteralPath (Join-Path $install 'Editor/Managed/TerraEngine.CSharp.dll') -Destination $refs
	Copy-Item -LiteralPath (Join-Path $install 'Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll') -Destination $refs
	$export = Start-WaterHost (Join-Path $install 'Editor/TerraEngine-Export.exe') @(
		'--project', $Project, '--profile', $profile, '--output', $package,
		'--evidence', $exportEvidence, '--run-id', [guid]::NewGuid().ToString('N')
	) (Join-Path $exportRoot 'Build')
	try {
		if (!$export.process.WaitForExit(300000)) { throw 'The normal Water export timed out.' }
	}
	finally { $row.exportProcess = Close-WaterHost $export }
	if ($row.exportProcess.exitCode -ne 0) { throw 'The normal Water export failed. See its Evidence directory.' }
	$result = Read-WaterProbeJson (Join-Path $exportEvidence 'export-result.json')
	$archive = [IO.Path]::GetFullPath($result.package.archivePath)
	if (!$result.success -or [IO.Path]::GetDirectoryName($archive) -ine $package -or
		!(Test-Path -LiteralPath $archive -PathType Leaf)) {
		throw 'The exporter did not publish an archive in its owned package directory.'
	}
	$launcher = [IO.Path]::ChangeExtension($archive, '.exe')
	$row.launcherSha256 = (Get-FileHash -LiteralPath $launcher -Algorithm SHA256).Hash
	$row.archiveSha256 = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash
	$runtimeDirectory = Join-Path $exportRoot 'Runtime'
	$framesDirectory = Join-Path $runtimeDirectory 'Frames'
	$null = [IO.Directory]::CreateDirectory($framesDirectory)
	$player = Start-WaterHost $launcher @() $runtimeDirectory @{TERRAENGINE_WATER_OUTPUT_ROOT = $framesDirectory}
	try {
		$clock = [Diagnostics.Stopwatch]::StartNew()
		$tracePath = Join-Path $runtimeDirectory 'stderr.log'
		do {
			$trace = @(Read-NativeTrace $tracePath)
			$coverage = @($trace | Where-Object {
				$_.kind -ceq 'view-admitted' -and $_.outputKind -eq 2 -and
				$_.waterRecorded -and $_.aaMode -eq 0 -and $_.upscalingMode -eq 0 -and
				$_.samples -eq 1 -and !$_.opaqueRateAttachment
			} | Select-Object -First 12)
			foreach ($view in $coverage) {
				$completed = @(Get-CompletedWaterView $trace $view)
				$present = @($trace | Where-Object {
					$_.kind -ceq 'runtime-present' -and $_.frame -eq $view.frame -and
					$_.renderer -eq $view.renderer -and $_.backend -eq $view.backend -and
					$_.presentationTarget -eq $view.presentationTarget -and $_.result -eq 0
				})
				if ($completed.Count -eq 1 -and $present.Count -eq 1 -and $present[0].frameSlot -eq $completed[0].frameSlot) {
					$readback = @($trace | Where-Object {
						$_.kind -ceq 'water-output-completed' -and $_.frame -eq $view.frame -and
						$_.deviceUuid -ceq $summary.adapterUuid -and
						$_.renderer -eq $view.renderer -and $_.backend -eq $view.backend -and
						$_.publicationIndex -eq $view.publicationIndex -and $_.settingsRevision -eq $view.settingsRevision -and
						$_.presentationTarget -eq $view.presentationTarget -and $_.frameSlot -eq $present[0].frameSlot -and
						$_.imageStage -ceq 'Composited' -and $_.readbackSerial -gt 0
					})
					if ($readback.Count -ne 1) { continue }
					$color = $readback[0]
					$artifact = Get-WaterProbeArtifact $framesDirectory $color.path
					if (!$artifact -or [long]$artifact.bytes -ne [long]$color.width * $color.height * 4L -or
						[long]$artifact.bytes -ne $color.bytes) { continue }
					$row.frames += @{view = $view; completed = $completed[0]; present = $present[0]; readback = $color; artifact = $artifact}
				}
			}
			if ($row.frames.Count) { break }
			Start-Sleep -Milliseconds 250
		} while (!$player.process.HasExited -and $clock.Elapsed.TotalSeconds -lt 35)
	}
	finally { $row.runtimeProcess = Close-WaterHost $player }
	$native = @(Read-QualifiedTrace (Join-Path $runtimeDirectory 'stderr.log'))
	$row.device = @($native | Where-Object kind -ceq 'adapter-selected')
	if ($row.frames.Count -and !$row.runtimeProcess.forced -and $row.runtimeProcess.exitCode -eq 0 -and
		!@($row.device | Where-Object validationEnabled).Count) {
		$row.status = 'CompletedAaOffNormalOutput'
	}
}

function Invoke-WaterCombinedEvidence {
	# Use a separate loopback port and require actual fragment and motion
	# observations from both normal hosts before closing the combined row.
	$row = @{status = 'Unverified'; path = 'combined'}
	$summary.probes.combined = $row
	try {
		& $shell -NoProfile -File (Join-Path $PSScriptRoot 'Invoke-WaterCombinedProbe.ps1') `
			-InstallRoot $install -OutputDirectory (Join-Path $work 'combined') `
			-AdapterUuid $summary.adapterUuid -Port ($Port + 2)
		$row.exitCode = $LASTEXITCODE
		$row.artifact = Get-WaterProbeArtifact $work 'combined/combined-rate-proof.json'
		if ($row.exitCode -ne 0 -or !$row.artifact) { return }
		$proof = Read-WaterProbeJson (Join-Path $work $row.artifact.path)
		foreach ($hostName in @('EditorGameView', 'ExportedRuntime')) {
			$matches = @($proof.lanes | Where-Object {
				$_.host -ceq $hostName -and $_.grade -ceq 'ObservedCoarseOpaqueAndFineWater' -and
				$_['validationErrors'] -eq 0 -and $_.ContainsKey('validationErrors') -and
				@($_.observations | Where-Object {
					$_['motion'] -and $_.motion.grade -ceq 'ObservedValidSampleZeroWaterMotion'
				}).Count -gt 0
			})
			if ($matches.Count -ne 1) { return }
		}
		$row.status = 'ObservedBothNormalHosts'
	}
	catch { $row.failure = $_.Exception.Message }
}

function Invoke-WaterRetirementEvidence {
	# The native fixture proves each hold separately on the requested Vulkan
	# adapter. Closing an owned host is required even when that proof fails.
	$row = @{status = 'Unverified'; path = 'retirement'}
	$summary.probes.retirement = $row
	$directory = Join-Path $work $row.path
	$resultPath = Join-Path $directory 'retirement.json'
	try {
		$executable = Join-Path $install 'Tests/Tools/Water/WaterRetirementFixture.exe'
		$probe = Start-WaterHost $executable @(
			'--install-root', $install, '--output', $resultPath,
			'--run-nonce', [guid]::NewGuid().ToString('N'), '--adapter-uuid', $summary.adapterUuid
		) (Join-Path $directory 'process')
		try { $row.timedOut = !$probe.process.WaitForExit(120000) }
		finally { $row.process = Close-WaterHost $probe }
		$row.artifact = Get-WaterProbeArtifact $work 'retirement/retirement.json'
		if (!$row.artifact) { return }
		$proof = Read-WaterProbeJson $resultPath
		if ($proof.status -ceq 'Failed') { $row.failure = $proof.reason }
		if ($row.timedOut -or $row.process.forced -or $row.process.exitCode -ne 0 -or
			$proof.status -cne 'Passed' -or !$proof.nativeExecuted -or
			$proof.adapter.deviceUuid -cne $summary.adapterUuid -or
			$proof.validationErrors -ne 0 -or $proof.backendErrors -ne 0 -or
			$proof.orders.Count -ne 2) { return }
		foreach ($order in @('editor-first', 'readback-first')) {
			if (@($proof.orders | Where-Object {$_.order -ceq $order -and $_.status -ceq 'Passed'}).Count -ne 1) {
				return
			}
		}
		$row.status = 'ObservedBothReleaseOrders'
	}
	catch { $row.failure = $_.Exception.Message }
}

try {
	if ($Lane -in @('Foundation', 'Commissioning')) {
		$path = Join-Path $work 'commissioning'
		& $shell -NoProfile -File (Join-Path $PSScriptRoot 'Invoke-WaterCommissioningSmoke.ps1') `
			-InstallRoot $install -SourceProjectRoot $source -OutputDirectory $path -Port $Port `
			-ExpectedAdapterName $ExpectedAdapterName -AdapterUuid $summary.adapterUuid -VulkanValidation -Execute
		$summary.probes.commissioning = @{exitCode = $LASTEXITCODE; path = 'commissioning'}
		if ($LASTEXITCODE -eq 0) {
			$evidence = Read-WaterProbeJson (Join-Path $path 'commissioning-summary.json')
			$trace = @(Read-QualifiedTrace (Join-Path $path 'editor.stderr.log'))
			foreach ($capture in $evidence.captures) {
				$view = @($trace | Where-Object {
					$_.kind -ceq 'view-admitted' -and $_.outputKind -eq 1 -and
					$_.frame -eq $capture.capture.frameId -and
					$_.renderer -eq $capture.capture.backendTarget.rendererSessionGeneration -and
					$_.presentationTarget -eq $capture.capture.backendTarget.targetGeneration
				})
				if ($view.Count -ne 1) { continue }
				$summary.probes.commissioning[$capture.id] = @{
					admitted = $view[0]
					completedWater = @(Get-CompletedWaterView $trace $view[0])
				}
			}
			$scene = $summary.probes.commissioning
			$dryPixels = @($evidence.comparisons | Where-Object {
				$_.before -ceq 'no-water' -and $_.after -ceq 'disabled' -and
				$_.metric.status -ceq 'Measured' -and $_.metric.changedPixelCount -eq 0
			})
			$dryViews = @('disabled', 'no-water' | ForEach-Object { $scene[$_] } | Where-Object { $null -ne $_ })
			$scene.dryControl = 'Unverified'
			if ($dryViews.Count -eq 2 -and $dryPixels.Count -eq 1 -and !@($dryViews | Where-Object {
				$_.admitted.waterDemand -or $_.admitted.waterRecorded -or $_.admitted.waterTarget -ne 0 -or
				$_.completedWater.Count -ne 0
			}).Count) {
				$scene.dryControl = 'IdenticalNativeRgbAndZeroWaterWork'
			}
			$scene.retirementTrace = @($trace | Where-Object kind -ceq 'water-retirement')
		}
	}
	if ($Lane -in @('Foundation', 'ScenePicking')) {
		& $shell -NoProfile -File (Join-Path $PSScriptRoot 'Invoke-WaterNativePicking.ps1') `
			-InstallRoot $install -SourceProjectRoot $source -OutputDirectory (Join-Path $work 'picking') `
			-Port ($Port + 1) -VulkanValidation -Execute
		$summary.probes.picking = @{exitCode = $LASTEXITCODE; path = 'picking'}
		if ($LASTEXITCODE -eq 0) {
			$null = Read-QualifiedTrace (Join-Path $work 'picking/editor.stderr.log')
			$picking = Read-WaterProbeJson (Join-Path $work 'picking/summary.json')
			$summary.probes.picking.edgeSampleZero = $picking.edgeSampleZero.status
		$summary.probes.picking.edgeColorDepth = $picking.edgeColorDepth.status
			$summary.probes.picking.exactWinners = @($picking.results | Where-Object {
				$_.status -ceq 'ObservedExpectedWinner'
			}).Count
		}
	}
	if ($Lane -ceq 'Foundation') {
		if ($summary.probes.commissioning.exitCode -eq 0) {
			try { Invoke-WaterNormalExport (Join-Path $work 'commissioning/project') }
			catch { $summary.probes.export.failure = $_.Exception.Message }
		}
		Invoke-WaterCombinedEvidence
		Invoke-WaterRetirementEvidence
		if ($summary.probes.combined.status -cne 'ObservedBothNormalHosts') {
			$summary.missing += 'Combined 4x MSAA, temporal and eligible/sensitive VRS witnesses'
		}
		if ($summary.probes.retirement.status -cne 'ObservedBothReleaseOrders') {
			$summary.missing += 'Independent editor and readback retirement holds'
		}
		if (!$summary.probes.commissioning.ContainsKey('dryControl') -or
			$summary.probes.commissioning.dryControl -cne 'IdenticalNativeRgbAndZeroWaterWork') {
			$summary.missing += 'Identical dry RGB with no Water work'
		}
		if (!$summary.probes.Contains('export') -or $summary.probes.export.status -cne 'CompletedAaOffNormalOutput') {
			$summary.missing += 'Completed native normal-export image readback with AA Off'
		}
	}
	if ($Lane -in @('Foundation', 'ScenePicking') -and
		(!$summary.probes.picking.ContainsKey('edgeSampleZero') -or
		$summary.probes.picking.edgeSampleZero -cne 'ObservedMixedWaterAndMeshSampleZero')) {
		$summary.missing += 'Exact mixed-coverage sample-zero picking observation'
	}
	if ($Lane -in @('Foundation', 'ScenePicking') -and
		(!$summary.probes.picking.ContainsKey('edgeColorDepth') -or
		$summary.probes.picking.edgeColorDepth -cne 'ObservedMixedWaterAndMeshColorDepthResolve')) {
		$summary.missing += 'Native mixed-coverage HDR average and depth sample-zero comparisons'
	}
	if ($Lane -in @('Foundation', 'ScenePicking') -and
		(!$summary.probes.picking.ContainsKey('exactWinners') -or $summary.probes.picking.exactWinners -ne 5)) {
		$summary.missing += 'Five exact Water, foreground mesh and cutout picking winners'
	}
	if ($Lane -ceq 'Foundation' -and !$summary.missing.Count) {
		$summary.grade = 'Passed'
	}
}
finally {
	$env:TERRAENGINE_WATER_VULKAN_UUID = $previousUuid
	$env:TERRAENGINE_WATER_EDGE_PIXELS = $previousEdgePlan
	Write-WaterProbeJson (Join-Path $work 'summary.json') $summary
}
Write-Output (Join-Path $work 'summary.json')
