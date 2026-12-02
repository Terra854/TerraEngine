#requires -Version 7.4
# Import/planning/grading launch nothing. Only explicit Invoke with native opt-in
# owns a normal installed host; all missing GPU/depth-owner evidence stays open.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$script:SamplingModulePath=$PSCommandPath
function MS-Require($Condition,[string]$Message){if(!$Condition){throw $Message}}
function MS-Init([string]$ToolRoot){
	$ToolRoot=(Resolve-Path -LiteralPath $ToolRoot).Path
	$script:MSFiles=Import-Module (Join-Path $ToolRoot 'WaterProbeFiles.psm1') -PassThru
	$script:MSHosts=Import-Module (Join-Path $ToolRoot 'WaterProbeHosts.psm1') -PassThru
	$script:MSPool=Import-Module (Join-Path $ToolRoot 'WaterPoolReplay.psm1') -PassThru
}
function MS-Read($Path){& $script:MSFiles {param($p) Read-WaterProbeJson $p} $Path}
function MS-Write($Path,$Value){& $script:MSFiles {param($p,$v) Write-WaterProbeJson $p $v} $Path $Value}
# Boot-named files are atomically published once, only after collection ends.
# The legacy mutable checkpoint is intentionally not consumed by this protocol.
function MS-TerminalPath($Lane,[string]$RunNonce,[string]$HostType){
	$paths=@(Get-ChildItem -LiteralPath $Lane.root -File -Filter 'water-managed-sampling-*.json'|Where-Object {$_.Name -cmatch '^water-managed-sampling-[0-9a-f]{32}\.json$'})
	if($paths.Count -eq 0){return $null}
	MS-Require ($paths.Count -eq 1) 'Multiple terminal boot checkpoints in one create-once lane'
	$path=$paths[0].FullName;$value=MS-Read $path
	MS-Require ($value.bootId -is [string] -and $paths[0].BaseName -ceq ('water-managed-sampling-'+$value.bootId) -and $value.runNonce -ceq $RunNonce -and $value.hostType -ceq $HostType -and $value.checkpointPolicy -ceq 'CreateOnceTerminal' -and $value.status -cin @('Collected','Failed','Unverified')) 'Terminal checkpoint filename/run/host/policy mismatch'
	return $path
}
function MS-Pin($Root,$Relative){& $script:MSFiles {param($r,$p) Get-WaterProbeArtifact $r $p} $Root $Relative}
function MS-Rpc($Session,$Name,$Arguments=@{}){& $script:MSPool {param($s,$n,$a) Invoke-WaterPoolTool $s.port $n $a $s.log} $Session $Name $Arguments}
function MS-Wait($Owner,$Stage,$Check,[int]$Seconds=120){& $script:MSPool {param($o,$s,$c,$t) Wait-WaterPoolCondition $o.process $s $c $t} $Owner $Stage $Check $Seconds}
function New-WaterManagedSamplingPlan {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$FixtureRoot,[Parameter(Mandatory)][string]$WaterToolRoot,[Parameter(Mandatory)][string]$CoastModule,[Parameter(Mandatory)][string]$OutputDirectory,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid)
	MS-Init $WaterToolRoot
	$coast=Import-Module (Resolve-Path -LiteralPath $CoastModule).Path -PassThru
	# Reuse the real scene/source inventory authority and its disjoint fresh-copy
	# policy. Add a controller only in that disposable copy, never in the source.
	$p=& $coast {param($i,$f,$t,$o,$u) New-WaterCoastWaveRunPlan -InstallRoot $i -FixtureRoot $f -WaterToolRoot $t -OutputDirectory $o -AdapterUuid $u -ScenarioId @('shore-oblique-calm')} $InstallRoot $FixtureRoot $WaterToolRoot $OutputDirectory $AdapterUuid
	$inputsRoot=Join-Path $p.install 'Tests/Fixtures/Water/ManagedSampling'
	$template=MS-Read (Join-Path $p.install 'Tests/Tools/Correctness/Fixtures/ManagedExportProject/Assets/Scenes/Startup.tescene');$controller=$template.objects[1]
	$controller.uuid='e5300000000000000000000000000001';$controller.name='WaterManagedSamplingController'
	$bindings=@($controller.components.Script.BindingsJson|ConvertFrom-Json -AsHashtable);MS-Require ($bindings.Count -eq 1) 'Actual script binding template changed'
	$bindings[0].className='WaterManagedSamplingFixture';$bindings[0].bindingId='e5300000000000000000000000000002';$controller.components.Script.BindingsJson=ConvertTo-Json -InputObject $bindings -Depth 30 -Compress
	$scene=MS-Read (Join-Path $p.project $p.scenes[0].scene);$scene.objects+=,$controller
	$scenePath=Join-Path $p.project 'Assets/Scenes/WaterManagedSampling.tescene';MS-Write $scenePath $scene
	$game=MS-Read (Join-Path $p.project 'game.json');$game.startupScene='Scenes/WaterManagedSampling.tescene';$game.gameId='water-managed-sampling-'+$p.runNonce;MS-Write (Join-Path $p.project 'game.json') $game
	$profile=MS-Read (Join-Path $p.project 'BuildProfiles/CoastWave-shore-oblique-calm.json');$profile.id='WaterManagedSampling';$profile.name=$profile.id;$profile.startupScene=$game.startupScene;$profile.enableManagedCompilation=$true
	$profilePath=Join-Path $p.project 'BuildProfiles/WaterManagedSampling.json';MS-Write $profilePath $profile
	$scripts=Join-Path $p.project 'Assets/Scripts';$refs=Join-Path $p.project 'Build/Assembly-CSharp/References';$null=[IO.Directory]::CreateDirectory($scripts);$null=[IO.Directory]::CreateDirectory($refs)
	Copy-Item -LiteralPath (Join-Path $inputsRoot 'WaterManagedSamplingFixture.cs') -Destination $scripts
	Copy-Item -LiteralPath (Join-Path $p.install 'Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj') -Destination $p.project
	foreach($relative in @('Editor/Managed/TerraEngine.CSharp.dll','Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll')){Copy-Item -LiteralPath (Join-Path $p.install $relative) -Destination $refs}
	$lanes=@();foreach($type in @('EditorGameView','ExportedRuntime')){$r=Join-Path $p.root $type;$null=[IO.Directory]::CreateDirectory($r);Copy-Item -LiteralPath (Join-Path $inputsRoot 'sampling-points.json') -Destination $r;$lanes+=,@{hostType=$type;root=$r;points=MS-Pin $r 'sampling-points.json'}}
	$extraInstalled=@();foreach($relative in @('Editor/TerraEngine-Export.exe','Editor/Managed/TerraEngine.CSharp.dll','Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll','Editor/DotNet/dotnet.exe')){$pin=MS-Pin $p.install $relative;MS-Require ($null -ne $pin) ('Missing installed prerequisite '+$relative);$extraInstalled+=,$pin}
	$inputs=@();foreach($relative in @('Assets/Scenes/WaterManagedSampling.tescene','Assets/Scripts/WaterManagedSamplingFixture.cs','game.json','BuildProfiles/WaterManagedSampling.json','Build/Assembly-CSharp/References/TerraEngine.CSharp.dll','Build/Assembly-CSharp/References/TerraEngine.Export.Generator.dll')){$inputs+=,(MS-Pin $p.project $relative)}
	$preparationPath=(Resolve-Path -LiteralPath (Join-Path (Split-Path -Parent $script:SamplingModulePath) 'WaterControlImportPreparation.psm1')).Path
	$plan=@{generatedWorkspace=@{initial=MS-Pin $p.project 'Assembly-CSharp.csproj';policy='CheckedStockGeneratedWorkspace'};importPreparation=@{path=$preparationPath;sha256=(Get-FileHash $preparationPath -Algorithm SHA256).Hash.ToLowerInvariant()};schemaVersion=1;fixtureId='water-managed-sampling-plan-v1';status='PlanOnly';grade='Unverified';runNonce=$p.runNonce;adapterUuid=$AdapterUuid;install=$p.install;fixture=$p.fixture;fixturePins=$p.fixturePins;tools=(Resolve-Path $WaterToolRoot).Path;root=$p.root;project=$p.project;profile=$profilePath;scene='Assets/Scenes/WaterManagedSampling.tescene';lanes=$lanes;inputs=$inputs;installed=@($p.installed)+@($extraInstalled);scenario='shore-oblique-calm';bodyId=$p.scenes[0].bodyId;depthAssetId=$p.scenes[0].depthAssetId;sourceScene=$p.scenes[0].source;moduleSha256=(Get-FileHash $script:SamplingModulePath -Algorithm SHA256).Hash.ToLowerInvariant();nativeOutputGrade='Unverified';typedDepthResourceGrade='Unverified'}
	MS-Write (Join-Path $p.root 'managed-sampling-plan.json') $plan;return $plan
}
function MS-Grade {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[Parameter(Mandatory)][ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType)
	MS-Init $Plan.tools;$lane=@($Plan.lanes|Where-Object hostType -CEQ $HostType)[0];$path=MS-TerminalPath $lane $Plan.runNonce $HostType
	$result=@{schemaVersion=1;runNonce=$Plan.runNonce;hostType=$HostType;managedQueryGrade='Unverified';providerClockGrade='Unverified';typedDepthResourceGrade='Unverified';nativeOutputGrade='Unverified';issues=@();artifact=$null}
	if(!$path){$result.issues+='No actual immutable terminal managed publication';return $result}
	$m=MS-Read $path;$result.artifact=MS-Pin $lane.root ([IO.Path]::GetFileName($path))
	if($m.fixtureId -cne 'water-managed-native-sampling-v1' -or $m.runNonce -cne $Plan.runNonce -or $m.hostType -cne $HostType -or $m.scenario -cne $Plan.scenario -or $m.pointsSha256 -cne $lane.points.sha256 -or ![guid]::TryParseExact([string]$m.bootId,'N',[ref]([guid]::Empty))){$result.issues+='Checkpoint identity mismatch';return $result}
	MS-Require ((MS-Pin $lane.root 'sampling-points.json').sha256 -ceq $lane.points.sha256) 'Frozen point artifact changed'
	MS-Require ($m.abiVersion -eq 1 -and $m.nativeAbiVersion -eq 1) 'Native copied ABI mismatch'
	$points=(MS-Read (Join-Path $lane.root 'sampling-points.json')).points
	$accepted=@($m.attempts|Where-Object {$_.Contains('coherent') -and $_.coherent -is [bool] -and $_.coherent})
	$last=$null
	foreach($cohort in $accepted){
		if($cohort.readStatus -cne 'Success' -or $cohort.rows.Count -ne 104){$result.issues+='Incomplete native cohort';continue}
		$s=$cohort.publication
		try {foreach($name in @('sceneGeneration','publicationRevision','epoch','tick')){MS-Require ([string]$s[$name] -cmatch '^(0|[1-9][0-9]*)$') 'Invalid exact stamp';$null=[ulong]::Parse([string]$s[$name],[Globalization.CultureInfo]::InvariantCulture)};MS-Require ([ulong]$s.sceneGeneration -gt 0 -and [ulong]$s.publicationRevision -gt 0 -and [ulong]$s.epoch -gt 0 -and [double]::IsFinite([double]$s.seconds) -and $s.seconds -ge 0) 'Invalid stamp'}catch{$result.issues+='Invalid native stamp';continue}
		if($null -ne $last -and ($s.sceneGeneration -cne $last.sceneGeneration -or $s.epoch -cne $last.epoch -or [ulong]$s.tick -le [ulong]$last.tick -or [double]$s.seconds -le [double]$last.seconds)){$result.issues+='Provider clock does not progress in one scene/epoch'}
		$last=$s
		for($i=0;$i -lt 104;$i++){
			$r=$cohort.rows[$i];$p=$points[$i]
			if($r.id -cne $p.id -or $r.status -cne 'Success' -or $r.domain -cne 'Surface' -or $r.wet -isnot [bool] -or $r.wet -ne $p.expectedWet -or $r.agrees -isnot [bool] -or !$r.agrees){$result.issues+='Sample identity/status/wet mismatch';continue}
			foreach($name in @('sceneGeneration','publicationRevision','epoch','tick','seconds')){if($r.publication[$name] -cne $s[$name]){$result.issues+='Mixed publication cohort'}}
			if(($r.requested.cell -join ',') -cne '0,0,0' -or ($r.requested.offsetMetres -join ',') -cne ($p.offsetMetres -join ',')){$result.issues+='Coordinate mismatch'}
			if($r.wet){
				$w=$r.surface
				if(!$w -or $w.bodyId -cne $Plan.bodyId -or $w.sceneGeneration -cne $s.sceneGeneration -or ![double]::IsFinite([double]$w.bottomDepthMetres) -or [Math]::Abs([double]$w.bottomDepthMetres-[double]$p.expectedBottomDepthMetres) -gt 1e-6){$result.issues+='Wet body/depth mismatch';continue}
				foreach($key in @('objectGeneration','componentGeneration','authoredRevision','transformRevision')){if([string]$w[$key] -cnotmatch '^[1-9][0-9]*$' -or [ulong]::Parse([string]$w[$key]) -eq 0){$result.issues+='Missing actual body generation'}}
				foreach($key in @('normal','surfaceVelocityMetresPerSecond','meanCurrentMetresPerSecond')){if($w[$key].Count -ne 3){$result.issues+='Invalid native vector';continue};foreach($v in $w[$key]){if(![double]::IsFinite([double]$v)){$result.issues+='Nonfinite native vector'}}}
				$norm=0.0;foreach($v in $w.normal){$norm+=[double]$v*[double]$v};if([Math]::Abs($norm-1.0) -gt 1e-6){$result.issues+='Native normal is not normalized'}
				if($w.surfacePosition.cell.Count -ne 3 -or $w.surfacePosition.offsetMetres.Count -ne 3){$result.issues+='Missing canonical sampled surface'}else{foreach($v in $w.surfacePosition.cell){$null=[long]::Parse([string]$v)};foreach($v in $w.surfacePosition.offsetMetres){if(![double]::IsFinite([double]$v) -or $v -lt -32768 -or $v -ge 32768){$result.issues+='Invalid canonical sampled surface'}}}
			}elseif($null -ne $r.surface){$result.issues+='Dry row invents wet owner'}
		}
	}
	if($m.status -ceq 'Collected' -and $accepted.Count -eq 3 -and $m.acceptedCohorts -eq 3 -and $result.issues.Count -eq 0){$result.managedQueryGrade='ObservedCopiedNativeQueries';$result.providerClockGrade='ObservedIncreasingNativeTicks'}else{$result.issues+='Three complete native cohorts not established'}
	return $result
}
function Get-WaterManagedSamplingEvidence {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[Parameter(Mandatory)][ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType)
	try{return MS-Grade $Plan $HostType}catch{return @{schemaVersion=1;runNonce=$Plan.runNonce;hostType=$HostType;managedQueryGrade='Unverified';providerClockGrade='Unverified';typedDepthResourceGrade='Unverified';nativeOutputGrade='Unverified';issues=@('Malformed/missing evidence: '+$_.Exception.Message);artifact=$null}}
}
function Test-WaterManagedSamplingCompile {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan)
	# This compiles only the copied fixture project against that install's actual
	# facade/analyzer. It neither builds the engine nor launches a native host.
	foreach($pin in $Plan.inputs){$current=MS-Pin $Plan.project $pin.path;MS-Require ($null -ne $current -and $current.sha256 -ceq $pin.sha256) ('Actual authored/assembly input changed '+$pin.path)}
	$dotnet=Join-Path $Plan.install 'Editor/DotNet/dotnet.exe';MS-Require (Test-Path $dotnet -PathType Leaf) 'Installed bundled SDK missing'
	$workspaceModule=Import-Module $Plan.importPreparation.path -PassThru
	$workspace=& $workspaceModule {param($p) Test-WaterControlManagedWorkspace $p} $Plan
	$initialProof=Join-Path $Plan.root 'managed-initial-template-compile.json'
	if($workspace.kind -cne 'ExactCopiedTemplate'){MS-Require (Test-Path $initialProof) 'Generated workspace requires prior exact initial-template compile';$proof=MS-Read $initialProof;MS-Require ($proof.templateSha256 -ceq $Plan.generatedWorkspace.initial.sha256 -and $proof.exitCode -eq 0) 'Initial template compile provenance mismatch'}
	$log=Join-Path $Plan.root 'managed-compile.log'
	& $dotnet build (Join-Path $Plan.project 'Assembly-CSharp.csproj') --nologo --verbosity minimal *> $log
	MS-Require ($LASTEXITCODE -eq 0) ('Installed facade compile failed; see '+$log)
	if($workspace.kind -ceq 'ExactCopiedTemplate' -and !(Test-Path $initialProof)){MS-Write $initialProof @{templateSha256=$Plan.generatedWorkspace.initial.sha256;exitCode=0;scope='Exact copied initial template compile before native editor launch'}}
	return @{scope='Actual copied installed managed project only';exitCode=0;log=$log}
}
function Invoke-WaterManagedSamplingPilot {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType='EditorGameView',[ValidateRange(1024,65535)][int]$Port=43480,[ValidateRange(60,1800)][int]$TimeoutSeconds=180)
	MS-Init $Plan.tools;MS-Require ($IsWindows -and $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -ceq '1') 'Explicit Windows native acceptance opt-in required'
	foreach($pin in $Plan.inputs){$now=MS-Pin $Plan.project $pin.path;MS-Require ($null -ne $now -and $now.sha256 -ceq $pin.sha256) ('Prepared input changed: '+$pin.path)}
	foreach($pin in $Plan.installed){$now=MS-Pin $Plan.install $pin.path;MS-Require ($null -ne $now -and $now.sha256 -ceq $pin.sha256) ('Installed source changed: '+$pin.path)}
	$null=Test-WaterManagedSamplingCompile $Plan
	$lane=@($Plan.lanes|Where-Object hostType -CEQ $HostType)[0];MS-Require (!(Test-Path (Join-Path $lane.root 'pilot-start.json'))) 'Create-once lane already attempted; make a fresh plan'
	MS-Require (@(Get-ChildItem -LiteralPath $lane.root -File -Filter 'water-managed-sampling*.json').Count -eq 0) 'Lane contains preexisting mutable or terminal evidence; create a fresh plan'
	MS-Write (Join-Path $lane.root 'pilot-start.json') @{runNonce=$Plan.runNonce;hostType=$HostType;grade='Unverified'}
	$envs=& $script:MSPool {param($p,$r) Get-WaterPoolEnvironment $p $r} $Plan $lane.root
	$envs.TERRAENGINE_WATER_SAMPLE_ROOT=$lane.root;$envs.TERRAENGINE_WATER_SAMPLE_RUN_NONCE=$Plan.runNonce;$envs.TERRAENGINE_WATER_SAMPLE_HOST_TYPE=$HostType
	$out=@{hostType=$HostType;grade='Unverified';export=$null;process=$null;evidence=$null;failure=$null}
	try{
		if($HostType -ceq 'EditorGameView'){
			MS-Require (@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue).Count -eq 0) 'Owned editor needs a free port'
			$prefs=Join-Path $lane.root 'preferences.json';MS-Write $prefs @{recentProjects=@();autoBuildScripts=$true;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true;renderDebugDiagnostics=$true};$envs.TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs
			$template=Join-Path $Plan.install 'Editor/Project/Templates/UserSettings';$settings=Join-Path $Plan.project 'UserSettings';if((Test-Path $template)-and !(Test-Path $settings)){Copy-Item -LiteralPath $template -Destination $settings -Recurse}
			$owner=& $script:MSHosts {param($p,$r,$e) Start-WaterHost (Join-Path $p.install 'Editor/TerraEngine-Editor.exe') @('--project',$p.project) $r $e} $Plan $lane.root $envs
			try{
				$s=@{port=$Port;log=(Join-Path $lane.root 'rpc.jsonl')}
				$null=MS-Wait $owner 'exact owned project' {$listen=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue);if($listen.Count -ne 1 -or $listen[0].OwningProcess -ne $owner.process.Id){return};$v=(MS-Rpc $s 'project.state').data;if($v.projectRoot -ieq $Plan.project -and !$v.assetImportsActive){$v}}
				$assets=@(Get-ChildItem (Join-Path $Plan.project 'Assets') -File|Where-Object Extension -in '.obj','.tmat','.tewaterdepth');foreach($a in $assets){$null=MS-Rpc $s 'asset.import' @{path=('Assets/'+$a.Name);force=$false}}
				$count=@($assets|Where-Object Extension -CEQ '.obj').Count
				$null=MS-Wait $owner 'ordinary cooked imports' {$v=(MS-Rpc $s 'project.state').data;if(!$v.assetImportsActive -and @(Get-ChildItem (Join-Path $Plan.project 'Build/Assets') -Filter '*.temf' -ErrorAction SilentlyContinue).Count -eq $count){$v}}
				$null=MS-Rpc $s 'scene.open' @{path=$Plan.scene}
				$null=MS-Wait $owner 'actual managed publication' {$v=(MS-Rpc $s 'script.status').data;if($v.loadedOutput.published -and $v.loadedOutput.identity){$v}}
				$null=MS-Rpc $s 'play.enter' @{expectedState='stopped'}
				$null=MS-Wait $owner 'actual managed sample checkpoint' {$file=MS-TerminalPath $lane $Plan.runNonce $HostType;if($file){MS-Read $file}} $TimeoutSeconds
				$null=MS-Rpc $s 'play.exit'
			}finally{$out.process=& $script:MSHosts {param($o) Close-WaterHost $o} $owner}
		}else{
			# Ordinary export is real work, not a package manufactured by the fixture.
			$package=Join-Path $Plan.root 'Package';MS-Require (!(Test-Path $package)) 'Fresh export package required'
			MS-Require ((Get-FileHash $Plan.importPreparation.path -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $Plan.importPreparation.sha256) 'Pinned import preparer changed'
			$preparation=Import-Module $Plan.importPreparation.path -PassThru
			$out.importPreparation=& $preparation {param($p,$port) Invoke-WaterControlImportPreparation -Plan $p -Port $port} $Plan $Port
			MS-Require ($out.importPreparation.grade -ceq 'ObservedOwnedEditorImportPreparation') 'Real editor pre-import failed; do not export missing compiled assets'
			$exportRoot=Join-Path $Plan.root 'Export';$processRoot=Join-Path $Plan.root 'ExportProcess'
			$export=& $script:MSHosts {param($p,$dest,$e,$r) Start-WaterHost (Join-Path $p.install 'Editor/TerraEngine-Export.exe') @('--project',$p.project,'--profile',$p.profile,'--output',$dest,'--evidence',$e,'--run-id',$p.runNonce) $r} $Plan $package $exportRoot $processRoot
			$finished=$export.process.WaitForExit($TimeoutSeconds*1000);$out.export=& $script:MSHosts {param($o) Close-WaterHost $o} $export
			MS-Require ($finished -and $out.export.exitCode -eq 0 -and !$out.export.forced) 'Ordinary managed export failed or timed out'
			$receipt=MS-Read (Join-Path $exportRoot 'export-result.json');$archive=[IO.Path]::GetFullPath([string]$receipt.package.archivePath);$launcher=[IO.Path]::ChangeExtension($archive,'.exe')
			MS-Require ($receipt.success -and (Test-Path $archive -PathType Leaf) -and [IO.Path]::GetDirectoryName($launcher) -ieq $package -and (Test-Path $launcher -PathType Leaf)) 'Actual exporter did not name the owned normal launcher'
			$owner=& $script:MSHosts {param($e,$r,$v) Start-WaterHost $e @() $r $v} $launcher $lane.root $envs
			try{$null=MS-Wait $owner 'runtime native sample checkpoint' {$file=MS-TerminalPath $lane $Plan.runNonce $HostType;if($file){MS-Read $file}} $TimeoutSeconds}finally{$out.process=& $script:MSHosts {param($o) Close-WaterHost $o} $owner}
		}
		$out.evidence=Get-WaterManagedSamplingEvidence $Plan $HostType
		# Query success deliberately does not upgrade native display/output proof.
		MS-Require (!$out.process.forced -and $out.process.exitCode -eq 0) 'Owned normal host did not exit cleanly'
	}catch{$out.failure=$_.Exception.Message}
	MS-Write (Join-Path $lane.root 'pilot-result.json') $out;return $out
}
Export-ModuleMember -Function New-WaterManagedSamplingPlan,Get-WaterManagedSamplingEvidence,Invoke-WaterManagedSamplingPilot,Test-WaterManagedSamplingCompile
