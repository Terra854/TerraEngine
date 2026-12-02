#requires -Version 7.4
# Import/planning/grading launch nothing. Only explicit Invoke with native opt-in
# owns a normal installed host; all missing GPU/depth-owner evidence stays open.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$script:BodiesModulePath=$PSCommandPath
function BC-Require($Condition,[string]$Message){if(!$Condition){throw $Message}}
function BC-Init([string]$ToolRoot){
	$ToolRoot=(Resolve-Path -LiteralPath $ToolRoot).Path
	$script:BCFiles=Import-Module (Join-Path $ToolRoot 'WaterProbeFiles.psm1') -PassThru
	$script:BCHosts=Import-Module (Join-Path $ToolRoot 'WaterProbeHosts.psm1') -PassThru
	$script:BCPool=Import-Module (Join-Path $ToolRoot 'WaterPoolReplay.psm1') -PassThru
}
function BC-Read($Path){& $script:BCFiles {param($p) Read-WaterProbeJson $p} $Path}
function BC-Write($Path,$Value){& $script:BCFiles {param($p,$v) Write-WaterProbeJson $p $v} $Path $Value}
# Boot-named files are atomically published once, only after collection ends.
# The legacy mutable checkpoint is intentionally not consumed by this protocol.
function BC-TerminalPath($Lane,[string]$RunNonce,[string]$HostType){
	$paths=@(Get-ChildItem -LiteralPath $Lane.root -File -Filter 'water-bodies-control-*.json'|Where-Object {$_.Name -cmatch '^water-bodies-control-[0-9a-f]{32}\.json$'})
	if($paths.Count -eq 0){return $null}
	BC-Require ($paths.Count -eq 1) 'Multiple terminal boot checkpoints in one create-once lane'
	$path=$paths[0].FullName;$value=BC-Read $path
	BC-Require ($value.bootId -is [string] -and $paths[0].BaseName -ceq ('water-bodies-control-'+$value.bootId) -and $value.runNonce -ceq $RunNonce -and $value.hostType -ceq $HostType -and $value.checkpointPolicy -ceq 'CreateOnceTerminal' -and $value.status -cin @('Collected','Failed','Unverified')) 'Terminal checkpoint filename/run/host/policy mismatch'
	return $path
}
function BC-Pin($Root,$Relative){& $script:BCFiles {param($r,$p) Get-WaterProbeArtifact $r $p} $Root $Relative}
function BC-Rpc($Session,$Name,$Arguments=@{}){& $script:BCPool {param($s,$n,$a) Invoke-WaterPoolTool $s.port $n $a $s.log} $Session $Name $Arguments}
function BC-Wait($Owner,$Stage,$Check,[int]$Seconds=120){& $script:BCPool {param($o,$s,$c,$t) Wait-WaterPoolCondition $o.process $s $c $t} $Owner $Stage $Check $Seconds}
function New-WaterBodiesControlPlan {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$FixtureRoot,[Parameter(Mandatory)][string]$WaterToolRoot,[Parameter(Mandatory)][string]$OutputDirectory,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,[string]$ManagedFixture)
	if (!$ManagedFixture) { $ManagedFixture = Join-Path $InstallRoot 'Tests/Fixtures/Water/BodyControl/WaterBodiesControlFixture.cs' }
	BC-Init $WaterToolRoot
	# The existing original Pool planner enforces source pins, safe fresh/disjoint
	# copies and installed shader/facade provenance. It launches nothing.
	$p=& $script:BCPool {param($i,$f,$o,$u) New-WaterPoolRunPlan -InstallRoot $i -FixtureRoot $f -OutputDirectory $o -AdapterUuid $u -FixtureId 'pool-swimming'} $InstallRoot $FixtureRoot $OutputDirectory $AdapterUuid
	$template=BC-Read (Join-Path $p.install 'Tests/Tools/Correctness/Fixtures/ManagedExportProject/Assets/Scenes/Startup.tescene')
	$scene=BC-Read (Join-Path $p.project $p.selected.scene);$body=@($scene.objects|Where-Object uuid -CEQ 'c2000000000000000000000000000002');BC-Require ($body.Count -eq 1) 'Original Swimming body absent'
	$scriptComponent=$template.objects[1].components.Script;$bindings=@($scriptComponent.BindingsJson|ConvertFrom-Json -AsHashtable);BC-Require ($bindings.Count -eq 1) 'Actual script template changed';$bindings[0].className='WaterBodiesControlFixture';$bindings[0].bindingId='e5400000000000000000000000000001';$scriptComponent.BindingsJson=ConvertTo-Json -InputObject $bindings -Depth 30 -Compress;$body[0].components.Script=$scriptComponent
	$scenePath='Assets/Scenes/WaterBodiesControl.tescene';BC-Write (Join-Path $p.project $scenePath) $scene
	$game=BC-Read (Join-Path $p.project 'game.json');$game.startupScene='Scenes/WaterBodiesControl.tescene';$game.gameId='water-bodies-control-'+$p.runNonce;BC-Write (Join-Path $p.project 'game.json') $game
	$profile=BC-Read $p.variants[0].profile;$profile.id='WaterBodiesControl';$profile.name=$profile.id;$profile.startupScene=$game.startupScene;$profile.enableManagedCompilation=$true;$profile.includedScenes=@($game.startupScene);$profilePath=Join-Path $p.project 'BuildProfiles/WaterBodiesControl.json';BC-Write $profilePath $profile
	$scripts=Join-Path $p.project 'Assets/Scripts';$bootstrap=Join-Path $scripts 'WaterRendererProbeScript.cs';if(Test-Path $bootstrap){Remove-Item -LiteralPath $bootstrap};Copy-Item -LiteralPath (Resolve-Path $ManagedFixture).Path -Destination (Join-Path $scripts 'WaterBodiesControlFixture.cs')
	# Original Pool static inputs do not alter project Physics defaults. Preserve
	# genuine Interaction primary fixed-step settings for this discrete provider lane.
	$physics=Join-Path (Split-Path $FixtureRoot -Parent) 'Interaction/project/ProjectSettings/PhysicsSettings.json';BC-Require (Test-Path $physics) 'Real Interaction fixed-step physics settings missing';Copy-Item -LiteralPath $physics -Destination (Join-Path $p.project 'ProjectSettings/PhysicsSettings.json')
	$lanes=@();foreach($type in @('EditorGameView','ExportedRuntime')){$r=Join-Path $p.root $type;$null=[IO.Directory]::CreateDirectory($r);$lanes+=,@{hostType=$type;root=$r}}
	$inputs=@();foreach($f in Get-ChildItem $p.project -File -Recurse){$rel=[IO.Path]::GetRelativePath($p.project,$f.FullName).Replace('\','/');if($rel -match '^(Assets/|ProjectSettings/|BuildProfiles/)' -or $rel -eq 'game.json' -or $rel -match '^Build/Assembly-CSharp/References/'){$inputs+=,(BC-Pin $p.project $rel)}}
	$installed=@($p.installed);foreach($rel in @('Editor/DotNet/dotnet.exe')){$installed+=,(BC-Pin $p.install $rel)}
	$prep=(Resolve-Path (Join-Path $WaterToolRoot 'WaterControlImportPreparation.psm1')).Path
	$plan=@{schemaVersion=1;fixtureId='water-bodies-control-plan-v1';grade='Unverified';runNonce=$p.runNonce;install=$p.install;fixture=$p.fixture;tools=(Resolve-Path $WaterToolRoot).Path;root=$p.root;project=$p.project;adapterUuid=$p.adapterUuid;scene=$scenePath;profile=$profilePath;lanes=$lanes;inputs=$inputs;installed=$installed;bodyObjectId=$body[0].uuid;generatedWorkspace=@{initial=BC-Pin $p.project 'Assembly-CSharp.csproj';policy='CheckedStockGeneratedWorkspace'};importPreparation=@{path=$prep;sha256=(Get-FileHash $prep -Algorithm SHA256).Hash.ToLowerInvariant()};nativeOutputGrade='Unverified';clockPolicy='Actual primary provider fixed steps; managed requests next actual published tick. No wall-clock substitution.';moduleSha256=(Get-FileHash $script:BodiesModulePath -Algorithm SHA256).Hash.ToLowerInvariant()}
	BC-Write (Join-Path $p.root 'body-control-plan.json') $plan;return $plan
}
function Get-WaterBodiesControlEvidence {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[Parameter(Mandatory)][ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType)
	BC-Init $Plan.tools;$result=@{grade='Unverified';authoringGrade='Unverified';wetImpulseGrade='Unverified';dryGrade='Unverified';staleGrade='Unverified';nativeOutputGrade='Unverified';issues=@();artifact=$null}
	try{
		$lane=@($Plan.lanes|Where-Object hostType -CEQ $HostType)[0];$file=BC-TerminalPath $lane $Plan.runNonce $HostType;BC-Require ($null -ne $file) 'No exact native body checkpoint';$m=BC-Read $file;$result.artifact=BC-Pin $lane.root ([IO.Path]::GetFileName($file));BC-Require ($m.fixtureId -ceq 'water-bodies-control-native-v1' -and $m.bodyObjectId -ceq $Plan.bodyObjectId) 'Wrong actual fixture/body';$result.terminalStatus=$m.status;$owned=BC-Read (Join-Path $lane.root 'owned-host-start.json');BC-Require ($owned.runNonce -ceq $Plan.runNonce -and $owned.hostType -ceq $HostType -and [int]$owned.processId -gt 0 -and [int]$m.processId -eq [int]$owned.processId) 'Terminal process differs from actual owned host'
		BC-Require ($m.commitAdmission.status -ceq 'Pending' -and $m.commitAdmission.requestId -cmatch '^[1-9][0-9]*$' -and $m.commitTerminal.status -ceq 'Committed' -and $m.commitAdmission.requestId -ceq $m.commitTerminal.requestId -and $m.rejectAdmission.status -ceq 'Pending' -and $m.rejectAdmission.requestId -cmatch '^[1-9][0-9]*$' -and $m.rejectAdmission.requestId -ceq $m.rejectTerminal.requestId -and $m.rejectTerminal.status -ceq 'Rejected' -and $null -ne $m.afterCommit -and $null -ne $m.afterReject) 'Native committed/rejected edit proof incomplete'
		foreach($key in @('sceneGeneration','objectGeneration','componentGeneration','transformRevision','authoringLease')){BC-Require ($m.afterCommit[$key] -ceq $m.afterReject[$key]) 'Rejected complete body candidate changed accepted identity/lease'}
		$result.authoringGrade='ObservedCommittedAndRejectedBodyEdits'
		$applied=@($m.impulses|Where-Object {$_.kind -ceq 'wet-next-step' -and $_.latest.status -ceq 'Applied'})
		foreach($a in $applied){BC-Require ($a.nativeSample.isWet -is [bool] -and $a.nativeSample.isWet -and [double]$a.nativeSample.surfaceOffsetY -eq .8 -and [double]$a.nativeSample.bottomDepthMetres -eq 1.75) 'Committed native authored level/depth sample missing';foreach($key in @('sceneGeneration','publicationRevision','epoch','tick')){BC-Require ($a.nativeSample.publication[$key] -ceq $a.expected[$key]) 'Native sample/request publication mismatch'};$r=$a.latest;BC-Require ($r.reason -ceq 'None' -and $a.admission.status -cin @('Pending','PendingResources') -and $r.requestId -cmatch '^[1-9][0-9]*$' -and $r.requestId -ceq $a.admission.requestId -and $r.appliedTick -ceq $r.targetTick -and [ulong]$r.targetTick -eq ([ulong]$a.expected.tick+1) -and $r.appliedEpoch -ceq $a.expected.epoch -and $r.appliedEpoch -ceq $r.committedPublication.epoch -and [ulong]$r.appliedTick -le [ulong]$r.committedPublication.tick -and $r.body.objectIdFirst -ceq $a.body.objectIdFirst -and $r.body.objectIdSecond -ceq $a.body.objectIdSecond) 'Actual Applied identity/tick/key mismatch';foreach($key in @('objectIdFirst','objectIdSecond','sceneGeneration','objectGeneration','componentGeneration','authoredRevision','transformRevision')){BC-Require ($r.body[$key] -ceq $a.body[$key]) 'Applied receipt changed exact body owner'};BC-Require ($r.committedPublication.sceneGeneration -ceq $a.expected.sceneGeneration -and [double]::IsFinite([double]$r.appliedSeconds) -and [double]$r.appliedSeconds -le [double]$r.committedPublication.seconds) 'Applied scene/time differs from actual publication'}
		if($applied.Count){$result.wetImpulseGrade='ObservedNativeAppliedLocalImpulse'}else{$result.issues+='No actual native Applied receipt; pending/stale/cold diagnostics retained'}
		if(@($m.impulses|Where-Object {$_.kind -ceq 'dry' -and $_.latest.status -ceq 'Dry' -and $_.latest.reason -ceq 'Dry'}).Count){$result.dryGrade='ObservedDryReceipt'}
		if(@($m.impulses|Where-Object {$_.kind -ceq 'stale-publication' -and $_.latest.status -ceq 'Stale' -and $_.latest.reason -cin @('StaleEpoch','StalePublication')}).Count){$result.staleGrade='ObservedStaleReceipt'}
		BC-Require (@($m.impulses|Where-Object {$_.kind -cne 'wet-next-step' -and $_.latest.status -ceq 'Applied'}).Count -eq 0) 'Negative request applied'
		if($m.status -ceq 'Collected' -and $result.wetImpulseGrade -ceq 'ObservedNativeAppliedLocalImpulse' -and $result.dryGrade -ceq 'ObservedDryReceipt' -and $result.staleGrade -ceq 'ObservedStaleReceipt'){$result.grade='ObservedNativeBodyControlReceipts'}
	}catch{$result.issues+=,$_.Exception.Message};return $result
}
function Test-WaterBodiesControlCompile {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan)
	# This compiles only the copied fixture project against that install's actual
	# facade/analyzer. It neither builds the engine nor launches a native host.
	foreach($pin in $Plan.inputs){$current=BC-Pin $Plan.project $pin.path;BC-Require ($null -ne $current -and $current.sha256 -ceq $pin.sha256) ('Actual authored/assembly input changed '+$pin.path)}
	$dotnet=Join-Path $Plan.install 'Editor/DotNet/dotnet.exe';BC-Require (Test-Path $dotnet -PathType Leaf) 'Installed bundled SDK missing'
	$workspaceModule=Import-Module $Plan.importPreparation.path -PassThru
	$workspace=& $workspaceModule {param($p) Test-WaterControlManagedWorkspace $p} $Plan
	$initialProof=Join-Path $Plan.root 'managed-initial-template-compile.json'
	if($workspace.kind -cne 'ExactCopiedTemplate'){BC-Require (Test-Path $initialProof) 'Generated workspace requires prior exact initial-template compile';$proof=BC-Read $initialProof;BC-Require ($proof.templateSha256 -ceq $Plan.generatedWorkspace.initial.sha256 -and $proof.exitCode -eq 0) 'Initial template compile provenance mismatch'}
	$log=Join-Path $Plan.root 'managed-compile.log'
	& $dotnet build (Join-Path $Plan.project 'Assembly-CSharp.csproj') --nologo --verbosity minimal *> $log
	BC-Require ($LASTEXITCODE -eq 0) ('Installed facade compile failed; see '+$log)
	if($workspace.kind -ceq 'ExactCopiedTemplate' -and !(Test-Path $initialProof)){BC-Write $initialProof @{templateSha256=$Plan.generatedWorkspace.initial.sha256;exitCode=0;scope='Exact copied initial template compile before native editor launch'}}
	return @{scope='Actual copied installed managed project only';exitCode=0;log=$log}
}
function Invoke-WaterBodiesControlPilot {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType='EditorGameView',[ValidateRange(1024,65535)][int]$Port=43480,[ValidateRange(60,1800)][int]$TimeoutSeconds=180)
	BC-Init $Plan.tools;BC-Require ($IsWindows -and $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -ceq '1') 'Explicit Windows native acceptance opt-in required'
	foreach($pin in $Plan.inputs){$now=BC-Pin $Plan.project $pin.path;BC-Require ($null -ne $now -and $now.sha256 -ceq $pin.sha256) ('Prepared input changed: '+$pin.path)}
	foreach($pin in $Plan.installed){$now=BC-Pin $Plan.install $pin.path;BC-Require ($null -ne $now -and $now.sha256 -ceq $pin.sha256) ('Installed source changed: '+$pin.path)}
	$null=Test-WaterBodiesControlCompile $Plan
	$lane=@($Plan.lanes|Where-Object hostType -CEQ $HostType)[0];BC-Require (!(Test-Path (Join-Path $lane.root 'pilot-start.json'))) 'Create-once lane already attempted; make a fresh plan'
	BC-Require (@(Get-ChildItem -LiteralPath $lane.root -File -Filter 'water-bodies-control*.json').Count -eq 0) 'Lane contains preexisting mutable or terminal evidence; create a fresh plan'
	BC-Write (Join-Path $lane.root 'pilot-start.json') @{runNonce=$Plan.runNonce;hostType=$HostType;grade='Unverified'}
	$envs=& $script:BCPool {param($p,$r) Get-WaterPoolEnvironment $p $r} $Plan $lane.root
	foreach($key in @('TERRAENGINE_WATER_SAMPLE_ROOT','TERRAENGINE_WATER_PREVIEW_PLAN','TERRAENGINE_WATER_PREVIEW_RUN_NONCE','TERRAENGINE_WATER_PREVIEW_BODY_ID')){$envs[$key]=''}
	$envs.TERRAENGINE_WATER_BODY_CONTROL_ROOT=$lane.root;$envs.TERRAENGINE_WATER_BODY_CONTROL_RUN_NONCE=$Plan.runNonce;$envs.TERRAENGINE_WATER_BODY_CONTROL_HOST_TYPE=$HostType
	$out=@{hostType=$HostType;grade='Unverified';export=$null;process=$null;evidence=$null;failure=$null}
	try{
		if($HostType -ceq 'EditorGameView'){
			BC-Require (@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue).Count -eq 0) 'Owned editor needs a free port'
			$prefs=Join-Path $lane.root 'preferences.json';BC-Write $prefs @{recentProjects=@();autoBuildScripts=$true;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true;renderDebugDiagnostics=$true};$envs.TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs
			$template=Join-Path $Plan.install 'Editor/Project/Templates/UserSettings';$settings=Join-Path $Plan.project 'UserSettings';if((Test-Path $template)-and !(Test-Path $settings)){Copy-Item -LiteralPath $template -Destination $settings -Recurse}
			$owner=& $script:BCHosts {param($p,$r,$e) Start-WaterHost (Join-Path $p.install 'Editor/TerraEngine-Editor.exe') @('--project',$p.project) $r $e} $Plan $lane.root $envs
			$lane.expectedProcessId=$owner.process.Id;$out.ownerProcessId=$owner.process.Id
			try{
				BC-Write (Join-Path $lane.root 'owned-host-start.json') @{runNonce=$Plan.runNonce;hostType=$HostType;processId=$owner.process.Id;processStartUtc=$owner.process.StartTime.ToUniversalTime().ToString('O')}
				$s=@{port=$Port;log=(Join-Path $lane.root 'rpc.jsonl')}
				$null=BC-Wait $owner 'exact owned project' {$listen=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue);if($listen.Count -ne 1 -or $listen[0].OwningProcess -ne $owner.process.Id){return};$v=(BC-Rpc $s 'project.state').data;if($v.projectRoot -ieq $Plan.project -and !$v.assetImportsActive){$v}}
				$assets=@(Get-ChildItem (Join-Path $Plan.project 'Assets') -File|Where-Object Extension -in '.obj','.tmat','.tewaterdepth');foreach($a in $assets){$null=BC-Rpc $s 'asset.import' @{path=('Assets/'+$a.Name);force=$false}}
				$count=@($assets|Where-Object Extension -CEQ '.obj').Count
				$null=BC-Wait $owner 'ordinary cooked imports' {$v=(BC-Rpc $s 'project.state').data;if(!$v.assetImportsActive -and @(Get-ChildItem (Join-Path $Plan.project 'Build/Assets') -Filter '*.temf' -ErrorAction SilentlyContinue).Count -eq $count){$v}}
				$null=BC-Rpc $s 'scene.open' @{path=$Plan.scene}
				$null=BC-Wait $owner 'actual managed publication' {$v=(BC-Rpc $s 'script.status').data;if($v.loadedOutput.published -and $v.loadedOutput.identity){$v}}
				$null=BC-Rpc $s 'play.enter' @{expectedState='stopped'}
				$null=BC-Wait $owner 'actual managed body-control checkpoint' {$file=BC-TerminalPath $lane $Plan.runNonce $HostType;if($file){BC-Read $file}} $TimeoutSeconds
				$null=BC-Rpc $s 'play.exit'
			}finally{$out.process=& $script:BCHosts {param($o) Close-WaterHost $o} $owner}
		}else{
			# Ordinary export is real work, not a package manufactured by the fixture.
			$package=Join-Path $Plan.root 'Package';BC-Require (!(Test-Path $package)) 'Fresh export package required'
			BC-Require ((Get-FileHash $Plan.importPreparation.path -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $Plan.importPreparation.sha256) 'Pinned import preparer changed'
			$prepModule=Import-Module $Plan.importPreparation.path -PassThru
			$out.importPreparation=& $prepModule {param($p,$port) Invoke-WaterControlImportPreparation -Plan $p -Port $port} $Plan $Port
			BC-Require ($out.importPreparation.grade -ceq 'ObservedOwnedEditorImportPreparation') 'Actual fresh-copy editor imports unavailable; do not export unprepared assets'
			$exportRoot=Join-Path $Plan.root 'Export';$processRoot=Join-Path $Plan.root 'ExportProcess'
			$export=& $script:BCHosts {param($p,$dest,$e,$r) Start-WaterHost (Join-Path $p.install 'Editor/TerraEngine-Export.exe') @('--project',$p.project,'--profile',$p.profile,'--output',$dest,'--evidence',$e,'--run-id',$p.runNonce) $r} $Plan $package $exportRoot $processRoot
			$finished=$export.process.WaitForExit($TimeoutSeconds*1000);$out.export=& $script:BCHosts {param($o) Close-WaterHost $o} $export
			BC-Require ($finished -and $out.export.exitCode -eq 0 -and !$out.export.forced) 'Ordinary managed export failed or timed out'
			$receipt=BC-Read (Join-Path $exportRoot 'export-result.json');$archive=[IO.Path]::GetFullPath([string]$receipt.package.archivePath);$launcher=[IO.Path]::ChangeExtension($archive,'.exe')
			BC-Require ($receipt.success -and (Test-Path $archive -PathType Leaf) -and [IO.Path]::GetDirectoryName($launcher) -ieq $package -and (Test-Path $launcher -PathType Leaf)) 'Actual exporter did not name the owned normal launcher'
			$owner=& $script:BCHosts {param($e,$r,$v) Start-WaterHost $e @() $r $v} $launcher $lane.root $envs
			$lane.expectedProcessId=$owner.process.Id;$out.ownerProcessId=$owner.process.Id
			try{BC-Write (Join-Path $lane.root 'owned-host-start.json') @{runNonce=$Plan.runNonce;hostType=$HostType;processId=$owner.process.Id;processStartUtc=$owner.process.StartTime.ToUniversalTime().ToString('O')};$null=BC-Wait $owner 'runtime native body-control checkpoint' {$file=BC-TerminalPath $lane $Plan.runNonce $HostType;if($file){BC-Read $file}} $TimeoutSeconds}finally{$out.process=& $script:BCHosts {param($o) Close-WaterHost $o} $owner}
		}
		$out.evidence=Get-WaterBodiesControlEvidence $Plan $HostType
		# Query success deliberately does not upgrade native display/output proof.
		BC-Require (!$out.process.forced -and $out.process.exitCode -eq 0) 'Owned normal host did not exit cleanly'
	}catch{$out.failure=$_.Exception.Message}
	BC-Write (Join-Path $lane.root 'pilot-result.json') $out;return $out
}
Export-ModuleMember -Function New-WaterBodiesControlPlan,Get-WaterBodiesControlEvidence,Invoke-WaterBodiesControlPilot,Test-WaterBodiesControlCompile
