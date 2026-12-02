#requires -Version 7.4
# Import/planning/grading launch nothing. Only explicit Invoke with native opt-in
# owns a normal installed host; all missing GPU/depth-owner evidence stays open.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$script:PourModulePath=$PSCommandPath
function PC-Require($Condition,[string]$Message){if(!$Condition){throw $Message}}
function PC-Init([string]$ToolRoot){
	$ToolRoot=(Resolve-Path -LiteralPath $ToolRoot).Path
	$script:PCFiles=Import-Module (Join-Path $ToolRoot 'WaterProbeFiles.psm1') -PassThru
	$script:PCHosts=Import-Module (Join-Path $ToolRoot 'WaterProbeHosts.psm1') -PassThru
	$script:PCPool=Import-Module (Join-Path $ToolRoot 'WaterPoolReplay.psm1') -PassThru
}
function PC-Read($Path){& $script:PCFiles {param($p) Read-WaterProbeJson $p} $Path}
function PC-Write($Path,$Value){& $script:PCFiles {param($p,$v) Write-WaterProbeJson $p $v} $Path $Value}
# Boot-named files are atomically published once, only after collection ends.
# The legacy mutable checkpoint is intentionally not consumed by this protocol.
function PC-TerminalPath($Lane,[string]$RunNonce,[string]$HostType){
	$paths=@(Get-ChildItem -LiteralPath $Lane.root -File -Filter 'water-pour-control-*.json'|Where-Object {$_.Name -cmatch '^water-pour-control-[0-9a-f]{32}\.json$'})
	if($paths.Count -eq 0){return $null}
	PC-Require ($paths.Count -eq 1) 'Multiple terminal boot checkpoints in one create-once lane'
	$path=$paths[0].FullName;$value=PC-Read $path
	PC-Require ($value.bootId -is [string] -and $paths[0].BaseName -ceq ('water-pour-control-'+$value.bootId) -and $value.runNonce -ceq $RunNonce -and $value.hostType -ceq $HostType -and $value.checkpointPolicy -ceq 'CreateOnceTerminal' -and $value.status -cin @('Collected','Failed','Unverified')) 'Terminal checkpoint filename/run/host/policy mismatch'
	return $path
}
function PC-Pin($Root,$Relative){& $script:PCFiles {param($r,$p) Get-WaterProbeArtifact $r $p} $Root $Relative}
function PC-Rpc($Session,$Name,$Arguments=@{}){& $script:PCPool {param($s,$n,$a) Invoke-WaterPoolTool $s.port $n $a $s.log} $Session $Name $Arguments}
function PC-Wait($Owner,$Stage,$Check,[int]$Seconds=120){& $script:PCPool {param($o,$s,$c,$t) Wait-WaterPoolCondition $o.process $s $c $t} $Owner $Stage $Check $Seconds}
function New-WaterPourControlPlan {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$FixtureRoot,[Parameter(Mandatory)][string]$WaterToolRoot,[Parameter(Mandatory)][string]$OutputDirectory,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid)
	PC-Init $WaterToolRoot
	$install=(Resolve-Path -LiteralPath $InstallRoot).Path;$fixture=(Resolve-Path -LiteralPath $FixtureRoot).Path;$root=[IO.Path]::GetFullPath($OutputDirectory)
	foreach($p in @($install,$fixture,$root)) {& $script:PCFiles {param($p) Assert-WaterProbeNoReparseAncestor $p} $p}
	PC-Require (!(Test-Path -LiteralPath $root)) 'Pour output must be fresh'
	foreach($base in @($install,$fixture)){$prefix=$base.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar;PC-Require ($root -ine $base -and !$root.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase) -and !$base.StartsWith($root.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) 'Install/fixture/output must be disjoint'}
	$inventory=PC-Read (Join-Path $fixture 'source-files.json');$manifest=PC-Read (Join-Path $fixture 'fixture-manifest.json')
	PC-Require ($inventory.fixtureId -ceq 'water-pour-source-original-v1' -and $manifest.fixtureId -ceq $inventory.fixtureId -and $manifest.sourceComponentSerialized -is [bool] -and $manifest.sourceComponentSerialized) 'Actual typed Pour fixture required'
	foreach($p in $inventory.files){$pin=PC-Pin $fixture $p.path;PC-Require ($null -ne $pin -and $pin.sha256 -ceq $p.sha256 -and [string]$pin.bytes -ceq [string]$p.bytes) ('Fixture source changed '+$p.path)}
	$null=[IO.Directory]::CreateDirectory($root);$project=Join-Path $root 'project';Copy-Item -LiteralPath (Join-Path $fixture 'project') -Destination $project -Recurse
	$scene=PC-Read (Join-Path $project 'Assets/Scenes/PourSourceDisabled.tescene');$source=@($scene.objects|Where-Object uuid -CEQ 'd6000000000000000000000000000003');PC-Require ($source.Count -eq 1) 'Original source object missing'
	$source=$source[0];$authored=$source.components.WaterSourceComponent
	PC-Require ($authored.active -is [bool] -and $authored.active -and $authored.enabled -is [bool] -and !$authored.enabled -and $authored.volumeFlowCubicMetresPerSecond -eq .0005 -and $authored.speedMetresPerSecond -eq 1) 'Initial fixed source inputs changed'
	$template=PC-Read (Join-Path $install 'Tests/Tools/Correctness/Fixtures/ManagedExportProject/Assets/Scenes/Startup.tescene');$script=($template.objects[1]).components.Script
	$bindings=@($script.BindingsJson|ConvertFrom-Json -AsHashtable);PC-Require ($bindings.Count -eq 1) 'Actual Script binding template changed';$bindings[0].className='WaterPourControlFixture';$bindings[0].bindingId='d6000000000000000000000000000301';$script.BindingsJson=ConvertTo-Json -InputObject $bindings -Depth 30 -Compress;$source.components.Script=$script
	$scene.name='Original Fixed Pour CSharp Control';$scenePath=Join-Path $project 'Assets/Scenes/WaterPourControl.tescene';PC-Write $scenePath $scene
	$nonce=[guid]::NewGuid().ToString('N');$game=PC-Read (Join-Path $project 'game.json');$game.startupScene='Scenes/WaterPourControl.tescene';$game.gameId='water-pour-control-'+$nonce;PC-Write (Join-Path $project 'game.json') $game
	$profile=PC-Read (Join-Path $project 'BuildProfiles/PourSourceDisabled.json');$profile.id='WaterPourControl';$profile.name=$profile.id;$profile.startupScene=$game.startupScene;$profile.enableManagedCompilation=$true;$profilePath=Join-Path $project 'BuildProfiles/WaterPourControl.json';PC-Write $profilePath $profile
	$inputsRoot=Join-Path $install 'Tests/Fixtures/Water/PourControl';$scripts=Join-Path $project 'Assets/Scripts';$refs=Join-Path $project 'Build/Assembly-CSharp/References';$null=[IO.Directory]::CreateDirectory($scripts);$null=[IO.Directory]::CreateDirectory($refs)
	Copy-Item -LiteralPath (Join-Path $inputsRoot 'WaterPourControlFixture.cs') -Destination $scripts
	Copy-Item -LiteralPath (Join-Path $install 'Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj') -Destination $project
	foreach($relative in @('Editor/Managed/TerraEngine.CSharp.dll','Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll')){Copy-Item -LiteralPath (Join-Path $install $relative) -Destination $refs}
	# Link the fixture against the pinned installed facade. Never ship a
	# parallel API shim in gameplay scripts; installed facade must provide it.
	$lanes=@();foreach($type in @('EditorGameView','ExportedRuntime')){$r=Join-Path $root $type;$null=[IO.Directory]::CreateDirectory($r);$lanes+=,@{hostType=$type;root=$r}}
	$installed=@();foreach($relative in @('Editor/TerraEngine-Editor.exe','Editor/TerraEngine-Export.exe','Editor/TerraEngine.dll','Editor/Managed/TerraEngine.CSharp.dll','Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll','Editor/DotNet/dotnet.exe')){$pin=PC-Pin $install $relative;PC-Require ($null -ne $pin) ('Installed prerequisite missing '+$relative);$installed+=,$pin}
	$inputs=@();foreach($relative in @('Assets/Scenes/WaterPourControl.tescene','Assets/Scripts/WaterPourControlFixture.cs','game.json','BuildProfiles/WaterPourControl.json','Build/Assembly-CSharp/References/TerraEngine.CSharp.dll','Build/Assembly-CSharp/References/TerraEngine.Export.Generator.dll')){$inputs+=,(PC-Pin $project $relative)}
	$preparationPath=(Resolve-Path -LiteralPath (Join-Path (Split-Path -Parent $script:PourModulePath) 'WaterControlImportPreparation.psm1')).Path
	$plan=@{generatedWorkspace=@{initial=PC-Pin $project 'Assembly-CSharp.csproj';policy='CheckedStockGeneratedWorkspace'};importPreparation=@{path=$preparationPath;sha256=(Get-FileHash $preparationPath -Algorithm SHA256).Hash.ToLowerInvariant()};schemaVersion=1;fixtureId='water-pour-control-plan-v1';grade='Unverified';runNonce=$nonce;adapterUuid=$AdapterUuid;install=$install;fixture=$fixture;tools=(Resolve-Path -LiteralPath $WaterToolRoot).Path;root=$root;project=$project;scene='Assets/Scenes/WaterPourControl.tescene';profile=$profilePath;lanes=$lanes;inputs=$inputs;installed=$installed;sourceObjectId=$source.uuid;expectedInitial=$authored;originalSourceScene=PC-Pin $fixture 'project/Assets/Scenes/PourSourceDisabled.tescene';fixtureInventory=PC-Pin $fixture 'source-files.json';facadeSource=@{path='Editor/Managed/TerraEngine.CSharp.dll';sha256=(PC-Pin $install 'Editor/Managed/TerraEngine.CSharp.dll').sha256};nativeProviderGrade='Unverified';moduleSha256=(Get-FileHash $script:PourModulePath -Algorithm SHA256).Hash.ToLowerInvariant()}
	PC-Write (Join-Path $root 'pour-control-plan.json') $plan;return $plan
}
function Get-WaterPourControlEvidence {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[Parameter(Mandatory)][ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType)
	$r=@{authoringGrade='Unverified';providerClockGrade='Unverified';nativeEmissionGrade='Unverified';contactMarksGrade='Unverified';settlingGrade='Unverified';stopTrailingGrade='Unverified';nativeOutputGrade='Unverified';artifact=$null;issues=@()}
	try{
		PC-Init $Plan.tools;$lane=@($Plan.lanes|Where-Object hostType -CEQ $HostType)[0];$path=PC-TerminalPath $lane $Plan.runNonce $HostType;PC-Require ($null -ne $path) 'No actual terminal source-control checkpoint';$m=PC-Read $path;$r.artifact=PC-Pin $lane.root ([IO.Path]::GetFileName($path))
		PC-Require ($m.fixtureId -ceq 'water-pour-control-native-v1' -and $m.sourceObjectId -ceq $Plan.sourceObjectId -and $m.attempts.Count -eq 3) 'Actual completed three-operation control evidence missing'
		$previous=$m.initial;$ids=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
		PC-Require ($previous.enabled -is [bool] -and !$previous.enabled -and $previous.flowCubicMetresPerSecond -eq .0005) 'Original stopped state unavailable'
		for($i=0;$i -lt 3;$i++){
			$a=$m.attempts[$i];$expected=@('start','flow','stop')[$i]
			PC-Require ($a.operation -ceq $expected -and $a.admission.status -ceq 'Pending' -and $a.terminal.status -ceq 'Committed' -and $a.admission.requestId -is [string] -and $a.admission.requestId -cmatch '^[1-9][0-9]*$' -and $a.admission.requestId -ceq $a.terminal.requestId -and $ids.Add($a.admission.requestId)) 'Actual distinct matching native request/terminal IDs required'
			$null=[ulong]::Parse($a.admission.requestId)
			foreach($s in @($a.baseline,$a.after)){
				PC-Require ($null -ne $s -and $s.objectId -ceq $Plan.sourceObjectId -and $s.speedMetresPerSecond -eq 1 -and $s.componentActive -is [bool] -and $s.componentActive -and $s.activeInHierarchy -is [bool] -and $s.activeInHierarchy) 'Actual source snapshot/active/speed missing'
				foreach($key in @('sceneGeneration','objectGeneration','componentGeneration','authoringLease','snapshotFrameId')){PC-Require ($s[$key] -is [string] -and $s[$key] -cmatch '^[1-9][0-9]*$' -and [ulong]::Parse($s[$key]) -gt 0) 'Exact native source generation/lease/frame required'}
				foreach($key in @('sceneGeneration','objectGeneration','playSessionGeneration')){PC-Require ($s[$key] -ceq $m.initial[$key]) 'Actual source scene/object/Play changed'}
			}
			PC-Require ([double]$a.baseline.flowCubicMetresPerSecond -eq [double]$previous.flowCubicMetresPerSecond -and $a.baseline.enabled -is [bool] -and $a.baseline.enabled -eq $previous.enabled -and [ulong]$a.after.snapshotFrameId -gt [ulong]$a.baseline.snapshotFrameId -and $a.after.authoringLease -cne $a.baseline.authoringLease) 'Fresh protected readback not proven after commit'
			$flow=if($i -eq 0){.0005}else{.00025};$enabled=$i -lt 2
			PC-Require ($a.after.enabled -is [bool] -and $a.after.enabled -eq $enabled -and $a.after.flowCubicMetresPerSecond -eq $flow) 'Actual authored values differ from requested result'
			$previous=$a.after
		}
		$r.authoringGrade='ObservedCommittedSourceAuthoringAndReadback';$r.terminalStatus=$m.status;if($m.status -ceq 'Failed'){$r.issues+=,'Fixture terminal Failed: '+$m.detail}
		foreach($a in $m.attempts){$before=$a.beforeHold;$after=$a.afterHold;foreach($stamp in @($before,$after)){foreach($key in @('sceneGeneration','publicationRevision','epoch')){PC-Require ($stamp[$key] -is [string] -and $stamp[$key] -cmatch '^[1-9][0-9]*$' -and [ulong]::Parse($stamp[$key]) -gt 0) 'Exact actual native Water stamp missing'};PC-Require ($stamp.tick -is [string] -and $stamp.tick -cmatch '^(0|[1-9][0-9]*)$') 'Exact native tick missing';$null=[ulong]::Parse($stamp.tick)};$seconds=if($a.operation -ceq 'start'){1.0}elseif($a.operation -ceq 'flow'){.5}else{2.0};PC-Require ($a.clockAdvanced -is [bool] -and $a.clockAdvanced -and $before.sceneGeneration -ceq $a.after.sceneGeneration -and $before.sceneGeneration -ceq $after.sceneGeneration -and $before.epoch -ceq $after.epoch -and [ulong]$after.tick -gt [ulong]$before.tick -and [double]::IsFinite([double]$after.seconds) -and [double]::IsFinite([double]$before.seconds) -and [double]$after.seconds-[double]$before.seconds -ge $seconds) 'Actual native Water clock hold missing'}
		$r.providerClockGrade='ObservedNativeWaterClockProgress'
	}catch{$r.issues+=,$_.Exception.Message};return $r
}
function Test-WaterPourControlCompile {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan)
	# This compiles only the copied fixture project against that install's actual
	# facade/analyzer. It neither builds the engine nor launches a native host.
	foreach($pin in $Plan.inputs){$current=PC-Pin $Plan.project $pin.path;PC-Require ($null -ne $current -and $current.sha256 -ceq $pin.sha256) ('Actual authored/assembly input changed '+$pin.path)}
	$dotnet=Join-Path $Plan.install 'Editor/DotNet/dotnet.exe';PC-Require (Test-Path $dotnet -PathType Leaf) 'Installed bundled SDK missing'
	$workspaceModule=Import-Module $Plan.importPreparation.path -PassThru
	$workspace=& $workspaceModule {param($p) Test-WaterControlManagedWorkspace $p} $Plan
	$initialProof=Join-Path $Plan.root 'managed-initial-template-compile.json'
	if($workspace.kind -cne 'ExactCopiedTemplate'){PC-Require (Test-Path $initialProof) 'Generated workspace requires prior exact initial-template compile';$proof=PC-Read $initialProof;PC-Require ($proof.templateSha256 -ceq $Plan.generatedWorkspace.initial.sha256 -and $proof.exitCode -eq 0) 'Initial template compile provenance mismatch'}
	$log=Join-Path $Plan.root 'managed-compile.log'
	& $dotnet build (Join-Path $Plan.project 'Assembly-CSharp.csproj') --nologo --verbosity minimal *> $log
	PC-Require ($LASTEXITCODE -eq 0) ('Installed facade compile failed; see '+$log)
	if($workspace.kind -ceq 'ExactCopiedTemplate' -and !(Test-Path $initialProof)){PC-Write $initialProof @{templateSha256=$Plan.generatedWorkspace.initial.sha256;exitCode=0;scope='Exact copied initial template compile before native editor launch'}}
	return @{scope='Actual copied installed managed project only';exitCode=0;log=$log}
}
function Invoke-WaterPourControlPilot {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType='EditorGameView',[ValidateRange(1024,65535)][int]$Port=43480,[ValidateRange(60,1800)][int]$TimeoutSeconds=180,[string]$PostTerminalCaptureReceipt='')
	PC-Init $Plan.tools;PC-Require ($IsWindows -and $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -ceq '1') 'Explicit Windows native acceptance opt-in required'
	foreach($pin in $Plan.inputs){$now=PC-Pin $Plan.project $pin.path;PC-Require ($null -ne $now -and $now.sha256 -ceq $pin.sha256) ('Prepared input changed: '+$pin.path)}
	foreach($pin in $Plan.installed){$now=PC-Pin $Plan.install $pin.path;PC-Require ($null -ne $now -and $now.sha256 -ceq $pin.sha256) ('Installed source changed: '+$pin.path)}
	$null=Test-WaterPourControlCompile $Plan
	$lane=@($Plan.lanes|Where-Object hostType -CEQ $HostType)[0];PC-Require (!(Test-Path (Join-Path $lane.root 'pilot-start.json'))) 'Create-once lane already attempted; make a fresh plan'
	PC-Require (@(Get-ChildItem -LiteralPath $lane.root -File -Filter 'water-pour-control*.json').Count -eq 0) 'Lane contains preexisting mutable or terminal evidence; create a fresh plan'
	PC-Write (Join-Path $lane.root 'pilot-start.json') @{runNonce=$Plan.runNonce;hostType=$HostType;grade='Unverified'}
	$envs=& $script:PCPool {param($p,$r) Get-WaterPoolEnvironment $p $r} $Plan $lane.root
	foreach($key in @('TERRAENGINE_WATER_SAMPLE_ROOT','TERRAENGINE_WATER_PREVIEW_PLAN','TERRAENGINE_WATER_PREVIEW_RUN_NONCE','TERRAENGINE_WATER_PREVIEW_BODY_ID')){$envs[$key]=''}
	$envs.TERRAENGINE_WATER_POUR_CONTROL_ROOT=$lane.root;$envs.TERRAENGINE_WATER_POUR_CONTROL_RUN_NONCE=$Plan.runNonce;$envs.TERRAENGINE_WATER_POUR_CONTROL_HOST_TYPE=$HostType
	$out=@{hostType=$HostType;grade='Unverified';export=$null;process=$null;evidence=$null;failure=$null}
	try{
		if($HostType -ceq 'EditorGameView'){
			PC-Require (@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue).Count -eq 0) 'Owned editor needs a free port'
			$prefs=Join-Path $lane.root 'preferences.json';PC-Write $prefs @{recentProjects=@();autoBuildScripts=$true;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true;renderDebugDiagnostics=$true};$envs.TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs
			$template=Join-Path $Plan.install 'Editor/Project/Templates/UserSettings';$settings=Join-Path $Plan.project 'UserSettings';if((Test-Path $template)-and !(Test-Path $settings)){Copy-Item -LiteralPath $template -Destination $settings -Recurse}
			$owner=& $script:PCHosts {param($p,$r,$e) Start-WaterHost (Join-Path $p.install 'Editor/TerraEngine-Editor.exe') @('--project',$p.project) $r $e} $Plan $lane.root $envs
			try{
				$s=@{port=$Port;log=(Join-Path $lane.root 'rpc.jsonl')}
				$null=PC-Wait $owner 'exact owned project' {$listen=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue);if($listen.Count -ne 1 -or $listen[0].OwningProcess -ne $owner.process.Id){return};$v=(PC-Rpc $s 'project.state').data;if($v.projectRoot -ieq $Plan.project -and !$v.assetImportsActive){$v}}
				$assets=@(Get-ChildItem (Join-Path $Plan.project 'Assets') -File|Where-Object Extension -in '.obj','.tmat','.tewaterdepth');foreach($a in $assets){$null=PC-Rpc $s 'asset.import' @{path=('Assets/'+$a.Name);force=$false}}
				$count=@($assets|Where-Object Extension -CEQ '.obj').Count
				$null=PC-Wait $owner 'ordinary cooked imports' {$v=(PC-Rpc $s 'project.state').data;if(!$v.assetImportsActive -and @(Get-ChildItem (Join-Path $Plan.project 'Build/Assets') -Filter '*.temf' -ErrorAction SilentlyContinue).Count -eq $count){$v}}
				$null=PC-Rpc $s 'scene.open' @{path=$Plan.scene}
				$null=PC-Wait $owner 'actual managed publication' {$v=(PC-Rpc $s 'script.status').data;if($v.loadedOutput.published -and $v.loadedOutput.identity){$v}}
				$null=PC-Rpc $s 'play.enter' @{expectedState='stopped'}
				$null=PC-Wait $owner 'actual managed source-control checkpoint' {$file=PC-TerminalPath $lane $Plan.runNonce $HostType;if($file){PC-Read $file}} $TimeoutSeconds
				$null=PC-Rpc $s 'play.exit'
			}finally{$out.process=& $script:PCHosts {param($o) Close-WaterHost $o} $owner}
		}else{
			# Ordinary export is real work, not a package manufactured by the fixture.
			$package=Join-Path $Plan.root 'Package';PC-Require (!(Test-Path $package)) 'Fresh export package required'
			PC-Require ((Get-FileHash $Plan.importPreparation.path -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $Plan.importPreparation.sha256) 'Pinned import preparer changed'
			$prepModule=Import-Module $Plan.importPreparation.path -PassThru
			$out.importPreparation=& $prepModule {param($p,$port) Invoke-WaterControlImportPreparation -Plan $p -Port $port} $Plan $Port
			if($Plan.Contains('dynamicProfileMetadataInitial')){
				# Only the opt-in temporal fixture carries this exact extra profile.
				$temporal=Import-Module (Join-Path $Plan.tools 'WaterTemporalFixture.psm1') -PassThru
				$out.importNormalization=& $temporal {param($p,$r) Resolve-WaterTemporalImportNormalization $p $r} $Plan $out.importPreparation
				PC-Write (Join-Path $Plan.root 'temporal-import-normalization.json') $out.importNormalization
			}else{
			PC-Require ($out.importPreparation.grade -ceq 'ObservedOwnedEditorImportPreparation') 'Actual fresh-copy editor imports unavailable; do not export unprepared assets'
			}
			$exportRoot=Join-Path $Plan.root 'Export';$processRoot=Join-Path $Plan.root 'ExportProcess'
			$export=& $script:PCHosts {param($p,$dest,$e,$r) Start-WaterHost (Join-Path $p.install 'Editor/TerraEngine-Export.exe') @('--project',$p.project,'--profile',$p.profile,'--output',$dest,'--evidence',$e,'--run-id',$p.runNonce) $r} $Plan $package $exportRoot $processRoot
			$finished=$export.process.WaitForExit($TimeoutSeconds*1000);$out.export=& $script:PCHosts {param($o) Close-WaterHost $o} $export
			PC-Require ($finished -and $out.export.exitCode -eq 0 -and !$out.export.forced) 'Ordinary managed export failed or timed out'
			$receipt=PC-Read (Join-Path $exportRoot 'export-result.json');$archive=[IO.Path]::GetFullPath([string]$receipt.package.archivePath);$launcher=[IO.Path]::ChangeExtension($archive,'.exe')
			PC-Require ($receipt.success -and (Test-Path $archive -PathType Leaf) -and [IO.Path]::GetDirectoryName($launcher) -ieq $package -and (Test-Path $launcher -PathType Leaf)) 'Actual exporter did not name the owned normal launcher'
			$owner=& $script:PCHosts {param($e,$r,$v) Start-WaterHost $e @() $r $v} $launcher $lane.root $envs
			try{PC-Write (Join-Path $lane.root 'owned-host-start.json') @{runNonce=$Plan.runNonce;hostType=$HostType;processId=$owner.process.Id;processStartUtc=$owner.process.StartTime.ToUniversalTime().ToString('O')};$null=PC-Wait $owner 'runtime native source-control checkpoint' {$file=PC-TerminalPath $lane $Plan.runNonce $HostType;if($file){PC-Read $file}} $TimeoutSeconds
				if($PostTerminalCaptureReceipt){
					# Keep the same real world alive until genuine late-frame receipts.
					$late=PC-Wait $owner 'same-world late temporal capture' {if(Test-Path -LiteralPath $PostTerminalCaptureReceipt){PC-Read $PostTerminalCaptureReceipt}} $TimeoutSeconds
					PC-Require ($late.runNonce -ceq $Plan.runNonce -and $late.grade -ceq 'ObservedCompletedCaptureReceiptsOnly') 'Late temporal capture receipt is missing/foreign/incomplete'
				}
			}finally{$out.process=& $script:PCHosts {param($o) Close-WaterHost $o} $owner}
		}
		$out.evidence=Get-WaterPourControlEvidence $Plan $HostType
		# Query success deliberately does not upgrade native display/output proof.
		PC-Require (!$out.process.forced -and $out.process.exitCode -eq 0) 'Owned normal host did not exit cleanly'
	}catch{$out.failure=$_.Exception.Message}
	PC-Write (Join-Path $lane.root 'pilot-result.json') $out;return $out
}
Export-ModuleMember -Function New-WaterPourControlPlan,Get-WaterPourControlEvidence,Invoke-WaterPourControlPilot,Test-WaterPourControlCompile
