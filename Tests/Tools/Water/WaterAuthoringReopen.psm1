#requires -Version 7.4
# Testing-only authored persistence replay. Import/plan/compare launch nothing.
# Explicit Invoke uses existing protected MCP saves/reloads in owned copies.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function AR-Need($v,$why){if(!$v){throw $why}}
function AR-Init($tools){$tools=(Resolve-Path $tools).Path;$script:ARFiles=Import-Module (Join-Path $tools 'WaterProbeFiles.psm1') -PassThru;$script:ARHosts=Import-Module (Join-Path $tools 'WaterProbeHosts.psm1') -PassThru;$script:ARPool=Import-Module (Join-Path $tools 'WaterPoolReplay.psm1') -PassThru}
function AR-Read($p){& $script:ARFiles {param($p) Read-WaterProbeJson $p} $p}
function AR-Write($p,$v){& $script:ARFiles {param($p,$v) Write-WaterProbeJson $p $v} $p $v}
function AR-Pin($r,$p){& $script:ARFiles {param($r,$p) Get-WaterProbeArtifact $r $p} $r $p}
function AR-Subset($a,$b){
	if($a -is [Collections.IDictionary]){if($b -isnot [Collections.IDictionary]){return $false};foreach($key in $a.Keys){if(!$b.Contains($key) -or !(AR-Subset $a[$key] $b[$key])){return $false}};return $true}
	if($a -is [Collections.IEnumerable] -and $a -isnot [string]){$aa=@($a);$bb=@($b);if($aa.Count -ne $bb.Count){return $false};for($i=0;$i -lt $aa.Count;$i++){if(!(AR-Subset $aa[$i] $bb[$i])){return $false}};return $true}
	if($a -is [bool]){return $b -is [bool] -and $a -eq $b};if($a -is [string]){return $b -is [string] -and $a -ceq $b};if($null -eq $a){return $null -eq $b};if($b -is [bool] -or $b -is [string] -or $null -eq $b){return $false}
	if($a -is [ValueType] -and $b -is [ValueType]){if($a -is [double] -or $b -is [double] -or $a -is [single] -or $b -is [single]){return [double]::IsFinite([double]$a) -and [double]::IsFinite([double]$b) -and [double]$a -eq [double]$b};return [Numerics.BigInteger]::Parse([string]$a) -eq [Numerics.BigInteger]::Parse([string]$b)};return $false
}
function Get-WaterAuthoringSceneSignature {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$ScenePath,[Parameter(Mandatory)][string]$WaterToolRoot)
	AR-Init $WaterToolRoot;$s=AR-Read $ScenePath;AR-Need ($s.format -ceq 'TerraSceneUnboundedV1' -and $s.objects.Count -gt 0) 'Expected authored unbounded scene'
	$ids=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal);$typed=@()
	foreach($o in $s.objects){AR-Need ($o.uuid -is [string] -and $o.uuid -cmatch '^[0-9a-f]{32}$' -and $ids.Add($o.uuid)) 'Missing/duplicate object UUID';foreach($type in @('WaterBodyComponent','WaterInteractionComponent','WaterSourceComponent')){if($o.components.Contains($type)){$typed+=,@{objectId=$o.uuid;component=$type;value=$o.components[$type];transformInput=$(if($o.components.Contains('Transform')){$o.components.Transform}else{$null})}}}}
	return @{format=$s.format;sceneName=$s.name;objectIds=@($ids|Sort-Object -CaseSensitive);typed=$typed;sha256=(Get-FileHash $ScenePath -Algorithm SHA256).Hash.ToLowerInvariant();scope='Authored UUID/typed serialized values; no runtime owner/lifetime'}
}
function Compare-WaterAuthoringSceneSignature {
	[CmdletBinding()]param([Parameter(Mandatory)]$Expected,[Parameter(Mandatory)]$Actual,[Parameter(Mandatory)][string]$WaterToolRoot,[switch]$AllowAddedDefaults)
	AR-Init $WaterToolRoot;$issues=@()
	if(($Expected.objectIds -join ',') -cne ($Actual.objectIds -join ',') -or $Expected.format -cne $Actual.format -or $Expected.sceneName -cne $Actual.sceneName){$issues+='Scene format/name/object UUID set differs'}
	foreach($target in $Expected.typed){$match=@($Actual.typed|Where-Object {$_.objectId -ceq $target.objectId -and $_.component -ceq $target.component});if($match.Count -ne 1){$issues+='Typed component missing/ambiguous '+$target.objectId+'/'+$target.component;continue};$same=AR-Subset $target.value $match[0].value;if(!$same){$issues+='Existing authored typed value changed '+$target.objectId+'/'+$target.component};if(!$AllowAddedDefaults){$reverse=AR-Subset $match[0].value $target.value;if(!$reverse){$issues+='Canonical typed key/value set changed '+$target.objectId+'/'+$target.component}}}
	if($Actual.typed.Count -ne $Expected.typed.Count){$issues+='Canonical typed component count differs'}
	return @{grade=$(if($issues.Count){'FailedPersistence'}else{if($AllowAddedDefaults){'ObservedPreservedExistingAuthoredFields'}else{'ObservedCanonicalTypedPersistence'}});issues=$issues;allowsAddedDefaults=[bool]$AllowAddedDefaults;transformGrade='Unverified: captured for inspection; no float-normalization equivalence invented';lifetimeGrade='Unverified'}
}
function New-WaterAuthoringReopenPlan {
	[CmdletBinding()]param([Parameter(Mandatory)][Collections.IDictionary]$FixtureRoots,[Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$WaterToolRoot,[Parameter(Mandatory)][string]$OutputDirectory,[switch]$AllScenes)
	AR-Init $WaterToolRoot;$install=(Resolve-Path $InstallRoot).Path;$root=[IO.Path]::GetFullPath($OutputDirectory);AR-Need (!(Test-Path $root)) 'Fresh authoring output required';$families=@()
	foreach($key in $FixtureRoots.Keys){AR-Need ($key -cin @('Pool','Coast','CoastWave','Pour','Interaction')) 'Unknown fixture family';$source=(Resolve-Path $FixtureRoots[$key]).Path
		foreach($path in @($source,$install)){AR-Need ($root -ine $path -and !$root.StartsWith($path.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase) -and !$path.StartsWith($root.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) 'Source/install/output must be disjoint'}
		& $script:ARFiles {param($p) Assert-WaterProbeNoReparseAncestor $p} $source
		$sourceProject=Join-Path $source 'project';AR-Need (Test-Path (Join-Path $sourceProject 'game.json')) 'Actual authored project missing'
		$pins=@();foreach($f in Get-ChildItem $sourceProject -Recurse -File){$relative=[IO.Path]::GetRelativePath($sourceProject,$f.FullName).Replace('\','/');AR-Need ($relative -notmatch '^(Build|Library|Temp|UserSettings)/' -and $f.Extension -notin '.dll','.temf','.tetf','.tepak','.spv') 'Fixture contains derived/runtime files';$pins+=,(AR-Pin $sourceProject $relative)}
		$familyRoot=Join-Path $root $key;$null=[IO.Directory]::CreateDirectory($familyRoot);$project=Join-Path $familyRoot 'project';Copy-Item $sourceProject $project -Recurse
		$game=AR-Read (Join-Path $project 'game.json');$startup=([string]$game.startupScene).Replace('\','/');if(!$startup.StartsWith('Assets/')){$startup='Assets/'+$startup}
		$all=@(Get-ChildItem (Join-Path $project 'Assets/Scenes') -File -Filter '*.tescene'|Sort-Object Name);$rows=@()
		foreach($f in $all){$scene=[IO.Path]::GetRelativePath($project,$f.FullName).Replace('\','/');$sig=Get-WaterAuthoringSceneSignature $f.FullName $WaterToolRoot;$selected=[bool]$AllScenes -or $scene -ceq $startup -or ($key -ceq 'Interaction' -and $f.Name -ceq 'float-still.tescene');$rows+=,@{id=($key+'/'+$f.BaseName);scene=$scene;selected=$selected;original=$sig;grade='Unverified'}}
		AR-Need (@($rows|Where-Object selected).Count -gt 0) 'No startup/representative scene selected'
		$manifests=@();foreach($name in @('fixture-manifest.json','scene-manifest.json','fixture-cases.json')){if(Test-Path (Join-Path $source $name)){$manifests+=,@{artifact=(AR-Pin $source $name);definition=(AR-Read (Join-Path $source $name));grade='UnverifiedDefinitionOnly';scope='All declared rows retained; scene persistence does not prove behavior/author usability'}}}
		$families+=,@{id=$key;source=$source;project=$project;root=$familyRoot;startup=$startup;authoredPins=$pins;scenes=$rows;manifests=$manifests}
	}
	$installed=@();foreach($name in @('Editor/TerraEngine-Editor.exe','Editor/TerraEngine.dll')){$pin=AR-Pin $install $name;AR-Need ($null -ne $pin) 'Installed editor prerequisite missing';$installed+=,$pin}
	$plan=@{schemaVersion=1;fixtureId='water-authoring-reopen-v1';grade='Unverified';runNonce=[guid]::NewGuid().ToString('N');root=$root;install=$install;tools=(Resolve-Path $WaterToolRoot).Path;families=$families;installed=$installed;allScenes=[bool]$AllScenes;manualCohort=@{grade='Unverified';participants=0;requiredFirstTimeAuthors=5;actualObservations=@()};lifetimeGrade='Unverified'}
	AR-Write (Join-Path $root 'authoring-plan.json') $plan;return $plan
}
function AR-ExactScene($State,$Project,$Relative){
	if($State.projectRoot -ine $Project -or $State.playState -cne 'stopped' -or $State.assetImportsActive){return $false};$actual=([string]$State.activeScenePath).Replace('\','/')
	if(![IO.Path]::IsPathRooted($actual)){if($actual.StartsWith('Assets/')){$actual=Join-Path $Project $actual}elseif($actual.StartsWith('Scenes/')){$actual=Join-Path $Project ('Assets/'+$actual)}else{return $false}}
	return [IO.Path]::GetFullPath($actual) -ieq [IO.Path]::GetFullPath((Join-Path $Project $Relative))
}
function AR-WaitScene($Owner,$Port,$Project,$Relative,$Log){
	# The scene.open reply acknowledges the protected swap. The loader can still
	# have active imports on the next poll, so wait for this exact scene to settle.
	$clock = [Diagnostics.Stopwatch]::StartNew()
	do {
		AR-Need (!$Owner.process.HasExited) 'Owned editor exited during scene replacement'
		$state = & $script:ARPool { param($p,$l) (Invoke-WaterPoolTool $p 'project.state' @{} $l).data } $Port $Log
		if (AR-ExactScene $state $Project $Relative) { return $state }
		Start-Sleep -Milliseconds 80
	} while ($clock.Elapsed.TotalSeconds -lt 60)
	throw "Scene did not finish loading in the owned stopped editor: $Relative"
}
function AR-Save($Owner,$Port,$Project,$Relative,$Log){
	# Keep retries inside the same settled editor/scene. A failed atomic write
	# leaves the authored destination intact and each attempt stays in the log.
	for ($attempt = 0; $attempt -lt 3; ++$attempt) {
		$null = AR-WaitScene $Owner $Port $Project $Relative $Log
		try {
			return & $script:ARPool { param($p,$s,$l) Invoke-WaterPoolTool $p 'scene.save' @{path=$s} $l } $Port $Relative $Log
		}
		catch {
			if ($attempt -eq 2 -or $_.Exception.Message -notmatch 'Access is denied|sharing violation') { throw }
			Start-Sleep -Milliseconds 200
		}
	}
}
function Invoke-WaterAuthoringReopenReplay {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[ValidateRange(1024,65535)][int]$Port=43544)
	AR-Init $Plan.tools;AR-Need ($IsWindows -and $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -ceq '1') 'Explicit native opt-in required';AR-Need (!(Test-Path (Join-Path $Plan.root 'authoring-start.json'))) 'Create-once authoring run already attempted'
	foreach($pin in $Plan.installed){$current=AR-Pin $Plan.install $pin.path;AR-Need ($null -ne $current -and $current.sha256 -ceq $pin.sha256) 'Installed editor changed'}
	AR-Write (Join-Path $Plan.root 'authoring-start.json') @{runNonce=$Plan.runNonce;grade='Unverified'}
	$report=@{schemaVersion=1;runNonce=$Plan.runNonce;grade='Unverified';families=@();manualCohort=$Plan.manualCohort;lifetimeGrade='Unverified';scope='Protected save/reopen typed authoring only; no first-time-author or owner lifetime claim'}
	foreach($family in $Plan.families){
		$out=@{id=$family.id;scenes=@();process=$null;failure=$null};$report.families+=,$out;$owner=$null
		try{
			AR-Need (@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue).Count -eq 0) 'Owned authoring MCP port unavailable'
			foreach($pin in $family.authoredPins){$current=AR-Pin $family.project $pin.path;AR-Need ($current.sha256 -ceq $pin.sha256) 'Isolated authored input changed before replay'}
			$logRoot=Join-Path $family.root 'Editor';$prefs=Join-Path $logRoot 'preferences.json';AR-Write $prefs @{recentProjects=@();autoBuildScripts=$false;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port}
			$environment=@{TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs;TERRAENGINE_SUPPRESS_PROJECT_RECENTS='1';TERRAENGINE_WATER_SAMPLE_ROOT='';TERRAENGINE_WATER_POUR_CONTROL_ROOT='';TERRAENGINE_WATER_PREVIEW_PLAN='';TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_ROOT='';TERRAENGINE_WATER_COMBINED_ROOT=''}
			$owner=& $script:ARHosts {param($p,$f,$r,$e) Start-WaterHost (Join-Path $p.install 'Editor/TerraEngine-Editor.exe') @('--project',$f.project) $r $e} $Plan $family $logRoot $environment
			$log=Join-Path $logRoot 'rpc.jsonl'
			$null=& $script:ARPool {param($o,$port,$project,$log) Wait-WaterPoolCondition $o.process 'owned authoring listener' {$l=@(Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue);if($l.Count -ne 1 -or $l[0].OwningProcess -ne $o.process.Id){return};$v=(Invoke-WaterPoolTool $port 'project.state' @{} $log).data;if($v.projectRoot -ieq $project -and !$v.assetImportsActive -and $v.playState -ceq 'stopped'){$v}} 120} $owner $Port $family.project $log
			foreach($entry in $family.scenes|Where-Object selected){
				$row=@{id=$entry.id;scene=$entry.scene;grade='Unverified';reads=@();saved=$null;resaved=$null;missing=@();lifetimeGrade='Unverified'};$out.scenes+=,$row
				try{
					$open=& $script:ARPool {param($port,$scene,$log) Invoke-WaterPoolTool $port 'scene.open' @{path=$scene} $log} $Port $entry.scene $log;$row.open=$open.data
					$row.beforeState = AR-WaitScene $owner $Port $family.project $entry.scene $log
					foreach($target in $entry.original.typed){$read=& $script:ARPool {param($port,$id,$type,$log) Invoke-WaterPoolTool $port 'component.get' @{object=$id;component=$type} $log} $Port $target.objectId $target.component $log;$row.reads+=,@{objectId=$target.objectId;component=$target.component;actual=$read.data}}
					$save = AR-Save $owner $Port $family.project $entry.scene $log
					$row.save=$save.data;AR-Need ($save.data.dirty -is [bool] -and !$save.data.dirty) 'Protected save remains dirty'
					$saved=Get-WaterAuthoringSceneSignature (Join-Path $family.project $entry.scene) $Plan.tools;$row.saved=$saved;$row.firstSave=Compare-WaterAuthoringSceneSignature $entry.original $saved $Plan.tools -AllowAddedDefaults;AR-Need ($row.firstSave.grade -ceq 'ObservedPreservedExistingAuthoredFields') ($row.firstSave.issues -join '; ')
					# Reopen after a real different authored scene, avoiding an active-path
					# no-op being mistaken for disk reread. This is still no lifetime proof.
					$away=@($family.scenes|Where-Object scene -CNE $entry.scene|Select-Object -First 1);AR-Need ($away.Count -eq 1) 'No independent scene available for explicit reopen boundary'
					$row.away=(& $script:ARPool {param($port,$scene,$log) Invoke-WaterPoolTool $port 'scene.open' @{path=$scene} $log} $Port $away[0].scene $log).data
					$row.awayState = AR-WaitScene $owner $Port $family.project $away[0].scene $log
					$row.reopen=(& $script:ARPool {param($port,$scene,$log) Invoke-WaterPoolTool $port 'scene.open' @{path=$scene} $log} $Port $entry.scene $log).data
					$row.reopenedState = AR-WaitScene $owner $Port $family.project $entry.scene $log
					$row.reopenedReads=@();foreach($target in $saved.typed){$read=& $script:ARPool {param($port,$id,$type,$log) Invoke-WaterPoolTool $port 'component.get' @{object=$id;component=$type} $log} $Port $target.objectId $target.component $log;$row.reopenedReads+=,@{objectId=$target.objectId;component=$target.component;actual=$read.data}}
					$row.resave = (AR-Save $owner $Port $family.project $entry.scene $log).data
					AR-Need ($row.resave.dirty -is [bool] -and !$row.resave.dirty) 'Reopened protected save remains dirty'
					$resaved=Get-WaterAuthoringSceneSignature (Join-Path $family.project $entry.scene) $Plan.tools;$row.resaved=$resaved;$row.persistence=Compare-WaterAuthoringSceneSignature $saved $resaved $Plan.tools;AR-Need ($row.persistence.grade -ceq 'ObservedCanonicalTypedPersistence') ($row.persistence.issues -join '; ');$row.grade='ObservedProtectedSaveReopenTypedPersistence'
				}catch{$row.missing+=,$_.Exception.Message}
			}
		}catch{$out.failure=$_.Exception.Message}finally{if($owner){$out.process=& $script:ARHosts {param($o) Close-WaterHost $o} $owner};AR-Write (Join-Path $family.root 'authoring-family.json') $out}
	}
	AR-Write (Join-Path $Plan.root 'authoring-summary.json') $report;return $report
}
Export-ModuleMember -Function New-WaterAuthoringReopenPlan,Invoke-WaterAuthoringReopenReplay,Get-WaterAuthoringSceneSignature,Compare-WaterAuthoringSceneSignature
