# Optional owned recorder only. Import/pure argument functions launch nothing.
Set-StrictMode -Version Latest
function Get-WaterPresentMonArguments([int]$PlayerId,[string]$Csv,[string]$Session,[ValidateSet('FrameView-v2.2','Official2.4.1-v2')][string]$Profile='FrameView-v2.2'){
	if($PlayerId -le 0 -or $Session -cnotmatch '^TerraWater-[0-9a-f]{32}$'){throw 'Invalid exact owned recorder scope'}
	# Keep dropped frames visible: --exclude_dropped would conceal a failed run.
	$arguments=@('--process_id',[string]$PlayerId,'--output_file',$Csv,'--timed','62','--terminate_after_timed','--terminate_on_proc_exit','--session_name',$Session,'--no_console_stats','--no_track_gpu','--no_track_input','--track_frame_type')
	if($Profile -ceq 'Official2.4.1-v2'){$arguments+=@('--v2_metrics','--track_etw_status','--qpc_time')}
	return ,$arguments
}
function PM-Hash([string]$Path){return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()}
function PM-Pin([string]$Path){if(!(Test-Path -LiteralPath $Path -PathType Leaf)){return $null};return @{path=[IO.Path]::GetFullPath($Path);sha256=(PM-Hash $Path)}}
function Start-WaterPresentMonCapture {
	[CmdletBinding()]
	param([Parameter(Mandatory)][Diagnostics.Process]$Player,[Parameter(Mandatory)]$RecorderPin,
		[Parameter(Mandatory)][string]$Directory,[Parameter(Mandatory)]$Identity,[Parameter(Mandatory)][string]$WaterToolRoot)
	if(!$IsWindows -or $Player.HasExited){throw 'Live owned Windows player required'}
	if((PM-Hash $RecorderPin.path) -cne $RecorderPin.sha256){throw 'Explicit PresentMon binary pin changed'}
	if(Test-Path -LiteralPath $Directory){throw 'Recorder directory must be fresh'}
	$null=[IO.Directory]::CreateDirectory($Directory);$session='TerraWater-'+[guid]::NewGuid().ToString('N');$csv=Join-Path $Directory 'display.csv'
	$argsCopy=Get-WaterPresentMonArguments $Player.Id $csv $session $RecorderPin.profile
	# Retain the original process handle, never locate/kill tools by name.
	Import-Module (Join-Path $WaterToolRoot 'WaterProbeHosts.psm1')
	$application=[IO.Path]::GetFileName($Player.MainModule.FileName);$playerStarted=$Player.StartTime.ToUniversalTime().ToString('O')
	$clock=[Diagnostics.Stopwatch]::StartNew();$hostProcess=Start-WaterHost $RecorderPin.path $argsCopy $Directory
	return @{hostProcess=$hostProcess;clock=$clock;timedExitObserved=$false;directory=$Directory;csv=$csv;arguments=$argsCopy;qpcFrequency=$(if($RecorderPin.profile -ceq 'Official2.4.1-v2'){[string][Diagnostics.Stopwatch]::Frequency}else{$null});sessionName=$session;recorder=$RecorderPin;playerId=$Player.Id;playerStartedUtc=$playerStarted;application=$application;identity=$Identity;tools=$WaterToolRoot}
}
function Complete-WaterPresentMonCapture {
	[CmdletBinding()]
	param([Parameter(Mandatory)]$Capture)
	$owned=$Capture.hostProcess;$cleanup=@{namedTerminationAttempted=$false;onlyOwnedProcess=$true;issues=@()};$forced=$false;$intervened=$false;$exitCode=$null
	try{
		# Normal timed exit is observed by caller BEFORE it closes the player.
		# --terminate_on_proc_exit is cleanup only, never timed-completion proof.
		if(!$owned.process.HasExited -and !$owned.process.WaitForExit(5000)){
			$intervened=$true
			if((Test-Path -LiteralPath $Capture.csv -PathType Leaf) -and (Get-Item -LiteralPath $Capture.csv).Length -gt 0 -and (PM-Hash $Capture.recorder.path) -ceq $Capture.recorder.sha256){
				$cleanup.namedTerminationAttempted=$true
				$stop=Start-WaterHost $Capture.recorder.path @('--session_name',$Capture.sessionName,'--terminate_existing_session') (Join-Path $Capture.directory 'OwnedSessionCleanup')
				try{$cleanup.stopExited=$stop.process.WaitForExit(5000)}finally{$cleanup.stopProcess=Close-WaterHost $stop}
			}else{$cleanup.reason='No positive owned CSV/session evidence or binary drift; no named-session termination attempted'}
		}
	}catch{$cleanup.issues+=,$_.Exception.Message;$intervened=$true}
	finally{
		# Any recorder error still releases only the original retained process,
		# never an unrelated process name/PID or an arbitrary ETW session.
		try{
			if(!$owned.process.HasExited -and !$owned.process.WaitForExit(5000)){$forced=$true;$owned.process.Kill();$owned.process.WaitForExit()}
			$exitCode=$owned.process.ExitCode
		}catch{$cleanup.issues+=,$_.Exception.Message;$intervened=$true}
		try{$closed=Close-WaterHost $owned;if($closed.forced){$forced=$true}}catch{$cleanup.issues+=,$_.Exception.Message;$intervened=$true}
		$Capture.clock.Stop()
	}
	$csvPin=PM-Pin $Capture.csv
	return @{schema='water-presentmon-capture-v1';runNonce=$Capture.identity.runNonce;runId=$Capture.identity.runId;bootId=$Capture.identity.bootId;processId=$Capture.playerId;playerStartedUtc=$Capture.playerStartedUtc;application=$Capture.application;profile=$Capture.recorder.profile;sessionName=$Capture.sessionName;requestedSeconds=62;targetMilliseconds=60000;arguments=$Capture.arguments;qpcFrequency=$(if($Capture.Contains('qpcFrequency')){$Capture.qpcFrequency}else{$null});recorder=$Capture.recorder;csv=$csvPin;stdout=(PM-Pin (Join-Path $Capture.directory 'stdout.log'));stderr=(PM-Pin (Join-Path $Capture.directory 'stderr.log'));exitCode=$exitCode;forced=$forced;recorderElapsedSeconds=$Capture.clock.Elapsed.TotalSeconds;timedExitObserved=$Capture.timedExitObserved;complete=($Capture.timedExitObserved -and !$intervened -and !$forced -and $exitCode -eq 0 -and $null -ne $csvPin);cleanup=$cleanup;displayProfile='PresentMon-v2-minimal-no-gpu-no-input-frame-type';referenceAcceptance='Unverified'}
}
Export-ModuleMember -Function Get-WaterPresentMonArguments,Start-WaterPresentMonCapture,Complete-WaterPresentMonCapture
