#requires -Version 7.4
# Performance-only integration. Import/planning/pure evidence validation start no
# application. Invoke alone delegates owned normal exports to the paired runner.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function WP-Need($Value,[string]$Reason){if(!$Value){throw $Reason}}
function WP-Hash([string]$Path){return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()}
function WP-U64($Value){
	if($Value -is [bool] -or $Value -is [double] -or $Value -is [single] -or $null -eq $Value){throw 'Noninteger native identity'}
	$text=[string]$Value;WP-Need ($text -cmatch '^[0-9]{1,20}$') 'Malformed native identity';return [uint64]::Parse($text,[Globalization.CultureInfo]::InvariantCulture)
}
function Get-WaterPerformanceWarmupEvidence {
	[CmdletBinding()]param([AllowEmptyCollection()][object[]]$Rows,[Parameter(Mandatory)]$Expected)
	# The native issuer must check actual resource/pipeline ownership on each
	# admitted frame and reset residencyReadySinceNs after any loss of readiness.
	$anchor=$null;$scope=$null;$priorFrame=0;$out=@{schema='water-performance-warmup-v1';status='Unverified';reason='No qualified native completed-ready frame';first=$null;last=$null;nativeWarmSeconds=$null}
	foreach($row in $Rows){
		if($row -isnot [Collections.IDictionary] -or !$row.Contains('kind') -or $row.kind -cne 'water-performance-frame-completed'){continue}
		try{
			WP-Need ($row.schemaVersion -eq 1 -and $row.runNonce -ceq $Expected.runNonce -and $row.runId -ceq $Expected.runId -and $row.bootId -ceq $Expected.bootId) 'Foreign readiness identity'
			$actual=([string]$row.startupScenePath).Replace('\','/');WP-Need ($actual -ceq $Expected.startupScene -or $actual -ceq ('Assets/'+$Expected.startupScene)) 'Wrong actual startup scene'
			foreach($id in @('frame','renderer','backend','view','sceneGeneration','settingsRevision','presentationTarget','submitSerial','completionSerial','resourceRequestEpoch')){WP-Need ((WP-U64 $row[$id]) -gt 0) ('Missing native owner '+$id)}
			# A dry direct view qualifies from its actual swapchain raster owner.
			# An absent offscreen source is intentional only on that concrete route.
			$source=WP-U64 $row.sourceTarget
			if(!$source){
				WP-Need (!$Expected.waterEnabled -and $row.Contains('directToPresentation') -and
					$row.directToPresentation -is [bool] -and $row.directToPresentation -and
					(WP-U64 $row.rasterTarget) -eq (WP-U64 $row.presentationTarget)) 'Missing native source or direct raster owner'
			}
			WP-Need ($row.width -eq 1920 -and $row.height -eq 1080 -and $row.aaMode -eq 0 -and $row.upscalingMode -eq 0 -and $row.opaqueRateAttachment -is [bool] -and !$row.opaqueRateAttachment -and $row.outputKind -eq 2) 'Wrong actual native view'
			WP-Need ($row.queuePresentResult -eq 0 -and (WP-U64 $row.completionSerial) -ge (WP-U64 $row.submitSerial)) 'No actual accepted-present/fence proof'
			foreach($flag in @('resourcesQualified','expectedAssetSetQualified','pipelinesQualified')){WP-Need ($row[$flag] -is [bool] -and $row[$flag]) ('Unqualified native '+$flag)}
			foreach($counter in @('pendingAssetRequests','physicalAssetTasks','pendingGpuUploads','pendingPipelines')){WP-Need ((WP-U64 $row[$counter]) -eq 0) ('Native work still pending '+$counter)}
			WP-Need ((WP-U64 $row.expectedDrawCount) -gt 0 -and (WP-U64 $row.actualPreparedDrawCount) -eq (WP-U64 $row.expectedDrawCount)) 'Prepared visible draw closure incomplete'
			WP-Need ($row.waterEnabled -is [bool] -and $row.waterEnabled -eq $Expected.waterEnabled -and $row.waterRecorded -is [bool] -and $row.waterRecorded -eq $Expected.waterEnabled) 'Wrong actual Water feature boundary'
			WP-Need ($(if($Expected.waterEnabled){(WP-U64 $row.waterTriangles) -gt 0}else{(WP-U64 $row.waterTriangles) -eq 0})) 'Wrong native Water geometry workload'
			$present=WP-U64 $row.monotonicPresentNs;$completed=WP-U64 $row.monotonicCompletionNs;$ready=WP-U64 $row.residencyReadySinceNs
			WP-Need ($present -gt 0 -and $completed -gt 0 -and $ready -gt 0 -and ($ready -le $present -or $ready -le $completed)) 'Native clock/readiness epoch unavailable'
			$key=(@('renderer','backend','view','sceneGeneration','settingsRevision','sourceTarget','presentationTarget','resourceRequestEpoch')|ForEach-Object {[string]$row[$_]}) -join '|'
			$frame=WP-U64 $row.frame
			if($null -eq $anchor -or $scope -cne $key -or $frame -ne ($priorFrame+1) -or
				[string]$anchor.residencyReadySinceNs -cne [string]$row.residencyReadySinceNs){
				$anchor=$row;$scope=$key;$out.first=$row
			}
			$priorFrame=$frame
			# The anchor is itself a completed/presented ready frame. Waiting starts
			# after its actual completion, not after stdout arrival or launch time.
			$start=WP-U64 $anchor.monotonicCompletionNs;$readyStart=WP-U64 $anchor.residencyReadySinceNs
			if($readyStart -gt $start){$start=$readyStart}
			if($present -ge $start -and $present-$start -ge 30000000000 -and (WP-U64 $row.frame) -gt (WP-U64 $anchor.frame)){
				$out.status='ObservedNativeCompletedWarmup';$out.reason='Exact same-lifetime completed-present/readiness span';$out.last=$row;$out.nativeWarmSeconds=[double]($present-$start)/1e9;return $out
			}
			$out.reason='Native completed-ready cohort has not yet spanned30seconds'
		}catch{$anchor=$null;$scope=$null;$priorFrame=0;$out.first=$null;$out.reason=$_.Exception.Message}
	};return $out
}
function Wait-WaterPerformanceWarmup {
	[CmdletBinding()]param([Parameter(Mandatory)][Diagnostics.Process]$Player,[Parameter(Mandatory)][string]$TracePath,[Parameter(Mandatory)]$Expected,[Parameter(Mandatory)][string]$WaterToolRoot,[ValidateRange(1,180)][int]$TimeoutSeconds=120,[scriptblock]$ObserveHealth)
	$clock=[Diagnostics.Stopwatch]::StartNew();$result=$null
	$reader=$null;$pending='';$buffer=[char[]]::new(65536)
	$nativeRows=[Collections.Generic.List[object]]::new()
	$prefix='WATER_NATIVE '
	try {
		do{
			if($Player.HasExited){return @{status='Unverified';reason='Owned player exited before completed native warmup'}}
			if($ObserveHealth){& $ObserveHealth | Out-Null}
			if($null -eq $reader -and (Test-Path -LiteralPath $TracePath -PathType Leaf)){
				$stream=[IO.File]::Open($TracePath,'Open','Read',([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
				$reader=[IO.StreamReader]::new($stream)
			}
			# Parse each appended line once. A partial write remains pending until
			# its newline arrives, so the live cursor cannot skip a ready frame.
			if($reader){
				while(($length=$reader.Read($buffer,0,$buffer.Length)) -gt 0){
					$lines=($pending+[string]::new($buffer,0,$length)).Split("`n")
					$pending=$lines[-1]
					for($i=0;$i -lt $lines.Count-1;++$i){
						$line=$lines[$i].TrimEnd("`r")
						if($line.StartsWith($prefix,[StringComparison]::Ordinal) -and $line.Contains('"kind":"water-performance-frame-completed"')){
							try{$nativeRows.Add((ConvertFrom-Json -InputObject $line.Substring($prefix.Length) -AsHashtable))}
							catch{return @{status='Unverified';reason='Malformed completed native warmup receipt'}}
						}
					}
				}
			}
			$result=Get-WaterPerformanceWarmupEvidence -Rows $nativeRows.ToArray() -Expected $Expected
			if($result.status -ceq 'ObservedNativeCompletedWarmup'){return $result}
			Start-Sleep -Milliseconds 250
		}while($clock.Elapsed.TotalSeconds -lt $TimeoutSeconds)
		$result.reason='Native warmup unavailable/timeout: '+$result.reason
		return $result
	}finally{if($reader){$reader.Dispose()}}
}
function New-WaterPerformanceRunPlan {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$WaterToolRoot,[Parameter(Mandatory)][string]$OutputDirectory,[Parameter(Mandatory)][string]$AdapterUuid,
		[Parameter(Mandatory)][string]$PoolPreparedPlan,[Parameter(Mandatory)][string]$PoolPreparedPlanSha256,[Parameter(Mandatory)][string]$CoastPreparedPlan,[Parameter(Mandatory)][string]$CoastPreparedPlanSha256,
		[string]$PresentMonExecutable='',[string]$PresentMonSha256='',[string]$PythonExecutable='',[string]$FixtureRoot='')
	Import-Module (Join-Path $WaterToolRoot 'WaterProbeFiles.psm1')
	$fixture=if($FixtureRoot){(Resolve-Path -LiteralPath $FixtureRoot).Path}else{Join-Path $InstallRoot 'Tests/Fixtures/Water'};$path=Join-Path $fixture 'Performance/benchmark-manifest.json';$m=Read-WaterProbeJson $path
	WP-Need ($m.schemaVersion -eq 1 -and $m.fixtureId -ceq 'water-performance-defaults-v1' -and $m.fixtures.Coast.scenario -ceq 'shore-oblique-breakers' -and $m.policy.outputExtent[0] -eq 1920 -and $m.policy.outputExtent[1] -eq 1080 -and $m.policy.warmSeconds -eq 30 -and $m.policy.measureSeconds -eq 60 -and $m.policy.presentMonSeconds -eq 62 -and $m.policy.pairsPerFixture -eq 3 -and $m.policy.aaMode -eq 0 -and $m.policy.vrs -is [bool] -and !$m.policy.vrs) 'Unexpected performance fixture revision'
	foreach($name in @('Pool','Coast')){foreach($role in @('on','off')){$pin=$m.fixtures[$name][$role];$actual=Get-WaterProbeArtifact $fixture $pin.path;WP-Need ($actual -and $actual.sha256 -ceq $pin.sha256) 'Original benchmark scene changed'}}
	$inputs=@{Mode='Prepare';InstallRoot=$InstallRoot;WaterToolRoot=$WaterToolRoot;OutputDirectory=$OutputDirectory;PoolPreparedPlan=$PoolPreparedPlan;PoolPreparedPlanSha256=$PoolPreparedPlanSha256;CoastPreparedPlan=$CoastPreparedPlan;CoastPreparedPlanSha256=$CoastPreparedPlanSha256;CoastScenarioId=$m.fixtures.Coast.scenario}
	if($PresentMonExecutable){$inputs.PresentMonExecutable=$PresentMonExecutable;$inputs.PresentMonSha256=$PresentMonSha256;$inputs.PythonExecutable=$PythonExecutable}
	$null=& (Join-Path $WaterToolRoot 'Performance/Invoke-WaterPairedReplay.ps1') @inputs
	$planPath=Join-Path $OutputDirectory 'replay-plan.json';$plan=Read-WaterProbeJson $planPath
	WP-Need ($plan.adapterUuid -ceq $AdapterUuid) 'Prepared adapter differs from requested adapter'
	# Join old imported projects to THIS frozen default, rather than merely
	# accepting two independently valid but different fixture revisions.
	foreach($f in $plan.fixtures){foreach($v in $f.variants){$role=if($v.waterEnabled){'on'}else{'off'};WP-Need ($v.scene.sha256 -ceq $m.fixtures[$f.fixture][$role].sha256) 'Prepared scene differs from current benchmark manifest'}}
	$plan.performanceFixture=@{path=$path;sha256=(WP-Hash $path);acceptance=$m.acceptance};Write-WaterProbeJson $planPath $plan
	return @{path=$planPath;sha256=(WP-Hash $planPath);grade='Unverified';scope='OfflinePerformancePlan'}
}
function Invoke-WaterPerformanceReplay {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[Parameter(Mandatory)][string]$WaterToolRoot,[Parameter(Mandatory)][string]$OutputDirectory)
	WP-Need ((WP-Hash $Plan.path) -ceq $Plan.sha256) 'Frozen performance plan changed'
	& (Join-Path $WaterToolRoot 'Performance/Invoke-WaterPairedReplay.ps1') -Mode Run -Execute -WaterToolRoot $WaterToolRoot -OutputDirectory $OutputDirectory -FrozenPlan $Plan.path -FrozenPlanSha256 $Plan.sha256
}
Export-ModuleMember -Function New-WaterPerformanceRunPlan,Invoke-WaterPerformanceReplay,Get-WaterPerformanceWarmupEvidence,Wait-WaterPerformanceWarmup
