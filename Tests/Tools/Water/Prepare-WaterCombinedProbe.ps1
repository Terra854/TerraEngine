#requires -Version 7.4
<# CPU-only source preparation. Use the resulting source with the installed normal editor and export entry points.
Use an installed Testing tree for exact current managed references and templates. #>
[CmdletBinding()]
param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$OutputDirectory)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$install=[IO.Path]::GetFullPath($InstallRoot);$output=[IO.Path]::GetFullPath($OutputDirectory)
$fixture=(Resolve-Path (Join-Path $PSScriptRoot '../../Fixtures/Water/EarlyRendererProbe')).Path
if(Test-Path -LiteralPath $output){throw 'Output must be fresh'}
foreach($root in @($install,$PSScriptRoot,$fixture)){
	$prefix=$root.TrimEnd('/','\')+[IO.Path]::DirectorySeparatorChar
	if($output -ieq $root -or $output.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)){throw 'Output must be disjoint from install and fixture source'}
}
$template=Join-Path $install 'Tests/Tools/Correctness/Fixtures/ManagedExportProject/Assets/Scenes/Startup.tescene'
$references=@{ 'Editor/Managed/TerraEngine.CSharp.dll'='TerraEngine.CSharp.dll';'Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll'='TerraEngine.Export.Generator.dll' }
foreach($file in @($template,(Join-Path $install 'Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj'))+@($references.Keys|ForEach-Object {Join-Path $install $_})){if(!(Test-Path -LiteralPath $file -PathType Leaf)){throw "Missing installed prerequisite $file"}}
$null=[IO.Directory]::CreateDirectory($output)
$project=Join-Path $output 'WaterCombinedProject'
Copy-Item -LiteralPath (Join-Path $fixture 'Project') -Destination $project -Recurse
function WriteJson($path,$value){[IO.File]::WriteAllText($path,($value|ConvertTo-Json -Depth 100)+"`n",[Text.UTF8Encoding]::new($false))}
$scene=Get-Content (Join-Path $project 'Assets/Scenes/EarlyWater.tescene') -Raw|ConvertFrom-Json -AsHashtable
$canonical=Get-Content -LiteralPath $template -Raw|ConvertFrom-Json -AsHashtable
$controller=$canonical.objects[1];$controller.uuid='b9000000000000000000000000000001';$controller.name='WaterCombinedRouteFixture'
$bindings=@($controller.components.Script.BindingsJson|ConvertFrom-Json -AsHashtable)
if($bindings.Count -ne 1){throw 'Installed controller binding is ambiguous'}
$bindings[0].className='WaterCombinedRouteFixture';$bindings[0].bindingId='b9000000000000000000000000000002'
$controller.components.Script.BindingsJson=ConvertTo-Json -InputObject $bindings -Depth 30 -Compress
$scene.objects+=,$controller;$scene.name='Original Water Combined Camera Route'
$scenePath=Join-Path $project 'Assets/Scenes/WaterCombined.tescene';WriteJson $scenePath $scene
$game=Get-Content (Join-Path $project 'game.json') -Raw|ConvertFrom-Json -AsHashtable
$nonce=[guid]::NewGuid().ToString('N');$game.gameId='water-combined-'+$nonce;$game.startupScene='Scenes/WaterCombined.tescene';WriteJson (Join-Path $project 'game.json') $game
$profile=Get-Content (Join-Path $project 'BuildProfiles/water-validation.json') -Raw|ConvertFrom-Json -AsHashtable
$profile.id='water-combined';$profile.name='water-combined';$profile.enableManagedCompilation=$true;$profile.startupScene=$game.startupScene;$profile.outputDirectory='Builds/water-combined'
$profile.includedScenes=@();WriteJson (Join-Path $project 'BuildProfiles/water-combined.json') $profile
$null=[IO.Directory]::CreateDirectory((Join-Path $project 'Assets/Scripts'))
$refs=Join-Path $project 'Build/Assembly-CSharp/References';$null=[IO.Directory]::CreateDirectory($refs)
Copy-Item -LiteralPath (Join-Path $fixture 'WaterCombinedRouteFixture.cs') -Destination (Join-Path $project 'Assets/Scripts')
Copy-Item -LiteralPath (Join-Path $install 'Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj') -Destination $project
foreach($key in $references.Keys){Copy-Item -LiteralPath (Join-Path $install $key) -Destination (Join-Path $refs $references[$key])}
$lanes=@()
foreach($hostType in @('EditorGameView','ExportedRuntime')){
	$lane=Join-Path $output $hostType;$null=[IO.Directory]::CreateDirectory($lane)
	$environment=@{TERRAENGINE_WATER_COMBINED_ROOT=$lane;TERRAENGINE_WATER_COMBINED_RUN_NONCE=$nonce;TERRAENGINE_WATER_COMBINED_HOST_TYPE=$hostType;TERRAENGINE_SUPPRESS_PROJECT_RECENTS='1';TERRAENGINE_GRAPHICS_FIXTURE_DATA_ROOT=(Join-Path $lane 'SaveData')}
	$lanes+=@{hostType=$hostType;environment=$environment;acceptanceGrade='Unverified'}
}
$recipe=@{schemaVersion=1;fixtureId='water-combined-route-v1';status='Prepared';acceptanceGrade='Unverified';runNonce=$nonce;project=$project;scene=$scenePath;sceneSha256=(Get-FileHash $scenePath -Algorithm SHA256).Hash.ToLowerInvariant();profile=(Join-Path $project 'BuildProfiles/water-combined.json');lanes=$lanes;editor=@{executable=(Join-Path $install 'Editor/TerraEngine-Editor.exe');arguments=@('--project',$project)};export=@{executable=(Join-Path $install 'Editor/TerraEngine-Export.exe');arguments=@('--project',$project,'--profile',(Join-Path $project 'BuildProfiles/water-combined.json'),'--output',(Join-Path $output 'Package'),'--evidence',(Join-Path $output 'Export'),'--run-id',$nonce)};physicalAdapterAdmission='Unverified'}
WriteJson (Join-Path $output 'recipe.json') $recipe
Write-Output (Join-Path $output 'recipe.json')
