#requires -Version 7.4
# Import/planning/grading launch nothing. Only explicit Invoke with native opt-in
# owns a normal installed host; all missing GPU/depth-owner evidence stays open.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$script:KinematicModulePath=$PSCommandPath
function KC-Require($Condition,[string]$Message){if(!$Condition){throw $Message}}
function KC-Init([string]$ToolRoot){
	$ToolRoot=(Resolve-Path -LiteralPath $ToolRoot).Path
	$script:KCFiles=Import-Module (Join-Path $ToolRoot 'WaterProbeFiles.psm1') -PassThru
	$script:KCHosts=Import-Module (Join-Path $ToolRoot 'WaterProbeHosts.psm1') -PassThru
	$script:KCPool=Import-Module (Join-Path $ToolRoot 'WaterPoolReplay.psm1') -PassThru
}
function KC-Read($Path){& $script:KCFiles {param($p) Read-WaterProbeJson $p} $Path}
function KC-Write($Path,$Value){& $script:KCFiles {param($p,$v) Write-WaterProbeJson $p $v} $Path $Value}
# Boot-named files are atomically published once, only after collection ends.
# The legacy mutable checkpoint is intentionally not consumed by this protocol.
function KC-TerminalPath($Lane,[string]$RunNonce,[string]$HostType){
	$paths=@(Get-ChildItem -LiteralPath $Lane.root -File -Filter 'water-kinematic-control-*.json'|Where-Object {$_.Name -cmatch '^water-kinematic-control-[0-9a-f]{32}\.json$'})
	if($paths.Count -eq 0){return $null}
	KC-Require ($paths.Count -eq 1) 'Multiple terminal boot checkpoints in one create-once lane'
	$path=$paths[0].FullName;$value=KC-Read $path
	KC-Require ($value.bootId -is [string] -and $paths[0].BaseName -ceq ('water-kinematic-control-'+$value.bootId) -and $value.runNonce -ceq $RunNonce -and $value.hostType -ceq $HostType -and $value.checkpointPolicy -ceq 'CreateOnceTerminal' -and $value.status -cin @('Collected','Failed','Unverified')) 'Terminal checkpoint filename/run/host/policy mismatch'
	return $path
}
function KC-Pin($Root,$Relative){& $script:KCFiles {param($r,$p) Get-WaterProbeArtifact $r $p} $Root $Relative}
function KC-Rpc($Session,$Name,$Arguments=@{}){& $script:KCPool {param($s,$n,$a) Invoke-WaterPoolTool $s.port $n $a $s.log} $Session $Name $Arguments}
function KC-Wait($Owner,$Stage,$Check,[int]$Seconds=120){& $script:KCPool {param($o,$s,$c,$t) Wait-WaterPoolCondition $o.process $s $c $t} $Owner $Stage $Check $Seconds}
function New-WaterKinematicInteractionPlan {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$FixtureRoot,[Parameter(Mandatory)][string]$WaterToolRoot,[Parameter(Mandatory)][string]$OutputDirectory,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{64}$')][string]$ExpectedRouteSha256,[string]$ManagedFixture=(Join-Path (Split-Path $script:KinematicModulePath) 'WaterKinematicInteractionFixture.cs'),[string]$ExperimentId='')
	KC-Init $WaterToolRoot;$install=(Resolve-Path $InstallRoot).Path;$fixture=(Resolve-Path $FixtureRoot).Path;$root=[IO.Path]::GetFullPath($OutputDirectory)
	foreach($p in @($install,$fixture,$root)){& $script:KCFiles {param($p) Assert-WaterProbeNoReparseAncestor $p} $p};KC-Require (!(Test-Path $root)) 'Fresh controller root required'
	foreach($base in @($install,$fixture)){$prefix=$base.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar;KC-Require ($root -ine $base -and !$root.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase) -and !$base.StartsWith($root.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) 'Source/install/output must be disjoint'}
	$inventory=KC-Read (Join-Path $fixture 'source-files.json');foreach($entry in @($inventory.files|Where-Object {$_.path.StartsWith('project/',[StringComparison]::Ordinal)})){$pin=KC-Pin $fixture $entry.path;KC-Require ($null -ne $pin -and $pin.sha256 -ceq $entry.sha256) ('Original Interaction pin mismatch '+$entry.path)}
	$null=[IO.Directory]::CreateDirectory($root);$project=Join-Path $root 'project';Copy-Item -LiteralPath (Join-Path $fixture 'project') -Destination $project -Recurse
	$scene=KC-Read (Join-Path $project 'Assets/Scenes/turning-wake-slow.tescene');$actor=@($scene.objects|Where-Object uuid -CEQ 'e3000000000000000000000000000002');KC-Require ($actor.Count -eq 1) 'Original actor absent';$actor=$actor[0];KC-Require ($actor.components.RigidBodyComponent.motionType -ceq 'Kinematic' -and $actor.components.RigidBodyComponent.enabled -and $actor.components.WaterInteractionComponent.active -and $actor.components.WaterInteractionComponent.surfaceContactEnabled -and !$actor.components.WaterInteractionComponent.physicsForcesEnabled) 'Original exact opt-in actor changed'
	$template=KC-Read (Join-Path $install 'Tests/Tools/Correctness/Fixtures/ManagedExportProject/Assets/Scenes/Startup.tescene');$script=$template.objects[1].components.Script;$bindings=@($script.BindingsJson|ConvertFrom-Json -AsHashtable);KC-Require ($bindings.Count -eq 1) 'Actual Script template changed';$bindings[0].className='WaterKinematicInteractionFixture';$bindings[0].bindingId='e5800000000000000000000000000001';$script.BindingsJson=ConvertTo-Json -InputObject $bindings -Depth 30 -Compress;$actor.components.Script=$script
	# Route scene deliberately has only physics owners. Copy the existing family
	# camera verbatim so the ordinary editor host can render; no collider/pose or
	# contact field is added to the route actor or original Water body.
	$view=KC-Read (Join-Path $project 'Assets/Scenes/InteractionPool.tescene');$cameras=@($view.objects|Where-Object {$_.components.Contains('CameraComponent')});KC-Require ($cameras.Count -eq 1) 'Original family camera missing';$scene.objects+=,$cameras[0]
	$scenePath='Assets/Scenes/WaterKinematicInteraction.tescene';KC-Write (Join-Path $project $scenePath) $scene
	$nonce=[guid]::NewGuid().ToString('N');$game=KC-Read (Join-Path $project 'game.json');$game.startupScene='Scenes/WaterKinematicInteraction.tescene';$game.gameId='water-kinematic-'+$(if($ExperimentId){KC-Require ($ExperimentId -cmatch '^[0-9a-f]{32}$' -and $ExperimentId -cne ('0'*32)) 'Explicit experiment identity must be nonzero32hex';$ExperimentId}else{$nonce});KC-Write (Join-Path $project 'game.json') $game
	$profile=KC-Read (Join-Path $project 'BuildProfiles/pool-validation.json');$profile.id='WaterKinematicInteraction';$profile.name=$profile.id;$profile.enableManagedCompilation=$true;$profile.startupScene=$game.startupScene;$profile.includedScenes=@($game.startupScene);$profilePath=Join-Path $project 'BuildProfiles/WaterKinematicInteraction.json';KC-Write $profilePath $profile
	$scripts=Join-Path $project 'Assets/Scripts';$refs=Join-Path $project 'Build/Assembly-CSharp/References';$null=[IO.Directory]::CreateDirectory($scripts);$null=[IO.Directory]::CreateDirectory($refs);Copy-Item -LiteralPath (Resolve-Path $ManagedFixture).Path -Destination $scripts;Copy-Item -LiteralPath (Join-Path $install 'Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj') -Destination $project
	foreach($rel in @('Editor/Managed/TerraEngine.CSharp.dll','Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll')){Copy-Item -LiteralPath (Join-Path $install $rel) -Destination $refs}
	$route=KC-Pin $fixture 'routes/turning-wake-slow.json';KC-Require ($route.sha256 -ceq $ExpectedRouteSha256) 'Explicit frozen current route SHA mismatch';$inventoryRoute=@($inventory.files|Where-Object path -CEQ 'routes/turning-wake-slow.json');KC-Require ($inventoryRoute.Count -eq 1) 'Route inventory row absent';$lanes=@();foreach($type in @('EditorGameView','ExportedRuntime')){$r=Join-Path $root $type;$null=[IO.Directory]::CreateDirectory($r);Copy-Item -LiteralPath (Join-Path $fixture $route.path) -Destination (Join-Path $r 'kinematic-route.json');$lanes+=,@{hostType=$type;root=$r;route=KC-Pin $r 'kinematic-route.json'}}
	$inputs=@();foreach($f in Get-ChildItem $project -File -Recurse){$rel=[IO.Path]::GetRelativePath($project,$f.FullName).Replace('\','/');if($rel -match '^(Assets/|ProjectSettings/|BuildProfiles/)' -or $rel -eq 'game.json' -or $rel -match '^Build/Assembly-CSharp/References/'){$inputs+=,(KC-Pin $project $rel)}}
	$installed=@();foreach($rel in @('Editor/TerraEngine-Editor.exe','Editor/TerraEngine-Export.exe','Editor/TerraEngine.dll','Editor/Managed/TerraEngine.CSharp.dll','Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll','Editor/DotNet/dotnet.exe')){$pin=KC-Pin $install $rel;KC-Require ($null -ne $pin) ('Installed prerequisite missing '+$rel);$installed+=,$pin}
	$prep=(Resolve-Path (Join-Path $WaterToolRoot 'WaterControlImportPreparation.psm1')).Path
	$plan=@{schemaVersion=1;fixtureId='water-kinematic-interaction-plan-v1';experimentId=$ExperimentId;grade='Unverified';runNonce=$nonce;install=$install;fixture=$fixture;tools=(Resolve-Path $WaterToolRoot).Path;root=$root;project=$project;scene=$scenePath;profile=$profilePath;adapterUuid=$AdapterUuid;lanes=$lanes;inputs=$inputs;installed=$installed;routeSource=$route;routeInventory=@{expectedSha256=$inventoryRoute[0].sha256;matchesCurrent=($route.sha256 -ceq $inventoryRoute[0].sha256);explicitCurrentExpectedSha256=$ExpectedRouteSha256;scope='Current exact route input pinned explicitly; stale general inventory is not silently repaired or represented as authenticated'};actorId=$actor.uuid;generatedWorkspace=@{initial=KC-Pin $project 'Assembly-CSharp.csproj';policy='CheckedStockGeneratedWorkspace'};importPreparation=@{path=$prep;sha256=(Get-FileHash $prep -Algorithm SHA256).Hash.ToLowerInvariant()};moduleSha256=(Get-FileHash $script:KinematicModulePath -Algorithm SHA256).Hash.ToLowerInvariant()}
	KC-Write (Join-Path $root 'kinematic-plan.json') $plan;return $plan
}
function Get-WaterKinematicInteractionEvidence {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[Parameter(Mandatory)][ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType)
	KC-Init $Plan.tools;$result=@{grade='Unverified';commandAdmissionGrade='Unverified';commandApplicationGrade='Unverified';waterContactGrade='Unverified';wakeGrade='Unverified';nativeOutputGrade='Unverified';issues=@()}
	try{$lane=@($Plan.lanes|Where-Object hostType -CEQ $HostType)[0];$path=KC-TerminalPath $lane $Plan.runNonce $HostType;KC-Require ($null -ne $path) 'No actual terminal kinematic checkpoint';$m=KC-Read $path;$result.artifact=KC-Pin $lane.root ([IO.Path]::GetFileName($path));$owned=KC-Read (Join-Path $lane.root 'owned-host-start.json');KC-Require ($m.fixtureId -ceq 'water-kinematic-interaction-control-v1' -and $m.routeSha256 -ceq $Plan.routeSource.sha256 -and $m.processId -eq $owned.processId -and $owned.runNonce -ceq $Plan.runNonce -and $owned.hostType -ceq $HostType) 'Actual route/owned host mismatch'
		KC-Require ($m.routeSamples -eq 1801 -and $m.admittedSamples -eq 1801 -and $m.commands.Count -eq 1801) 'Full original frozen route not admitted';$frozen=KC-Read (Join-Path $lane.root 'kinematic-route.json');KC-Require ((KC-Pin $lane.root 'kinematic-route.json').sha256 -ceq $Plan.routeSource.sha256 -and $frozen.samples.Count -eq 1801) 'Frozen lane route bytes changed';$ids=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
		for($i=0;$i -lt 1801;$i++){$c=$m.commands[$i];$r=$c.nativeAdmission;KC-Require ($r.status -cin @('Accepted','Success') -and $r.commandId -cmatch '^[1-9][0-9]*$' -and $ids.Add($r.commandId) -and [ulong]$c.relativeTick -eq $i -and [ulong]$c.requestedCorrelationId -eq ($i+1) -and ([ulong]$r.correlationId -eq 0 -or [ulong]$r.correlationId -eq [ulong]$c.requestedCorrelationId) -and $r.effectiveTick -ceq $c.requestedEffectiveTick -and [ulong]$r.effectiveTick -eq ([ulong]$m.startProviderTick+$i) -and [ulong]$c.observedProviderTickAtEnqueue -lt [ulong]$r.effectiveTick) 'Actual ordered admission/tick/correlation missing';$pose=$frozen.samples[$i].canonicalPose;for($k=0;$k -lt 3;$k++){KC-Require ([single]$c.targetPose.position[$k] -eq [single]$pose.position.offsetMetres[$k]) 'Requested target differs from exact frozen route'};foreach($pair in @(@(0,1),@(1,2),@(2,3),@(3,0))){KC-Require ([single]$c.targetPose.rotationXyzw[$pair[0]] -eq [single]$pose.rotation[$pair[1]]) 'Requested quaternion differs from frozen wxyz route'} }
		$omitted=@($m.commands|Where-Object {$_.nativeAdmission.correlationId -ceq '0'}).Count;$result.actualOmittedCorrelationCount=$omitted;$result.correlationEchoGrade=if($omitted){'UnverifiedCurrentAbiOmittedNumericEcho'}else{'ObservedMatchingNumericEcho'};$result.commandAdmissionGrade='ObservedNativeKinematicAdmissions';$result.grade='ObservedNativeKinematicAdmissionsOnly';$result.observedBodySnapshotCount=$m.actualBodySnapshots.Count;$result.issues+='Requested correlations are input provenance only when receipt echo is zero; no correlation-joined completion is established';$result.issues+='No per-command terminal getter in managed Physics ABI; extracted pose is not command application/contact/visual proof'
	}catch{$result.issues+=,$_.Exception.Message};return $result
}
function Test-WaterKinematicInteractionCompile {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan)
	# This compiles only the copied fixture project against that install's actual
	# facade/analyzer. It neither builds the engine nor launches a native host.
	foreach($pin in $Plan.inputs){$current=KC-Pin $Plan.project $pin.path;KC-Require ($null -ne $current -and $current.sha256 -ceq $pin.sha256) ('Actual authored/assembly input changed '+$pin.path)}
	$dotnet=Join-Path $Plan.install 'Editor/DotNet/dotnet.exe';KC-Require (Test-Path $dotnet -PathType Leaf) 'Installed bundled SDK missing'
	$workspaceModule=Import-Module $Plan.importPreparation.path -PassThru
	$workspace=& $workspaceModule {param($p) Test-WaterControlManagedWorkspace $p} $Plan
	$initialProof=Join-Path $Plan.root 'managed-initial-template-compile.json'
	if($workspace.kind -cne 'ExactCopiedTemplate'){KC-Require (Test-Path $initialProof) 'Generated workspace requires prior exact initial-template compile';$proof=KC-Read $initialProof;KC-Require ($proof.templateSha256 -ceq $Plan.generatedWorkspace.initial.sha256 -and $proof.exitCode -eq 0) 'Initial template compile provenance mismatch'}
	$log=Join-Path $Plan.root 'managed-compile.log'
	& $dotnet build (Join-Path $Plan.project 'Assembly-CSharp.csproj') --nologo --verbosity minimal *> $log
	KC-Require ($LASTEXITCODE -eq 0) ('Installed facade compile failed; see '+$log)
	if($workspace.kind -ceq 'ExactCopiedTemplate' -and !(Test-Path $initialProof)){KC-Write $initialProof @{templateSha256=$Plan.generatedWorkspace.initial.sha256;exitCode=0;scope='Exact copied initial template compile before native editor launch'}}
	return @{scope='Actual copied installed managed project only';exitCode=0;log=$log}
}
function Invoke-WaterKinematicInteractionPilot {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType='EditorGameView',[ValidateRange(1024,65535)][int]$Port=43480,[ValidateRange(60,1800)][int]$TimeoutSeconds=180,[switch]$TemporalCoverage,[ValidateRange(0,3600)][uint64]$PinnedStartTick=0,[switch]$CurrentOnlyReference,[string]$PostTerminalCaptureReceipt='')
	KC-Init $Plan.tools;KC-Require ($IsWindows -and $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -ceq '1') 'Explicit Windows native acceptance opt-in required'
	foreach($pin in $Plan.inputs){$now=KC-Pin $Plan.project $pin.path;KC-Require ($null -ne $now -and $now.sha256 -ceq $pin.sha256) ('Prepared input changed: '+$pin.path)}
	foreach($pin in $Plan.installed){$now=KC-Pin $Plan.install $pin.path;KC-Require ($null -ne $now -and $now.sha256 -ceq $pin.sha256) ('Installed source changed: '+$pin.path)}
	$null=Test-WaterKinematicInteractionCompile $Plan
	$lane=@($Plan.lanes|Where-Object hostType -CEQ $HostType)[0];KC-Require (!(Test-Path (Join-Path $lane.root 'pilot-start.json'))) 'Create-once lane already attempted; make a fresh plan'
	KC-Require (@(Get-ChildItem -LiteralPath $lane.root -File -Filter 'water-kinematic-control*.json').Count -eq 0) 'Lane contains preexisting mutable or terminal evidence; create a fresh plan'
	KC-Require ((KC-Pin $lane.root 'kinematic-route.json').sha256 -ceq $lane.route.sha256) 'Frozen lane route changed';KC-Write (Join-Path $lane.root 'pilot-start.json') @{runNonce=$Plan.runNonce;hostType=$HostType;grade='Unverified'}
	$envs=& $script:KCPool {param($p,$r) Get-WaterPoolEnvironment $p $r} $Plan $lane.root
	foreach($key in @('TERRAENGINE_WATER_SAMPLE_ROOT','TERRAENGINE_WATER_PREVIEW_PLAN','TERRAENGINE_WATER_PREVIEW_RUN_NONCE','TERRAENGINE_WATER_PREVIEW_BODY_ID')){$envs[$key]=''}
	$envs.TERRAENGINE_WATER_KINEMATIC_CONTROL_ROUTE_SHA256=$lane.route.sha256;$envs.TERRAENGINE_WATER_KINEMATIC_CONTROL_ROOT=$lane.root;$envs.TERRAENGINE_WATER_KINEMATIC_CONTROL_RUN_NONCE=$Plan.runNonce;$envs.TERRAENGINE_WATER_KINEMATIC_CONTROL_HOST_TYPE=$HostType
	$envs.TERRAENGINE_WATER_KINEMATIC_TEMPORAL_COVERAGE = if($TemporalCoverage){'1'}else{'0'}
	# Only explicit arguments override inherited test controls. Ordinary callers
	# retain their prior behavior and the C# fixture validates the actual input.
	if($PSBoundParameters.ContainsKey('PinnedStartTick')){
		KC-Require ($PinnedStartTick -eq 0 -or $PinnedStartTick -ge 64) 'Pinned start tick must be0(unset) or64..3600'
		$envs.TERRAENGINE_WATER_KINEMATIC_START_TICK=if($PinnedStartTick){[string]$PinnedStartTick}else{''}
	}
	if($PSBoundParameters.ContainsKey('CurrentOnlyReference')){
		KC-Require (!$CurrentOnlyReference -or $TemporalCoverage) 'Current-only comparison requires the actual temporal coverage path'
		$envs.TERRAENGINE_WATER_COMPARE_CURRENT_ONLY=if($CurrentOnlyReference){'1'}else{'0'}
	}
	$out=@{hostType=$HostType;grade='Unverified';export=$null;process=$null;evidence=$null;failure=$null}
	try{
		if($HostType -ceq 'EditorGameView'){
			KC-Require (@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue).Count -eq 0) 'Owned editor needs a free port'
			$prefs=Join-Path $lane.root 'preferences.json';KC-Write $prefs @{recentProjects=@();autoBuildScripts=$true;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true;renderDebugDiagnostics=$true};$envs.TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs
			$template=Join-Path $Plan.install 'Editor/Project/Templates/UserSettings';$settings=Join-Path $Plan.project 'UserSettings';if((Test-Path $template)-and !(Test-Path $settings)){Copy-Item -LiteralPath $template -Destination $settings -Recurse}
			$owner=& $script:KCHosts {param($p,$r,$e) Start-WaterHost (Join-Path $p.install 'Editor/TerraEngine-Editor.exe') @('--project',$p.project) $r $e} $Plan $lane.root $envs
			$lane.expectedProcessId=$owner.process.Id;$out.ownerProcessId=$owner.process.Id
			try{
				KC-Write (Join-Path $lane.root 'owned-host-start.json') @{runNonce=$Plan.runNonce;hostType=$HostType;processId=$owner.process.Id;processStartUtc=$owner.process.StartTime.ToUniversalTime().ToString('O')}
				$s=@{port=$Port;log=(Join-Path $lane.root 'rpc.jsonl')}
				$null=KC-Wait $owner 'exact owned project' {$listen=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue);if($listen.Count -ne 1 -or $listen[0].OwningProcess -ne $owner.process.Id){return};$v=(KC-Rpc $s 'project.state').data;if($v.projectRoot -ieq $Plan.project -and !$v.assetImportsActive){$v}}
				$assets=@(Get-ChildItem (Join-Path $Plan.project 'Assets') -File|Where-Object Extension -in '.obj','.tmat','.tewaterdepth');foreach($a in $assets){$null=KC-Rpc $s 'asset.import' @{path=('Assets/'+$a.Name);force=$false}}
				$count=@($assets|Where-Object Extension -CEQ '.obj').Count
				$null=KC-Wait $owner 'ordinary cooked imports' {$v=(KC-Rpc $s 'project.state').data;if(!$v.assetImportsActive -and @(Get-ChildItem (Join-Path $Plan.project 'Build/Assets') -Filter '*.temf' -ErrorAction SilentlyContinue).Count -eq $count){$v}}
				$null=KC-Rpc $s 'scene.open' @{path=$Plan.scene}
				$null=KC-Wait $owner 'actual managed publication' {$v=(KC-Rpc $s 'script.status').data;if($v.loadedOutput.published -and $v.loadedOutput.identity){$v}}
				$null=KC-Rpc $s 'play.enter' @{expectedState='stopped'}
				$null=KC-Wait $owner 'actual managed body-control checkpoint' {$file=KC-TerminalPath $lane $Plan.runNonce $HostType;if($file){KC-Read $file}} $TimeoutSeconds
				$null=KC-Rpc $s 'play.exit'
			}finally{$out.process=& $script:KCHosts {param($o) Close-WaterHost $o} $owner}
		}else{
			# Ordinary export is real work, not a package manufactured by the fixture.
			$package=Join-Path $Plan.root 'Package';KC-Require (!(Test-Path $package)) 'Fresh export package required'
			KC-Require ((Get-FileHash $Plan.importPreparation.path -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $Plan.importPreparation.sha256) 'Pinned import preparer changed'
			$prepModule=Import-Module $Plan.importPreparation.path -PassThru
			$out.importPreparation=& $prepModule {param($p,$port) Invoke-WaterControlImportPreparation -Plan $p -Port $port} $Plan $Port
			KC-Require ($out.importPreparation.grade -ceq 'ObservedOwnedEditorImportPreparation') 'Actual fresh-copy editor imports unavailable; do not export unprepared assets'
			$exportRoot=Join-Path $Plan.root 'Export';$processRoot=Join-Path $Plan.root 'ExportProcess'
			$export=& $script:KCHosts {param($p,$dest,$e,$r) Start-WaterHost (Join-Path $p.install 'Editor/TerraEngine-Export.exe') @('--project',$p.project,'--profile',$p.profile,'--output',$dest,'--evidence',$e,'--run-id',$p.runNonce) $r} $Plan $package $exportRoot $processRoot
			$finished=$export.process.WaitForExit($TimeoutSeconds*1000);$out.export=& $script:KCHosts {param($o) Close-WaterHost $o} $export
			KC-Require ($finished -and $out.export.exitCode -eq 0 -and !$out.export.forced) 'Ordinary managed export failed or timed out'
			$receipt=KC-Read (Join-Path $exportRoot 'export-result.json');$archive=[IO.Path]::GetFullPath([string]$receipt.package.archivePath);$launcher=[IO.Path]::ChangeExtension($archive,'.exe')
			KC-Require ($receipt.success -and (Test-Path $archive -PathType Leaf) -and [IO.Path]::GetDirectoryName($launcher) -ieq $package -and (Test-Path $launcher -PathType Leaf)) 'Actual exporter did not name the owned normal launcher'
			$owner=& $script:KCHosts {param($e,$r,$v) Start-WaterHost $e @() $r $v} $launcher $lane.root $envs
			$lane.expectedProcessId=$owner.process.Id;$out.ownerProcessId=$owner.process.Id
			try{KC-Write (Join-Path $lane.root 'owned-host-start.json') @{runNonce=$Plan.runNonce;hostType=$HostType;processId=$owner.process.Id;processStartUtc=$owner.process.StartTime.ToUniversalTime().ToString('O')};$null=KC-Wait $owner 'runtime native body-control checkpoint' {$file=KC-TerminalPath $lane $Plan.runNonce $HostType;if($file){KC-Read $file}} $TimeoutSeconds;if($PostTerminalCaptureReceipt){
				# Keep this exact owned world running; only the external file observer
				# can finish after genuine late-window submitted/fenced readbacks.
				$late=KC-Wait $owner 'same-process late capture receipt' {if(Test-Path -LiteralPath $PostTerminalCaptureReceipt){KC-Read $PostTerminalCaptureReceipt}} $TimeoutSeconds
				KC-Require ($late.runNonce -ceq $Plan.runNonce -and $late.grade -ceq 'ObservedCompletedCaptureReceiptsOnly') 'Late capture observer failed or returned foreign receipt'
			}}finally{$out.process=& $script:KCHosts {param($o) Close-WaterHost $o} $owner}
		}
		$out.evidence=Get-WaterKinematicInteractionEvidence $Plan $HostType
		# Query success deliberately does not upgrade native display/output proof.
		KC-Require (!$out.process.forced -and $out.process.exitCode -eq 0) 'Owned normal host did not exit cleanly'
	}catch{$out.failure=$_.Exception.Message}
	KC-Write (Join-Path $lane.root 'pilot-result.json') $out;return $out
}
Export-ModuleMember -Function New-WaterKinematicInteractionPlan,Get-WaterKinematicInteractionEvidence,Invoke-WaterKinematicInteractionPilot,Test-WaterKinematicInteractionCompile
