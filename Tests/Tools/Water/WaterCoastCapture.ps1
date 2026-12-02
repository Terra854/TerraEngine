#requires -Version 7.4
<#
Attach-only original Game camera collector. Parent launches the disposable
project with the environment in WaterCoastPacketProject's manifest plus:
	TERRAENGINE_WATER_NATIVE_ACCEPTANCE=1, TERRAENGINE_WATER_DEPTH_NORMAL_WITNESS=1,
	TERRAENGINE_WATER_VISIBLE_QUERY_ROOT=<LaneDirectory>,
	TERRAENGINE_WATER_COAST_CLOCK_ROOT=<LaneDirectory>, WATER_OUTPUT_ROOT likewise,
	TERRAENGINE_WATER_VISIBLE_RUN_NONCE/BOOT_ID/HOST_TYPE=manifest values/EditorGameView,
	TERRAENGINE_WATER_VISIBLE_LEVEL_SHA256=manifest.sceneSha256.
For an already exported runtime, pass -HostType ExportedRuntime: no MCP or Play manipulation occurs; the actual authored startup scene and clock must already run. No process is launched or closed here. -Execute explicitly controls the actual
owned process's Play state, fixture clock and native observer request files.
Run from repo root after installed Testing setup:
	./Tests/Tools/Water/WaterCoastCapture.ps1 -ProjectPlan <coast-project.json>
		-LaneDirectory <existing lane> -ProcessId <pid> -ProcessStartUtc <ISO time>
		-Port <owned MCP port> -Execute
#>
[CmdletBinding()]
param([Parameter(Mandatory)][string]$ProjectPlan,[Parameter(Mandatory)][string]$LaneDirectory,
	[Parameter(Mandatory)][int]$ProcessId,[Parameter(Mandatory)][string]$ProcessStartUtc,
	[ValidateRange(0,65535)][int]$Port=0,[ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType='EditorGameView',[string]$Python='python',
	[ValidateRange(10,180)][int]$TimeoutSeconds=60,[switch]$Execute)
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
function Need($v,[string]$why){if(!$v){throw $why}}
function Read([string]$path){
	$file=[IO.File]::Open($path,'Open','Read',([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
	try{Need ($file.Length -le 268435456) 'JSON input exceeds bound';$reader=[IO.StreamReader]::new($file);try{return $reader.ReadToEnd()|ConvertFrom-Json -AsHashtable -Depth 100}finally{$reader.Dispose()}}finally{$file.Dispose()}
}
function Hash([string]$path){return (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant()}
$plan=Read (Resolve-Path -LiteralPath $ProjectPlan).Path;$lane=(Resolve-Path -LiteralPath $LaneDirectory).Path;$tools=$PSScriptRoot
Need ($plan.fixtureId -cin @('water-coast-beat-project-v1','water-coast-measurement-project-v1')) 'Expected explicitly prepared Coast project'
foreach($p in @($lane,$plan.project)){for($d=[IO.DirectoryInfo]::new($p);$null -ne $d;$d=$d.Parent){Need (!( $d.Attributes -band [IO.FileAttributes]::ReparsePoint)) 'No reparse ancestors permitted'}}
Need ((Hash (Join-Path $plan.project $plan.scene)) -ceq $plan.sceneSha256 -and (Hash $plan.recipe) -ceq $plan.recipeSha256) 'Frozen actual scene/recipe changed'
$recipe=Read $plan.recipe;$process=Get-Process -Id $ProcessId
Need ([Math]::Abs(($process.StartTime.ToUniversalTime()-[DateTime]::Parse($ProcessStartUtc).ToUniversalTime()).TotalSeconds) -lt .001) 'Process start identity differs'
$module=Import-Module (Join-Path $tools 'WaterPoolReplay.psm1') -Force -PassThru
$poolFiles=Import-Module (Join-Path $tools 'WaterProbeFiles.psm1') -Force -PassThru
$summaryPath=Join-Path (Split-Path -Parent $ProjectPlan) 'coast-capture-loop.json'
Need (!(Test-Path -LiteralPath $summaryPath)) 'Use a fresh collection; prior evidence is never overwritten'
$report=@{schemaVersion=1;fixtureId='water-coast-capture-loop-v1';status='PreparedOnly';acceptance='Unverified';nativeExecution=$false;control=$plan.control;hostType=$HostType;cohorts=@();failure=$null;restored=$false;processId=$ProcessId;processStartUtc=$ProcessStartUtc;planSha256=(Hash $ProjectPlan)}
if(!$Execute){$report|ConvertTo-Json -Depth 20;return}
Need ($IsWindows -and $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -ceq '1') 'Explicit Windows native acceptance opt-in required'
function Write-CoastInput([string]$name,$value){
	$target=Join-Path $lane $name;$temp=$target+'.'+[guid]::NewGuid().ToString('N')+'.tmp';[IO.File]::WriteAllText($temp,($value|ConvertTo-Json -Depth 100 -Compress),[Text.UTF8Encoding]::new($false))
	for($attempt=0;$attempt -lt 20;$attempt++){try{[IO.File]::Move($temp,$target,$true);return}catch{if($attempt -eq 19){throw};Start-Sleep -Milliseconds 50}}
}
function Tool([string]$name,[hashtable]$arguments=@{}){
	Need (!$process.HasExited) 'Exact owned editor exited';$listeners=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)
	Need ($listeners.Count -eq 1 -and $listeners[0].OwningProcess -eq $ProcessId) 'MCP listener does not belong to exact process'
	return & $module {param($p,$n,$a,$log) Invoke-WaterPoolTool $p $n $a $log} $Port $name $arguments (Join-Path $lane 'coast-capture-rpc.jsonl')
}
function Wait([string]$stage,[scriptblock]$check){
	$clock=[Diagnostics.Stopwatch]::StartNew();$last=''
	do{Need (!$process.HasExited) 'Owned native process exited';$terminal=Join-Path $lane 'water-coast-clock-terminal.json';if(Test-Path $terminal){$t=Read $terminal;if($t.status -ceq 'Failed'){throw ('Clock failed: '+$t.detail)}}
		try{$v=& $check;if($v){return $v}}catch{$last=$_.Exception.Message};Start-Sleep -Milliseconds 100
	}while($clock.Elapsed.TotalSeconds -lt $TimeoutSeconds)
	throw ('Coast timeout '+$stage+': '+$last)
}
function Ready([string]$id){return Wait ('actual held root '+$id) {$path=Join-Path $lane 'water-coast-clock-ready.json';if(Test-Path $path){$r=Read $path;if($r.runNonce -ceq $plan.runNonce -and $r.bootId -ceq $plan.bootId -and $r.requestId -ceq $id -and $r.status -ceq 'Held' -and $r.actualTimeScale -eq 0 -and $r.stableObservations -ge 3){$r}}}}
$enteredPlay=$false;$sequence=0;$clockStarted=$false
try{
	if($HostType -ceq 'EditorGameView'){
		Need ($Port -ge 1024) 'Editor collection needs its exact owned MCP port'
	$state=Wait 'owned listener and ready project' {$s=(Tool 'project.state').data;if($s.hasProject -and !$s.assetImportsActive){$s}};Need ([IO.Path]::GetFullPath($state.projectRoot) -ieq [IO.Path]::GetFullPath($plan.project)) 'Attached editor has another project'
	$play=(Tool 'play.state').data
	if($play.currentState -ceq 'stopped'){
		$null=Tool 'scene.open' @{path=$plan.scene};$null=Wait 'actual selected scene/imports' {$s=(Tool 'project.state').data;if(!$s.assetImportsActive -and ([string]$s.activeScenePath).Replace('\','/').EndsWith($plan.scene.Substring(7),[StringComparison]::Ordinal)){$s}}
		foreach($asset in Get-ChildItem (Join-Path $plan.project 'Assets') -File|Where-Object Extension -In '.obj','.tmat','.tewaterdepth'){$null=Tool 'asset.import' @{path=$asset.Name;force=$false}}
		$null=Wait 'ordinary imports' {$s=(Tool 'project.state').data;if(!$s.assetImportsActive){$s}}
		$null=Tool 'script.workspace.sync';$compile=(Tool 'script.compile' @{correlationId=('coast-clock-'+$plan.runNonce)}).data
		$null=Wait 'ordinary managed compile' {$j=(Tool 'jobs.get' @{jobId=$compile.jobId}).data.job;Need ($j.state -cnotin @('failed','cancelled')) 'Actual managed compile failed';if($j.state -ceq 'succeeded'){$j}}
		$null=Wait 'actual published clock controller type' {$s=(Tool 'script.status').data;$types=(Tool 'script.types.list').data.types;if($s.loadedOutput.published -and $s.loadedOutput.identity -and @($types|Where-Object qualifiedName -CEQ 'WaterCoastClockFixture').Count -eq 1){$s}}
		$null=Tool 'play.enter' @{expectedState='stopped'};$enteredPlay=$true
	}
	$null=Wait 'actual playing' {$s=(Tool 'play.state').data;if($s.currentState -ceq 'playing' -and $null -eq $s.pendingTransition){$s}}
		}
	$held=Ready '0';$clockStarted=$true;$report.nativeExecution=$true
	$requestText=& $Python (Join-Path $tools 'WaterCoastMeasurements.py') --plan $plan.recipe --print-request --control $plan.control
	Need ($LASTEXITCODE -eq 0) 'Native request generation failed';$request=($requestText -join "`n")|ConvertFrom-Json -AsHashtable -Depth 100
	$points=Read (Join-Path (Split-Path -Parent $ProjectPlan) 'native-points.json');Need ((Hash (Join-Path (Split-Path -Parent $ProjectPlan) 'native-points.json')) -ceq $plan.pointsSha256) 'Predeclared physical ray plan changed'
	function Capture([int]$index,$ready){
		$offer=Wait 'same actual native Runtime owner offer' {$path=Join-Path $lane 'water-visible-offer.json';if(Test-Path $path){$o=Read $path;$same=$true;foreach($k in @('sceneGeneration','publicationRevision','epoch','tick','secondsBits')){if($o.scopeTemplate.waterStamp[$k] -cne $ready.waterStamp[$k]){$same=$false}};if($same -and $o.scopeTemplate.runNonce -ceq $plan.runNonce -and $o.scopeTemplate.bootId -ceq $plan.bootId -and $o.scopeTemplate.hostType -ceq $HostType -and $o.scopeTemplate.levelSha256 -ceq $plan.sceneSha256){$o}}}
		$scope=$offer.scopeTemplate;$scope.cohortId='coast-'+$index;$scope.coastMeasurements=$request;$pixels=@();$seen=[Collections.Generic.HashSet[string]]::new();$matrix=@($offer.currentRasterViewProjectionFloat32Bits|ForEach-Object {[BitConverter]::ToSingle([BitConverter]::GetBytes([uint32]$_),0)})
		foreach($point in $points.points){$local=@(0.0,0.0,0.0,1.0);for($axis=0;$axis -lt 3;$axis++){$local[$axis]=[double](-[decimal]::Parse($scope.reference.cell[$axis],[Globalization.CultureInfo]::InvariantCulture)*65536+[decimal]$point[$axis]-[decimal]$scope.reference.offsetMetres[$axis])};$clip=@(0.0,0.0,0.0,0.0);for($row=0;$row -lt 4;$row++){for($column=0;$column -lt 4;$column++){$clip[$row]+=$matrix[$column*4+$row]*$local[$column]}}
			Need ($clip[3] -gt 0 -and $clip[2] -ge 0 -and $clip[2] -le $clip[3]) 'Predeclared physical point outside actual projection; no favorable filtering'
			$x=[int][Math]::Floor(($clip[0]/$clip[3]*.5+.5)*$scope.extent[0]);$y=[int][Math]::Floor(($clip[1]/$clip[3]*.5+.5)*$scope.extent[1]);Need ($x -ge 2 -and $y -ge 2 -and $x -lt $scope.extent[0]-2 -and $y -lt $scope.extent[1]-2 -and $seen.Add("$x,$y")) 'Predeclared pixel outside2pixel erosion or duplicate';$pixels+=,@([uint32]$x,[uint32]$y)
		}
		$scope.pixels=$pixels;$scope.pixelPlanSha256=$plan.pointsSha256;$scope.pixelPlanFirst=0;$scope.pixelPlanCount=$pixels.Count
		Write-CoastInput 'water-visible-scope.json' $scope;$sha=Hash (Join-Path $lane 'water-visible-scope.json');Write-CoastInput 'water-visible-arm.json' @{schemaVersion=1;fixtureId='water-visible-depth-normal-arm-v1';runNonce=$plan.runNonce;bootId=$plan.bootId;hostType=$HostType;scopeSha256=$sha}
		$path=Join-Path $lane ('water-visible-coast-'+$index+'/completed.json');$done=Wait ('original GPU cohort '+$index) {if(Test-Path $path){$d=Read $path;if($d.status -ceq 'Completed' -and $d.scopeSha256 -ceq $sha){$d}}};Need ($done.Contains('coastMeasurements')) 'Installed native producer has no Coast extension'
		$script:report.cohorts+=,@{index=$index;path=$path;waterStamp=$done.waterStamp;nativeToken=$done.nativeToken;scopeSha256=$sha};return $path
	}
	$setup=Capture 0 $held;$scheduleText=& $Python (Join-Path $tools 'WaterCoastMeasurements.py') --plan $plan.recipe --schedule-from $setup --control $plan.control;Need ($LASTEXITCODE -eq 0) 'Actual source schedule unavailable';$schedule=($scheduleText -join "`n")|ConvertFrom-Json -AsHashtable -Depth 100;Need ($schedule.targetTimes.Count -le 30) 'Native32cohort cap exceeded';$report.schedule=$schedule
	foreach($target in $schedule.targetTimes){$sequence++;Write-CoastInput 'water-coast-clock-request.json' @{schemaVersion=1;runNonce=$plan.runNonce;bootId=$plan.bootId;requestId=[string]$sequence;action='advance';targetSeconds=$target};$held=Ready ([string]$sequence);Need ($held.actualSeconds -ge $target -and $held.actualSeconds -le $target+.08) 'Actual clock overshot capture bracket; do not fabricate a time';$null=Capture $sequence $held}
	$paths=@($report.cohorts|ForEach-Object path);$score=& $Python (Join-Path $tools 'WaterCoastMeasurements.py') --plan $plan.recipe @paths;Need ($LASTEXITCODE -eq 0) 'Offline native scoring failed';$report.score=($score -join "`n")|ConvertFrom-Json -AsHashtable -Depth 100;$report.status='ObservedCompletedNativeCohorts'
}catch{$report.status='Failed';$report.failure=$_.Exception.Message;throw}
finally{
	try{if($clockStarted){$sequence++;Write-CoastInput 'water-coast-clock-request.json' @{schemaVersion=1;runNonce=$plan.runNonce;bootId=$plan.bootId;requestId=[string]$sequence;action='finish'};$terminal=Wait 'real clock restoration' {$p=Join-Path $lane 'water-coast-clock-terminal.json';if(Test-Path $p){$v=Read $p;if($v.status -ceq 'Restored'){$v}}};$report.restored=$true}}catch{$report.failure=[string]$report.failure+'; restoration: '+$_.Exception.Message}
	try{if($enteredPlay){$null=Tool 'play.exit' @{expectedState='playing'}}}catch{$report.failure=[string]$report.failure+'; Play exit: '+$_.Exception.Message}
	& $poolFiles {param($p,$v) Write-WaterProbeJson $p $v} $summaryPath $report
}
