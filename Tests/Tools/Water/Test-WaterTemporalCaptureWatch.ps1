#requires -Version 7.4
# Synthetic trace/control test only; this starts no renderer and creates no GPU evidence.
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
$root=Join-Path ([IO.Path]::GetTempPath()) ('water-watch-'+[guid]::NewGuid().ToString('N'));$null=[IO.Directory]::CreateDirectory($root)
$nonce='11111111111111111111111111111111';$script=(Resolve-Path (Join-Path $PSScriptRoot 'Watch-WaterTemporalCapture.ps1')).Path;$job=$null
function Append($row){[IO.File]::AppendAllText((Join-Path $root 'stderr.log'),('WATER_NATIVE '+(ConvertTo-Json $row -Depth 20 -Compress)+"`n"))}
try {
	$job=Start-Job -ScriptBlock {param($s,$r,$n)& $s -LaneRoot $r -RunNonce $n -MinimumWaterTick 100 -MaximumWaterTick 200 -CaptureCount 17 -SettledCaptureCount 2 -SettledMinimumWaterTick 300 -SettledMaximumWaterTick 400 -TimeoutSeconds 30} -ArgumentList $script,$root,$nonce
	$scope=@{project='1';play='1';renderer='1';backend='1';scene='1';cameraId='11111111111111111111111111111111';objectGeneration='1';componentGeneration='1';bindingGeneration='1';viewType='1';outputKind='2';outputId='1';viewLifetime='1';referenceViewId='1';waterEpoch='2';settingsRevision='3'}
	Append @{kind='water-output-completed';capturePermit=$null;captureProof=@{scope=$scope}}
	foreach($id in 1..3){
		$tick=if($id -eq 3){300}else{100};$deadline=[Diagnostics.Stopwatch]::StartNew();$permit=$null
		while($deadline.Elapsed.TotalSeconds -lt 15){
			Append @{kind='view-admitted';frame='1000';waterTick=[string]$tick;outputKind=2;renderer='1';backend='1';waterEpoch='2';view='1';settingsRevision='3'}
			Start-Sleep -Milliseconds 100
			$p=Join-Path $root 'water-capture-permit.json';if(Test-Path $p){$v=Get-Content $p -Raw|ConvertFrom-Json -AsHashtable;if([int]$v.permitId -eq $id){$permit=$v;break}}
		}
		if(!$permit){throw "Permit$id not issued"}
		$expected=if($id -eq 1){16}elseif($id -eq 2){1}else{2};if([int]$permit.captureCount -ne $expected){throw 'Incorrect bounded batch count'}
		foreach($ordinal in 0..($expected-1)){
			Append @{kind='water-capture-permit-accepted';runNonce=$nonce;permitId=[string]$id;ordinal=$ordinal}
			Append @{kind='water-output-completed';capturePermit=@{runNonce=$nonce;permitId=[string]$id;ordinal=$ordinal};captureProof=@{scope=$scope}}
		}
	}
	$null=Wait-Job $job -Timeout 10;$errors=@($job.ChildJobs|ForEach-Object {$_.Error});if($job.State -ne 'Completed' -or $errors.Count){throw ('Observer error '+($errors -join ';'))}
	$r=Get-Content (Join-Path $root 'temporal-capture-watch.json') -Raw|ConvertFrom-Json -AsHashtable
	if($r.grade -cne 'ObservedCompletedCaptureReceiptsOnly' -or $r.completed.Count -ne 19 -or $r.permits.Count -ne 3 -or $r.phases[2].phase -cne 'Settled'){throw 'Incomplete phase/batch receipts'}
	$null=Receive-Job $job
	'PASS19 synthetic completions across16+1 active and2 late; no native acceptance'
}finally{if($job){if($job.State -eq 'Running'){Stop-Job $job};Remove-Job $job -Force};Get-ChildItem -LiteralPath $root -File|ForEach-Object {[IO.File]::Delete($_.FullName)};[IO.Directory]::Delete($root)}
