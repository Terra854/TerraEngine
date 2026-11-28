#requires -Version 7.4
<# Clone explicitly supplied disposable cooked fixture inputs and bind the real
managed normal-sequence controller. No editor/export/runtime process is launched.
Parent runner exports BuildProfiles/sequence.json and supplies the three SEQUENCE
root/run/host environment variables. Native frame receipts remain mandatory.
Use the normally imported four-mesh baseline (three frozen geometry owners plus
background) for continuous/cut/resize. Disocclusion/invalid-motion require the
separate five-mesh imported source with the genuine occluder.
#>
[CmdletBinding()]
param([Parameter(Mandatory)][string]$SourceProject,[Parameter(Mandatory)][string]$InstallRoot,
	[Parameter(Mandatory)][string]$OutputDirectory,[Parameter(Mandatory)][string]$PlanDirectory,
	[string]$Scene='Assets/Scenes/MovingEdges.tescene')
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function ReadJson($path){Get-Content -LiteralPath $path -Raw|ConvertFrom-Json -AsHashtable}
function WriteJson($path,$value){$null=[IO.Directory]::CreateDirectory((Split-Path $path));[IO.File]::WriteAllText($path,($value|ConvertTo-Json -Depth 80)+"`n",[Text.UTF8Encoding]::new($false))}
function Objects($rows){foreach($row in $rows){$row;if($row.ContainsKey('children')){Objects $row.children}}}
if(Test-Path -LiteralPath $OutputDirectory){throw 'Project output must be fresh.'}
$source=(Resolve-Path $SourceProject).Path;$install=(Resolve-Path $InstallRoot).Path;$root=[IO.Path]::GetFullPath($OutputDirectory)
if($root.StartsWith($source.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)){throw 'Project output may not be inside source project.'}
$planPath=Join-Path (Resolve-Path $PlanDirectory).Path 'sequence-plan.json';$plan=ReadJson $planPath
if($plan.schemaVersion-ne1-or$plan.fixtureId-cne'game-view-temporal-sequence-plan-v1'-or$plan.hostType-notin@('EditorGameView','ExportedRuntime')-or$plan.runNonce-cnotmatch'^[A-Za-z0-9-]{1,80}$'){throw 'Wrong or malformed sequence plan identity.'}
$project=Join-Path $root 'Project';$null=[IO.Directory]::CreateDirectory($project)
foreach($name in @('Assets','ProjectSettings','BuildProfiles')){if(Test-Path (Join-Path $source $name)){Copy-Item -LiteralPath (Join-Path $source $name) -Destination (Join-Path $project $name) -Recurse}}
# The normal export command consumes compiled assets from the actual imported
# source project. Copy those outputs with the authored source into this lane.
$cooked=Join-Path $source 'Build/Assets'
if(!(Test-Path -LiteralPath $cooked -PathType Container)){throw 'The sequence source has no imported Build/Assets tree.'}
$build=Join-Path $project 'Build';$null=[IO.Directory]::CreateDirectory($build)
Copy-Item -LiteralPath $cooked -Destination $build -Recurse
$scenePath=[IO.Path]::GetFullPath((Join-Path $project $Scene));if(!$scenePath.StartsWith($project+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)){throw 'Scene escapes owned project.'}
$sourceSceneHash=(Get-FileHash $scenePath -Algorithm SHA256).Hash.ToLowerInvariant()
$document=ReadJson $scenePath;$objects=@(Objects $document.objects)
foreach($name in @('slanted-panel','thin-rigid-foreground','deforming-ribbon','frozen-background')){if(@($objects|Where-Object name -CEQ $name).Count-ne1){throw "Missing/ambiguous actual imported mesh $name"}}
if($plan.sequence.StartsWith('disocclusion')-or$plan.sequence.StartsWith('invalid-motion')){if(@($objects|Where-Object name -CEQ occluder).Count-ne1){throw 'This sequence needs a genuine imported occluder.'}}
$expectedNames=@($plan.referenceGeometry|ForEach-Object {$_.id})+@('frozen-background');$actualNames=@($objects|Where-Object {$_.components.ContainsKey('MeshRenderComponent')}|ForEach-Object {$_.name})
$expectedKey=($expectedNames|Sort-Object)-join ',';$actualKey=($actualNames|Sort-Object)-join ','
if($expectedKey -cne $actualKey){throw "Actual mesh set differs from selected immutable sequence source. Expected [$expectedKey], actual [$actualKey]. Supply the normally imported baseline-four-mesh source for continuous/cut/resize and the five-mesh occluder source for disocclusion/invalid-motion."}
# The protected native producer resolves the real authored camera. Reject an
# ambiguous clone now rather than quietly selecting a different runtime owner.
$cameras=@($objects|Where-Object {$_.components.ContainsKey('CameraComponent')})
if($cameras.Count-ne1-or$cameras[0].uuid-cne$plan.cameraObjectId){throw 'Source must contain the single exact authored camera pinned by the plan.'}
$sourceMeshOwners=@($objects|Where-Object {$_.components.ContainsKey('MeshRenderComponent')}|ForEach-Object {@{name=$_.name;objectId=$_.uuid}})
$animators=@($objects|Where-Object {$_.components.ContainsKey('AnimatorComponent')})
if($animators.Count -ne 1){throw 'The frozen replay requires exactly one imported animator.'}
# Match the existing moving-edges reference fixture. Author an exact, held
# two-joint pose that the normal Animation system can publish and verify.
$animator=$animators[0].components.AnimatorComponent
$animator.playAutomatically=$false
$animator.defaultClipStartFrame=0
$animator.loopDefaultClip=$false
$animator.requestedMode=3 # ForceCpuDeterministicFallback for this fixture only.
$template=Join-Path $install 'Tests/Tools/Correctness/Fixtures/ManagedExportProject';$canonical=ReadJson (Join-Path $template 'Assets/Scenes/Startup.tescene')
$controller=$canonical.objects[1];$controller.name='GameViewTemporalSequenceFixture';$controller.uuid='73000000000000000000000000000013'
$bindings=@($controller.components.Script.BindingsJson|ConvertFrom-Json -AsHashtable);if($bindings.Count-ne1){throw 'Canonical controller binding ambiguous.'}
$bindings[0].className='GameViewTemporalSequenceFixture';$bindings[0].bindingId='74000000000000000000000000000013';$controller.components.Script.BindingsJson=ConvertTo-Json -InputObject $bindings -Depth 40 -Compress
$document.objects=@($document.objects|Where-Object name -CNE GameViewTemporalSequenceFixture)+@($controller)
if(@($objects|Where-Object {$_.components.ContainsKey('CameraComponent')}).Count-eq0){throw 'Sequence requires a genuine authored camera.'}
WriteJson $scenePath $document
$scriptRoot=Join-Path $project 'Assets/Scripts';$refs=Join-Path $project 'Build/Assembly-CSharp/References';$null=[IO.Directory]::CreateDirectory($scriptRoot);$null=[IO.Directory]::CreateDirectory($refs)
Copy-Item (Join-Path $install 'Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj') $project
# Prefer the current source fixture during development; installed runners own
# the same relative script next to this tool after parent installation.
$script=Join-Path $PSScriptRoot '../../Fixtures/PostProcessing/Scripts/GameViewTemporalSequenceFixture.cs';Copy-Item $script $scriptRoot
Copy-Item (Join-Path $install 'Editor/Managed/TerraEngine.CSharp.dll') $refs
Copy-Item (Join-Path $install 'Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll') $refs
$renderPath=Join-Path $project 'ProjectSettings/RenderSettings.json';$render=ReadJson $renderPath
if(!$render.settings.ContainsKey('virtualGeometry')){$render.settings.virtualGeometry=@{}}
$render.settings.virtualGeometry.lodErrorScale=64.0;$render.settings.virtualGeometry.maxLodDrop=0;$render.validationEnabled=$true;WriteJson $renderPath $render
WriteJson (Join-Path $project 'game.json') @{name='GameViewTemporalSequence';gameId=$plan.runNonce;version='1.0.0';startupScene=$Scene.Replace('Assets/','')}
$profile=ReadJson (Join-Path $template 'BuildProfiles/correctness.json');$profile.startupScene=$Scene.Replace('Assets/','');$profile.enableVulkanValidationLayers=$true;WriteJson (Join-Path $project 'BuildProfiles/sequence.json') $profile
$result=@{schemaVersion=1;status='PreparedInputsOnly';project=$project;scene=$scenePath;profile=(Join-Path $project 'BuildProfiles/sequence.json');planPath=$planPath;planSha256=(Get-FileHash $planPath -Algorithm SHA256).Hash.ToLowerInvariant();sceneSha256=(Get-FileHash $scenePath -Algorithm SHA256).Hash.ToLowerInvariant();sourceSceneSha256=$sourceSceneHash;sourceProject=$source;sourceMeshOwners=$sourceMeshOwners;sourceCameraObjectId=$cameras[0].uuid;sourceGeometryRecipe=$(if($expectedNames.Count-eq4){'baseline-four-mesh'}else{'occluder-five-mesh'});nativeRendererExecuted=$false;
	environment=@{TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_ROOT=(Resolve-Path $PlanDirectory).Path;TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_RUN_NONCE=$plan.runNonce;TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_HOST_TYPE=$plan.hostType}}
WriteJson (Join-Path $root 'sequence-project.json') $result;$result|ConvertTo-Json -Depth 8
