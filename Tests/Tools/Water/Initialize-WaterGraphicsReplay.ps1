#requires -Version 7.4
<#
Prepare a separate original Graphics copy; this script never starts a host.
Parent usage: ./Initialize-WaterGraphicsReplay.ps1 -InstallRoot <Testing-install>
  -FixtureRoot <install>/Tests/Fixtures/Water/Graphics -OutputDirectory <fresh-root>
  -HostType EditorGameView   # or ExportedRuntime, same prepared scene recipe
Normal import/compile/export and the native advance collector remain explicit
parent work. Each step is held until an independently authenticated advance.
#>
[CmdletBinding()]
param(
	[Parameter(Mandatory)][string]$InstallRoot,
	[Parameter(Mandatory)][string]$FixtureRoot,
	[Parameter(Mandatory)][string]$OutputDirectory,
	[Parameter(Mandatory)][ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType,
	[string]$InputPath='')
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1') -Force
function Need($ok,$why){if(!$ok){throw $why}}
$install=(Resolve-Path -LiteralPath $InstallRoot).Path
$fixture=(Resolve-Path -LiteralPath $FixtureRoot).Path
$output=[IO.Path]::GetFullPath($OutputDirectory)
foreach($path in @($install,$fixture,$output)){Assert-WaterProbeNoReparseAncestor $path}
Need (!(Test-Path -LiteralPath $output)) 'Replay output must be fresh'
foreach($source in @($install,$fixture)){
	Need (!$output.StartsWith($source.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase) -and !$source.StartsWith($output.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase) -and $source -ine $output) 'Output/install/fixture must be disjoint'
}
$inventory=Read-WaterProbeJson (Join-Path $fixture 'source-files.json')
foreach($pin in $inventory.files){
	$a=Get-WaterProbeArtifact $fixture $pin.path
	Need ($a -and $a.sha256 -ceq $pin.sha256 -and $a.bytes -ceq [string]$pin.bytes) ('Original authored pin differs '+$pin.path)
}
if(!$InputPath){$InputPath=Join-Path $fixture 'water-graphics-replay-input.json'}
$replayInput=Read-WaterProbeJson (Resolve-Path -LiteralPath $InputPath).Path
Need ($replayInput.schemaVersion -eq 1 -and $replayInput.fixtureId -ceq 'water-graphics-replay-input-v1' -and $replayInput.steps.Count -ge 2 -and $replayInput.steps.Count -le 128) 'Wrong bounded replay input'
$ids=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
foreach($step in $replayInput.steps){
	Need ($step.id -cmatch '^[A-Za-z0-9-]{1,64}$' -and $ids.Add($step.id) -and $step.cameraOffsetMetres.Count -eq 3) 'Unsafe/duplicate replay step'
	foreach($v in $step.cameraOffsetMetres){Need ($v -isnot [string] -and $v -isnot [bool] -and [double]::IsFinite([double]$v) -and [math]::Abs([double]$v) -le 32) 'Invalid bounded camera offset'}
}
Need ($replayInput.samplePointMetres.Count -eq 3) 'Three sample coordinates required'
foreach($v in $replayInput.samplePointMetres){Need ($v -isnot [string] -and $v -isnot [bool] -and [double]::IsFinite([double]$v)) 'Nonfinite sample coordinate'}
$script=Join-Path $fixture 'WaterGraphicsReplayFixture.cs'
Need (Test-Path -LiteralPath $script) 'Installed opt-in replay source absent'
$null=[IO.Directory]::CreateDirectory($output)
$project=Join-Path $output 'project';Copy-Item -LiteralPath (Join-Path $fixture 'Project') -Destination $project -Recurse
$template=Read-WaterProbeJson (Join-Path $install 'Tests/Tools/Correctness/Fixtures/ManagedExportProject/Assets/Scenes/Startup.tescene')
$controller=$template.objects[1];$controller.uuid='e9500000000000000000000000000001';$controller.name='WaterGraphicsReplayController'
$binding=@($controller.components.Script.BindingsJson|ConvertFrom-Json -AsHashtable)
Need ($binding.Count -eq 1) 'Installed normal script binding template changed'
$binding[0].className='WaterGraphicsReplayFixture';$binding[0].bindingId='e9500000000000000000000000000002'
$controller.components.Script.BindingsJson=ConvertTo-Json -InputObject $binding -Depth 30 -Compress
$scene=Read-WaterProbeJson (Join-Path $project 'Assets/Scenes/GraphicsWet.tescene')
Need (@($scene.objects|Where-Object name -CEQ $replayInput.cameraName).Count -eq 1) 'Replay camera does not uniquely resolve in original scene'
$scene.objects+=,$controller;$scene.name='Original Water Graphics Camera Replay'
$scenePath=Join-Path $project 'Assets/Scenes/WaterGraphicsReplay.tescene';Write-WaterProbeJson $scenePath $scene
$game=Read-WaterProbeJson (Join-Path $project 'game.json');$game.startupScene='Scenes/WaterGraphicsReplay.tescene';Write-WaterProbeJson (Join-Path $project 'game.json') $game
$profile=Read-WaterProbeJson (Join-Path $project 'BuildProfiles/graphics-native.json')
$profile.id='water-graphics-replay';$profile.name=$profile.id;$profile.startupScene=$game.startupScene;$profile.enableManagedCompilation=$true;$profile.enableVulkanValidationLayers=$true;$profile.enableRenderDebugDiagnostics=$true
Write-WaterProbeJson (Join-Path $project 'BuildProfiles/water-graphics-replay.json') $profile
$scripts=Join-Path $project 'Assets/Scripts';$null=[IO.Directory]::CreateDirectory($scripts);Copy-Item -LiteralPath $script -Destination $scripts
$refs=Join-Path $project 'Build/Assembly-CSharp/References';$null=[IO.Directory]::CreateDirectory($refs)
Copy-Item (Join-Path $install 'Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj') $project
foreach($relative in @('Editor/Managed/TerraEngine.CSharp.dll','Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll')){Copy-Item (Join-Path $install $relative) $refs}
$lane=Join-Path $output $HostType;$null=[IO.Directory]::CreateDirectory($lane)
Write-WaterProbeJson (Join-Path $lane 'water-graphics-replay-input.json') $replayInput
$pins=@(Get-ChildItem $project -Recurse -File|ForEach-Object {Get-WaterProbeArtifact $project ([IO.Path]::GetRelativePath($project,$_.FullName).Replace('\','/'))})
$nonce=[guid]::NewGuid().ToString('N')
$plan=@{schemaVersion=1;fixtureId='water-graphics-replay-plan-v1';status='PreparedOnly';acceptanceGrade='Unverified';project=$project;scene=$scenePath;profile=(Join-Path $project 'BuildProfiles/water-graphics-replay.json');hostType=$HostType;runNonce=$nonce;lane=$lane;projectFiles=$pins;fixtureInventory=(Get-WaterProbeArtifact $fixture 'source-files.json');environment=@{TERRAENGINE_WATER_GRAPHICS_REPLAY_ROOT=$lane;TERRAENGINE_WATER_GRAPHICS_REPLAY_RUN_NONCE=$nonce;TERRAENGINE_WATER_GRAPHICS_REPLAY_HOST_TYPE=$HostType};advancePolicy='Exact runNonce/bootId/stepIndex create-once advance after independent native observation';nativeConsumption='Unverified';transientEvent='Unverified; camera motion never substitutes for a Water event'}
Write-WaterProbeJson (Join-Path $output 'replay-plan.json') $plan
$plan
