#requires -Version 7.4
<#
Parent-facing disposable ordinary Editor Scene/Game witness runner. Default prepares only;
-Execute additionally compiles only the fixture with the installed bundled SDK,
launches one owned ordinary editor, imports original assets, uses real MCP
script rebuild/Play/Scene AAOff, then consumes actual native64+36 and C# files.
No engine build/install, generic capture substitute, or task completion occurs.
Example (after exact Testing install):
  $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE='1'
  ./Invoke-WaterVisibleDepthNormal.ps1 -InstallRoot <installed Build> -OutputDirectory <fresh root> -AdapterUuid <32hex> -WindowMode Foreground -Execute
#>
[CmdletBinding()]
param(
 [Parameter(Mandatory)][ValidateSet('shore-oblique-calm','shore-oblique-windy')][string]$WaveCase,
 [Parameter(Mandatory)][string]$InstallRoot,
 [Parameter(Mandatory)][string]$OutputDirectory,
 [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,
 [string]$RepositoryRoot=(Get-Location).Path,
 [string]$FixtureRoot='',
 [string]$FixtureScript='',
 [string]$ScopeBuilder='',
 [ValidateRange(1024,65535)][int]$Port=43935,
 [ValidateRange(30,600)][int]$PreparationTimeoutSeconds=240,
 [ValidateSet('Hidden','Foreground')][string]$WindowMode='Hidden',
 [ValidateSet('EditorSceneView','EditorGameView')][string]$HostType='EditorGameView',
 [switch]$Execute
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
if($HostType -cne 'EditorGameView'){throw 'Wave runner requires ordinary authored EditorGameView; Scene mode needs a separate exact camera adapter'}
$repo=(Resolve-Path -LiteralPath $RepositoryRoot).Path
$tools=Join-Path $repo 'Tests/Tools/Water'
Import-Module (Join-Path $tools 'WaterProbeFiles.psm1') -Force
$poolTools = Import-Module (Join-Path $tools 'WaterPoolReplay.psm1') -Force -PassThru
Import-Module (Join-Path $tools 'WaterProbeHosts.psm1') -Force
Import-Module (Join-Path $tools 'WaterControlImportPreparation.psm1') -Force
function Need($Ok,[string]$Message){if(!$Ok){throw $Message}}
function Pick-File([string[]]$Candidates){foreach($candidate in $Candidates){if([IO.File]::Exists($candidate)){return (Resolve-Path -LiteralPath $candidate).Path}};throw ('Missing required input: '+($Candidates -join ' or '))}
function Hash([string]$Path){return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()}
function Pin([string]$Base,[string]$Relative){$v=Get-WaterProbeArtifact $Base $Relative;Need ($null -ne $v) ('Missing installed/input artifact '+$Relative);return $v}
$install=(Resolve-Path -LiteralPath $InstallRoot).Path
$work=[IO.Path]::GetFullPath($OutputDirectory)
if(!$FixtureRoot){$FixtureRoot=Join-Path $repo 'Tests/Fixtures/Water/Pool'}
$fixture=(Resolve-Path -LiteralPath $FixtureRoot).Path
foreach($path in @($install,$work,$fixture)){Assert-WaterProbeNoReparseAncestor $path}
Need (!(Test-Path -LiteralPath $work)) 'OutputDirectory must be fresh; evidence is never replaced'
foreach($source in @($install,$fixture)){$prefix=$source.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar;Need ($work -ine $source -and !$work.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase) -and !$source.StartsWith($work.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) 'Source/install/evidence must be disjoint'}
if(!$FixtureScript){$FixtureScript=Join-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) 'Fixtures/Water/WaterVisibleQueryFixture.cs'}
if(!$FixtureScript){$FixtureScript=Pick-File @((Join-Path $install 'Tests/Fixtures/Water/WaterVisibleQueryFixture.cs'),(Join-Path $repo 'Tests/Fixtures/Water/WaterVisibleQueryFixture.cs'))}
if(!$ScopeBuilder){$ScopeBuilder=Join-Path $PSScriptRoot 'New-WaterWaveVisibleFrozenScope.ps1'}
if(!$ScopeBuilder){$ScopeBuilder=Pick-File @((Join-Path $install 'Tests/Tools/Water/New-WaterVisibleFrozenScope.ps1'),(Join-Path $tools 'New-WaterVisibleFrozenScope.ps1'))}
$FixtureScript=(Resolve-Path -LiteralPath $FixtureScript).Path;$ScopeBuilder=(Resolve-Path -LiteralPath $ScopeBuilder).Path
foreach($path in @($FixtureScript,$ScopeBuilder)){Assert-WaterProbeNoReparseAncestor $path}
$required=@('Editor/TerraEngine-Editor.exe','Editor/TerraEngine.dll','Editor/DotNet/dotnet.exe','Editor/Managed/TerraEngine.CSharp.dll','Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll','Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj','Tests/Tools/Correctness/Fixtures/ManagedExportProject/Assets/Scenes/Startup.tescene','Editor/Shaders/Water/WaterSurface.mesh.spv','Editor/Shaders/Water/WaterOceanRectangleSurface.frag.spv','Editor/Shaders/Water/Validation/WaterVisibleDepthNormalOceanRectangles1.frag.spv','Editor/Shaders/Water/Validation/WaterVisibleDepthNormalCollect1.comp.spv')
$installed=@();foreach($relative in $required){$installed+=,(Pin $install $relative)}
# Use the repository's maintained original Pool copier/pin authority. This is
# source preparation only; its functions launch nothing without explicit Invoke.
$pool=New-WaterPoolRunPlan -InstallRoot $install -OutputDirectory $work -AdapterUuid $AdapterUuid -FixtureRoot $fixture -FixtureId pool-plunge
# Keep the maintained stock managed/bootstrap preparation, then copy the real
# pinned CoastWave authored assets unchanged into this fresh disposable project.
$waveFixture=Join-Path $repo 'Tests/Fixtures/Water/CoastWaveScenes'
$coastTools=Import-Module (Join-Path $tools 'WaterCoastReplay.psm1') -Force -PassThru
$wavePins=& $coastTools {param($tools,$fixture) Initialize-CoastTools $tools;Test-WaterCoastWavePins $fixture} $tools $waveFixture
$waveFiles=(Read-WaterProbeJson (Join-Path $waveFixture 'source-files.json')).files
$project=$pool.project
Copy-Item -Path (Join-Path $waveFixture 'project/Assets/*') -Destination (Join-Path $project 'Assets') -Recurse -Force
$waveSourceRelative='project/Assets/Scenes/CoastWave-'+$WaveCase+'.tescene'
$waveScenePin=Pin $waveFixture $waveSourceRelative
$project=$pool.project;$lane=Join-Path $work $HostType;$null=[IO.Directory]::CreateDirectory($lane)
$run=[guid]::NewGuid().ToString('N');$boot=[guid]::NewGuid().ToString('N')
$template=Read-WaterProbeJson (Join-Path $install 'Tests/Tools/Correctness/Fixtures/ManagedExportProject/Assets/Scenes/Startup.tescene')
$controller=$template.objects[1];$controller.uuid='e5350000000000000000000000000001';$controller.name='OriginalNativeWaterQueryController'
$bindings=@($controller.components.Script.BindingsJson|ConvertFrom-Json -Depth 40 -AsHashtable)
Need ($bindings.Count -eq 1) 'Known actual script-binding template changed'
$bindings[0].className='WaterVisibleQueryFixture';$bindings[0].bindingId='e5350000000000000000000000000002'
$controller.components.Script.BindingsJson=ConvertTo-Json -InputObject $bindings -Depth 40 -Compress
$scene=Read-WaterProbeJson (Join-Path $project ('Assets/Scenes/CoastWave-'+$WaveCase+'.tescene'));$scene.objects+=,$controller;$scene.name='Original CoastWave '+$WaveCase+' Native Depth Normal'
$sceneRelative='Assets/Scenes/WaterVisibleCoastWave-'+$WaveCase+'.tescene';$scenePath=Join-Path $project $sceneRelative;Write-WaterProbeJson $scenePath $scene
$game=Read-WaterProbeJson (Join-Path $project 'game.json');$game.gameId='water-visible-'+$run;$game.startupScene=$sceneRelative.Substring(7);Write-WaterProbeJson (Join-Path $project 'game.json') $game
# The Pool copier adds only an empty exporter bootstrap; retain it and compile
# this one genuine new controller against the exact installed facade/analyzer.
Copy-Item -LiteralPath $FixtureScript -Destination (Join-Path $project 'Assets/Scripts/WaterVisibleQueryFixture.cs')
$userSettings=Join-Path $project 'UserSettings';$layout=Join-Path $install 'Editor/Project/Templates/UserSettings'
if((Test-Path -LiteralPath $layout)-and !(Test-Path -LiteralPath $userSettings)){Copy-Item -LiteralPath $layout -Destination $userSettings -Recurse}
$sceneSha=Hash $scenePath;$initialTemplate=Pin $project 'Assembly-CSharp.csproj'
$inputs=@();foreach($relative in @($sceneRelative,'game.json','Assets/Scripts/WaterVisibleQueryFixture.cs','Assets/Scripts/WaterRendererProbeScript.cs','Build/Assembly-CSharp/References/TerraEngine.CSharp.dll','Build/Assembly-CSharp/References/TerraEngine.Export.Generator.dll')){$inputs+=,(Pin $project $relative)}
$workspacePlan=@{project=$project;root=$work;tools=$tools;generatedWorkspace=@{initial=$initialTemplate};inputs=$inputs}
$rawInputs=@(Get-ChildItem -LiteralPath (Join-Path $project 'Assets') -File|Where-Object Extension -in '.obj','.tmat','.tewaterdepth'|ForEach-Object {@{path=('Assets/'+$_.Name);sha256=(Hash $_.FullName)}})
$prefs=Join-Path $lane 'preferences.json';Write-WaterProbeJson $prefs @{recentProjects=@();autoBuildScripts=$true;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true;renderDebugDiagnostics=$true}
$environment=@{TERRAENGINE_WATER_NATIVE_ACCEPTANCE='1';TERRAENGINE_WATER_DEPTH_NORMAL_WITNESS='1';TERRAENGINE_WATER_VULKAN_UUID=$AdapterUuid;TERRAENGINE_WATER_OUTPUT_ROOT=$lane;TERRAENGINE_WATER_VISIBLE_QUERY_ROOT=$lane;TERRAENGINE_WATER_VISIBLE_RUN_NONCE=$run;TERRAENGINE_WATER_VISIBLE_BOOT_ID=$boot;TERRAENGINE_WATER_VISIBLE_HOST_TYPE=$HostType;TERRAENGINE_WATER_VISIBLE_LEVEL_SHA256=$sceneSha;TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs;TERRAENGINE_SUPPRESS_PROJECT_RECENTS='1';TERRAENGINE_GRAPHICS_FIXTURE_DATA_ROOT=(Join-Path $lane 'SaveData')}
$summary=@{waveCase=$WaveCase;waveFixture=$waveFixture;wavePins=$wavePins;waveScenePin=$waveScenePin;waveFiles=$waveFiles;schemaVersion=1;fixtureId='water-visible-native-editor-run-v1';runNonce=$run;bootId=$boot;status='PreparedOnly';acceptanceGrade='Unverified';hostType=$HostType;project=$project;scene=$sceneRelative;sceneSha256=$sceneSha;adapterUuid=$AdapterUuid;windowMode=$WindowMode;installed=$installed;inputs=$inputs;rawInputs=$rawInputs;fixtureScript=@{path=$FixtureScript;sha256=(Hash $FixtureScript)};scopeBuilder=@{path=$ScopeBuilder;sha256=(Hash $ScopeBuilder)};explicitEnvironment=$environment;process=$null;compile=$null;scriptCompile=$null;sceneGraphics=$null;cohorts=@();terminal=$null;statistics=$null;validation=$null;cleanup=$null;failure=$null;nativeExecution=$false}
$summaryPath=Join-Path $work 'visible-editor-run.json';Write-WaterProbeJson $summaryPath $summary
if(!$Execute){Write-Output $summaryPath;return}
Need ($IsWindows -and $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -ceq '1') 'Execute requires Windows and explicit TERRAENGINE_WATER_NATIVE_ACCEPTANCE=1'
Need ($AdapterUuid -cne ('0'*32)) 'Execute requires an actual nonzero Vulkan device UUID'
Need (@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue).Count -eq 0) 'The requested MCP port already belongs to another process'
function Start-Owned([string]$Exe,[string[]]$Arguments,[string]$Root,[hashtable]$Variables,[bool]$Native){
 $null=[IO.Directory]::CreateDirectory($Root);$start=[Diagnostics.ProcessStartInfo]::new($Exe);$start.UseShellExecute=$false;$start.WorkingDirectory=Split-Path -Parent $Exe;$start.RedirectStandardOutput=$true;$start.RedirectStandardError=$true
 $start.WindowStyle=if($Native -and $WindowMode -ceq 'Foreground'){[Diagnostics.ProcessWindowStyle]::Normal}else{[Diagnostics.ProcessWindowStyle]::Hidden}
 foreach($argument in $Arguments){$start.ArgumentList.Add($argument)}
 # Clear inherited validation scenarios only in this owned child. Contact,
 # Source, replay or matrix scenarios must not retarget the original fixture.
 foreach($key in @($start.Environment.Keys)){if($key.StartsWith('TERRAENGINE_WATER_') -or $key.StartsWith('TERRAENGINE_GAME_VIEW_GRAPHICS_') -or $key.StartsWith('TERRAENGINE_RENDERER_EFFICIENCY_')){$null=$start.Environment.Remove($key)}}
 foreach($key in $Variables.Keys){$start.Environment[$key]=$Variables[$key]}
 $out=[IO.File]::Open((Join-Path $Root 'stdout.log'),'CreateNew','Write','Read');$err=[IO.File]::Open((Join-Path $Root 'stderr.log'),'CreateNew','Write','Read')
 try{$child=[Diagnostics.Process]::Start($start);return @{process=$child;stdout=$out;stderr=$err;copyOut=$child.StandardOutput.BaseStream.CopyToAsync($out);copyErr=$child.StandardError.BaseStream.CopyToAsync($err)}}catch{$out.Dispose();$err.Dispose();throw}
}
$owner=$null;$playEntered=$false;$rpcLog=Join-Path $lane 'rpc.jsonl';$lastPoll=''
function Tool([string]$Name,[hashtable]$Arguments=@{}){
 Need ($owner -and !$owner.process.HasExited) 'No live owned Editor is available for MCP'
 $listeners=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)
 Need ($listeners.Count -eq 1 -and $listeners[0].OwningProcess -eq $owner.process.Id) 'MCP listener no longer belongs to the exact owned child'
 return & $poolTools {
  param($ToolPort,$Operation,$ToolArguments,$LogPath)
  Invoke-WaterPoolTool -Port $ToolPort -Operation $Operation -Arguments $ToolArguments -LogPath $LogPath
 } $Port $Name $Arguments $rpcLog
}
function Wait-Actual([string]$Stage,[scriptblock]$Check,[int]$Seconds=$PreparationTimeoutSeconds){
 $clock=[Diagnostics.Stopwatch]::StartNew();$last=''
 do{
  if($owner -and $owner.process.HasExited){throw ('Owned editor exited during '+$Stage)}
  $terminalPath=Join-Path $lane 'water-visible-query-terminal.json'
  if($playEntered -and (Test-Path -LiteralPath $terminalPath)){$terminal=Read-WaterProbeJson $terminalPath;if($terminal.status -ceq 'Failed'){throw ('Managed controller failed: '+$terminal.detail)}}
  try{$value=& $Check;if($value){return $value}}catch{$last=$_.Exception.Message;if($last.StartsWith('TERMINAL:')){throw}}
  Start-Sleep -Milliseconds 125
 }while($clock.Elapsed.TotalSeconds -lt $Seconds)
 throw ('Timeout '+$Stage+': '+$last)
}
function Read-IfPresent([string]$Name){$path=Join-Path $lane $Name;if(Test-Path -LiteralPath $path){return Read-WaterProbeJson $path};return $null}
function Read-NativeTrace{
 $path=Join-Path $lane 'stderr.log';if(!(Test-Path -LiteralPath $path)){return ,@()}
 $stream=[IO.File]::Open($path,'Open','Read',([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete));$reader=[IO.StreamReader]::new($stream)
 try{$text=$reader.ReadToEnd()}finally{$reader.Dispose()}
 $rows=@();foreach($line in $text -split '\r?\n'){if($line.StartsWith('WATER_NATIVE {')){try{$rows+=,($line.Substring(13)|ConvertFrom-Json -AsHashtable -Depth 100)}catch{}}};return ,$rows
}
try{
 $summary.status='Running'
 $workspace=Test-WaterControlManagedWorkspace -Plan $workspacePlan
 Need ($workspace.kind -ceq 'ExactCopiedTemplate') 'Initial fixture must use the exact stock managed workspace'
 $sdk=Join-Path $install 'Editor/DotNet/dotnet.exe';$compileRoot=Join-Path $work 'ManagedCompile'
 $compileOwner=Start-Owned $sdk @('build',(Join-Path $project 'Assembly-CSharp.csproj'),'--nologo','--verbosity','minimal','-p:UseSharedCompilation=false','-nodeReuse:false') $compileRoot @{DOTNET_CLI_HOME=(Join-Path $work 'sdk-home');DOTNET_CLI_TELEMETRY_OPTOUT='1';DOTNET_SKIP_FIRST_TIME_EXPERIENCE='1'} $false
 try{Need ($compileOwner.process.WaitForExit($PreparationTimeoutSeconds*1000)) 'Bundled fixture compile timeout'}finally{$summary.compile=Close-WaterHost $compileOwner}
 Need ($summary.compile.exitCode -eq 0 -and !$summary.compile.forced) 'Actual installed facade fixture compile failed'
 Write-WaterProbeJson (Join-Path $work 'managed-initial-template-compile.json') @{templateSha256=$initialTemplate.sha256;exitCode=0;scope='Actual exact copied stock template against the installed facade before native launch'}
 $owner=Start-Owned (Join-Path $install 'Editor/TerraEngine-Editor.exe') @('--project',$project) $lane $environment $true
 $summary.nativeExecution=$true;$summary.process=@{pid=$owner.process.Id;startUtc=$owner.process.StartTime.ToUniversalTime().ToString('o')}
 $null=Wait-Actual 'owned listener and exact project' {$listeners=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue);if($listeners.Count -ne 1 -or $listeners[0].OwningProcess -ne $owner.process.Id){return};$s=(Tool 'project.state').data;if($s.hasProject -and [IO.Path]::GetFullPath([string]$s.projectRoot) -ieq $project -and !$s.assetImportsActive){$s}}
 foreach($asset in $rawInputs){$null=Tool 'asset.import' @{path=$asset.path;force=$false}}
 $summary.cooked=Wait-Actual 'ordinary actual source/cooked outputs' {$state=(Tool 'project.state').data;if(!$state.assetImportsActive){$cooked=Get-WaterControlCookedInputs -Project $project -WaterToolRoot $tools;if($cooked.grade -ceq 'ObservedActualCookedAssetFiles'){$cooked}}}
 $null=Tool 'scene.open' @{path=$sceneRelative}
 $null=Wait-Actual 'actual selected cloned Plunge' {$s=(Tool 'project.state').data;if(!$s.assetImportsActive -and ([string]$s.activeScenePath).Replace('\','/').EndsWith($sceneRelative.Substring(7),[StringComparison]::Ordinal)){$s}}
 $null=Tool 'script.workspace.sync'
 $summary.scriptCompile=(Tool 'script.compile' @{correlationId=('water-visible-'+$run)}).data
 Need ($summary.scriptCompile.forcedBuild -eq $true -and $summary.scriptCompile.jobId) 'Missing actual explicit script rebuild job'
 $job=Wait-Actual 'ordinary managed rebuild completion' {$j=(Tool 'jobs.get' @{jobId=$summary.scriptCompile.jobId}).data.job;if($j.state -cin @('failed','cancelled')){throw ('TERMINAL: actual script build '+$j.state)};if($j.state -ceq 'succeeded'){$j}}
 $summary.loadedScript=Wait-Actual 'actual script publication/type' {$s=(Tool 'script.status').data;$types=(Tool 'script.types.list').data.types;if($s.loadedOutput.published -and $s.loadedOutput.identity -and @($types|Where-Object qualifiedName -CEQ 'WaterVisibleQueryFixture').Count -eq 1){$s}}
 $summary.workspaceAfter=Test-WaterControlManagedWorkspace -Plan $workspacePlan
 # Game uses the unchanged authored Camera component. Scene-only camera and
 # settings commands must not redirect or activate another producer in this lane.
 if($HostType -ceq 'EditorSceneView'){
 $null=Tool 'scene_view.orientation.set' @{orientation='perspective'}
 $pose=@{position=@{cell=@{x='0';y='0';z='0'};offsetMetres=@(0.0,1.6875,3.0)};focus=@{cell=@{x='0';y='0';z='0'};offsetMetres=@(0.0,0.0,0.0)}}
 $summary.poseRequest=(Tool 'scene_view.camera.set' $pose).data
 $g=Wait-Actual 'registered original Scene output' {$s=(Tool 'scene_view.graphics.get').data;if([uint64]$s.view.lifetimeGeneration -gt 0){$s}}
 $request=(Tool 'scene_view.graphics.request' @{lifecycle=$g.lifecycle;view=$g.view;baseRevision=$g.revision;values=@(@{id=64;value=0})}).data.receipt
 $summary.sceneGraphics=Wait-Actual 'actual Scene AAOff publication' {$r=(Tool 'scene_view.graphics.receipt' @{graphicsRequestId=$request.graphicsRequestId}).data.receipt;$s=(Tool 'scene_view.graphics.get').data;if($r.reason -ne 0){throw ('TERMINAL: Scene AAOff rejected '+$r.detail)};if([uint64]$r.appliedFrameId -gt 0 -and @($s.effective.values|Where-Object {$_.id -eq 64 -and $_.value -eq 0}).Count -eq 1){@{receipt=$r;effective=$s}}}
 }
 $null=Tool 'play.enter' @{expectedState='stopped'};$playEntered=$true
 $null=Wait-Actual 'actual running Play state' {$state=(Tool 'play.state').data;if($state.currentState -ceq 'playing' -and $null -eq $state.pendingTransition){$state}}
 # Reassert the same above-water pose after Play rebinding, never an altered
 # camera capture. The native offer/arm still checks actual retained matrices.
 if($HostType -ceq 'EditorSceneView'){$null=Tool 'scene_view.camera.set' $pose}
 $ready=Wait-Actual 'actual TimeScale0 held Runtime query root' {$v=Read-IfPresent 'water-visible-query-ready.json';if($v -and $v.runNonce -ceq $run -and $v.bootId -ceq $boot -and $v.status -ceq 'Ready' -and $v.actualTimeScale -eq 0 -and $v.stableObservations -ge 3){$v}} 70
 $offer=Wait-Actual 'actual Runtime-owned original selected-view offer' {$v=Read-IfPresent 'water-visible-offer.json';if($v -and $v.status -ceq 'UnverifiedOffer' -and $v.scopeTemplate.runNonce -ceq $run -and $v.scopeTemplate.bootId -ceq $boot -and $v.scopeTemplate.hostType -ceq $HostType -and $v.scopeTemplate.levelSha256 -ceq $sceneSha){$v}} 20
 # Two distinct real admissions after the same frozen Runtime offer prove
 # that ordinary Game rendering remains active. No hidden/dedicated capture or
 # copied UI state is accepted as a producer. The final fence joins remain below.
 if($HostType -ceq 'EditorGameView'){
  $summary.gameProducer=Wait-Actual 'two real active authored Game AAOff frames' {
   $scope=$offer.scopeTemplate
   $rows=@((Read-NativeTrace)|Where-Object {$_.kind -ceq 'view-admitted' -and $_.outputKind -eq 0 -and [string]$_.view -ceq $scope.viewId -and [string]$_.renderer -ceq $scope.rendererGeneration -and [string]$_.backend -ceq $scope.backendGeneration -and [string]$_.sourceTarget -ceq $scope.targetGeneration -and [string]$_.waterRevision -ceq $ready.waterStamp.publicationRevision -and [string]$_.waterEpoch -ceq $ready.waterStamp.epoch -and $_.aaMode -eq 0 -and $_.upscalingMode -eq 0 -and $_.samples -eq 1 -and !$_.opaqueRateAttachment -and !$_.waterContacts -and !$_.waterVolumeRecorded -and $_.waterRecorded -and $_.waterTriangles -gt 0})
   if(@($rows|Select-Object -ExpandProperty frame -Unique).Count -ge 2){@{hostType=$HostType;cameraObjectId='d3000000000000000000000000000003';first=$rows[0];last=$rows[-1];proof='Distinct actual normal Game primary admissions, not UI focus inference'}}
  } 20
 }
 foreach($index in @(0,1)){
  Need ((Hash $ScopeBuilder) -ceq $summary.scopeBuilder.sha256 -and (Hash $scenePath) -ceq $sceneSha) 'Pinned builder or frozen clone changed'
  $arm=& $ScopeBuilder -Root $lane -FrozenScene $scenePath -CohortPrefix depth -CohortIndex $index -WaveCase $WaveCase -Mode Arm
  $native=Wait-Actual ('actual native original draw/completion '+$index) {$v=Read-IfPresent ('water-visible-depth-'+$index+'/completed.json');if($v -and $v.status -ceq 'Completed'){$v}} 20
  $expectedCount=if($index -eq 0){64}else{36};Need ($native.records.Count -eq $expectedCount -and $native.originalTarget.samples -eq 1 -and $native.depthRead -ceq 'OriginalNativeD32Attachment') 'Native fixed cohort source/count differs'
  $null=& $ScopeBuilder -Root $lane -FrozenScene $scenePath -CohortPrefix depth -CohortIndex $index -WaveCase $WaveCase -Mode Query
  $managed=Wait-Actual ('actual C# same-root query cohort '+$index) {$v=Read-IfPresent ('water-visible-query-depth-'+$index+'.json');if($v -and $v.status -ceq 'Observed'){$v}} 10
  Need ($managed.records.Count -eq $expectedCount -and $managed.runNonce -ceq $run -and $managed.bootId -ceq $boot) 'Managed fixed cohort count/identity differs'
  $summary.cohorts+=,@{index=$index;cohortId=('depth-'+$index);arm=$arm;native=$native;managed=$managed}
 }
 $summary.terminal=Wait-Actual 'actual time-scale restoration' {$v=Read-IfPresent 'water-visible-query-terminal.json';if($v -and $v.status -ceq 'Observed' -and $v.restorationVerified -eq $true){$v}} 10
 $trace=Read-NativeTrace;$devices=@($trace|Where-Object kind -CEQ 'adapter-selected');Need ($devices.Count -eq 1 -and $devices[0].deviceUuid -ceq $AdapterUuid -and $devices[0].validationEnabled -eq $true) 'Actual selected Vulkan UUID/validation differs'
 $summary.adapter=$devices[0]
 foreach($cohort in $summary.cohorts){
  $n=$cohort.native;$t=$n.nativeToken
  $v=@($trace|Where-Object {$_.kind -ceq 'view-admitted' -and [string]$_.frame -ceq $t.frameId -and [string]$_.renderer -ceq $t.rendererGeneration -and [string]$_.backend -ceq $t.backendGeneration -and [string]$_.view -ceq $t.viewId -and [string]$_.sourceTarget -ceq $t.targetGeneration -and $_.frameSlot -eq $t.frameSlot})
  Need ($v.Count -eq 1 -and $v[0].aaMode -eq 0 -and $v[0].upscalingMode -eq 0 -and $v[0].samples -eq 1 -and !$v[0].opaqueRateAttachment -and !$v[0].waterContacts -and !$v[0].waterVolumeRecorded -and $v[0].waterRecorded -and $v[0].waterTriangles -gt 0) 'Actual admitted native1x ordinary Water view does not match frozen cohort'
  Need ($n.scope.hostType -ceq $HostType -and $v[0].outputKind -eq $(if($HostType -ceq 'EditorGameView'){0}else{1})) 'Actual native scope/normal output differs from selected host'
  $done=@($trace|Where-Object {$_.kind -ceq 'water-completed' -and [string]$_.frame -ceq $t.frameId -and [string]$_.renderer -ceq $t.rendererGeneration -and [string]$_.backend -ceq $t.backendGeneration -and [string]$_.view -ceq $t.viewId -and [string]$_.sourceTarget -ceq $t.targetGeneration -and [string]$_.useEpoch -ceq [string]$n.completionSerial})
  Need ($done.Count -eq 1 -and [uint64]$done[0].observedEpoch -ge [uint64]$done[0].useEpoch) 'Missing actual exact Water fence-completion join'
  $record=@($trace|Where-Object {$_.kind -ceq 'visible-depth-normal-completed' -and $_.cohortId -ceq $cohort.cohortId -and $_.scopeSha256 -ceq $n.scopeSha256 -and $_.rawSha256 -ceq $n.raw.sha256 -and [string]$_.frameId -ceq $t.frameId})
  Need ($record.Count -eq 1) 'Missing exact native original-depth writer trace'
  foreach($entry in @(@('originalMesh','Editor/Shaders/Water/WaterSurface.mesh.spv'),@('originalFragment','Editor/Shaders/Water/WaterOceanRectangleSurface.frag.spv'),@('witnessFragment','Editor/Shaders/Water/Validation/WaterVisibleDepthNormalOceanRectangles1.frag.spv'),@('collector','Editor/Shaders/Water/Validation/WaterVisibleDepthNormalCollect1.comp.spv'))){Need ($n.shaderSha256[$entry[0]] -ceq (Hash (Join-Path $install $entry[1]))) 'Actual shader input differs from exact installed engine fixture'}
  $cohort.traceJoin=@{view=$v[0];waterCompleted=$done[0];writer=$record[0]}
 }
 # Diagnostic thresholds preserve every invalid row in the denominator. This
 # is one fixed finite still cohort, never whole-Water acceptance or time proof.
 $measurements=@();$validCount=0;$within=0
 foreach($cohort in $summary.cohorts){for($i=0;$i -lt $cohort.managed.records.Count;$i++){
  $row=$cohort.managed.records[$i];$n=$cohort.native.records[$i];$body=$cohort.native.scope.body
  $valid=($n.correlated -eq $true -and $row.queried -eq $true -and $row.wet -eq $true -and $row.sampleStatus -ceq 'Success')
  $height=$null;$angle=$null
  if($valid){
   foreach($name in @('sceneGeneration','publicationRevision','epoch','tick','secondsBits')){if($row.sampleStamp[$name] -cne $cohort.native.waterStamp[$name]){$valid=$false}}
   if($row.bodyId -cne $body.objectId){$valid=$false}
   foreach($name in @('sceneGeneration','objectGeneration','componentGeneration','authoredRevision','transformRevision')){if($row[$name] -cne $body[$name]){$valid=$false}}
  }
  if($valid){
   $height=[Math]::Abs([double](([decimal]::Parse($row.surfacePosition.cell[1],[Globalization.CultureInfo]::InvariantCulture)-[decimal]::Parse($n.queryPosition.cell[1],[Globalization.CultureInfo]::InvariantCulture))*65536+[decimal]$row.surfacePosition.offsetMetres[1]-[decimal]$n.queryPosition.offsetMetres[1]))
   $dot=0.0;$a=0.0;$b=0.0;for($axis=0;$axis -lt 3;$axis++){$x=[double]$row.normal[$axis];$y=[double]$n.normalShaderDepth[$axis];$dot+=$x*$y;$a+=$x*$x;$b+=$y*$y}
   if($a -gt 0 -and $b -gt 0){$angle=[Math]::Acos([Math]::Clamp($dot/[Math]::Sqrt($a*$b),-1.0,1.0))*180/[Math]::PI}
   if($null -eq $angle -or ![double]::IsFinite($angle) -or ![double]::IsFinite($height)){$valid=$false}
  }
  $good=($valid -and $height -le 0.05 -and $angle -le 10.0);if($valid){$validCount++};if($good){$within++}
  $measurements+=,@{cohortId=$cohort.cohortId;index=$i;valid=$valid;heightMetres=$height;normalDegrees=$angle;withinDiagnosticBounds=$good}
 }}
 $summary.statistics=@{scope='Fixed100PointOriginalOceanWaveHeldTimeDiagnosticOnly';total=$measurements.Count;valid=$validCount;withinDeclaredBounds=$within;required=95;heightLimitMetres=0.05;normalLimitDegrees=10;fixedSetMeetsBounds=($measurements.Count -eq 100 -and $within -ge 95);rows=$measurements}
 # Domain evidence is separate from depth parity and mandatory in this lane.
 $domainRows=@();foreach($cohort in $summary.cohorts){Need ($cohort.managed.domainRecords.Count -eq 57) 'Missing mandatory wet/dry boundary cohort';foreach($row in $cohort.managed.domainRecords){foreach($key in @('sceneGeneration','publicationRevision','epoch','tick','secondsBits')){Need ($row.sampleStamp[$key] -ceq $cohort.native.waterStamp[$key]) 'Margin query has stale publication'};if($row.wet){Need ($row.bodyId -ceq $cohort.native.scope.body.objectId) 'Margin query selected a different Water body';foreach($key in @('componentGeneration','objectGeneration','authoredRevision','transformRevision')){Need ($row[$key] -ceq $cohort.native.scope.body[$key]) 'Margin query selected stale Water identity'}};$domainRows+=,$row}}
 $summary.domain=@{scope='Actual managed wet/dry margin queries, not GPU parity';total=$domainRows.Count;matches=@($domainRows|Where-Object {$_.wet -eq $_.planned.expectedWet -and $_.sampleStatus -ceq 'Success'}).Count;rows=$domainRows}
 Need ($summary.domain.matches -eq $summary.domain.total) 'Actual native-query wet/dry margins disagree with original exclusion'
 $summary.status='ObservedNativeAndManaged100';$summary.acceptanceGrade='Unverified';$summary.missing=@('Independent full quality grading','4x/Spill/Source/Contact/underwater/temporal coverage','30-second changing-field/actor accuracy')
}catch{$summary.status='Failed';$summary.failure=$_.Exception.Message}
finally{
 if($owner){
  try{if(!$owner.process.HasExited){$state=(Tool 'play.state').data;if($state.currentState -cin @('playing','paused')){$null=Tool 'play.exit' @{expectedState=$state.currentState};$playEntered=$false;$null=Wait-Actual 'owned Play stop' {$s=(Tool 'play.state').data;if($s.currentState -ceq 'stopped' -and $null -eq $s.pendingTransition){$s}} 15}}}catch{if(!$summary.failure){$summary.failure='Cleanup Play exit: '+$_.Exception.Message}}
  $summary.cleanup=Close-WaterHost $owner;$owner=$null
  if($summary.cleanup.forced -or $summary.cleanup.exitCode -ne 0){$summary.status='Failed';if(!$summary.failure){$summary.failure='Owned editor did not exit normally'}}
 }
 try{
  foreach($pin in $waveFiles){Need ((Pin $waveFixture $pin.path).sha256 -ceq $pin.sha256) 'Original CoastWave source changed'}
  foreach($pin in $installed){Need ((Pin $install $pin.path).sha256 -ceq $pin.sha256) ('Installed binary/source changed during run '+$pin.path)}
  foreach($pin in $inputs){Need ((Pin $project $pin.path).sha256 -ceq $pin.sha256) ('Actual authored/reference input changed '+$pin.path)}
  foreach($pin in $rawInputs){Need ((Hash (Join-Path $project $pin.path)) -ceq $pin.sha256) 'Original source asset bytes changed'}
  $nativeLogs='';foreach($name in @('stdout.log','stderr.log')){$path=Join-Path $lane $name;if(Test-Path -LiteralPath $path){$nativeLogs+=[IO.File]::ReadAllText($path)}}
  $errors=@($nativeLogs -split '\r?\n'|Where-Object {$_ -match 'Validation Error|Validation error|VUID-|SYNC-HAZARD-'})
  $summary.validation=@{errorOrVuidLineCount=$errors.Count;lines=$errors;grade=$(if(!$summary.nativeExecution -or !$summary.ContainsKey('adapter')){'NotEstablished'}elseif($errors.Count){'Failed'}else{'ObservedNoValidationErrorLines'})}
  if($errors.Count){$summary.status='Failed';if(!$summary.failure){$summary.failure='Native validation emitted errors/VUIDs'}}
 }catch{$summary.status='Failed';if(!$summary.failure){$summary.failure=$_.Exception.Message}}
 Write-WaterProbeJson $summaryPath $summary
}
Write-Output $summaryPath
if($summary.status -ceq 'Failed'){throw $summary.failure}
