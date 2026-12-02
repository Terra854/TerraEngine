#requires -Version 7.4
# Only explicit Invoke starts owned normal fixture apps. New-* is an executable
# dry-plan/source-preparation entry; it never invokes a compiler/exporter/editor.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$script:GraphicsBatchModule=$PSCommandPath
function WG-Require($Value,[string]$Reason){if(!$Value){throw $Reason}}
function WG-Init([string]$Root){
	$Root=(Resolve-Path -LiteralPath $Root).Path
	$script:WGFiles=Import-Module (Join-Path $Root 'WaterProbeFiles.psm1') -PassThru
	$script:WGHosts=Import-Module (Join-Path $Root 'WaterProbeHosts.psm1') -PassThru
	$script:WGPool=Import-Module (Join-Path $Root 'WaterPoolReplay.psm1') -PassThru
}
function WG-Read($Path){return & $script:WGFiles {param($p) Read-WaterProbeJson $p} $Path}
function WG-Write($Path,$Value){& $script:WGFiles {param($p,$v) Write-WaterProbeJson $p $v} $Path $Value}
function WG-Artifact($Root,$Relative){return & $script:WGFiles {param($r,$p) Get-WaterProbeArtifact $r $p} $Root $Relative}
function WG-CreateJson($Path,$Value){
	# Create-once records cannot be silently replaced by another run/worker.
	$stream=[IO.File]::Open($Path,'CreateNew','Write','Read')
	try{$bytes=[Text.Encoding]::UTF8.GetBytes((WG-Canonical $Value)+"`n");$stream.Write($bytes,0,$bytes.Length);$stream.Flush($true)}finally{$stream.Dispose()}
}
function WG-Hash([string]$Text){return [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes($Text))).ToLowerInvariant()}
function WG-Value($Actual,$Expected){
	if($Actual -is [bool] -or $Expected -is [bool]){return $Actual -is [bool] -and $Expected -is [bool] -and $Actual -eq $Expected}
	return $null -ne $Actual -and $null -ne $Expected -and $Actual -isnot [string] -and $Expected -isnot [string] -and [double]::IsFinite([double]$Actual) -and [double]::IsFinite([double]$Expected) -and [double]$Actual -eq [double]$Expected
}
function WG-InstallSnapshot([string]$Root){
	# Validate every directory/reparse boundary once, then hash each file once.
	# Rewalking the entire ancestor chain for each SDK file made dry plans slow.
	& $script:WGFiles {param($p) Assert-WaterProbeNoReparseAncestor $p} $Root
	$entries=[Collections.Generic.List[object]]::new()
	foreach($sub in @('Editor','Engine','Launcher')){
		WG-Require (!(Get-Item -LiteralPath (Join-Path $Root $sub) -Force).Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) 'Installed subtree root is a reparse entry'
		$items=@(Get-ChildItem (Join-Path $Root $sub) -Recurse -Force|Sort-Object FullName)
		foreach($item in $items){WG-Require (!$item.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) 'Installed tree contains a reparse entry';if(!$item.PSIsContainer){$entries.Add(@{path=[IO.Path]::GetRelativePath($Root,$item.FullName).Replace('\','/');bytes=[string]$item.Length;sha256=(Get-FileHash -LiteralPath $item.FullName -Algorithm SHA256).Hash.ToLowerInvariant()})}}
	}
	foreach($relative in @('Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj','Tests/Tools/Correctness/Fixtures/ManagedExportProject/Assets/Scenes/Startup.tescene')){$a=WG-Artifact $Root $relative;WG-Require ($null -ne $a) ('Missing installed template '+$relative);$entries.Add($a)}
	return ,$entries.ToArray()
}function WG-Canonical($Value){return & $script:WGFiles {param($v) ConvertTo-WaterProbeCanonicalValue $v|ConvertTo-Json -Depth 100 -Compress} $Value}
function Get-WaterGraphicsBatchSelection($Matrix,[string[]]$CaseId,[switch]$AllCases){
	WG-Require ($Matrix.schemaVersion -eq 1 -and $Matrix.requestedAttempts -eq 48 -and $Matrix.rows.Count -eq 48) 'Expected original48 Water graphics rows'
	$editor=@($Matrix.rows|Where-Object host -CEQ 'EditorGameView');$runtime=@($Matrix.rows|Where-Object host -CEQ 'ExportedRuntime')
	WG-Require ($editor.Count -eq 24 -and $runtime.Count -eq 24) 'Both original normal hosts are required'
	$seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
	foreach($row in $editor){WG-Require ($row.caseId -cmatch '^[a-z0-9-]+$' -and $seen.Add($row.caseId)) 'Duplicate/unsafe case';$other=@($runtime|Where-Object caseId -CEQ $row.caseId);WG-Require ($other.Count -eq 1 -and (WG-Canonical $row.requested) -ceq (WG-Canonical $other[0].requested)) 'Host request tuples differ'}
	if($AllCases){WG-Require (!$CaseId.Count) 'Choose AllCases or explicit case selection';$selected=@($editor.caseId)}else{if(!$CaseId.Count){$CaseId=@('native-off-rate-off')};$selected=@($CaseId);WG-Require ($selected.Count -eq @($selected|Sort-Object -Unique).Count) 'Duplicate selected case'}
	foreach($id in $selected){WG-Require ($seen.Contains($id)) ('Unknown selected case '+$id)}
	# Preserve original manifest order, independent of the caller's list order.
	return ,@($editor|Where-Object {$_.caseId -cin $selected})
}
function New-WaterGraphicsBatchPlan {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$FixtureRoot,[Parameter(Mandatory)][string]$WaterToolRoot,[Parameter(Mandatory)][string]$OutputDirectory,[Parameter(Mandatory)][string]$CacheRoot,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,[string[]]$CaseId=@(),[switch]$AllCases,[System.Collections.IDictionary]$EdgeSamples)
	WG-Init $WaterToolRoot
	$install=(Resolve-Path -LiteralPath $InstallRoot).Path;$fixture=(Resolve-Path -LiteralPath $FixtureRoot).Path;$tools=(Resolve-Path -LiteralPath $WaterToolRoot).Path;$root=[IO.Path]::GetFullPath($OutputDirectory);$cache=[IO.Path]::GetFullPath($CacheRoot)
	foreach($p in @($install,$fixture,$tools,$root,$cache)){& $script:WGFiles {param($v) Assert-WaterProbeNoReparseAncestor $v} $p}
	WG-Require (!(Test-Path -LiteralPath $root)) 'Run output must be fresh'
	foreach($source in @($install,$fixture,$tools,$cache)){$a=$source.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar;$b=$root.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar;WG-Require ($root -ine $source -and !$root.StartsWith($a,[StringComparison]::OrdinalIgnoreCase) -and !$source.StartsWith($b,[StringComparison]::OrdinalIgnoreCase)) 'Run/cache/source/install must be disjoint'}
	$inventory=WG-Artifact $fixture 'source-files.json';WG-Require ($inventory.sha256 -ceq 'b70f551e7e4dfeeb787ce16106fbe9c3e98f15781a81950a43eebc0326c43bf1') 'Original Graphics source inventory changed; register reviewed revision'
	foreach($pin in (WG-Read (Join-Path $fixture 'source-files.json')).files){$a=WG-Artifact $fixture $pin.path;WG-Require ($null -ne $a -and $a.sha256 -ceq $pin.sha256 -and $a.bytes -ceq [string]$pin.bytes) ('Graphics source pin differs '+$pin.path)}
	$matrix=WG-Read (Join-Path $fixture 'camera-matrix.json');$selected=Get-WaterGraphicsBatchSelection $matrix $CaseId -AllCases:$AllCases
	$samplePlan = $null
	if ($EdgeSamples) {
		# The native witness addresses internal pixels. A plan for one extent
		# cannot be applied to another extent or a single-sample camera.
		WG-Require ($EdgeSamples.Count -eq 2 -and $EdgeSamples.Contains('extent') -and $EdgeSamples.Contains('pixels') -and
			$EdgeSamples.extent.Count -eq 2 -and $EdgeSamples.pixels.Count -in (1..8)) 'Invalid optional Water edge pixel plan'
		$extent = $EdgeSamples.extent
		foreach ($case in $selected) {
			WG-Require ($case.fourSampleObligations -and (WG-Value $extent[0] $case.internalExtent[0]) -and
				(WG-Value $extent[1] $case.internalExtent[1])) 'Water edge pixel extent must match each selected 4x internal raster'
		}
		$pixels = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
		foreach ($pixel in $EdgeSamples.pixels) {
			WG-Require ($pixel.Count -eq 2 -and (WG-Value $pixel[0] ([Math]::Truncate($pixel[0]))) -and
				(WG-Value $pixel[1] ([Math]::Truncate($pixel[1]))) -and $pixel[0] -ge 0 -and $pixel[1] -ge 0 -and
				$pixel[0] -lt $extent[0] -and $pixel[1] -lt $extent[1] -and $pixels.Add(($pixel -join ','))) 'Edge pixel must be unique, integral and within the internal raster'
		}
		$samplePlan = @{extent=@($extent | ForEach-Object {[int]$_}); pixels=@($EdgeSamples.pixels | ForEach-Object { ,@([int]$_[0],[int]$_[1]) })}
	}
	$scriptSource=Join-Path $tools '../../Fixtures/Water/EarlyRendererProbe/WaterCombinedRouteFixture.cs';$scriptSource=(Resolve-Path -LiteralPath $scriptSource).Path
	$source=[IO.File]::ReadAllText($scriptSource);$pattern='(?s)private static Row\[\] MakeRows\(\) => new\[\] \{.*?\r?\n\t\t\};'
	WG-Require ([regex]::Matches($source,$pattern).Count -eq 1) 'Known real managed request-table seam changed'
	$lines=@($selected|ForEach-Object {'new Row("'+$_.caseId+'", '+$_.requested.aaMode+'U, '+$_.requested.upscalingMode+'U, '+([string]$_.requested.vrsEnabled).ToLowerInvariant()+')'})
	$source=[regex]::Replace($source,$pattern,('private static Row[] MakeRows() => new[] {'+"`n`t`t`t"+($lines -join ",`n`t`t`t")+"`n`t`t};"))
	$source=$source.Replace('Narrow controls only. The 24-row matrix and archived quality profile are not run.','Rows are generated from the pinned original Water graphics selection; native/quality proof remains independent.')
	# Real typed ingress and receipt logic remain unchanged; only selected rows
	# and their existing comment are lowered. No native ACK/capture is fabricated.
	$installed=WG-InstallSnapshot $install
	$toolPins=@();foreach($name in @('WaterProbeFiles.psm1','WaterProbeHosts.psm1','WaterPoolReplay.psm1','Initialize-WaterFineScope.ps1','WaterOwnedWindow.psm1')){$a=WG-Artifact $tools $name;WG-Require ($null -ne $a) ('Missing real helper '+$name);$toolPins+=,$a}
	$selectionHash=WG-Hash (WG-Canonical @($selected|ForEach-Object {@{caseId=$_.caseId;requested=$_.requested}}))
	$buildKey=WG-Hash (WG-Canonical @{schemaVersion=1;generatorModule=(Get-FileHash $script:GraphicsBatchModule -Algorithm SHA256).Hash.ToLowerInvariant();selection=$selectionHash;fixtureInventory=$inventory.sha256;managedSource=WG-Hash $source;installed=$installed;helpers=$toolPins})
	$null=[IO.Directory]::CreateDirectory($root);$project=Join-Path $root 'project';Copy-Item -LiteralPath (Join-Path $fixture 'Project') -Destination $project -Recurse
	$template=WG-Read (Join-Path $install 'Tests/Tools/Correctness/Fixtures/ManagedExportProject/Assets/Scenes/Startup.tescene');$controller=$template.objects[1]
	$controller.uuid='e9000000000000000000000000000001';$controller.name='WaterGraphicsMatrixController';$bindings=@($controller.components.Script.BindingsJson|ConvertFrom-Json -AsHashtable);WG-Require ($bindings.Count -eq 1) 'Actual script binding template changed';$bindings[0].className='WaterCombinedRouteFixture';$bindings[0].bindingId='e9000000000000000000000000000002';$controller.components.Script.BindingsJson=ConvertTo-Json -InputObject $bindings -Depth 30 -Compress
	$scene=WG-Read (Join-Path $project 'Assets/Scenes/GraphicsWet.tescene');$scene.objects+=,$controller;$scene.name='Original Water Graphics Matrix';$scenePath=Join-Path $project 'Assets/Scenes/WaterGraphicsMatrix.tescene';WG-Write $scenePath $scene
	$game=WG-Read (Join-Path $project 'game.json');$game.gameId='water-graphics-'+$buildKey.Substring(0,20);$game.startupScene='Scenes/WaterGraphicsMatrix.tescene';WG-Write (Join-Path $project 'game.json') $game
	$profile=WG-Read (Join-Path $project 'BuildProfiles/graphics-native.json');$profile.id='water-graphics-batch';$profile.name=$profile.id;$profile.startupScene=$game.startupScene;$profile.enableManagedCompilation=$true;$profile.enableVulkanValidationLayers=$true;$profile.enableRenderDebugDiagnostics=$true;WG-Write (Join-Path $project 'BuildProfiles/water-graphics-batch.json') $profile
	$null=[IO.Directory]::CreateDirectory((Join-Path $project 'Assets/Scripts'));[IO.File]::WriteAllText((Join-Path $project 'Assets/Scripts/WaterCombinedRouteFixture.cs'),$source,[Text.UTF8Encoding]::new($false))
	$refs=Join-Path $project 'Build/Assembly-CSharp/References';$null=[IO.Directory]::CreateDirectory($refs);Copy-Item (Join-Path $install 'Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj') $project
	foreach($relative in @('Editor/Managed/TerraEngine.CSharp.dll','Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll')){Copy-Item (Join-Path $install $relative) $refs}
	$nonce=[guid]::NewGuid().ToString('N');$lanes=@();foreach($hostType in @('EditorGameView','ExportedRuntime')){$lane=Join-Path $root $hostType;$null=[IO.Directory]::CreateDirectory($lane);$hostCases=@($matrix.rows|Where-Object {$_.host -ceq $hostType -and $_.caseId -cin @($selected.caseId)});WG-Write (Join-Path $lane 'host-manifest.json') @{schemaVersion=1;runNonce=$nonce;hostType=$hostType;selectionSha256=$selectionHash;buildKey=$buildKey;cases=$hostCases;nativeExpectedOutcome='Unverified'};$lanes+=,@{hostType=$hostType;root=$lane;selectedAttempts=$selected.Count}}
	$rows=@($matrix.rows|ForEach-Object {@{host=$_.host;caseId=$_.caseId;requested=$_.requested;selected=($_.caseId -cin @($selected.caseId));status='Unverified';requestId=$null;bootId=$null;runNonce=$nonce}})
	$plan=@{schemaVersion=1;fixtureId='water-graphics-batch-plan-v1';status='DryPlanPrepared';acceptanceGrade='Unverified';generatorModuleSha256=(Get-FileHash $script:GraphicsBatchModule -Algorithm SHA256).Hash.ToLowerInvariant();mode=$(if($AllCases){'Full24'}else{'PilotSelection'});runNonce=$nonce;adapterUuid=$AdapterUuid;root=$root;cacheRoot=$cache;buildKey=$buildKey;selectionSha256=$selectionHash;selectedCases=$selected;rows=$rows;install=$install;fixture=$fixture;tools=$tools;installed=$installed;toolPins=$toolPins;scene=$scenePath;project=$project;profile=(Join-Path $project 'BuildProfiles/water-graphics-batch.json');sceneSha256=(Get-FileHash $scenePath -Algorithm SHA256).Hash.ToLowerInvariant();managedSourceSha256=WG-Hash $source;lanes=$lanes;packagePolicy='One ordinary export per immutable selection/build key; exact same package bytes for both hosts/reruns; never reuse a pilot package as full24';nativeProof='Optional actual producer artifacts only; missing capture/admission/display/quality stays Unverified'}
	$plan.edgeSamples = $samplePlan
	WG-Write (Join-Path $root 'batch-plan.json') $plan;return $plan
}
Export-ModuleMember -Function New-WaterGraphicsBatchPlan,Get-WaterGraphicsBatchSelection
function WG-Rpc($Session,[string]$Operation,$Arguments=@{}){return & $script:WGPool {param($owned,$operation,$argsCopy) Invoke-WaterPoolTool $owned.port $operation $argsCopy $owned.rpcLog} $Session $Operation $Arguments}
function WG-Wait($Owner,[string]$Stage,$Check,[int]$Seconds=110){
	$clock=[Diagnostics.Stopwatch]::StartNew();$last=''
	do{if($Owner.process.HasExited){throw ('Owned graphics host exited: '+$Stage)};try{$value=& $Check;if($value){return $value}}catch{$last=$_.Exception.Message};Start-Sleep -Milliseconds 200}while($clock.Elapsed.TotalSeconds -lt $Seconds)
	throw ('Bounded graphics wait '+$Stage+': '+$last)
}
function Wait-WaterGraphicsBatchCheckpoint($Lane,$Plan,$Owner,[int]$TimeoutSeconds=900,$NativeCollector=$null){
	$clock=[Diagnostics.Stopwatch]::StartNew();$boot='';$started=$false
	$manifest = WG-Read (Join-Path $Lane.root 'host-manifest.json')
	while($clock.Elapsed.TotalSeconds -lt $TimeoutSeconds){
		$path=Join-Path $Lane.root 'water-combined-observation.json'
		if(Test-Path -LiteralPath $path){
			$row=WG-Read $path
			WG-Require ($row.schemaVersion -eq 1 -and $row.fixtureId -ceq 'water-combined-route-v1' -and $row.runNonce -ceq $Plan.runNonce -and $row.hostType -ceq $Lane.hostType) 'Managed checkpoint belongs to another lane/run/schema'
			if(!$boot){$boot=$row.bootId};WG-Require (![string]::IsNullOrWhiteSpace($boot) -and $row.bootId -ceq $boot) 'Native host restarted within lane'
			$expectedExtent = $Lane.expectedExtent -join ','
			$observedExtent = if ($row.effective) { $row.effective.outputExtent -join ',' } else { '' }
			if(!$started -and $row.phase -ceq 'Baseline' -and $observedExtent -ceq $expectedExtent){
				WG-Require ($row.cases.Count -eq $Plan.selectedCases.Count) 'Managed selection count differs'
				for($i=0;$i -lt $row.cases.Count;$i++){$actual=$row.cases[$i];$expected=$Plan.selectedCases[$i];WG-Require ($actual.caseId -ceq $expected.caseId) 'Managed row order differs';foreach($k in @('aaMode','upscalingMode','internalScale','sharpness','vrsEnabled')){WG-Require (WG-Value $actual[$k] $expected.requested[$k]) ('Managed requested value differs '+$k)}}
				$start=Join-Path $Lane.root 'water-combined-start.json';WG-Require (!(Test-Path $start)) 'Fresh actual boot start already exists';WG-CreateJson $start @{runNonce=$Plan.runNonce;bootId=$boot};$started=$true
			}
			if($row.status -ceq 'Failed'){return @{status='ManagedFailed';checkpoint=$row;reason=$row.failure}}
			if($row.status -ceq 'Collected'){WG-Require ($started -and $row.attempts.Count -eq $Plan.selectedCases.Count) 'Completed checkpoint omitted requests';return @{status='ManagedCollected';checkpoint=$row;nativeProof='Optional actual native artifacts only'}}
			if ($started -and $NativeCollector -and $row.phase -ceq 'NativeEvidence') {
				$case = @($manifest.cases | Where-Object caseId -CEQ $row.caseId)
				WG-Require ($case.Count -eq 1) 'Active managed case differs from this owned lane'
				$destination = Join-Path $Lane.root ('water-combined-native-' + $case[0].caseId + '.json')
				if (!(Test-Path -LiteralPath $destination)) {
					$completed = & $NativeCollector { param($root,$c,$checkpoint,$uuid,$files,$requireEdge)
						Get-WaterCompletedGraphicsCheckpoint -LaneRoot $root -Case $c -Checkpoint $checkpoint `
							-AdapterUuid $uuid -ProbeFilesModule $files -RequireEdgeSamples:$requireEdge
					} $Lane.root $case[0] $row $Plan.adapterUuid (Join-Path $Plan.tools 'WaterProbeFiles.psm1') ([bool]$Plan.edgeSamples)
					if ($completed) { WG-CreateJson $destination $completed }
				}
			}
		}
		if($Owner.process.HasExited){throw 'Owned normal host exited before a completed managed checkpoint'}
		Start-Sleep -Milliseconds 150
	};throw 'Bounded managed checkpoint deadline expired; missing proof remains Unverified'
}
function Get-WaterGraphicsCachedPackage($Plan){
	$entry=Join-Path $Plan.cacheRoot $Plan.buildKey;$manifestPath=Join-Path $entry 'package-cache.json'
	if(!(Test-Path -LiteralPath $manifestPath)){return $null}
	$m=WG-Read $manifestPath;WG-Require ($m.schemaVersion -eq 1 -and $m.buildKey -ceq $Plan.buildKey -and $m.selectionSha256 -ceq $Plan.selectionSha256 -and $m.sceneSha256 -ceq $Plan.sceneSha256 -and $m.managedSourceSha256 -ceq $Plan.managedSourceSha256) 'Cache entry aliases another source/selection/build'
	foreach($file in $m.files){$actual=WG-Artifact $entry $file.path;WG-Require ($null -ne $actual -and $actual.sha256 -ceq $file.sha256 -and $actual.bytes -ceq [string]$file.bytes) 'Cached package bytes changed'}
	$actualFiles=@(Get-ChildItem (Join-Path $entry 'Package') -Recurse -File|ForEach-Object {[IO.Path]::GetRelativePath($entry,$_.FullName).Replace('\','/')}|Sort-Object)
	WG-Require (!@(Compare-Object $actualFiles @($m.files.path|Sort-Object) -CaseSensitive).Count) 'Cached package contains missing/extra files'
	$launcher=WG-Artifact $entry $m.launcher;WG-Require ($null -ne $launcher -and $m.launcher.EndsWith('.exe',[StringComparison]::OrdinalIgnoreCase)) 'Cached real launcher unavailable'
	return @{entry=$entry;manifest=$m;cacheHit=$true}
}
function Invoke-WaterGraphicsBatch {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[ValidateRange(1024,65535)][int]$Port=43252,[ValidateRange(30,1800)][int]$TimeoutSeconds=900,[string]$QualificationModulePath='')
	WG-Init $Plan.tools
	WG-Require ($IsWindows -and $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -ceq '1') 'Windows parent-invoked native opt-in required'
	WG-Require (!(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)) 'Owned editor requires a free loopback port'
	WG-Require ((Get-FileHash $script:GraphicsBatchModule -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $Plan.generatorModuleSha256) 'Generator changed since dry-plan; prepare a fresh immutable plan'
	WG-Require ((WG-Canonical (WG-InstallSnapshot $Plan.install)) -ceq (WG-Canonical $Plan.installed)) 'Installed tree changed since dry-plan; prepare a fresh coherent plan'
	foreach($pin in $Plan.toolPins){$a=WG-Artifact $Plan.tools $pin.path;WG-Require ($null -ne $a -and $a.sha256 -ceq $pin.sha256) 'Real helper changed since plan'}
	Import-Module (Join-Path $Plan.tools 'WaterOwnedWindow.psm1')
	$nativeCollector = if ($QualificationModulePath) { Import-Module $QualificationModulePath -PassThru } else { $null }
	WG-Require ((Get-FileHash $Plan.scene -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $Plan.sceneSha256 -and (Get-FileHash (Join-Path $Plan.project 'Assets/Scripts/WaterCombinedRouteFixture.cs') -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $Plan.managedSourceSha256) 'Prepared scene/managed selection changed'
	WG-Require (!(Test-Path (Join-Path $Plan.root 'execution-start.json'))) 'Each immutable plan executes once; generate a fresh run for retries'
	WG-CreateJson (Join-Path $Plan.root 'execution-start.json') @{runNonce=$Plan.runNonce;buildKey=$Plan.buildKey;status='ParentInvoked'}
	. (Join-Path $Plan.tools 'Initialize-WaterFineScope.ps1')
	$summary=@{schemaVersion=1;fixtureId='water-graphics-batch-execution-v1';runNonce=$Plan.runNonce;grade='Unverified';buildKey=$Plan.buildKey;lanes=@();rows=@();missing=@()};$cacheLock=$null;$lockPath=''
	try{
		foreach($lane in $Plan.lanes){
			$frames=Join-Path $lane.root 'Frames';$null=[IO.Directory]::CreateDirectory($frames)
			$envs=& $script:WGPool {param($p,$r) Get-WaterPoolEnvironment $p $r} $Plan $frames
			if ($Plan.edgeSamples) {
				# The isolated host baseline clears inherited witness scopes. Restore
				# only the exact explicit plan carried by this batch.
				$envs.TERRAENGINE_WATER_EDGE_PIXELS = WG-Canonical $Plan.edgeSamples
			}
			$envs.TERRAENGINE_WATER_COMBINED_ROOT=$lane.root;$envs.TERRAENGINE_WATER_COMBINED_RUN_NONCE=$Plan.runNonce;$envs.TERRAENGINE_WATER_COMBINED_HOST_TYPE=$lane.hostType
			$envs.TERRAENGINE_WATER_COARSE_OBJECT_ID='bc000000000000000000000000000004';$envs.TERRAENGINE_WATER_FINE_SCOPE_SHA256=Initialize-WaterFineScope $Plan $lane $lane.root
			foreach($key in @('TERRAENGINE_WATER_PREVIEW_PLAN','TERRAENGINE_WATER_PREVIEW_RUN_NONCE','TERRAENGINE_WATER_PREVIEW_BODY_ID')){$envs[$key]=''}
			$requestedExtents = @($Plan.selectedCases | ForEach-Object { $_.outputExtent -join ',' } | Select-Object -Unique)
			WG-Require ($requestedExtents.Count -eq 1) 'All matrix cases must use the same authored output extent'
			$lane.expectedExtent = @($requestedExtents[0].Split(',') | ForEach-Object { [int]$_ })
			$lane.environment=$envs
		}
		$lane=@($Plan.lanes|Where-Object hostType -CEQ 'EditorGameView')[0];$prefs=Join-Path $lane.root 'editor-preferences.json'
		WG-Write $prefs @{recentProjects=@();autoBuildScripts=$true;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true;renderDebugDiagnostics=$true};$lane.environment.TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs
		$template=Join-Path $Plan.install 'Editor/Project/Templates/UserSettings';$settings=Join-Path $Plan.project 'UserSettings';if((Test-Path $template)-and !(Test-Path $settings)){Copy-Item -LiteralPath $template -Destination $settings -Recurse}
		$owner=& $script:WGHosts {param($p,$l) Start-WaterHost (Join-Path $p.install 'Editor/TerraEngine-Editor.exe') @('--project',$p.project) $l.root $l.environment} $Plan $lane
		$out=@{hostType=$lane.hostType;status='Unverified'};$summary.lanes+=,$out
		try{
			$session=@{port=$Port;rpcLog=(Join-Path $lane.root 'rpc.jsonl')}
			$null=WG-Wait $owner 'owned normal project' {$listeners=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue);if($listeners.Count -ne 1 -or $listeners[0].OwningProcess -ne $owner.process.Id){return};$v=(WG-Rpc $session 'project.state').data;if($v.projectRoot -ieq $Plan.project -and !$v.assetImportsActive){$v}}
			$assets=@(Get-ChildItem (Join-Path $Plan.project 'Assets') -File|Where-Object Extension -in '.obj','.tmat');foreach($asset in $assets){$null=WG-Rpc $session 'asset.import' @{path='Assets/'+$asset.Name;force=$false}}
			$count=@($assets|Where-Object Extension -CEQ '.obj').Count
			$null=WG-Wait $owner 'actual cooked imports' {$v=(WG-Rpc $session 'project.state').data;if(!$v.assetImportsActive -and @(Get-ChildItem (Join-Path $Plan.project 'Build/Assets') -Filter '*.temf' -File -ErrorAction SilentlyContinue).Count -eq $count){$v}}
			$null=WG-Rpc $session 'scene.open' @{path='Assets/Scenes/WaterGraphicsMatrix.tescene'}
			$null=WG-Wait $owner 'actual script publication' {$v=(WG-Rpc $session 'script.status').data;if($v.loadedOutput.published -and $v.loadedOutput.identity){$v}}
			$null=WG-Rpc $session 'play.enter' @{expectedState='stopped'}
			$out.coordination=Wait-WaterGraphicsBatchCheckpoint $lane $Plan $owner $TimeoutSeconds $nativeCollector;$out.status=$out.coordination.status
			$null=WG-Rpc $session 'play.exit'
		}finally{$out.process=& $script:WGHosts {param($o) Close-WaterHost $o} $owner}
		WG-Require (!$out.process.forced -and $out.process.exitCode -eq 0) 'Owned editor did not close normally'
		$cached=Get-WaterGraphicsCachedPackage $Plan
		if($null -eq $cached){
			$null=[IO.Directory]::CreateDirectory($Plan.cacheRoot);$lockPath=Join-Path $Plan.cacheRoot ($Plan.buildKey+'.lock');$cacheLock=[IO.File]::Open($lockPath,'CreateNew','Write','None')
			$entry=Join-Path $Plan.cacheRoot $Plan.buildKey;WG-Require (!(Test-Path -LiteralPath $entry)) 'Unsealed/partial cache entry exists; use a fresh owned cache root or inspect it explicitly'
			$null=[IO.Directory]::CreateDirectory($entry);$package=Join-Path $entry 'Package';$exportEvidence=Join-Path $Plan.root 'Export'
			$export=& $script:WGHosts {param($p,$dest,$evidence) Start-WaterHost (Join-Path $p.install 'Editor/TerraEngine-Export.exe') @('--project',$p.project,'--profile',$p.profile,'--output',$dest,'--evidence',$evidence,'--run-id',$p.runNonce) (Join-Path $p.root 'ExportProcess')} $Plan $package $exportEvidence
			try{WG-Require ($export.process.WaitForExit(300000)) 'Ordinary export exceeded bounded deadline'}finally{$summary.exportProcess=& $script:WGHosts {param($o) Close-WaterHost $o} $export}
			WG-Require (!$summary.exportProcess.forced -and $summary.exportProcess.exitCode -eq 0) 'Ordinary exporter failed'
			$result=WG-Read (Join-Path $exportEvidence 'export-result.json');$archive=[IO.Path]::GetFullPath($result.package.archivePath)
			WG-Require ($result.success -and [IO.Path]::GetDirectoryName($archive) -ieq $package -and (Test-Path -LiteralPath $archive)) 'Exporter did not publish its real owned package'
			$launcher=[IO.Path]::ChangeExtension($archive,'.exe');WG-Require (Test-Path -LiteralPath $launcher) 'Real packaged launcher unavailable'
			$files=@(Get-ChildItem $package -Recurse -File|Sort-Object FullName|ForEach-Object {WG-Artifact $entry ([IO.Path]::GetRelativePath($entry,$_.FullName).Replace('\','/'))})
			WG-Write (Join-Path $entry 'package-cache.json') @{schemaVersion=1;buildKey=$Plan.buildKey;selectionSha256=$Plan.selectionSha256;sceneSha256=$Plan.sceneSha256;managedSourceSha256=$Plan.managedSourceSha256;launcher=[IO.Path]::GetRelativePath($entry,$launcher).Replace('\','/');files=$files}
			$cached=Get-WaterGraphicsCachedPackage $Plan;$cached.cacheHit=$false
		}
		$summary.package=@{cacheHit=$cached.cacheHit;manifest=$cached.manifest;source='Actual exporter output; no per-case package generation'}
		$materialized=Join-Path $Plan.root 'Package';WG-Require (!(Test-Path $materialized)) 'Run package must be a fresh immutable copy';Copy-Item -LiteralPath (Join-Path $cached.entry 'Package') -Destination $materialized -Recurse
		foreach($file in $cached.manifest.files){$a=WG-Artifact $Plan.root $file.path;WG-Require ($null -ne $a -and $a.sha256 -ceq $file.sha256) 'Materialized package bytes differ from cached generation'}
		$lane=@($Plan.lanes|Where-Object hostType -CEQ 'ExportedRuntime')[0];$launcher=Join-Path $Plan.root $cached.manifest.launcher
		$owner=& $script:WGHosts {param($exe,$l) Start-WaterHost $exe @() $l.root $l.environment} $launcher $lane
		$out=@{hostType=$lane.hostType;status='Unverified'};$summary.lanes+=,$out
		try{
			Set-WaterOwnedClientExtent -Process $owner.process -Width $lane.expectedExtent[0] -Height $lane.expectedExtent[1]
			$out.coordination=Wait-WaterGraphicsBatchCheckpoint $lane $Plan $owner $TimeoutSeconds $nativeCollector
			$out.status=$out.coordination.status
		}finally{$out.process=& $script:WGHosts {param($o) Close-WaterHost $o} $owner}
		WG-Require (!$out.process.forced -and $out.process.exitCode -eq 0) 'Owned runtime did not close normally'
	}catch{$summary.missing+=,$_.Exception.Message}finally{
		if($null -ne $cacheLock){$cacheLock.Dispose();[IO.File]::Delete($lockPath)}
		$rowsRoot=Join-Path $Plan.root 'Rows';$null=[IO.Directory]::CreateDirectory($rowsRoot)
		foreach($frozen in $Plan.rows){
			$row=@{host=$frozen.host;caseId=$frozen.caseId;requested=$frozen.requested;runNonce=$Plan.runNonce;buildKey=$Plan.buildKey;selectionSha256=$Plan.selectionSha256;grade='Unverified';selected=$frozen.selected;actualAttempt=$null;missing=@()}
			$lane=@($Plan.lanes|Where-Object hostType -CEQ $frozen.host)[0];$checkpoint=Join-Path $lane.root 'water-combined-observation.json'
			if($frozen.selected -and (Test-Path $checkpoint)){
				$m=WG-Read $checkpoint;$attempt=@($m.attempts|Where-Object caseId -CEQ $frozen.caseId)
				if($m.runNonce -ceq $Plan.runNonce -and $m.hostType -ceq $frozen.host -and $attempt.Count -eq 1){$row.bootId=$m.bootId;$row.requestId=$attempt[0].requestId;$row.actualAttempt=$attempt[0];$row.checkpoint=WG-Artifact $lane.root 'water-combined-observation.json';$row.nativeArtifact=WG-Artifact $lane.root $attempt[0].nativeEvidenceFile}else{$row.missing+='Missing exact actual request/checkpoint identity'}
			}else{$row.missing+='Not selected or actual request unavailable in this immutable run'}
			$key=WG-Hash (WG-Canonical @{runNonce=$Plan.runNonce;host=$row.host;caseId=$row.caseId;bootId=$(if($row.Contains('bootId')){$row.bootId}else{$null});requestId=$(if($row.Contains('requestId')){$row.requestId}else{$null});buildKey=$Plan.buildKey})
			$path=Join-Path $rowsRoot ($key+'.json');WG-Require (!(Test-Path $path)) 'Immutable cross-run row already exists';WG-CreateJson $path $row;$summary.rows+=,@{host=$row.host;caseId=$row.caseId;path=('Rows/'+$key+'.json');sha256=(Get-FileHash $path -Algorithm SHA256).Hash.ToLowerInvariant();grade='Unverified'}
		}
		if($QualificationModulePath){try{Import-Module $QualificationModulePath -Force;$summary.qualification=Get-WaterQualification -FixtureRoot $Plan.fixture -RunRoot $Plan.root -RunNonce $Plan.runNonce -AdapterUuid $Plan.adapterUuid -ProbeFilesModule (Join-Path $Plan.tools 'WaterProbeFiles.psm1')}catch{$summary.missing+='Qualification unavailable: '+$_.Exception.Message}}
		WG-Write (Join-Path $Plan.root 'batch-summary.json') $summary
	};return $summary
}
Export-ModuleMember -Function Invoke-WaterGraphicsBatch
