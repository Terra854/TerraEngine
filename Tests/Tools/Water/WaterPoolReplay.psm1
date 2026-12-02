#requires -Version 7.4
# Installed Pool acceptance support. Import and pure inspectors launch nothing.
# Only explicit Invoke functions own normal fixture apps; behavior APIs are not guessed.
Set-StrictMode -Version Latest
Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1')
Import-Module (Join-Path $PSScriptRoot 'WaterProbeHosts.psm1')
Import-Module (Join-Path $PSScriptRoot 'WaterCommissioningSupport.psm1')

function Assert-WaterPoolNativeOptIn {
	if (!$IsWindows -or $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -cne '1') { throw 'Windows native execution requires TERRAENGINE_WATER_NATIVE_ACCEPTANCE=1.' }
}
function Get-WaterPoolArtifact([string]$Root,[string]$Path) {
	$relative=[IO.Path]::GetRelativePath($Root,$Path).Replace('\','/')
	return Get-WaterProbeArtifact $Root $relative
}
function Test-WaterPoolAuthoredSubset($Expected,$Actual) {
	# Numeric authored values compare exactly; no tolerance hides a changed level.
	if($Expected -is [Collections.IDictionary]) {
		if($Actual -isnot [Collections.IDictionary]){return $false}
		foreach($key in $Expected.Keys){if(!$Actual.Contains($key) -or !(Test-WaterPoolAuthoredSubset $Expected[$key] $Actual[$key])){return $false}}
		return $true
	}
	if($Expected -is [Collections.IEnumerable] -and $Expected -isnot [string]) {
		$a=@($Expected);$b=@($Actual);if($a.Count -ne $b.Count){return $false}
		for($i=0;$i -lt $a.Count;$i++){if(!(Test-WaterPoolAuthoredSubset $a[$i] $b[$i])){return $false}};return $true
	}
	if($Expected -is [bool]){return $Actual -is [bool] -and $Expected -eq $Actual}
	if($Actual -is [bool]){return $false}
	if($Expected -is [string]){return $Actual -is [string] -and $Expected -ceq $Actual}
	if($Expected -is [ValueType] -and $Actual -is [ValueType] -and $Expected -isnot [bool] -and $Actual -isnot [bool]){return [decimal]$Expected -eq [decimal]$Actual}
	return $Expected -ceq $Actual
}
function New-WaterPoolRunPlan {
	[CmdletBinding()]
	param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$OutputDirectory,
		[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,
		[string]$FixtureRoot='', [ValidateSet('pool-plunge','pool-swimming','pool-concave-cutout')][string]$FixtureId='pool-plunge')
	$install=(Resolve-Path -LiteralPath $InstallRoot).Path
	if(!$FixtureRoot){$FixtureRoot=Join-Path $install 'Tests/Fixtures/Water/Pool'}
	$fixture=(Resolve-Path -LiteralPath $FixtureRoot).Path;$work=[IO.Path]::GetFullPath($OutputDirectory)
	foreach($path in @($install,$fixture,$work)){Assert-WaterProbeNoReparseAncestor $path}
	if(Test-Path -LiteralPath $work){throw 'Pool output must be fresh'}
	foreach($root in @($install,$fixture)){
		$prefix=$root.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar
		if($work -ieq $root -or $work.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase) -or $root.StartsWith($work.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)){throw 'Pool source, install and output must be disjoint'}
	}
	$manifestPath=Join-Path $fixture 'fixture-manifest.json';$pinsPath=Join-Path $fixture 'source-files.json'
	if((Get-FileHash $manifestPath -Algorithm SHA256).Hash.ToLowerInvariant() -cne 'a2526f895087b064409f3d30761d8ff47a2590cc06bde2b67bb1989b8bafa541' -or
		(Get-FileHash $pinsPath -Algorithm SHA256).Hash.ToLowerInvariant() -cne 'b1bdfc7439c92883af5afa40f45ba926daac1ce4379e550af57b476ba73b8b75'){throw 'Original Pool revision/pins changed; review and register a new fixture revision'}
	$manifest=Read-WaterProbeJson $manifestPath;$pins=Read-WaterProbeJson $pinsPath
	foreach($entry in $pins.files){$actual=Get-WaterProbeArtifact $fixture $entry.path;if(!$actual -or $actual.sha256 -cne $entry.sha256){throw "Pool source pin mismatch: $($entry.path)"}}
	$projectSource=Join-Path $fixture 'project';$actualInputs=@()
	foreach($item in Get-ChildItem -LiteralPath $projectSource -Recurse -Force){
		if($item.Attributes -band [IO.FileAttributes]::ReparsePoint){throw 'Pool authored project contains a reparse point'}
		if(!$item.PSIsContainer){$actualInputs+=,[IO.Path]::GetRelativePath($fixture,$item.FullName).Replace('\','/')}
	}
	$expectedInputs=@($pins.files|Where-Object {$_.path.StartsWith('project/',[StringComparison]::Ordinal)}|ForEach-Object path|Sort-Object)
	if(@(Compare-Object ($actualInputs|Sort-Object) $expectedInputs -CaseSensitive).Count){throw 'Pool project contains missing or unpinned extra input files'}
	$selected=@($manifest.fixtures|Where-Object id -ceq $FixtureId);if($selected.Count -ne 1){throw 'Pool fixture selection is ambiguous'};$selected=$selected[0]
	$required=@('Editor/TerraEngine-Editor.exe','Editor/TerraEngine-Export.exe','Editor/TerraEngine.dll','Editor/Shaders/Water/WaterSurface.mesh.spv','Editor/Shaders/Water/WaterSurface.frag.spv','Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj','Tests/Fixtures/Water/EarlyRendererProbe/WaterRendererProbeScript.cs','Editor/Managed/TerraEngine.CSharp.dll','Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll')
	$installed=@();foreach($relative in $required){$artifact=Get-WaterProbeArtifact $install $relative;if(!$artifact){throw "Missing installed Pool prerequisite: $relative"};$installed+=,$artifact}
	$null=[IO.Directory]::CreateDirectory($work);$project=Join-Path $work 'project'
	Copy-Item -LiteralPath (Join-Path $fixture 'project') -Destination $project -Recurse
	$enabled=Read-WaterProbeJson (Join-Path $project $selected.scene);$disabled=Read-WaterProbeJson (Join-Path $project $selected.disabledScene)
	$expected=Read-WaterProbeJson (Join-Path $project $selected.scene);$expected.name=$disabled.name
	$body=@($expected.objects|Where-Object uuid -ceq $selected.waterObjectId);if($body.Count -ne 1){throw 'Unique Pool Water object missing'}
	$body[0].components.WaterBodyComponent.active=$false
	if(!(Test-WaterPoolAuthoredSubset $expected $disabled) -or !(Test-WaterPoolAuthoredSubset $disabled $expected)){throw 'Pool disabled scene differs beyond active/name'}
	# The known empty bootstrap only supplies the normal AOT gameplay assembly.
	# It attaches no fake Water controls, callbacks, settings requests or evidence.
	$refs=Join-Path $project 'Build/Assembly-CSharp/References';$scripts=Join-Path $project 'Assets/Scripts'
	$null=[IO.Directory]::CreateDirectory($refs);$null=[IO.Directory]::CreateDirectory($scripts)
	Copy-Item (Join-Path $install 'Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj') $project
	Copy-Item (Join-Path $install 'Tests/Fixtures/Water/EarlyRendererProbe/WaterRendererProbeScript.cs') $scripts
	Copy-Item (Join-Path $install 'Editor/Managed/TerraEngine.CSharp.dll') $refs
	Copy-Item (Join-Path $install 'Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll') $refs
	$profiles=@();foreach($variant in @('enabled','disabled')){
		$profile=Read-WaterProbeJson (Join-Path $project 'BuildProfiles/pool-validation.json')
		$scene=if($variant -ceq 'enabled'){$selected.scene}else{$selected.disabledScene}
		$profile.startupScene=$scene.Replace('Assets/','');$profile.includedScenes=@();$profile.enableManagedCompilation=$true
		$profile.enableVulkanValidationLayers=$false;$profile.enableRenderDebugDiagnostics=$true;$profile.id='pool-native-'+$variant
		$path=Join-Path $project ('BuildProfiles/'+$profile.id+'.json');Write-WaterProbeJson $path $profile
		$profiles+=@{variant=$variant;scene=$scene;profile=$path;sceneSha256=(Get-FileHash (Join-Path $project $scene) -Algorithm SHA256).Hash.ToLowerInvariant()}
	}
	$route=Read-WaterProbeJson (Join-Path $fixture ($selected.metadataDirectory+'/camera-route.json'))
	Write-WaterProbeJson (Join-Path $work 'camera-route-input.json') $route
	$plan=@{schemaVersion=1;scope='OriginalPoolNativeSupport';grade='Unverified';runNonce=[guid]::NewGuid().ToString('N');adapterUuid=$AdapterUuid.ToLowerInvariant();fixtureId=$FixtureId;fixture=$fixture;fixtureManifestSha256=(Get-FileHash $manifestPath -Algorithm SHA256).Hash.ToLowerInvariant();install=$install;root=$work;project=$project;selected=$selected;variants=$profiles;installed=$installed;cameraRoute='camera-route-input.json';expectedComponent=@($enabled.objects|Where-Object uuid -ceq $selected.waterObjectId)[0].components.WaterBodyComponent;nativeAPIs='No Water managed/MCP query/disturbance/underwater API assumed'}
	Write-WaterProbeJson (Join-Path $work 'pool-plan.json') $plan;return $plan
}
function Invoke-WaterPoolTool {
	param([int]$Port,[string]$Operation,[hashtable]$Arguments=@{},[string]$LogPath='')
	$request=@{jsonrpc='2.0';id=[guid]::NewGuid().ToString('N');method='tools/call';params=@{name=$Operation;arguments=$Arguments}}
	$response=Invoke-RestMethod -Uri "http://127.0.0.1:$Port/mcp" -Method Post -ContentType 'application/json' -Body ($request|ConvertTo-Json -Depth 50 -Compress) -TimeoutSec 20
	if($response.PSObject.Properties['error']){throw "MCP failed: $Operation"}
	$text=@($response.result.content|Where-Object type -ceq 'text');if($text.Count -ne 1){throw "Ambiguous MCP result: $Operation"}
	$envelope=$text[0].text|ConvertFrom-Json -AsHashtable -Depth 100
	if($LogPath){[IO.File]::AppendAllText($LogPath,((@{operation=$Operation;arguments=$Arguments;envelope=$envelope}|ConvertTo-Json -Depth 100 -Compress)+"`n"))}
	if(!$envelope.ok){throw "$Operation : $($envelope.message)"}
	return @{data=$envelope.data;images=@($response.result.content|Where-Object type -ceq 'image')}
}
function Wait-WaterPoolCondition([Diagnostics.Process]$Process,[string]$Stage,[scriptblock]$Check,[int]$TimeoutSeconds=120) {
	$clock=[Diagnostics.Stopwatch]::StartNew();$last=''
	do {if($Process.HasExited){throw "Pool host exited during $Stage"};try{$result=&$Check;if($result){return $result}}catch{$last=$_.Exception.Message};Start-Sleep -Milliseconds 150}while($clock.Elapsed.TotalSeconds -lt $TimeoutSeconds)
	throw "Pool timeout: $Stage. $last"
}
function Get-WaterPoolEnvironment($Plan,[string]$FrameRoot='') {
	# Clear other validation routes; the real authored camera remains authoritative.
	$values=@{TERRAENGINE_WATER_NATIVE_ACCEPTANCE='1';TERRAENGINE_WATER_VULKAN_UUID=$Plan.adapterUuid;TERRAENGINE_SUPPRESS_PROJECT_RECENTS='1';TERRAENGINE_WATER_OUTPUT_ROOT=$FrameRoot;TERRAENGINE_WATER_DRY_NATIVE_OUTPUT=''}
	foreach($name in @('TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_ROOT','TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_ROOT','TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_ROOT','TERRAENGINE_WATER_COMBINED_ROOT','TERRAENGINE_WATER_FINE_SCOPE_SHA256','TERRAENGINE_WATER_COARSE_OBJECT_ID','TERRAENGINE_WATER_EDGE_PIXELS')){$values[$name]=''}
	return $values
}
function Assert-WaterPoolInstalledPins($Plan) {
	foreach($entry in $Plan.installed){$actual=Get-WaterProbeArtifact $Plan.install $entry.path;if(!$actual -or $actual.sha256 -cne $entry.sha256){throw "Installed Pool dependency changed: $($entry.path)"}}
}
function Invoke-WaterPoolEditorSetup {
	[CmdletBinding()]
	param([Parameter(Mandatory)]$Plan,[ValidateRange(1024,65535)][int]$Port=43240)
	Assert-WaterPoolNativeOptIn;Assert-WaterPoolInstalledPins $Plan
	if(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue){throw 'Pool editor needs a free owned MCP port'}
	$root=Join-Path $Plan.root 'Editor';$null=[IO.Directory]::CreateDirectory($root);$prefs=Join-Path $root 'preferences.json'
	Write-WaterProbeJson $prefs @{recentProjects=@();autoBuildScripts=$false;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true;renderDebugDiagnostics=$true}
	# Use the installed default dock layout in the disposable editor project.
	# A collapsed unseeded Scene View cannot qualify a visual route.
	$templateSettings = Join-Path $Plan.install 'Editor/Project/Templates/UserSettings'
	$projectSettings = Join-Path $Plan.project 'UserSettings'
	if ((Test-Path -LiteralPath $templateSettings -PathType Container) -and !(Test-Path -LiteralPath $projectSettings)) {
		Copy-Item -LiteralPath $templateSettings -Destination $projectSettings -Recurse
	}
	$environment=Get-WaterPoolEnvironment $Plan;$environment.TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs
	$owner=Start-WaterHost (Join-Path $Plan.install 'Editor/TerraEngine-Editor.exe') @('--project',$Plan.project) $root $environment
	$session=@{owner=$owner;root=$root;port=$Port;rpcLog=(Join-Path $root 'rpc.jsonl');codec=@{grade='Unverified'}}
	try{
		$null=Wait-WaterPoolCondition $owner.process 'owned project listener' {
			$listener=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)
			if($listener.Count -ne 1 -or $listener[0].OwningProcess -ne $owner.process.Id){return}
			$state=(Invoke-WaterPoolTool $Port 'project.state' @{} $session.rpcLog).data
			if($state.projectRoot -ieq $Plan.project -and !$state.assetImportsActive){$state}
		}
		foreach($asset in Get-ChildItem (Join-Path $Plan.project 'Assets') -File|Where-Object Extension -in '.obj','.tmat'){$null=Invoke-WaterPoolTool $Port 'asset.import' @{path='Assets/'+$asset.Name;force=$false} $session.rpcLog}
		$null=Wait-WaterPoolCondition $owner.process 'real source import settlement' {
			$state=(Invoke-WaterPoolTool $Port 'project.state' @{} $session.rpcLog).data
			$meshes=@(Get-ChildItem (Join-Path $Plan.project 'Build/Assets') -Filter '*.temf' -File -ErrorAction SilentlyContinue)
			if(!$state.assetImportsActive -and $meshes.Count -eq 1){$state}
		}
		$null=Invoke-WaterPoolTool $Port 'scene.open' @{path=$Plan.selected.scene} $session.rpcLog
		$null=Wait-WaterPoolCondition $owner.process 'exact Pool scene' {
			$state=(Invoke-WaterPoolTool $Port 'project.state' @{} $session.rpcLog).data
			if(!$state.assetImportsActive -and ([string]$state.activeScenePath).Replace('\','/').EndsWith($Plan.selected.scene.Replace('Assets/',''),[StringComparison]::Ordinal)){$state}
		}
		$read=(Invoke-WaterPoolTool $Port 'component.get' @{object=$Plan.selected.waterObjectId;component='WaterBodyComponent'} $session.rpcLog).data
		$matches=Test-WaterPoolAuthoredSubset $Plan.expectedComponent $read.properties
		$session.codec=@{grade=$(if($matches){'ObservedAuthoredComponent'}else{'Failed'});expected=$Plan.expectedComponent;actual=$read.properties;scope='Read actual installed editor component after real scene load; not runtime behavior'}
		Write-WaterProbeJson (Join-Path $root 'authored-component.json') $session.codec
		if(!$matches){throw 'Actual loaded Pool component differs from authored source'}
		return $session
	}catch{$session.close=Close-WaterHost $owner;Write-WaterProbeJson (Join-Path $root 'setup-failure.json') @{grade='Failed';reason=$_.Exception.Message;process=$session.close};throw}
}
function Close-WaterPoolEditor($Session) {return Close-WaterHost $Session.owner}
function Read-WaterPoolTrace([string]$Path) {
	if(!(Test-Path -LiteralPath $Path)){return ,@()}
	$stream=[IO.File]::Open($Path,'Open','Read',([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete));$reader=[IO.StreamReader]::new($stream)
	$rows = [Collections.Generic.List[object]]::new()
	try {
		while ($null -ne ($line = $reader.ReadLine())) {
			if ($line.StartsWith('WATER_NATIVE {',[StringComparison]::Ordinal) -and $line.EndsWith('}')) {
				try { $rows.Add((ConvertFrom-Json -InputObject $line.Substring(13) -AsHashtable -Depth 100)) }
				catch { } # A live producer can leave its final row incomplete.
			}
		}
	}
	finally { $reader.Dispose() }
	return ,$rows.ToArray()
}
function Test-WaterPoolFields($Row,[string[]]$Fields) {
	if($Row -isnot [Collections.IDictionary]){return $false};foreach($field in $Fields){if(!$Row.Contains($field)){return $false}};return $true
}
function Get-WaterPoolMatchedFrames {
	[CmdletBinding()]
	param([Parameter(Mandatory)][AllowEmptyCollection()][object[]]$Trace,[Parameter(Mandatory)][string]$FrameRoot,[Parameter(Mandatory)][string]$AdapterUuid,[switch]$Dry)
	$frames=@();$Trace=@($Trace|Where-Object {Test-WaterPoolFields $_ @('kind')});$devices=@($Trace|Where-Object kind -ceq 'adapter-selected')
	if(@($devices|Where-Object {!(Test-WaterPoolFields $_ @('deviceUuid'))}).Count){return ,$frames}
	if(!$devices.Count -or @($devices|Where-Object deviceUuid -cne $AdapterUuid).Count){return ,$frames}
	# The color fence first bounds the candidate frames. Without it, scanning
	# every view against the whole growing trace cannot prove a completed pair.
	$outputFrames = [Collections.Generic.HashSet[uint64]]::new()
	foreach ($row in $Trace) {
		if ($row.kind -ceq 'water-output-completed' -and [string]$row['frame'] -match '^[1-9][0-9]*$') {
			$null = $outputFrames.Add([uint64]$row.frame)
		}
	}
	if (!$outputFrames.Count) { return ,$frames }
	$views=@($Trace|Where-Object {$_.kind -ceq 'view-admitted' -and (Test-WaterPoolFields $_ @('frame','renderer','backend','view','settingsRevision','presentationTarget','sourceTarget','publicationIndex','outputKind','aaMode','upscalingMode','samples','opaqueRateAttachment','waterDemand','waterRecorded','waterTarget','waterTriangles','waterMotionRecorded','waterRevision','waterEpoch','waterTick','internalWidth','internalHeight','temporalResolveCount')) -and $_.outputKind -eq 2 -and $_.aaMode -eq 0 -and $_.upscalingMode -eq 0 -and $_.samples -eq 1 -and !$_.opaqueRateAttachment -and $_.temporalResolveCount -eq 0})
	foreach($view in $views){
		if(@('frame','renderer','backend','view','settingsRevision','presentationTarget')|Where-Object {[string]$view[$_] -notmatch '^[1-9][0-9]*$'}){continue}
		if (!$outputFrames.Contains([uint64]$view.frame)) { continue }
		if(($Dry -and ($view.waterDemand -or $view.waterRecorded -or $view.waterTarget -ne 0 -or $view.waterTriangles -ne 0 -or $view.waterMotionRecorded)) -or (!$Dry -and (!$view.waterDemand -or !$view.waterRecorded -or $view.waterTriangles -le 0))){continue}
		$completed=@($Trace|Where-Object {$_.kind -ceq 'water-completed' -and (Test-WaterPoolFields $_ @('frame','renderer','backend','view','sourceTarget','waterTarget','waterRevision','waterEpoch','waterTick','triangles','samples','useEpoch','observedEpoch','frameSlot')) -and $_.frame -eq $view.frame -and $_.renderer -eq $view.renderer -and $_.backend -eq $view.backend -and $_.view -eq $view.view -and $_.sourceTarget -eq $view.sourceTarget -and $_.waterTarget -eq $view.waterTarget -and $_.waterRevision -eq $view.waterRevision -and $_.waterEpoch -eq $view.waterEpoch -and $_.waterTick -eq $view.waterTick -and $_.triangles -eq $view.waterTriangles -and $_.samples -eq $view.samples -and $_.useEpoch -gt 0 -and $_.observedEpoch -ge $_.useEpoch})
		if(!$Dry -and $completed.Count -ne 1){continue}
		if($Dry -and @($Trace|Where-Object {$_.kind -ceq 'water-completed' -and (Test-WaterPoolFields $_ @('frame','renderer','backend','view','sourceTarget','waterTarget','waterRevision','waterEpoch','waterTick','triangles','samples','useEpoch','observedEpoch','frameSlot')) -and $_.frame -eq $view.frame -and $_.renderer -eq $view.renderer -and $_.backend -eq $view.backend -and $_.view -eq $view.view}).Count){continue}
		$present=@($Trace|Where-Object {$_.kind -ceq 'runtime-present' -and (Test-WaterPoolFields $_ @('frame','renderer','backend','presentationTarget','result','frameSlot')) -and $_.frame -eq $view.frame -and $_.renderer -eq $view.renderer -and $_.backend -eq $view.backend -and $_.presentationTarget -eq $view.presentationTarget -and $_.result -eq 0})
		if($present.Count -ne 1){continue}
		$colors=@($Trace|Where-Object {$_.kind -ceq 'water-output-completed' -and (Test-WaterPoolFields $_ @('frame','renderer','backend','publicationIndex','settingsRevision','presentationTarget','frameSlot','deviceUuid','readbackSerial','imageStage','path','width','height','bytes','encoding')) -and $_.frame -eq $view.frame -and $_.renderer -eq $view.renderer -and $_.backend -eq $view.backend -and $_.publicationIndex -eq $view.publicationIndex -and $_.settingsRevision -eq $view.settingsRevision -and $_.presentationTarget -eq $view.presentationTarget -and $_.frameSlot -eq $present[0].frameSlot -and $_.deviceUuid -ceq $AdapterUuid -and $_.readbackSerial -gt 0 -and $_.imageStage -ceq 'Composited'})
		if($colors.Count -ne 1){continue};$color=$colors[0]
		if([string]$color.width -notmatch '^[1-9][0-9]*$' -or [string]$color.height -notmatch '^[1-9][0-9]*$' -or !$color.ContainsKey('encoding') -or $color.encoding -notin @(1,2)){continue}
		if(!$Dry -and $completed[0].frameSlot -ne $color.frameSlot){continue}
		if([long]$color.width -ne [long]$view.internalWidth -or [long]$color.height -ne [long]$view.internalHeight){continue}
		$artifact=Get-WaterProbeArtifact $FrameRoot $color.path
		if(!$artifact -or [long]$artifact.bytes -ne [long]$color.width*$color.height*4L -or [long]$artifact.bytes -ne [long]$color.bytes){continue}
		$frames+=@{view=$view;completedWater=$completed;present=$present[0];readback=$color;artifact=$artifact;nativeBodyIdentity='Unverified unless independently supplied exact native body proof';dryElision=$(if($Dry){'ObservedIsolatedDryPrimaryCoveredByNormalReadbackFence'}else{'NotApplicable'})}
	};return ,$frames
}
function Invoke-WaterPoolExportPair {
	[CmdletBinding()]
	param([Parameter(Mandatory)]$Plan,[ValidateRange(5,120)][int]$ObserveSeconds=35)
	Assert-WaterPoolNativeOptIn;Assert-WaterPoolInstalledPins $Plan
	$result=@{schemaVersion=1;scope='PoolOrdinaryExportAaOffSupport';grade='Unverified';variants=@();missing=@('Typed still/disturbance/underwater capability and actual behavior proof')}
	foreach($variant in $Plan.variants){
		$root=Join-Path $Plan.root ('Export-'+$variant.variant);$package=Join-Path $root 'Package';$evidence=Join-Path $root 'Evidence'
		$row=@{variant=$variant.variant;grade='Unverified';frames=@();sceneSha256=$variant.sceneSha256};$result.variants+=,$row
		$export=Start-WaterHost (Join-Path $Plan.install 'Editor/TerraEngine-Export.exe') @('--project',$Plan.project,'--profile',$variant.profile,'--output',$package,'--evidence',$evidence,'--run-id',$Plan.runNonce) (Join-Path $root 'Build')
		try{$finished=$export.process.WaitForExit(300000)}finally{$row.exportProcess=Close-WaterHost $export}
		if(!$finished -or $row.exportProcess.exitCode -ne 0 -or $row.exportProcess.forced){$row.grade='Failed';$row.reason='Ordinary export did not terminate successfully';continue}
		$exportResult=Read-WaterProbeJson (Join-Path $evidence 'export-result.json');$archive=[IO.Path]::GetFullPath($exportResult.package.archivePath);$launcher=[IO.Path]::ChangeExtension($archive,'.exe')
		if(!$exportResult.success -or [IO.Path]::GetDirectoryName($archive) -ine $package -or !(Test-Path $archive -PathType Leaf) -or !(Test-Path $launcher -PathType Leaf)){throw 'Exporter did not publish its exact owned normal package'}
		$row.launcher=Get-WaterPoolArtifact $Plan.root $launcher;$row.archive=Get-WaterPoolArtifact $Plan.root $archive
		$runtime=Join-Path $root 'Runtime';$frames=Join-Path $runtime 'Frames';$null=[IO.Directory]::CreateDirectory($frames)
		$environment=Get-WaterPoolEnvironment $Plan $frames
		if($variant.variant -ceq 'disabled'){$environment.TERRAENGINE_WATER_DRY_NATIVE_OUTPUT='1'}
		$player=Start-WaterHost $launcher @() $runtime $environment
		try{
			$clock=[Diagnostics.Stopwatch]::StartNew();do{
				$trace=Read-WaterPoolTrace (Join-Path $runtime 'stderr.log')
				$row.frames=Get-WaterPoolMatchedFrames -Trace $trace -FrameRoot $frames -AdapterUuid $Plan.adapterUuid -Dry:($variant.variant -ceq 'disabled')
				if($row.frames.Count){break};Start-Sleep -Milliseconds 250
			}while(!$player.process.HasExited -and $clock.Elapsed.TotalSeconds -lt $ObserveSeconds)
		}finally{$row.runtimeProcess=Close-WaterHost $player}
		$trace=Read-WaterPoolTrace (Join-Path $runtime 'stderr.log');$row.devices=@($trace|Where-Object kind -ceq 'adapter-selected');$row.validationRequested=$false
		$row.validationErrorObserved=[bool](Select-String -LiteralPath (Join-Path $runtime 'stdout.log'),(Join-Path $runtime 'stderr.log') -Pattern 'Validation Error|VUID-' -Quiet)
		if($row.runtimeProcess.forced -or $row.runtimeProcess.exitCode -ne 0 -or $row.validationErrorObserved -or !$row.devices.Count -or @($row.devices|Where-Object deviceUuid -cne $Plan.adapterUuid).Count){$row.grade='Failed';$row.reason='Runtime lifecycle, device admission or validation guard failed'}
		elseif($row.frames.Count){$row.grade=if($variant.variant -ceq 'enabled'){'ObservedAaOffWaterReadback'}else{'ObservedAaOffDryReadback'} }
		else{$row.reason=if($variant.variant -ceq 'disabled'){'Missing completed normal dry color/zero-stage proof; absent Water ledger never proves elision'}else{'No exact completed AA-Off Water/present/readback join'}}
		Write-WaterProbeJson (Join-Path $root 'variant.json') $row
	}
	# Colors are retained honestly; differing epoch/pose/lighting cannot be
	# silently aligned or graded as a matched visual or stillness comparison.
	if(@($result.variants|Where-Object grade -ceq 'Failed').Count){$result.grade='Failed'}
	$result.pixelComparison=@{grade='Unverified';reason='Requires exact camera/scene-lighting/phase counterpart and actual dry completed zero-stage ledger'}
	Assert-WaterPoolInstalledPins $Plan
	Write-WaterProbeJson (Join-Path $Plan.root 'pool-export-support.json') $result;return $result
}
function Invoke-WaterPoolCameraRoute {
	[CmdletBinding()]
	param([Parameter(Mandatory)]$Plan,[Parameter(Mandatory)]$Session,
		[int[]]$PoseIndices=@(0,180,360,540,720,900,1080,1260,1440,1620,1800))
	Assert-WaterPoolNativeOptIn
	$route=Read-WaterProbeJson (Join-Path $Plan.root $Plan.cameraRoute)
	$indices=@($PoseIndices|Sort-Object -Unique)
	if(!$indices.Count -or $indices[0] -lt 0 -or $indices[-1] -ge $route.poses.Count){throw 'Camera route indices are outside the frozen input file'}
	$directory=Join-Path $Session.root 'CameraRoute';if(Test-Path $directory){throw 'Use a fresh route evidence directory'};$null=[IO.Directory]::CreateDirectory($directory)
	$report=@{schemaVersion=1;scope='ActualSceneInputAndNativeCaptureSupport';grade='Unverified';durationSeconds=$route.durationSeconds;requestedInputCount=$indices.Count;frozenInputCount=$route.poses.Count;fullInputCoverage=($indices.Count -eq $route.poses.Count);samples=@();missing=@('Native underwater/optics and still/disturbance typed capability','Exact consumed30second Water simulation/camera schedule')}
	$graphics=(Invoke-WaterPoolTool $Session.port 'scene_view.graphics.get' @{} $Session.rpcLog).data
	$request=(Invoke-WaterPoolTool $Session.port 'scene_view.graphics.request' @{lifecycle=$graphics.lifecycle;view=$graphics.view;baseRevision=$graphics.revision;values=@(@{id=64;value=0})} $Session.rpcLog).data.receipt
	$receipt=Wait-WaterPoolCondition $Session.owner.process 'actual Scene AA Off' {
		$r=(Invoke-WaterPoolTool $Session.port 'scene_view.graphics.receipt' @{graphicsRequestId=$request.graphicsRequestId} $Session.rpcLog).data.receipt
		$current=(Invoke-WaterPoolTool $Session.port 'scene_view.graphics.get' @{} $Session.rpcLog).data
		if($r.reason -ne 0){throw $r.detail};if([uint64]$r.appliedFrameId -gt 0 -and ($current.effective.values|Where-Object id -eq 64).value -eq 0){$r}
	}
	$clock=[Diagnostics.Stopwatch]::StartNew();$lastFrame=0UL
	foreach($index in $indices){
		$pose=$route.poses[$index]
		while($clock.Elapsed.TotalSeconds -lt [double]$pose.relativeTimeSeconds){Start-Sleep -Milliseconds 10}
		# Own a fresh trace window for this pose. Unrelated older frames can
		# otherwise fill the bounded ring before a later exit is captured.
		$traceAvailable = $true
		try { $null = Invoke-WaterPoolTool $Session.port 'scene_view.trace.start' @{} $Session.rpcLog }
		catch { $traceAvailable = $false; $report.traceFailure = $_.Exception.Message }
		$inputTime=$clock.Elapsed.TotalSeconds
		# Scene View accepts both endpoints as canonical world positions.
		$cell = @{x='0';y='0';z='0'}
		$position = @{cell=$cell;offsetMetres=$pose.positionMetres}
		$focus = @{cell=$cell;offsetMetres=$pose.lookAtMetres}
		$camera=(Invoke-WaterPoolTool $Session.port 'scene_view.camera.set' @{position=$position;focus=$focus} $Session.rpcLog).data.state
		$row=@{inputIndex=$index;authoredRelativeSeconds=$pose.relativeTimeSeconds;actualInputElapsedSeconds=$inputTime;queuedPoseSequence=[string]$camera.queuedPoseSequence;grade='Unverified';capture=$null;nativePoseJoin=$null;waterViewEvidence=@();underwaterEffect='Unverified'}
		$report.samples+=,$row
		try{
			$captured=Wait-WaterPoolCondition $Session.owner.process 'actual native Scene capture' {
				# Active Water stages the ordinary camera output even with AA Off.
				# The legacy alias loses the exact graphics revision needed to
				# join this native frame to the sampled Scene View image.
				$r=Invoke-WaterPoolTool $Session.port 'scene_view.capture' @{freshness='latestCompleted';imageStage='composited';includeOverlays=$false} $Session.rpcLog
				$c=$r.data
				if($c.backendReadback -and !$c.deterministicFallback -and $c.backendTarget -and !$c.backendTarget.dedicatedCaptureTarget -and $c.sourceKind -ceq 'scene_view' -and [uint64]$c.frameId -gt $lastFrame -and [uint64]$c.frameId -ge [uint64]$receipt.appliedFrameId -and $c.width -ge 100 -and $c.height -ge 100 -and $c.width -eq $c.backendTarget.sourceWidth -and $c.height -eq $c.backendTarget.sourceHeight -and $r.images.Count -eq 1){
					$r.nativePoseJoin=$null;$r.nativeTrace=$null
					if($traceAvailable){
						$r.nativeTrace=(Invoke-WaterPoolTool $Session.port 'scene_view.trace.get' @{afterSequence='0';limit=1024} $Session.rpcLog).data.trace
						$r.nativePoseJoin=Find-WaterCommissionPoseJoin $r.nativeTrace $c $row.queuedPoseSequence
						if(!$r.nativePoseJoin -or !$r.nativePoseJoin.uiCompletionObserved){return}
					}
					$r
				}
			} 15
			$cap=$captured.data;$lastFrame=[uint64]$cap.frameId;$path=Join-Path $directory ("pose-$index.png")
			[IO.File]::WriteAllBytes($path,[Convert]::FromBase64String($captured.images[0].data));$row.capture=$cap;$row.artifact=Get-WaterPoolArtifact $Plan.root $path
			if($traceAvailable){
				$row.nativePoseJoin=$captured.nativePoseJoin
				Write-WaterProbeJson (Join-Path $directory ("pose-$index-trace.json")) $captured.nativeTrace
			}
			$native=Read-WaterPoolTrace (Join-Path $Session.root 'stderr.log')
			$row.waterViewEvidence=@($native|Where-Object {$_.kind -ceq 'view-admitted' -and (Test-WaterPoolFields $_ @('frame','renderer','backend','view','settingsRevision','presentationTarget','sourceTarget','publicationIndex','outputKind','aaMode','upscalingMode','samples','opaqueRateAttachment','waterDemand','waterRecorded','waterTarget','waterTriangles','waterMotionRecorded','waterRevision','waterEpoch','waterTick','internalWidth','internalHeight','temporalResolveCount')) -and $_.outputKind -eq 1 -and [string]$_.frame -ceq [string]$cap.frameId})
			if($row.nativePoseJoin){$row.grade='ObservedExactScenePoseCapture'}
		}catch{$row.reason=$_.Exception.Message}
		finally {
			if ($traceAvailable) { $null = Invoke-WaterPoolTool $Session.port 'scene_view.trace.stop' @{} $Session.rpcLog }
		}
	}
	$report.actualElapsedSeconds=$clock.Elapsed.TotalSeconds
	$report.exactPoseCaptureCount=@($report.samples|Where-Object grade -ceq 'ObservedExactScenePoseCapture').Count
	# Even all requested captures are supporting proof only. A subset or slow
	# MCP schedule cannot be re-labelled the full60Hz/30s behavioral replay.
	Write-WaterProbeJson (Join-Path $directory 'route-support.json') $report;return $report
}

function Get-WaterPoolBehaviorStatus {
	# No managed/MCP Water behavior API is assumed. Future native signatures
	# must add a reviewed adapter and exact owner joins before changing grades.
	[CmdletBinding()]
	param([Parameter(Mandatory)]$Plan,[AllowNull()]$CapabilityEvidence=$null)
	$rows=@();foreach($id in @('still30','disturbance-reflection-settle','underwater-volume-and-optics','visible-depth-normal-parity')){$rows+=@{id=$id;grade='Unverified';reason='Installed typed behavior capability/signature not bound in this adapter';evidence=@()}}
	return @{schemaVersion=1;fixtureId=$Plan.fixtureId;grade='Unverified';capabilityEvidenceProvided=($null -ne $CapabilityEvidence);capabilityEvidence=$CapabilityEvidence;checks=$rows;clock='Runtime ticks cannot be manufactured from render delta';cameraRoute=$Plan.cameraRoute}
}
Export-ModuleMember -Function New-WaterPoolRunPlan,Invoke-WaterPoolEditorSetup,Close-WaterPoolEditor,Invoke-WaterPoolExportPair,Get-WaterPoolMatchedFrames,Get-WaterPoolBehaviorStatus,Invoke-WaterPoolCameraRoute,Read-WaterPoolTrace,Test-WaterPoolAuthoredSubset
