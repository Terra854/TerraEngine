#requires -Version 7.4
<#
Run the original perspective Water probe through installed Game View and its
ordinary packaged launcher. This workflow owns both processes and their data.
#>
[CmdletBinding()]
param(
	[Parameter(Mandatory)][string]$InstallRoot,
	[Parameter(Mandatory)][string]$OutputDirectory,
	[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,
	[ValidateRange(1024,65535)][int]$Port = 43230
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (!$IsWindows -or $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -cne '1') {
	throw 'Run against the Windows Testing install with TERRAENGINE_WATER_NATIVE_ACCEPTANCE=1.'
}
if (Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue) {
	throw 'The combined probe requires a free loopback listener.'
}
Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterProbeHosts.psm1') -Force
. (Join-Path $PSScriptRoot 'Initialize-WaterFineScope.ps1')

$install = (Resolve-Path -LiteralPath $InstallRoot).Path
$work = [IO.Path]::GetFullPath($OutputDirectory)
Assert-WaterProbeNoReparseAncestor $work
$recipePath = & (Join-Path $PSScriptRoot 'Prepare-WaterCombinedProbe.ps1') -InstallRoot $install -OutputDirectory $work
$recipe = Read-WaterProbeJson $recipePath
$summary = @{schemaVersion = 1; grade = 'Unverified'; adapterUuid = $AdapterUuid.ToLowerInvariant()}

foreach ($lane in $recipe.lanes) {
	$environment = $lane.environment
	$root = $environment.TERRAENGINE_WATER_COMBINED_ROOT
	$environment.TERRAENGINE_WATER_NATIVE_ACCEPTANCE = '1'
	$environment.TERRAENGINE_WATER_VULKAN_UUID = $summary.adapterUuid
	$environment.TERRAENGINE_WATER_OUTPUT_ROOT = Join-Path $root 'Frames'
	$environment.TERRAENGINE_WATER_COARSE_OBJECT_ID = 'bc000000000000000000000000000004'
	$environment.TERRAENGINE_WATER_FINE_SCOPE_SHA256 = Initialize-WaterFineScope $recipe $lane $root
	$null = [IO.Directory]::CreateDirectory($environment.TERRAENGINE_WATER_OUTPUT_ROOT)
}

function Invoke-ProbeTool([string]$Operation, [hashtable]$Arguments = @{}) {
	$request = @{
		jsonrpc = '2.0'
		id = [guid]::NewGuid().ToString('N')
		method = 'tools/call'
		params = @{name = $Operation; arguments = $Arguments}
	}
	$reply = Invoke-RestMethod -Uri "http://127.0.0.1:$Port/mcp" -Method Post -ContentType 'application/json' `
		-Body ($request | ConvertTo-Json -Depth 20 -Compress) -TimeoutSec 15
	$text = @($reply.result.content | Where-Object type -ceq 'text')
	if ($text.Count -ne 1) { throw "Missing unique result for $Operation." }
	$envelope = $text[0].text | ConvertFrom-Json -AsHashtable
	if (!$envelope.ok) { throw "MCP operation failed for $Operation. $($envelope.message)" }
	return $envelope.data
}

function Wait-ProbeEditor([Diagnostics.Process]$Process, [string]$Stage, [scriptblock]$Check) {
	$deadline = [DateTime]::UtcNow.AddSeconds(110)
	$last = ''
	do {
		if ($Process.HasExited) { throw "Owned editor exited during $Stage." }
		try {
			$ready = & $Check
			if ($ready) { return $ready }
		}
		catch { $last = $_.Exception.Message }
		Start-Sleep -Milliseconds 200
	} while ([DateTime]::UtcNow -lt $deadline)
	throw "Timed out waiting for $Stage. $last"
}

$checkpoint = Join-Path $PSScriptRoot 'Watch-WaterCombinedCheckpoint.ps1'
try {
	$lane = @($recipe.lanes | Where-Object hostType -ceq 'EditorGameView')[0]
	$root = $lane.environment.TERRAENGINE_WATER_COMBINED_ROOT
	$prefs = Join-Path $root 'editor-preferences.json'
	Write-WaterProbeJson $prefs @{
		recentProjects = @(); autoBuildScripts = $true; editorMcpEnabled = $true
		editorMcpWriteModeDefault = 'writes_enabled'; editorMcpListenPort = $Port
		rendererDiagnosticsPreferencesInitialized = $true; vulkanValidationLayers = $true
	}
	$lane.environment.TERRAENGINE_EDITOR_PREFS_SESSION_PATH = $prefs
	$editor = Start-WaterHost $recipe.editor.executable $recipe.editor.arguments $root $lane.environment
	try {
		$null = Wait-ProbeEditor $editor.process 'owned project listener' {
			$listen = @(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)
			if ($listen.Count -ne 1 -or $listen[0].OwningProcess -ne $editor.process.Id) { return }
			$state = Invoke-ProbeTool 'project.state'
			if ($state.projectRoot -ieq $recipe.project -and !$state.assetImportsActive) { $state }
		}
		foreach ($asset in Get-ChildItem -LiteralPath (Join-Path $recipe.project 'Assets') -File |
			Where-Object Extension -in '.obj','.tmat') {
			$null = Invoke-ProbeTool 'asset.import' @{path = 'Assets/' + $asset.Name; force = $false}
		}
		$null = Wait-ProbeEditor $editor.process 'native imported assets' {
			$state = Invoke-ProbeTool 'project.state'
			$meshes = @(Get-ChildItem (Join-Path $recipe.project 'Build/Assets') -Filter '*.temf' -File -ErrorAction SilentlyContinue)
			if ($meshes.Count -eq 4 -and !$state.assetImportsActive) { $state }
		}
		$null = Invoke-ProbeTool 'scene.open' @{path = 'Assets/Scenes/WaterCombined.tescene'}
		$null = Wait-ProbeEditor $editor.process 'compiled project scripts' {
			$scripting = Invoke-ProbeTool 'script.status'
			if ($scripting.loadedOutput.published -and $scripting.loadedOutput.identity) { $scripting }
		}
		$null = Invoke-ProbeTool 'play.enter' @{expectedState = 'stopped'}
		$summary.editorCheckpoint = & $checkpoint -Lane $root -RunNonce $recipe.runNonce -HostType EditorGameView
		$null = Invoke-ProbeTool 'play.exit'
	}
	finally { $summary.editorProcess = Close-WaterHost $editor }
	if ($summary.editorProcess.forced -or $summary.editorProcess.exitCode -ne 0) { throw 'The owned editor did not close normally.' }

	$export = Start-WaterHost $recipe.export.executable $recipe.export.arguments (Join-Path $work 'ExportProcess')
	try { if (!$export.process.WaitForExit(300000)) { throw 'The combined Water export timed out.' } }
	finally { $summary.exportProcess = Close-WaterHost $export }
	if ($summary.exportProcess.exitCode -ne 0) { throw 'The ordinary export failed.' }
	$result = Read-WaterProbeJson (Join-Path $work 'Export/export-result.json')
	$archive = [IO.Path]::GetFullPath($result.package.archivePath)
	if (!$result.success -or [IO.Path]::GetDirectoryName($archive) -ine (Join-Path $work 'Package')) {
		throw 'The combined export did not publish its owned package.'
	}
	$launcher = [IO.Path]::ChangeExtension($archive, '.exe')
	$summary.archiveSha256 = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash
	$summary.launcherSha256 = (Get-FileHash -LiteralPath $launcher -Algorithm SHA256).Hash
	$lane = @($recipe.lanes | Where-Object hostType -ceq 'ExportedRuntime')[0]
	$root = $lane.environment.TERRAENGINE_WATER_COMBINED_ROOT
	$player = Start-WaterHost $launcher @() $root $lane.environment
	try { $summary.runtimeCheckpoint = & $checkpoint -Lane $root -RunNonce $recipe.runNonce -HostType ExportedRuntime }
	finally { $summary.runtimeProcess = Close-WaterHost $player }
	if ($summary.runtimeProcess.forced -or $summary.runtimeProcess.exitCode -ne 0) { throw 'The owned game did not close normally.' }

	$analysis = Join-Path $PSScriptRoot 'Test-WaterCombinedRateEvidence.py'
	if (Get-Command python -ErrorAction SilentlyContinue) {
		& python $analysis $work $summary.adapterUuid
		if ($LASTEXITCODE -ne 0) { throw 'The recorded Vulkan evidence could not be inspected.' }
		$summary.rates = Read-WaterProbeJson (Join-Path $work 'combined-rate-proof.json')
	}
}
finally { Write-WaterProbeJson (Join-Path $work 'combined-probe-summary.json') $summary }
