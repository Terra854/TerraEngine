#requires -Version 7.4
<#
Run the original paired dynamic dive scenes through an installed exporter.
The scratch copy adds the existing Interaction camera but retains both actual
physics actors, their collision floor, and Water authoring without edits.
#>
[CmdletBinding()]
param(
	[Parameter(Mandatory)][string]$InstallRoot,
	[Parameter(Mandatory)][string]$OutputDirectory,
	[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,
	[ValidateRange(1024,65535)][int]$Port = 43870,
	[ValidateRange(6,45)][int]$CaptureSeconds = 12,
	[ValidateSet('dive-force-release-slow','dive-force-release-fast','drift-river')]
	[string[]]$Case = @('dive-force-release-slow','dive-force-release-fast')
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (!$IsWindows -or $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -cne '1') {
	throw 'Use an installed Windows Testing tree and explicitly opt in to native Water acceptance.'
}
Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterProbeHosts.psm1') -Force
$poolModule = Import-Module (Join-Path $PSScriptRoot 'WaterPoolReplay.psm1') -Force -PassThru
$install = (Resolve-Path -LiteralPath $InstallRoot).Path
$fixtures = (Resolve-Path -LiteralPath (Join-Path $install 'Tests/Fixtures/Water/Interaction')).Path
$output = [IO.Path]::GetFullPath($OutputDirectory)
Assert-WaterProbeNoReparseAncestor $output
if (Test-Path -LiteralPath $output) { throw 'Dynamic replay needs a fresh output directory.' }
$installPrefix = $install.TrimEnd('\','/') + [IO.Path]::DirectorySeparatorChar
if ($output.StartsWith($installPrefix,[StringComparison]::OrdinalIgnoreCase)) { throw 'Output cannot be inside the installed input tree.' }
$null = [IO.Directory]::CreateDirectory($output)
$inventory = Read-WaterProbeJson (Join-Path $fixtures 'source-files.json')
foreach ($entry in $inventory.files | Where-Object { $_.path.StartsWith('project/',[StringComparison]::Ordinal) }) {
	$pin = Get-WaterProbeArtifact $fixtures $entry.path
	if (!$pin -or $pin.sha256 -cne $entry.sha256) { throw ('Original Interaction asset differs at ' + $entry.path) }
}
$installed = @('Editor/TerraEngine-Editor.exe','Editor/TerraEngine-Export.exe','Editor/TerraEngine.dll' | ForEach-Object { Get-WaterProbeArtifact $install $_ })
if ($installed.Count -ne 3) { throw 'Editor or export tools are missing from the Testing installation.' }
$result = [ordered]@{adapterUuid=$AdapterUuid; runs=@()}
foreach ($caseId in $Case) {
	$root = Join-Path $output $caseId
	$null = [IO.Directory]::CreateDirectory($root)
	$project = Join-Path $root 'project'
	Copy-Item -LiteralPath (Join-Path $fixtures 'project') -Destination $project -Recurse
	$sourceRelative = "Assets/Scenes/$caseId.tescene"
	$scene = Read-WaterProbeJson (Join-Path $project $sourceRelative)
	$originalCamera = Read-WaterProbeJson (Join-Path $project 'Assets/Scenes/InteractionPool.tescene')
	$camera = @($originalCamera.objects | Where-Object { $_.components.Contains('CameraComponent') })
	if ($camera.Count -ne 1) { throw 'Expected exactly one authored Interaction camera.' }
	$scene.objects += $camera
	$sceneRelative = "Assets/Scenes/$caseId-View.tescene"
	Write-WaterProbeJson (Join-Path $project $sceneRelative) $scene
	$gamePath = Join-Path $project 'game.json'
	$game = Read-WaterProbeJson $gamePath
	$game.startupScene = $sceneRelative.Substring(7)
	$game.gameId = 'water-dynamic-replay-' + [guid]::NewGuid().ToString('N')
	Write-WaterProbeJson $gamePath $game
	$profilePath = Join-Path $project 'BuildProfiles/pool-validation.json'
	$profile = Read-WaterProbeJson $profilePath
	$profile.startupScene = $game.startupScene
	$profile.includedScenes = @($game.startupScene)
	$profile.enableManagedCompilation = $true
	Write-WaterProbeJson $profilePath $profile
	$water = @($scene.objects | Where-Object { $_.components.Contains('WaterBodyComponent') })
	if ($water.Count -ne 1) { throw 'The selected dive must retain its one authored Water body.' }
	$plan = @{install=$install; root=$root; project=$project; installed=$installed; adapterUuid=$AdapterUuid;
		selected=@{scene=$sceneRelative;waterObjectId=$water[0].uuid}; expectedComponent=$water[0].components.WaterBodyComponent}
	$row = [ordered]@{case=$caseId; source=(Get-WaterProbeArtifact $project $sourceRelative); scene=(Get-WaterProbeArtifact $project $sceneRelative);
		import=$null; export=$null; runtime=$null; failure=$null}
	$result.runs += ,$row
	try {
		$editor = & $poolModule { param($p,$port) Invoke-WaterPoolEditorSetup -Plan $p -Port $port } $plan $Port
		$row.import = & $poolModule { param($s) Close-WaterPoolEditor $s } $editor
		if ($row.import.forced -or $row.import.exitCode -ne 0) { throw 'Owned import editor did not exit cleanly.' }
		# The stock player loads a NativeAOT assembly at startup, even when no
		# scene entity has callbacks. Reuse the existing empty probe assembly.
		$scripts = Join-Path $project 'Assets/Scripts'
		$references = Join-Path $project 'Build/Assembly-CSharp/References'
		$null = [IO.Directory]::CreateDirectory($scripts)
		$null = [IO.Directory]::CreateDirectory($references)
		Copy-Item -LiteralPath (Join-Path $install 'Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj') -Destination $project
		Copy-Item -LiteralPath (Join-Path $install 'Tests/Fixtures/Water/EarlyRendererProbe/WaterRendererProbeScript.cs') -Destination $scripts
		foreach ($relative in 'Editor/Managed/TerraEngine.CSharp.dll','Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll') {
			Copy-Item -LiteralPath (Join-Path $install $relative) -Destination $references
		}
		$package = Join-Path $root 'Package'
		$evidence = Join-Path $root 'Export'
		$exporter = Start-WaterHost (Join-Path $install 'Editor/TerraEngine-Export.exe') `
			@('--project',$project,'--profile',$profilePath,'--output',$package,'--evidence',$evidence,'--run-id',$game.gameId) `
			(Join-Path $root 'ExportProcess')
		try { $ended = $exporter.process.WaitForExit(180000) }
		finally { $row.export = Close-WaterHost $exporter }
		if (!$ended -or $row.export.forced -or $row.export.exitCode -ne 0) { throw 'Owned headless export failed.' }
		$export = Read-WaterProbeJson (Join-Path $evidence 'export-result.json')
		$archive = [IO.Path]::GetFullPath([string]$export.package.archivePath)
		$launcher = [IO.Path]::ChangeExtension($archive,'.exe')
		if (!$export.success -or [IO.Path]::GetDirectoryName($launcher) -ine $package -or !(Test-Path -LiteralPath $launcher -PathType Leaf)) {
			throw 'Export did not publish a launcher inside the owned package.'
		}
		$lane = Join-Path $root 'Runtime'
		$environment = & $poolModule { param($p,$root) Get-WaterPoolEnvironment $p $root } $plan $lane
		$owned = Start-WaterHost $launcher @() $lane $environment
		try {
			$row.runtimeProcessId = $owned.process.Id
			# Wall time only bounds collection. Observed Water/physics ticks and
			# queue fences are graded separately from this time budget.
			$null = $owned.process.WaitForExit($CaptureSeconds*1000)
		} finally { $row.runtime = Close-WaterHost $owned }
		if ($row.runtime.forced -or $row.runtime.exitCode -ne 0) { throw 'Owned exported runtime did not exit cleanly.' }
	} catch { $row.failure = $_.Exception.Message }
	Write-WaterProbeJson (Join-Path $output 'dynamic-replay.json') $result
}
Write-Output (Join-Path $output 'dynamic-replay.json')
