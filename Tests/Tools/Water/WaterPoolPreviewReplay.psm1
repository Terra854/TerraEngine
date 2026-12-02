#requires -Version 7.4
# Testing-only Water preview replay. Import and evidence inspection launch nothing.
# Parent example after preparing a fresh New-WaterPoolRunPlan:
# Import-Module <this-file>; Invoke-WaterPoolPreviewReplay -Plan $plan -WaterToolRoot <installed-or-source Tests/Tools/Water> -Port 43244
# Native sample and renderer grades are separate from optical/finite exit archives.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$script:PreviewReplayModulePath=$PSCommandPath
function Assert-Preview($Value,[string]$Reason){if(!$Value){throw $Reason}}
function Test-PreviewEqual($A,$B){
	if($null -eq $A -or $null -eq $B){return $null -eq $A -and $null -eq $B}
	if($A -is [Collections.IDictionary] -or $B -is [Collections.IDictionary]){
		if($A -isnot [Collections.IDictionary] -or $B -isnot [Collections.IDictionary] -or $A.Count -ne $B.Count){return $false}
		foreach($k in $A.Keys){if(!$B.Contains($k) -or !(Test-PreviewEqual $A[$k] $B[$k])){return $false}};return $true
	}
	if($A -is [array] -or $B -is [array]){if($A -isnot [array] -or $B -isnot [array] -or $A.Count -ne $B.Count){return $false};for($i=0;$i -lt $A.Count;$i++){if(!(Test-PreviewEqual $A[$i] $B[$i])){return $false}};return $true}
	if($A -is [bool] -or $B -is [bool]){return $A -is [bool] -and $B -is [bool] -and $A -eq $B}
	if($A -is [string] -or $B -is [string]){return $A -is [string] -and $B -is [string] -and $A -ceq $B}
	return [double]::IsFinite([double]$A) -and [double]::IsFinite([double]$B) -and [double]$A -eq [double]$B
}
function Get-PreviewUInt($Value,[switch]$Zero){Assert-Preview ($Value -is [string] -and $Value -cmatch '^(0|[1-9][0-9]*)$') 'Expected exact decimal uint64 string';$n=[uint64]::Parse($Value,[Globalization.CultureInfo]::InvariantCulture);Assert-Preview ($Zero -or $n -gt 0) 'Expected nonzero identity';return $n}
function Get-PreviewFieldUInt($Value){Assert-Preview ($Value -isnot [bool] -and [string]$Value -cmatch '^(0|[1-9][0-9]*)$') 'Expected integer trace identity';return [uint64]$Value}
function Test-PreviewFiniteVector($Value,[int]$Count=3){return $Value -is [array] -and $Value.Count -eq $Count -and @($Value|Where-Object {$_ -is [bool] -or $_ -is [string] -or ![double]::IsFinite([double]$_)}).Count -eq 0}
function Read-WaterPreviewTrace([string]$Path,[hashtable]$Cursor){
	if($null -ne $Cursor){return Read-WaterPreviewTraceIncremental $Path $Cursor}

	$rows=[Collections.Generic.List[object]]::new();$issues=[Collections.Generic.List[object]]::new();if(!(Test-Path -LiteralPath $Path)){return @{rows=@();issues=@('TraceAbsent')}}
	$stream=[IO.File]::Open($Path,'Open','Read',([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete));$reader=[IO.StreamReader]::new($stream);$lineNumber=0
	try{while($null -ne ($line=$reader.ReadLine())){++$lineNumber;if(!$line.StartsWith('WATER_NATIVE ',[StringComparison]::Ordinal)){continue};try{$r=$line.Substring(13)|ConvertFrom-Json -AsHashtable -Depth 100;Assert-Preview ($r -is [Collections.IDictionary]) 'Trace row not object';$r['_traceIndex']=$lineNumber;$rows.Add($r)}catch{$issues.Add(@{line=$lineNumber;reason=$_.Exception.Message;raw=$line})}}}finally{$reader.Dispose()}
	return @{rows=$rows.ToArray();issues=$issues.ToArray()}
}
function Get-PreviewCompletionKey($Row){
	# Normalize only actual integer trace identities, with an unambiguous separator.
	$parts=foreach($key in @('frame','renderer','backend','view','sourceTarget','waterTarget','waterRevision','waterEpoch','waterTick')){[string](Get-PreviewFieldUInt $Row[$key])}
	return $parts -join '|'
}
function Add-PreviewIndex($Index,[string]$Key,$Row){
	if(!$Index.ContainsKey($Key)){$Index[$Key]=[Collections.Generic.List[object]]::new()};$Index[$Key].Add($Row)
}
function Get-WaterPoolPreviewEvidence {
	[CmdletBinding()]param([Parameter(Mandatory)][AllowEmptyCollection()][object[]]$Trace,[Parameter(Mandatory)]$PreviewPlan,[Parameter(Mandatory)][uint64]$ProcessId)
	$report=@{schemaVersion=1;grade='Unverified';sampleGrade='Unverified';rendererGrade='Unverified';displayedPixelGrade='Unverified';opticalArchiveGrade='Independent';missing=@();joins=@();requestId='0';sampleCount=0;nonzeroMotionObserved=$false}
	try{
		$p=$PreviewPlan;Assert-Preview ((Get-PreviewUInt $p.processId) -eq $ProcessId) 'Plan process does not match owned host';$arm=Get-PreviewUInt $p.armedTick;$epoch=Get-PreviewUInt $p.epoch
		$rows=@($Trace|Where-Object {$_.Contains('kind') -and ([string]$_.kind).StartsWith('water-preview-',[StringComparison]::Ordinal) -and $_.Contains('runNonce') -and $_.runNonce -ceq $p.runNonce})
		Assert-Preview ($rows.Count -gt 0) 'Preview rows absent';$previousFrame=0UL;foreach($r in $rows){Assert-Preview ($r.fixtureId -ceq 'water-pool-preview-v1' -and (Get-PreviewUInt $r.processId) -eq $ProcessId) 'Mixed preview fixture/process';$nextFrame=Get-PreviewUInt $r.engineObserverFrameId;Assert-Preview ($nextFrame -ge $previousFrame) 'Preview observer frames regressed';$previousFrame=$nextFrame}
		$bad=@($rows|Where-Object {$_.kind -ceq 'water-preview-sample-gap' -or ($_.kind -ceq 'water-preview-probe-state' -and $_.status -in @('Stale','Unavailable'))});Assert-Preview (!$bad.Count) 'Native stale/unavailable/exact-tick gap retained'
		$plans=@($rows|Where-Object kind -ceq 'water-preview-plan');Assert-Preview ($plans.Count -eq 1 -and $plans[0].status -ceq 'Frozen' -and (Test-PreviewEqual $plans[0].plan $p)) 'Exact frozen native plan absent/ambiguous'
		$owners=@($rows|Where-Object {$_.kind -ceq 'water-preview-owner' -and $_._traceIndex -lt $plans[0]._traceIndex -and (Test-PreviewEqual $_.body $p.body) -and $_.componentGeneration -ceq $p.componentGeneration -and $_.transformRevision -ceq $p.transformRevision -and $_.waterTime.epoch -ceq $p.epoch -and (Get-PreviewUInt $_.waterTime.tick -Zero) -lt $arm -and $_.enabled -is [bool] -and $_.enabled});Assert-Preview ($owners.Count -gt 0) 'Actual pre-plan owned future-tick anchor absent'
		$requests=@($rows|Where-Object kind -ceq 'water-preview-request');Assert-Preview ($requests.Count -eq 1 -and $requests[0].status -ceq 'Pending') 'One actual native request required';$request=$requests[0];$requestId=Get-PreviewUInt $request.requestId;$report.requestId=[string]$requestId
		Assert-Preview ((Get-PreviewUInt $request.armedWaterTime.epoch) -eq $epoch -and (Get-PreviewUInt $request.armedWaterTime.tick -Zero) -eq $arm -and $request._traceIndex -gt $plans[0]._traceIndex) 'Request did not follow exact arm/plan'
		$receipts=@($rows|Where-Object kind -ceq 'water-preview-receipt');Assert-Preview ($receipts.Count -ge 2) 'Native pending/applied receipt pair absent';foreach($r in $receipts){Assert-Preview ((Get-PreviewUInt $r.requestId) -eq $requestId -and $r._traceIndex -gt $request._traceIndex) 'Wrong or early native receipt'}
		Assert-Preview ($receipts[0].status -ceq 'Pending') 'First actual receipt not Pending';$applied=@($receipts|Where-Object status -ceq 'Applied');Assert-Preview ($applied.Count -eq 1 -and $receipts[-1].status -ceq 'Applied' -and @($receipts|Where-Object status -notin @('Pending','Applied')).Count -eq 0) 'No unique terminal Applied receipt'
		$applied=$applied[0];$applyTick=Get-PreviewUInt $applied.appliedWaterTime.tick;Assert-Preview ((Get-PreviewUInt $applied.appliedWaterTime.epoch) -eq $epoch -and $applyTick -gt $arm -and (Get-PreviewUInt $applied.publicationRevision) -gt (Get-PreviewUInt $request.publicationRevision)) 'Applied receipt lacks future actual tick/revision'
		$samples=@($rows|Where-Object kind -ceq 'water-preview-sample');$report.sampleCount=$samples.Count;Assert-Preview ($samples.Count -eq $p.marks.Count*$p.sampleTicks.Count) 'Required sample matrix incomplete or duplicate'
		$baseline=@{};$lastSampleTick=0UL
		# O(trace + samples) indexing replaces sample-times-entire-log predicates.
		# Lists retain duplicates so every original exact uniqueness guard survives.
		$sampleIndex=[Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
		$neededFrames=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
		foreach($sample in $samples){Add-PreviewIndex $sampleIndex ([string]$sample.waterTime.tick+'|'+[string]$sample.markId) $sample;$null=$neededFrames.Add([string](Get-PreviewUInt $sample.engineObserverFrameId))}
		$viewIndex=[Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
		$completionIndex=[Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
		foreach($r in $Trace){
			if(!$r.Contains('kind') -or $r.kind -cnotin @('view-admitted','water-completed')){continue}
			$frameKey=[string](Get-PreviewFieldUInt $r.frame);if(!$neededFrames.Contains($frameKey)){continue}
			if($r.kind -ceq 'view-admitted'){Add-PreviewIndex $viewIndex $frameKey $r}else{Add-PreviewIndex $completionIndex (Get-PreviewCompletionKey $r) $r}
		}
		foreach($tickText in $p.sampleTicks){$tick=Get-PreviewUInt $tickText -Zero;foreach($mark in $p.marks){
			$sampleKey=[string]$tickText+'|'+[string]$mark.id;$match=if($sampleIndex.ContainsKey($sampleKey)){$sampleIndex[$sampleKey].ToArray()}else{@()};$match=@($match);Assert-Preview ($match.Count -eq 1) 'Missing/duplicate exact sample';$sample=$match[0];Assert-Preview ($tick -ge $lastSampleTick) 'Sample ticks regressed';$lastSampleTick=$tick
			Assert-Preview ((Get-PreviewUInt $sample.requestId) -eq $requestId -and (Get-PreviewUInt $sample.waterTime.epoch) -eq $epoch -and (Test-PreviewEqual $sample.body $p.body) -and $sample.componentGeneration -ceq $p.componentGeneration -and $sample.transformRevision -ceq $p.transformRevision) 'Sample owner mismatch'
			Assert-Preview ($sample.succeeded -is [bool] -and $sample.succeeded -and $sample.geometryReason -eq 0 -and $sample.disturbanceReason -eq 0 -and $sample.worldError -eq 0 -and $null -ne $sample.sample) 'Dry/invalid sample cannot prove wet preview'
			Assert-Preview ((Test-PreviewEqual $sample.requestedPosition $mark.position) -and (Test-PreviewEqual $sample.sample.body $p.body) -and (Test-PreviewEqual $sample.sample.waterTime $sample.waterTime)) 'Actual sample position/body/time mismatch'
			foreach($v in @($sample.sample.normal,$sample.sample.surfaceVelocityMetresPerSecond,$sample.sample.meanCurrentMetresPerSecond,$sample.sample.surfacePosition.offsetMetres)){Assert-Preview (Test-PreviewFiniteVector $v) 'Nonfinite sampled numeric vector'}
			Assert-Preview ([double]::IsFinite([double]$sample.sample.bottomDepthMetres) -and $sample.sample.bottomDepthMetres -gt 0) 'Invalid sampled bottom'

			if($tick -eq $arm){$baseline[$mark.id]=$sample.sample.surfacePosition}
			elseif($tick -ge $applyTick -and $baseline.ContainsKey($mark.id)){
				$before=$baseline[$mark.id];$after=$sample.sample.surfacePosition;$dy=([decimal]$after.cell.y-[decimal]$before.cell.y)*([decimal]65536)+[decimal]$after.offsetMetres[1]-[decimal]$before.offsetMetres[1]
				if([math]::Abs([double]$dy) -gt 1e-9 -or [math]::Abs([double]$sample.sample.surfaceVelocityMetresPerSecond[1]) -gt 1e-9){$report.nonzeroMotionObserved=$true}
			}
		}}
		$report.sampleGrade='ObservedFiniteSamples'
		foreach($sample in $samples){
			$tick=Get-PreviewUInt $sample.waterTime.tick -Zero;$tickText=$sample.waterTime.tick
			$frame=Get-PreviewUInt $sample.engineObserverFrameId;$revision=Get-PreviewUInt $sample.publicationRevision
			$frameViews=if($viewIndex.ContainsKey([string]$frame)){$viewIndex[[string]$frame].ToArray()}else{@()};$joined=@($frameViews|Where-Object {(Get-PreviewFieldUInt $_.frame) -eq $frame -and (Get-PreviewFieldUInt $_.waterRevision) -eq $revision -and (Get-PreviewFieldUInt $_.waterEpoch) -eq $epoch -and (Get-PreviewFieldUInt $_.waterTick) -eq $tick -and $_.outputKind -eq 1 -and $_.aaMode -eq 0 -and $_.upscalingMode -eq 0 -and $_.samples -eq 1 -and $_.opaqueRateAttachment -is [bool] -and !$_.opaqueRateAttachment -and $_.waterRecorded -is [bool] -and $_.waterRecorded -and $_.waterTriangles -gt 0 -and $_.internalWidth -gt 0 -and $_.internalHeight -gt 0 -and $_.temporalResolveCount -eq 0})
			Assert-Preview ($joined.Count -eq 1) 'Exact sealed-frame native Scene admission absent/ambiguous';$view=$joined[0]
			foreach($key in @('renderer','backend','view','sourceTarget','waterTarget')){Assert-Preview ((Get-PreviewFieldUInt $view[$key]) -gt 0) 'Native target identity unavailable'}
			$completionKey=Get-PreviewCompletionKey $view;$exactCompletions=if($completionIndex.ContainsKey($completionKey)){$completionIndex[$completionKey].ToArray()}else{@()};$fences=@($exactCompletions|Where-Object {$c=$_;$equal=$true;foreach($key in @('frame','renderer','backend','view','sourceTarget','waterTarget','waterRevision','waterEpoch','waterTick')){if((Get-PreviewFieldUInt $c[$key]) -ne (Get-PreviewFieldUInt $view[$key])){$equal=$false}};$equal -and $c.triangles -eq $view.waterTriangles -and $c.samples -eq $view.samples -and (Get-PreviewFieldUInt $c.sceneGeneration) -eq (Get-PreviewUInt $p.body.sceneGeneration) -and (Get-PreviewFieldUInt $c.useEpoch) -gt 0 -and (Get-PreviewFieldUInt $c.observedEpoch) -ge (Get-PreviewFieldUInt $c.useEpoch)})
			Assert-Preview ($fences.Count -eq 1) 'Exact native Water completion/fence tuple absent/ambiguous'
			$report.joins+=,@{markId=$sample.markId;tick=$tickText;sample=$sample;admission=$view;completion=$fences[0]}
		}
		$report.rendererGrade='ObservedExactAdmissionAndFence';Assert-Preview $report.nonzeroMotionObserved 'No actual nonzero sampled disturbance after Applied';$report.grade='ObservedNativePreviewSampleAndRendererJoin'
	}catch{$report.missing+=,$_.Exception.Message}
	return $report
}
function Initialize-WaterPreviewDependencies([string]$Root){
	$script:PreviewPoolModule=Import-Module (Join-Path $Root 'WaterPoolReplay.psm1') -PassThru
	$script:PreviewFilesModule=Import-Module (Join-Path $Root 'WaterProbeFiles.psm1') -PassThru;$script:PreviewHostsModule=Import-Module (Join-Path $Root 'WaterProbeHosts.psm1') -PassThru
}
# Retain dependency module owners and invoke their actual helpers in-module;
# do not leak or depend on transient function-local import commands.
function Write-PreviewJson($Path,$Value){& $script:PreviewFilesModule {param($p,$v) Write-WaterProbeJson $p $v} $Path $Value}
function Read-PreviewJson($Path){return & $script:PreviewFilesModule {param($p) Read-WaterProbeJson $p} $Path}
function Assert-PreviewNoReparse($Path){& $script:PreviewFilesModule {param($p) Assert-WaterProbeNoReparseAncestor $p} $Path}
function Start-PreviewHost($Exe,$Arguments,$Log,$Environment){return & $script:PreviewHostsModule {param($e,$a,$l,$v) Start-WaterHost $e $a $l $v} $Exe $Arguments $Log $Environment}
function Close-PreviewHost($Owner){return & $script:PreviewHostsModule {param($o) Close-WaterHost $o} $Owner}
function Invoke-PreviewRpc([int]$Port,[string]$Operation,[hashtable]$Arguments,[string]$Log){return & $script:PreviewPoolModule {param($p,$o,$a,$l) Invoke-WaterPoolTool $p $o $a $l} $Port $Operation $Arguments $Log}
function Wait-Preview([Diagnostics.Process]$Process,[string]$Stage,[scriptblock]$Check,[int]$Seconds){$clock=[Diagnostics.Stopwatch]::StartNew();$last='';do{if($Process.HasExited){throw "Owned preview editor exited during $Stage"};try{$r=& $Check;if($r){return $r}}catch{$last=$_.Exception.Message};Start-Sleep -Milliseconds 150}while($clock.Elapsed.TotalSeconds -lt $Seconds);throw "Preview timeout $Stage : $last"}
function Invoke-WaterPoolPreviewReplay {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[string]$WaterToolRoot=$PSScriptRoot,[ValidateRange(1024,65535)][int]$Port=43244,[ValidateRange(120,1800)][int]$ArmLeadTicks=240,[ValidateRange(30,300)][int]$TimeoutSeconds=120,[ValidateSet('Smoke','WallReflection')][string]$ScenarioMode='Smoke',[double]$RequestedVelocityMetresPerSecond=.2)
	Initialize-WaterPreviewDependencies $WaterToolRoot
	& $script:PreviewPoolModule {param($p) Assert-WaterPoolNativeOptIn;Assert-WaterPoolInstalledPins $p} $Plan
	Assert-Preview (!(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)) 'Preview needs a free owned port'
	$root=Join-Path $Plan.root 'PreviewEditor';Assert-PreviewNoReparse $root;Assert-Preview (!(Test-Path -LiteralPath $root)) 'Preview directory must be fresh';$null=[IO.Directory]::CreateDirectory($root)
	$evidence=Join-Path $root 'Evidence';$hostRoot=Join-Path $root 'Host';$null=[IO.Directory]::CreateDirectory($evidence);$nonce=[guid]::NewGuid().ToString('N');$planPath=Join-Path $evidence ("water-preview-$nonce.json");$rpc=Join-Path $root 'rpc.jsonl';$prefs=Join-Path $root 'preferences.json'
	Write-PreviewJson $prefs @{recentProjects=@();autoBuildScripts=$false;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true;renderDebugDiagnostics=$true}
	$template=Join-Path $Plan.install 'Editor/Project/Templates/UserSettings';$settings=Join-Path $Plan.project 'UserSettings';if((Test-Path -LiteralPath $template)-and !(Test-Path -LiteralPath $settings)){Copy-Item -LiteralPath $template -Destination $settings -Recurse}
	$environment=& $script:PreviewPoolModule {param($p,$r) Get-WaterPoolEnvironment $p $r} $Plan $evidence
	$environment.TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs;$environment.TERRAENGINE_WATER_PREVIEW_PLAN=$planPath;$environment.TERRAENGINE_WATER_PREVIEW_RUN_NONCE=$nonce;$environment.TERRAENGINE_WATER_PREVIEW_BODY_ID=$Plan.selected.waterObjectId
	$traceCursor=@{};$owner=$null;$nativePlan=$null;$result=@{schemaVersion=1;grade='Unverified';sampleGrade='Unverified';rendererGrade='Unverified';opticalArchiveGrade='Independent';runNonce=$nonce;root=$root;missing=@()}
	try{
		$owner=Start-PreviewHost (Join-Path $Plan.install 'Editor/TerraEngine-Editor.exe') @('--project',$Plan.project) $hostRoot $environment;$result.processId=[string]$owner.process.Id;$stderr=Join-Path $hostRoot 'stderr.log'
		$null=Wait-Preview $owner.process 'owned project' { $l=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue);if($l.Count -ne 1 -or $l[0].OwningProcess -ne $owner.process.Id){return};$s=(Invoke-PreviewRpc $Port 'project.state' @{} $rpc).data;if($s.projectRoot -ieq $Plan.project -and !$s.assetImportsActive){$s}} $TimeoutSeconds
		foreach($asset in Get-ChildItem (Join-Path $Plan.project 'Assets') -File|Where-Object Extension -in '.obj','.tmat'){$null=Invoke-PreviewRpc $Port 'asset.import' @{path='Assets/'+$asset.Name;force=$false} $rpc}
		$null=Wait-Preview $owner.process 'real cook' {$s=(Invoke-PreviewRpc $Port 'project.state' @{} $rpc).data;if(!$s.assetImportsActive -and @(Get-ChildItem (Join-Path $Plan.project 'Build/Assets') -Filter '*.temf' -File -ErrorAction SilentlyContinue).Count -eq 1){$s}} $TimeoutSeconds
		$null=Invoke-PreviewRpc $Port 'scene.open' @{path=$Plan.selected.scene} $rpc
		$null=Wait-Preview $owner.process 'exact loaded scene' {$s=(Invoke-PreviewRpc $Port 'project.state' @{} $rpc).data;if(!$s.assetImportsActive -and ([string]$s.activeScenePath).Replace('\','/').EndsWith($Plan.selected.scene.Replace('Assets/',''),[StringComparison]::Ordinal)){$s}} $TimeoutSeconds
		$component=(Invoke-PreviewRpc $Port 'component.get' @{object=$Plan.selected.waterObjectId;component='WaterBodyComponent'} $rpc).data;Assert-Preview (& $script:PreviewPoolModule {param($e,$a) Test-WaterPoolAuthoredSubset $e $a} $Plan.expectedComponent $component.properties) 'Installed preview authored component mismatch';Write-PreviewJson (Join-Path $root 'authored-component.json') $component
		$g=(Invoke-PreviewRpc $Port 'scene_view.graphics.get' @{} $rpc).data;$request=(Invoke-PreviewRpc $Port 'scene_view.graphics.request' @{lifecycle=$g.lifecycle;view=$g.view;baseRevision=$g.revision;values=@(@{id=64;value=0})} $rpc).data.receipt
		$null=Wait-Preview $owner.process 'AAOff applied' {$r=(Invoke-PreviewRpc $Port 'scene_view.graphics.receipt' @{graphicsRequestId=$request.graphicsRequestId} $rpc).data.receipt;if($r.reason -ne 0){throw $r.detail};if([uint64]$r.appliedFrameId -gt 0){$r}} $TimeoutSeconds
		$route=Read-PreviewJson (Join-Path $Plan.fixture ($Plan.selected.metadataDirectory+'/camera-route.json'));$pose=$route.poses[0];$null=Invoke-PreviewRpc $Port 'scene_view.camera.set' @{position=@{cell=@{x='0';y='0';z='0'};offsetMetres=$pose.positionMetres};focus=@{cell=@{x='0';y='0';z='0'};offsetMetres=$pose.lookAtMetres}} $rpc
		$observed=Wait-Preview $owner.process 'actual preview owner' {$t=Read-WaterPreviewTrace -Path $stderr -Cursor $traceCursor;$c=@($t.rows|Where-Object {$_.kind -ceq 'water-preview-owner' -and $_.runNonce -ceq $nonce -and $_.processId -ceq [string]$owner.process.Id -and $_.body.objectId -ceq $Plan.selected.waterObjectId -and $_.enabled});if($c.Count){$c[-1]}} $TimeoutSeconds
		Write-PreviewJson (Join-Path $root 'observed-owner.json') $observed
		$marksFile=Read-PreviewJson (Join-Path $Plan.fixture ($Plan.selected.metadataDirectory+'/query-and-pick-marks.json'));$wet=@($marksFile.pickMarks|Where-Object {$_.expectedDomain -ceq 'Water' -and $_.expectedObjectId -ceq $Plan.selected.waterObjectId}|Select-Object -First 5);Assert-Preview ($wet.Count -gt 0) 'Predeclared wet marks missing'
		$marks=@($wet|ForEach-Object {@{id=$_.id;position=@{cell=@{x='0';y='0';z='0'};offsetMetres=$_.positionMetres}}});$arm=(Get-PreviewUInt $observed.waterTime.tick -Zero)+[uint64]$ArmLeadTicks
		$nativePlan=@{schemaVersion=1;fixtureId='water-pool-preview-v1';runNonce=$nonce;processId=[string]$owner.process.Id;body=$observed.body;componentGeneration=$observed.componentGeneration;transformRevision=$observed.transformRevision;epoch=$observed.waterTime.epoch;armedTick=[string]$arm;impulse=@{position=$marks[0].position;radiusMetres=.3;velocityMetresPerSecond=.2};marks=$marks;sampleTicks=@(0,4,12,30,90,180|ForEach-Object {[string]($arm+[uint64]$_)})}
		if($ScenarioMode -ceq 'WallReflection'){Assert-Preview ($Plan.selected.id -ceq 'pool-plunge') 'Pinned reflection mode only supports original Plunge';$nativePlan=New-WaterPoolReflectionPlan -ObservedOwner $observed -RunNonce $nonce -ProcessId $owner.process.Id -ArmedTick $arm -ReferencePath (Join-Path $Plan.fixture 'still-disturbance-reference.json') -RequestedVelocityMetresPerSecond $RequestedVelocityMetresPerSecond}
		$traceCursor.plan=$nativePlan;Write-PreviewJson $planPath $nativePlan;Write-PreviewJson (Join-Path $root 'plan-pin.json') @{planSha256=(Get-FileHash $planPath -Algorithm SHA256).Hash.ToLowerInvariant();replayModuleSha256=(Get-FileHash $script:PreviewReplayModulePath -Algorithm SHA256).Hash.ToLowerInvariant();nativePlan=$nativePlan;installed=$Plan.installed;fixtureManifestSha256=$Plan.fixtureManifestSha256}
		$lastPreviewEvaluation=[Diagnostics.Stopwatch]::StartNew();$lastPreviewEvaluation.Stop();$null=Wait-Preview $owner.process 'exact preview samples and fences' {if($lastPreviewEvaluation.IsRunning -and $lastPreviewEvaluation.ElapsedMilliseconds -lt 1000){return};$lastPreviewEvaluation.Restart();$t=Read-WaterPreviewTrace -Path $stderr -Cursor $traceCursor;$r=Get-WaterPoolPreviewEvidence -Trace $t.rows -PreviewPlan $nativePlan -ProcessId $owner.process.Id;Write-PreviewJson (Join-Path $root 'partial-evidence.json') $r;if($r.grade -ceq 'ObservedNativePreviewSampleAndRendererJoin'){$r}} $TimeoutSeconds
	}catch{$result.missing+=,$_.Exception.Message}
	finally{if($owner){try{$result.close=Close-PreviewHost $owner}catch{$result.close=@{forced=$true;exitCode=-1;reason=$_.Exception.Message};$result.missing+=,'Owned close failed'}};if($nativePlan){$t=Read-WaterPreviewTrace -Path (Join-Path $hostRoot 'stderr.log') -Cursor $traceCursor;$result.evidence=Get-WaterPoolPreviewEvidence -Trace $t.rows -PreviewPlan $nativePlan -ProcessId ([uint64]$result.processId);$result.traceIssues=$t.issues;if($ScenarioMode -ceq 'WallReflection'){$result.reflection=Get-WaterPoolReflectionEvidence -Trace $t.rows -PreviewPlan $nativePlan -ProcessId ([uint64]$result.processId) -ReferencePath (Join-Path $Plan.fixture 'still-disturbance-reference.json')};$result.scenarioMode=$ScenarioMode;$result.grade=$result.evidence.grade;$result.sampleGrade=$result.evidence.sampleGrade;$result.rendererGrade=$result.evidence.rendererGrade;if($result.missing.Count -or $t.issues.Count -or $result.close.forced -or $result.close.exitCode -ne 0){$result.grade='Unverified';$result.missing+=,'Trace parse gap or unsuccessful owned host shutdown'}};Write-PreviewJson (Join-Path $root 'preview-summary.json') $result}
	return $result
}
Export-ModuleMember -Function Invoke-WaterPoolPreviewReplay,Get-WaterPoolPreviewEvidence,Read-WaterPreviewTrace
# Pure schema/adversarial checks; manufactured rows below are test inputs only,
# never archived as actual native evidence. This function launches no host.
function Test-WaterPoolPreviewReplayOffline {
	$checks=[Collections.Generic.List[string]]::new()
	function Clone-Preview($v){return $v|ConvertTo-Json -Depth 100|ConvertFrom-Json -AsHashtable -Depth 100}
	$body=@{objectId=('ab'+'0'*30);sceneGeneration='2';objectGeneration='3';authoredRevision='4'};$pos=@{cell=@{x='0';y='0';z='0'};offsetMetres=@(0,0,0)}
	$p=@{schemaVersion=1;fixtureId='water-pool-preview-v1';runNonce='offline-schema-only';processId='42';body=$body;componentGeneration='5';transformRevision='6';epoch='7';armedTick='100';impulse=@{position=$pos;radiusMetres=.3;velocityMetresPerSecond=.2};marks=@(@{id='mark';position=$pos});sampleTicks=@('100','104')}
	function Scope-Preview([string]$Kind,[int]$Frame){return @{kind=$Kind;schemaVersion=1;fixtureId=$p.fixtureId;runNonce=$p.runNonce;processId='42';engineObserverFrameId=[string]$Frame;nativeFrameAccepted=$null;nativeFrameCompleted=$null}}
	$rows=[Collections.Generic.List[object]]::new();$r=Scope-Preview 'water-preview-owner' 9;$r.body=Clone-Preview $body;$r.componentGeneration='5';$r.transformRevision='6';$r.waterTime=@{epoch='7';tick='50';seconds=.8};$r.enabled=$true;$rows.Add($r);$r=Scope-Preview 'water-preview-plan' 10;$r.status='Frozen';$r.plan=Clone-Preview $p;$rows.Add($r)
	$r=Scope-Preview 'water-preview-request' 11;$r.status='Pending';$r.requestId='9';$r.armedWaterTime=@{epoch='7';tick='100';seconds=1.0};$r.publicationRevision='20';$rows.Add($r)
	foreach($status in @('Pending','Applied')){$r=Scope-Preview 'water-preview-receipt' $(if($status -eq 'Pending'){11}else{12});$r.status=$status;$r.requestId='9';$r.appliedWaterTime=@{epoch='7';tick='101';seconds=1.01};$r.publicationRevision='21';$rows.Add($r)}
	foreach($tick in @('100','104')){
		$frame=if($tick -eq '100'){11}else{13};$rev=if($tick -eq '100'){'20'}else{'22'};$time=@{epoch='7';tick=$tick;seconds=([double]$tick/60)};$r=Scope-Preview 'water-preview-sample' $frame
		$r.markId='mark';$r.requestId='9';$r.requestedPosition=Clone-Preview $pos;$r.publicationRevision=$rev;$r.waterTime=$time;$r.body=Clone-Preview $body;$r.componentGeneration='5';$r.transformRevision='6';$r.succeeded=$true;$r.geometryReason=0;$r.disturbanceReason=0;$r.worldError=0
		$surface=Clone-Preview $pos;if($tick -eq '104'){$surface.offsetMetres[1]=.01};$r.sample=@{body=(Clone-Preview $body);waterTime=$time;surfacePosition=$surface;normal=@(0,1,0);surfaceVelocityMetresPerSecond=@(0,.02,0);meanCurrentMetresPerSecond=@(0,0,0);bottomDepthMetres=2};$rows.Add($r)
		$v=@{kind='view-admitted';frame=$frame;renderer=1;backend=2;view=3;sourceTarget=4;waterTarget=5;waterRevision=$rev;waterEpoch=7;waterTick=[int]$tick;outputKind=1;aaMode=0;upscalingMode=0;samples=1;opaqueRateAttachment=$false;waterRecorded=$true;waterTriangles=2;internalWidth=640;internalHeight=360;temporalResolveCount=0};$rows.Add($v)
		$c=Clone-Preview $v;$c.kind='water-completed';$c.triangles=2;$c.sceneGeneration=2;$c.frameSlot=1;$c.useEpoch=8;$c.observedEpoch=8;$rows.Add($c)
	}
	$ordered=@($rows.ToArray()|Sort-Object -Stable @{Expression={if($_.Contains('engineObserverFrameId')){[uint64]$_.engineObserverFrameId}else{[uint64]$_.frame}}});$rows.Clear();foreach($r in $ordered){$rows.Add($r)}
	for($i=0;$i -lt $rows.Count;$i++){$rows[$i]._traceIndex=$i+1}
	$positive=Get-WaterPoolPreviewEvidence $rows.ToArray() $p 42;Assert-Preview ($positive.grade -ceq 'ObservedNativePreviewSampleAndRendererJoin') ('Faithful schema positive failed: '+($positive.missing -join ';'));$checks.Add('faithful exact schema joins')
	$cases=@(
		@{name='missing completion';edit={param($r) return ,@($r|Where-Object kind -cne 'water-completed')}},
		@{name='wrong completion target';edit={param($r) @($r|Where-Object kind -ceq 'water-completed')[0].sourceTarget=99;return ,$r}},
		@{name='nearest frame forbidden';edit={param($r) @($r|Where-Object kind -ceq 'view-admitted')[0].frame=12;return ,$r}},
		@{name='pending never applied';edit={param($r) return ,@($r|Where-Object {$_.kind -cne 'water-preview-receipt' -or $_.status -cne 'Applied'})}},
		@{name='duplicate request';edit={param($r) return ,@($r+@(Clone-Preview @($r|Where-Object kind -ceq 'water-preview-request')[0]))}},
		@{name='mixed process';edit={param($r) @($r|Where-Object kind -ceq 'water-preview-sample')[0].processId='43';return ,$r}},
		@{name='dry sample';edit={param($r) @($r|Where-Object kind -ceq 'water-preview-sample')[0].sample=$null;return ,$r}},
		@{name='missing exact tick';edit={param($r) return ,@($r|Where-Object {$_.kind -cne 'water-preview-sample' -or $_.waterTime.tick -cne '104'})}},
		@{name='wrong body';edit={param($r) @($r|Where-Object kind -ceq 'water-preview-sample')[0].body.objectGeneration='999';return ,$r}},
		@{name='wrong epoch';edit={param($r) @($r|Where-Object kind -ceq 'water-preview-sample')[0].waterTime.epoch='8';return ,$r}},
		@{name='unobserved fence';edit={param($r) @($r|Where-Object kind -ceq 'water-completed')[0].observedEpoch=7;return ,$r}},
		@{name='wrong requested mark';edit={param($r) @($r|Where-Object kind -ceq 'water-preview-sample')[0].requestedPosition.offsetMetres[0]=9;return ,$r}},
		@{name='wrong frozen plan';edit={param($r) @($r|Where-Object kind -ceq 'water-preview-plan')[0].plan.armedTick='99';return ,$r}},
		@{name='native sample gap';edit={param($r) $gap=Scope-Preview 'water-preview-sample-gap' 11;$gap.requestedTick='100';return ,@($r+@($gap))}},
		@{name='nonfinite sample';edit={param($r) @($r|Where-Object kind -ceq 'water-preview-sample')[0].sample.normal[0]=[double]::NaN;return ,$r}},
		@{name='calm data not disturbance';edit={param($r) foreach($a in @($r|Where-Object kind -ceq 'water-preview-sample')){$a.sample.surfacePosition.offsetMetres[1]=0;$a.sample.surfaceVelocityMetresPerSecond[1]=0};return ,$r}}
	)
	foreach($case in $cases){$copy=Clone-Preview $rows.ToArray();$changed=& $case.edit $copy;$r=Get-WaterPoolPreviewEvidence $changed $p 42;Assert-Preview ($r.grade -ceq 'Unverified' -and $r.missing.Count -gt 0) ('Adversary falsely passed: '+$case.name);$checks.Add($case.name)}
	$missing=Get-WaterPoolPreviewEvidence @() $p 42;Assert-Preview ($missing.grade -ceq 'Unverified') 'Empty trace passed';$checks.Add('empty trace unavailable')
	$r=Get-WaterPoolPreviewEvidence @($rows|Where-Object kind -cne 'water-completed') $p 42;Assert-Preview ($r.sampleGrade -ceq 'ObservedFiniteSamples' -and $r.rendererGrade -ceq 'Unverified') 'Finite sample and renderer grades conflated';$checks.Add('independent sample/renderer grades')
	return @{scope='OfflineSchemaOnlyNoRuntimeProof';passed=$true;checkCount=$checks.Count;checks=$checks.ToArray()}
}
Export-ModuleMember -Function Test-WaterPoolPreviewReplayOffline
# Wall-side reference mode is additive to the unchanged smoke plan. It never
# adds prospective keys to the strict native preview JSON schema.
function Read-PoolReflectionReference([string]$Path){
	$pin='1c77c55638946836b67103c813fb37d1f2bf35de7879166fba496f9c1b50b160'
	Assert-Preview ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $pin) 'Original Pool reflection reference pin differs'
	$r=Get-Content -Raw -LiteralPath $Path|ConvertFrom-Json -AsHashtable -Depth 40
	Assert-Preview ($r.schemaVersion -eq 1 -and $r.fixtureId -ceq 'pool-still-reflection' -and $r.sourceFixtureId -ceq 'pool-plunge') 'Reflection reference schema differs'
	return $r
}
function New-WaterPoolReflectionPlan {
	[CmdletBinding()]param([Parameter(Mandatory)]$ObservedOwner,[Parameter(Mandatory)][string]$RunNonce,[Parameter(Mandatory)][uint64]$ProcessId,[Parameter(Mandatory)][uint64]$ArmedTick,[Parameter(Mandatory)][string]$ReferencePath,[double]$RequestedVelocityMetresPerSecond=.2)
	$r=Read-PoolReflectionReference $ReferencePath
	Assert-Preview ($ObservedOwner.body.objectId -ceq 'c2000000000000000000000000000001' -and $ObservedOwner.enabled -is [bool] -and $ObservedOwner.enabled) 'Wall reference requires actual enabled original Plunge owner'
	Assert-Preview ($ObservedOwner.processId -ceq [string]$ProcessId -and $ObservedOwner.runNonce -ceq $RunNonce -and $ArmedTick -gt (Get-PreviewUInt $ObservedOwner.waterTime.tick -Zero)) 'Reflection arm must follow exact owned observation'
	Assert-Preview ([double]::IsFinite($RequestedVelocityMetresPerSecond) -and $RequestedVelocityMetresPerSecond -ne 0 -and [math]::Abs($RequestedVelocityMetresPerSecond) -le 10) 'Requested velocity outside current native preview bound'
	$marks=@();$index=0
	foreach($xz in $r.disturbance.observationXZ){$marks+=,@{id=('reflection-'+$index);position=@{cell=@{x='0';y='0';z='0'};offsetMetres=@($xz[0],0,$xz[1])}};$index++}
	$index=0;foreach($xz in $r.stillSampleXZ){$marks+=,@{id=('settling-'+$index);position=@{cell=@{x='0';y='0';z='0'};offsetMetres=@($xz[0],0,$xz[1])}};$index++}
	# The current preview timeline advances at 60 Hz. Numerical grading uses the
	# actual applied/sample seconds, never assumes a receipt occurred at arm+1.
	$offsets=@(0..15|ForEach-Object {$_*2})+@(36,42,48,54,60,72,84,96,108,120,150,180,210,240,270,300,360,420,480,540,600,630,660,690,720);$offsets=@($offsets+@(601..612)|Sort-Object -Unique)
	Assert-Preview ($offsets.Count -le 64 -and $marks.Count -le 16) 'Reflection plan exceeds native probe bounds'
	return @{schemaVersion=1;fixtureId='water-pool-preview-v1';runNonce=$RunNonce;processId=[string]$ProcessId;body=$ObservedOwner.body;componentGeneration=$ObservedOwner.componentGeneration;transformRevision=$ObservedOwner.transformRevision;epoch=$ObservedOwner.waterTime.epoch;armedTick=[string]$ArmedTick;impulse=@{position=@{cell=@{x='0';y='0';z='0'};offsetMetres=$r.disturbance.positionMetres};radiusMetres=$r.disturbance.radiusMetres;velocityMetresPerSecond=$RequestedVelocityMetresPerSecond};marks=$marks;sampleTicks=@($offsets|ForEach-Object {[string]($ArmedTick+[uint64]$_)})}
}
function Get-WaterPoolReflectionEvidence {
	[CmdletBinding()]param([Parameter(Mandatory)][AllowEmptyCollection()][object[]]$Trace,[Parameter(Mandatory)]$PreviewPlan,[Parameter(Mandatory)][uint64]$ProcessId,[Parameter(Mandatory)][string]$ReferencePath)
	$report=@{schemaVersion=1;fixtureId='water-pool-reflection-support-v1';grade='Unverified';native='Unverified';outgoing='Unverified';reflected='Unverified';decay='Unverified';settling='Unverified';settlingDeadline='Unverified';dryLeakage='Unverified';optical='Unverified';missing=@();measurements=@();acceptedVelocityMetresPerSecond=$null;acceptedDisplacementAmplitudeMetres=$null;scope='Native sampled numerical response only; reflection and GPU optical evidence remain independent.'}
	try{
		$r=Read-PoolReflectionReference $ReferencePath
		$report.referenceSha256=(Get-FileHash -LiteralPath $ReferencePath -Algorithm SHA256).Hash.ToLowerInvariant()
		$report.requestedVelocityMetresPerSecond=$PreviewPlan.impulse.velocityMetresPerSecond;$report.authoredDesiredAmplitudeMetres=$r.disturbance.requestedAmplitudeMetres
		Assert-Preview ((Test-PreviewEqual $PreviewPlan.impulse.position.offsetMetres $r.disturbance.positionMetres) -and $PreviewPlan.impulse.radiusMetres -eq $r.disturbance.radiusMetres) 'Plan is not the pinned wall-side impulse'
		$base=Get-WaterPoolPreviewEvidence -Trace $Trace -PreviewPlan $PreviewPlan -ProcessId $ProcessId
		$report.nativeEvidence=$base;Assert-Preview ($base.grade -ceq 'ObservedNativePreviewSampleAndRendererJoin') ('Exact preview prerequisite: '+($base.missing -join ';'))
		$ownerRows=@($Trace|Where-Object {$_.kind -ceq 'water-preview-owner' -and $_.Contains('runNonce') -and $_.runNonce -ceq $PreviewPlan.runNonce -and $_.body.objectId -ceq $PreviewPlan.body.objectId -and [uint64]$_.waterTime.tick -lt [uint64]$PreviewPlan.armedTick})
		Assert-Preview ($ownerRows.Count -gt 0) 'Original reference owner absent'
		$expected=New-WaterPoolReflectionPlan -ObservedOwner $ownerRows[0] -RunNonce $PreviewPlan.runNonce -ProcessId $ProcessId -ArmedTick ([uint64]$PreviewPlan.armedTick) -ReferencePath $ReferencePath -RequestedVelocityMetresPerSecond $PreviewPlan.impulse.velocityMetresPerSecond
		Assert-Preview ((Test-PreviewEqual $expected.impulse $PreviewPlan.impulse) -and (Test-PreviewEqual $expected.marks $PreviewPlan.marks) -and (Test-PreviewEqual $expected.sampleTicks $PreviewPlan.sampleTicks)) 'Fixed reference marks or tick offsets differ'
		$report.native=$base.grade;$report.inputEvidence='ObservedFrozenNativePlanAndAppliedRequest';$report.requestId=$base.requestId
		# Native currently emits a frozen exact plan and Applied receipt, not a
		# separate accepted input echo or metres-of-height calibration. Keep both
		# unavailable fields above null; velocity is not displacement amplitude.
		$applied=@($Trace|Where-Object {$_.kind -ceq 'water-preview-receipt' -and $_.Contains('runNonce') -and $_.runNonce -ceq $PreviewPlan.runNonce -and $_.requestId -ceq $base.requestId -and $_.status -ceq 'Applied'})
		Assert-Preview ($applied.Count -eq 1) 'Applied time unavailable';$appliedSeconds=[double]$applied[0].appliedWaterTime.seconds
		$baseline=@{};foreach($j in $base.joins|Where-Object tick -CEQ $PreviewPlan.armedTick){$baseline[$j.markId]=$j.sample.sample.surfacePosition}
		foreach($j in $base.joins){
			Assert-Preview ($baseline.ContainsKey($j.markId)) 'Baseline mark missing'
			$b=$baseline[$j.markId];$s=$j.sample.sample.surfacePosition
			$delta=([decimal]$s.cell.y-[decimal]$b.cell.y)*[decimal]65536+[decimal]$s.offsetMetres[1]-[decimal]$b.offsetMetres[1]
			$relative=[double]$j.sample.waterTime.seconds-$appliedSeconds
			Assert-Preview ([double]::IsFinite($relative)) 'Nonfinite relative time'
			$report.measurements+=,@{markId=$j.markId;tick=$j.tick;secondsAfterApplied=$relative;heightFromBaselineMetres=[double]$delta;heightFromAuthoredPlaneMetres=[double](([decimal]$s.cell.y)*[decimal]65536+[decimal]$s.offsetMetres[1]);verticalVelocityMetresPerSecond=$j.sample.sample.surfaceVelocityMetresPerSecond[1]}
		}
		# This is a measurability floor for copied numeric doubles, not a ripple
		# acceptance amplitude or an oracle for a reflected packet.
		$floor=1e-9;$arrivals=@{}
		foreach($id in @('reflection-0','reflection-1','reflection-2')){
			$first=@($report.measurements|Where-Object {$_.markId -ceq $id -and $_.secondsAfterApplied -ge 0 -and [math]::Abs($_.heightFromBaselineMetres) -gt $floor}|Sort-Object secondsAfterApplied|Select-Object -First 1)
			if($first.Count){$arrivals[$id]=$first[0]}
		}
		if($arrivals.ContainsKey('reflection-1') -and $arrivals.ContainsKey('reflection-0') -and $arrivals['reflection-1'].secondsAfterApplied -lt $arrivals['reflection-0'].secondsAfterApplied){$report.outgoing='ObservedOrderedOutwardNumericalResponse';$report.arrivals=$arrivals}else{$report.missing+='No temporally distinguishable outward numeric arrival at x0.4 then x0.2'}
		$early=@($report.measurements|Where-Object {$_.markId -ceq 'reflection-0' -and $_.secondsAfterApplied -ge 0 -and $_.secondsAfterApplied -le 3}|ForEach-Object {[math]::Abs($_.heightFromBaselineMetres)})
		$later=@($report.measurements|Where-Object {$_.markId -ceq 'reflection-0' -and $_.secondsAfterApplied -ge 5 -and $_.secondsAfterApplied -le 10}|ForEach-Object {[math]::Abs($_.heightFromBaselineMetres)})
		if($early.Count -and $later.Count){$report.earlyPeakMetres=($early|Measure-Object -Maximum).Maximum;$report.laterPeakMetres=($later|Measure-Object -Maximum).Maximum;if($report.earlyPeakMetres -gt $floor -and $report.laterPeakMetres -lt $report.earlyPeakMetres){$report.decay='ObservedLowerLaterSampledPeak'}}
		$late=@($report.measurements|Where-Object {$_.secondsAfterApplied -ge $r.settlingTimeSeconds})
		$marks=@($PreviewPlan.marks.id);$lateMarks=@($late.markId|Sort-Object -Unique)
		if($late.Count -gt 0 -and $lateMarks.Count -eq $marks.Count -and !@($marks|Where-Object {$_ -notin $lateMarks}).Count){
			$max=($late|ForEach-Object {[math]::Abs($_.heightFromAuthoredPlaneMetres)}|Measure-Object -Maximum).Maximum;$report.maximumLateHeightMetres=$max
			if($max -le $r.settlingBandMetres){$report.settling='ObservedSampledReturnWithin1mmAfter10s'}else{$report.settling='FailedSampledSettlingBand'}
		}else{$report.missing+='Every fixed mark needs actual samples at least10seconds after Applied'}
		$deadline=@($report.measurements|Where-Object {[math]::Abs($_.secondsAfterApplied-$r.settlingTimeSeconds) -le 1e-8})
		$deadlineMarks=@($deadline.markId|Sort-Object -Unique)
		if($deadlineMarks.Count -eq $marks.Count -and !@($marks|Where-Object {$_ -notin $deadlineMarks}).Count){
			$maximum=($deadline|ForEach-Object {[math]::Abs($_.heightFromAuthoredPlaneMetres)}|Measure-Object -Maximum).Maximum
			$report.settlingDeadline=if($maximum -le $r.settlingBandMetres){'ObservedSampledBandAt10s'}else{'FailedSampledBandAt10s'}
		}
		$report.missing+='Actual solver configuration and absence of unrelated source input are not emitted by the current native probe'
		$report.missing+='Reflection attribution needs actual solver grid/settings and boundary authority, or an independently validated matching mirrored reference with a distinguishable no-reflection control; a late peak alone is insufficient'
		$report.missing+='Dry point event leakage and native optical image response are not sampled by this wet-only probe'
		$report.grade='ObservedNativeNumericalResponseOnly'
	}catch{$report.missing+=,$_.Exception.Message}
	return $report
}
Export-ModuleMember -Function New-WaterPoolReflectionPlan,Get-WaterPoolReflectionEvidence
function Test-PreviewCursorLine([string]$Line,$Cursor){
	# Inspect only the three preview-relevant kinds before JSON conversion. Exact
	# decoded validation still occurs below; this is not an acceptance shortcut.
	if(!$Line.StartsWith('WATER_NATIVE ',[StringComparison]::Ordinal)){return $false}
	$isPreview=$Line -cmatch '"kind"\s*:\s*"water-preview-'
	if($isPreview){return $true}
	if($Line -cnotmatch '"kind"\s*:\s*"(view-admitted|water-completed)"'){return $false}
	if($Cursor.ContainsKey('plan') -and $null -ne $Cursor.plan){
		$epoch=[regex]::Match($Line,'"waterEpoch"\s*:\s*"?([0-9]+)"?');$tick=[regex]::Match($Line,'"waterTick"\s*:\s*"?([0-9]+)"?')
		return $epoch.Success -and $tick.Success -and $epoch.Groups[1].Value -ceq [string]$Cursor.plan.epoch -and $Cursor.ticks.Contains($tick.Groups[1].Value)
	};return $true
}
function Read-WaterPreviewTraceIncremental([string]$Path,[hashtable]$Cursor){
	if(!$Cursor.ContainsKey('path')){
		$Cursor.path=[IO.Path]::GetFullPath($Path);$Cursor.offset=0L;$Cursor.pending='';$Cursor.line=0L
		$Cursor.rows=[Collections.Generic.List[object]]::new();$Cursor.issues=[Collections.Generic.List[object]]::new();$Cursor.decoder=[Text.UTF8Encoding]::new($false,$true).GetDecoder();$Cursor.planFiltered=$false
	}
	Assert-Preview ($Cursor.path -ceq [IO.Path]::GetFullPath($Path)) 'Incremental trace owner changed'
	if($Cursor.ContainsKey('plan') -and $null -ne $Cursor.plan -and !$Cursor.planFiltered){
		$Cursor.ticks=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal);foreach($tick in $Cursor.plan.sampleTicks){$null=$Cursor.ticks.Add([string]$tick)}
		$retained=[Collections.Generic.List[object]]::new()
		foreach($r in $Cursor.rows){if(([string]$r.kind).StartsWith('water-preview-',[StringComparison]::Ordinal) -or ($r.Contains('waterEpoch') -and [string]$r.waterEpoch -ceq [string]$Cursor.plan.epoch -and $Cursor.ticks.Contains([string]$r.waterTick))){$retained.Add($r)}}
		$Cursor.rows=$retained;$Cursor.planFiltered=$true
	}
	if(!(Test-Path -LiteralPath $Path)){return @{rows=$Cursor.rows.ToArray();issues=@('TraceAbsent')}}
	$stream=[IO.File]::Open($Path,'Open','Read',([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
	try{
		Assert-Preview ($stream.Length -ge $Cursor.offset) 'Native trace truncated/replaced; incremental ownership invalid'
		$null=$stream.Seek($Cursor.offset,[IO.SeekOrigin]::Begin);$limit=$stream.Length
		$bytes=[byte[]]::new(65536);$chars=[char[]]::new(65540)
		while($stream.Position -lt $limit){
			$count=$stream.Read($bytes,0,[int][math]::Min($bytes.Length,$limit-$stream.Position));if(!$count){break}
			$n=$Cursor.decoder.GetChars($bytes,0,$count,$chars,0,$false);$Cursor.pending+=[string]::new($chars,0,$n);$Cursor.offset=$stream.Position
			while(($end=$Cursor.pending.IndexOf("`n",[StringComparison]::Ordinal)) -ge 0){
				$line=$Cursor.pending.Substring(0,$end).TrimEnd("`r");$Cursor.pending=$Cursor.pending.Substring($end+1);$Cursor.line++
				if(!(Test-PreviewCursorLine $line $Cursor)){
					# Skipping irrelevant objects must not hide a malformed native row.
					# CLR JSON validation avoids constructing large PowerShell dictionaries.
					if($line.StartsWith('WATER_NATIVE ',[StringComparison]::Ordinal)){
						$document=$null;try{$document=[Text.Json.JsonDocument]::Parse($line.Substring(13));Assert-Preview ($document.RootElement.ValueKind -eq [Text.Json.JsonValueKind]::Object) 'Trace row not object'}catch{$Cursor.issues.Add(@{line=$Cursor.line;reason=$_.Exception.Message;raw=$line})}finally{if($null -ne $document){$document.Dispose()}}
					};continue
				}
				try{$r=$line.Substring(13)|ConvertFrom-Json -AsHashtable -Depth 100;Assert-Preview ($r -is [Collections.IDictionary]) 'Trace row not object';$r['_traceIndex']=$Cursor.line;$Cursor.rows.Add($r)}catch{$Cursor.issues.Add(@{line=$Cursor.line;reason=$_.Exception.Message;raw=$line})}
			}
		}
	}finally{$stream.Dispose()}
	# No newline means no completed publication: retain that tail for the next
	# read, including partial multi-byte UTF-8. Never grade a torn JSON row.
	return @{rows=$Cursor.rows.ToArray();issues=$Cursor.issues.ToArray();bytesReadThrough=[string]$Cursor.offset;pendingCharacters=$Cursor.pending.Length}
}
function Get-WaterPoolPreviewArchiveEvidence {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$PreviewRoot,[Parameter(Mandatory)][string]$ReferencePath)
	$pin=Get-Content -Raw -LiteralPath (Join-Path $PreviewRoot 'plan-pin.json')|ConvertFrom-Json -AsHashtable -Depth 100
	$cursor=@{plan=$pin.nativePlan};$cpu=[Diagnostics.Process]::GetCurrentProcess();$cpuStart=$cpu.TotalProcessorTime.TotalMilliseconds;$clock=[Diagnostics.Stopwatch]::StartNew()
	$trace=Read-WaterPreviewTrace -Path (Join-Path $PreviewRoot 'Host/stderr.log') -Cursor $cursor;$read=$clock.Elapsed.TotalMilliseconds;$cpu.Refresh();$readCpu=$cpu.TotalProcessorTime.TotalMilliseconds-$cpuStart;$cpuStart=$cpu.TotalProcessorTime.TotalMilliseconds;$clock.Restart()
	$e=Get-WaterPoolReflectionEvidence -Trace $trace.rows -PreviewPlan $pin.nativePlan -ProcessId ([uint64]$pin.nativePlan.processId) -ReferencePath $ReferencePath
	$cpu.Refresh();$gradeCpu=$cpu.TotalProcessorTime.TotalMilliseconds-$cpuStart
	return @{schemaVersion=1;scope='Read-only archive/native snapshot; no app control';graderModuleSha256=(Get-FileHash $script:PreviewReplayModulePath -Algorithm SHA256).Hash.ToLowerInvariant();traceRows=$trace.rows.Count;traceIssues=$trace.issues;readCpuMilliseconds=$readCpu;gradeCpuMilliseconds=$gradeCpu;cpuScope='Current isolated PowerShell host process, including GC/runtime work';readMilliseconds=$read;gradeMilliseconds=$clock.Elapsed.TotalMilliseconds;bytesReadThrough=$trace.bytesReadThrough;evidence=$e;sourcePlanPinSha256=(Get-FileHash (Join-Path $PreviewRoot 'plan-pin.json') -Algorithm SHA256).Hash.ToLowerInvariant()}
}
Export-ModuleMember -Function Get-WaterPoolPreviewArchiveEvidence
