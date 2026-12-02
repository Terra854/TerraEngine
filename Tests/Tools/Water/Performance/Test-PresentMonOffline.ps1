#requires -Version 7.4
# Pure mock/AST checks. Never starts a recorder, ETW session or player.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$script:checks=0
function Check($Value){if(!$Value){throw 'Mock check failed'};++$script:checks}
Import-Module (Join-Path $PSScriptRoot 'PresentMonDisplay.psm1')
$session='TerraWater-'+('a'*32)
$legacy=Get-WaterPresentMonArguments 1234 'C:/owned/display.csv' $session
$official=Get-WaterPresentMonArguments 1234 'C:/owned/display.csv' $session 'Official2.4.1-v2'
Check ($legacy.Count -eq 14);Check ($official.Count -eq 17);Check ($official -contains '--v2_metrics');Check ($official -contains '--track_etw_status');Check ($official -contains '--qpc_time');Check ($legacy -notcontains '--qpc_time')
foreach($arg in @('--exclude_dropped','--no_track_display','--restart_as_admin','--stop_existing_session','--terminate_existing_session')){Check ($official -notcontains $arg)}
$rejected=$false;try{$null=Get-WaterPresentMonArguments 0 'C:/owned/display.csv' $session}catch{$rejected=$true};Check $rejected
$rejected=$false;try{$null=Get-WaterPresentMonArguments 1234 'C:/owned/display.csv' 'PresentMon'}catch{$rejected=$true};Check $rejected
$tokens=$null;$errors=$null;$ast=[Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot 'Invoke-WaterPairedReplay.ps1'),[ref]$tokens,[ref]$errors);Check (!$errors.Count)
$function=@($ast.FindAll({param($n) $n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -ceq 'DisplayPairs'},$true));Check ($function.Count -eq 1)
. ([scriptblock]::Create($function[0].Extent.Text))
$rows=@();foreach($fixture in @('Pool','Coast')){foreach($pair in 1..3){foreach($enabled in @($true,$false)){
	$rows+=,@{run=@{fixture=$fixture;pair=$pair;waterEnabled=$enabled};process=@{forced=$false;exitCode=0};foregroundThroughout=$true;clientExtentThroughout=$true;referenceUncappedObserved=$true;actualNativeWarmupQualified=$true;actualNativePhaseQualified=$true;displayTiming=@{status='ObservedProvisionalDisplayIntervals';etwLossCountersQualified=$true;presentedIntervalP95Ms=$(if($enabled){12}else{10});displayConfiguration=[ordered]@{runtime='Other';presentMode='Hardware: Independent Flip';syncInterval='0';presentFlags='0';allowsTearing='1'}}}
}}}
$result=DisplayPairs $rows;Check ($result.Pool.medianPairDeltaMs -eq 2);Check ($result.Coast.medianPairDeltaMs -eq 2);Check ($result.Pool.status -ceq 'ProvisionalPresentMonPairs');Check ($result.Pool.referenceAcceptance -like 'Unverified*')
$rows[0].referenceUncappedObserved=$false;$result=DisplayPairs $rows;Check ($null -eq $result.Pool.medianPairDeltaMs);Check ($result.Pool.status -ceq 'Unverified')
$rows[0].referenceUncappedObserved=$true;$rows[0].displayTiming.etwLossCountersQualified=$false;$result=DisplayPairs $rows;Check ($null -eq $result.Pool.medianPairDeltaMs)
$rows[0].displayTiming.etwLossCountersQualified=$true;$rows[0].process.forced=$true;$result=DisplayPairs $rows;Check ($null -eq $result.Pool.medianPairDeltaMs)
$rows[0].process.forced=$false;$rows[0].foregroundThroughout=$false;$rows[0].clientExtentThroughout=$false;$result=DisplayPairs $rows;Check ($null -eq $result.Pool.medianPairDeltaMs)
$rows[0].foregroundThroughout=$true;$rows[0].clientExtentThroughout=$true;$rows[0].actualNativeWarmupQualified=$false;$result=DisplayPairs $rows;Check ($null -eq $result.Pool.medianPairDeltaMs)
$rows[0].actualNativeWarmupQualified=$true;$rows[0].actualNativePhaseQualified=$false;$result=DisplayPairs $rows;Check ($null -eq $result.Pool.medianPairDeltaMs)
$module=Get-Module PresentMonDisplay
$mockChecks=& $module {
	param([string]$Root)
	$ErrorActionPreference='Stop'
	# Override only this throwaway imported module instance. These functions
	# record mock calls and cannot start a native executable or ETW session.
	$script:mockStarts=@();$script:mockCloseCount=0
	function script:NewMockProcess([bool]$Exited){
		$p=[pscustomobject]@{HasExited=$Exited;ExitCode=0;KillCount=0}
		$p|Add-Member ScriptMethod WaitForExit {param([int]$Milliseconds=0) if($PSBoundParameters.ContainsKey('Milliseconds')){return $this.HasExited}}
		$p|Add-Member ScriptMethod Kill {$this.KillCount++;$this.HasExited=$true}
		return $p
	}
	function script:Start-WaterHost($Exe,$Arguments,$Directory){$script:mockStarts+=,@($Arguments);$script:original.HasExited=$true;return @{process=(NewMockProcess $true)}}
	function script:Close-WaterHost($Owner){$script:mockCloseCount++;return @{exitCode=$Owner.process.ExitCode;forced=$false}}
	$dir=Join-Path $Root ('mock-cleanup-'+[guid]::NewGuid().ToString('N'));$null=[IO.Directory]::CreateDirectory($dir)
	$binary=Join-Path $dir 'mock-recorder.txt';[IO.File]::WriteAllText($binary,'Non-executable cleanup mock only')
	[IO.File]::WriteAllText((Join-Path $dir 'stdout.log'),'');[IO.File]::WriteAllText((Join-Path $dir 'stderr.log'),'')
	$script:original=NewMockProcess $false
	$cap=@{hostProcess=@{process=$script:original};clock=[Diagnostics.Stopwatch]::StartNew();directory=$dir;csv=(Join-Path $dir 'mock.csv');arguments=@();sessionName=('TerraWater-'+('a'*32));recorder=@{path=$binary;sha256=(PM-Hash $binary);profile='Official2.4.1-v2'};playerId=1234;playerStartedUtc='Mock';application='Mock.exe';identity=@{runNonce='Mock';runId='Mock';bootId='Mock'};timedExitObserved=$false}
	$result=Complete-WaterPresentMonCapture $cap
	if($result.complete -or $script:mockStarts.Count -ne 0 -or $script:original.KillCount -ne 1){throw 'No-CSV cleanup failed closed/owned-PID rule'}
	$script:original=NewMockProcess $false;$cap.hostProcess=@{process=$script:original};$cap.clock=[Diagnostics.Stopwatch]::StartNew();[IO.File]::WriteAllText($cap.csv,'Mock marker only, not display measurements')
	$result=Complete-WaterPresentMonCapture $cap
	if($result.complete -or $script:mockStarts.Count -ne 1 -or $script:original.KillCount -ne 0){throw 'Named owned cleanup mock failed'}
	$actual=$script:mockStarts[0];if($actual.Count -ne 3 -or $actual[0] -cne '--session_name' -or $actual[1] -cne $cap.sessionName -or $actual[2] -cne '--terminate_existing_session'){throw 'Cleanup attempted a foreign/global session'}
	foreach($file in @($binary,$cap.csv,(Join-Path $dir 'stdout.log'),(Join-Path $dir 'stderr.log'))){[IO.File]::Delete($file)}
	[IO.Directory]::Delete($dir)
	return 3
} ([IO.Path]::GetTempPath())
$script:checks+=$mockChecks
# Do not leave mock command overrides available to a later real runner.
Remove-Module -ModuleInfo $module
Write-Output "PASS $script:checks pure argument/pair/guard checks; no recorder or ETW execution"
