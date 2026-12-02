#requires -Version 7.4
# Pure source-level polling regression. Optional archived RPC pages are read-only;
# placeholder image payloads never constitute new native image evidence.
param([string]$ArchiveRpc='',[string]$Output='')
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$coastPath=Join-Path $PSScriptRoot 'WaterCoastReplay.psm1';$source=Get-Content $coastPath -Raw
$begin=$source.IndexOf('$pendingSceneCapture=@{value=$null}');$end=$source.IndexOf('$path=$scene.id',$begin);if($begin -lt 0 -or $end -le $begin){throw 'Exact production capture polling block not found'};$block=$source.Substring($begin,$end-$begin)
$commission=Import-Module (Join-Path $PSScriptRoot 'WaterCommissioningSupport.psm1') -PassThru
$module=Import-Module $coastPath -PassThru -Force
function Copy-LifecycleValue($x){return $x|ConvertTo-Json -Depth 100 -Compress|ConvertFrom-Json -AsHashtable -Depth 100}
$capture=@{backendReadback=$true;deterministicFallback=$false;frameId=285;settingsRevision=3;imageStage='composited';backendTarget=@{dedicatedCaptureTarget=$false;targetGeneration=3;rendererSessionGeneration=2;sourceWidth=711;sourceHeight=303}}
$content=@{frameId='285';poseSequence='3';targetGeneration='3';rendererSessionGeneration='2';backendResourceGeneration='3';settingsRevision='3';outputWidth=711;outputHeight=303;aaMode=0;imageStage='composited'}
$event=@{eventSequence='1';submissionSerial='285';completedUiSubmissionSerial='284';lifecycle=@{rendererSessionGeneration='2';backendResourceGeneration='3'};samples=@(@{sampledByAcceptedUiSubmit=$true;content=$content;descriptorSessionIdentity='5';resourceGeneration='3'})}
$first=@{events=@($event)};$later=Copy-LifecycleValue $first;$later.events+=,@{eventSequence='2';completedUiSubmissionSerial='293';lifecycle=@{rendererSessionGeneration='2';backendResourceGeneration='3'};samples=@()}
$archivePin=$null
if($ArchiveRpc){$entries=@(Get-Content -LiteralPath $ArchiveRpc|ForEach-Object {$_|ConvertFrom-Json -AsHashtable -Depth 100});$at=-1;for($i=0;$i -lt $entries.Count;$i++){if($entries[$i].operation -ceq 'scene_view.capture'){$at=$i;break}};if($at -lt 0){throw 'Archive has no actual capture'};$capture=$entries[$at].envelope.data;$pages=@($entries[($at+1)..($entries.Count-1)]|Where-Object operation -CEQ 'scene_view.trace.get'|ForEach-Object {$_.envelope.data.trace});if($pages.Count -lt 2){throw 'Archive needs current and later trace pages'};$first=$pages[0];$later=$pages[1];$archivePin=@{path=[IO.Path]::GetFullPath($ArchiveRpc);sha256=(Get-FileHash $ArchiveRpc -Algorithm SHA256).Hash.ToLowerInvariant()}}
function Run($captures,$pages,[bool]$timeout=$false){
	$state=@{captures=$captures;pages=$pages;captureCalls=0;traceCalls=0;bound=4}
	$r=& $module {param($text,$state,$commission)
		$script:ReplayCaptureState=$state;$script:CoastCommission=$commission
		function Coast-Rpc($Session,$Operation,$Arguments=@{}){if($Operation -ceq 'scene_view.capture'){$i=[Math]::Min($script:ReplayCaptureState.captureCalls,$script:ReplayCaptureState.captures.Count-1);$script:ReplayCaptureState.captureCalls++;return @{data=$script:ReplayCaptureState.captures[$i];images=@(@{data='AA=='})}};if($Operation -ceq 'scene_view.trace.get'){$i=[Math]::Min($script:ReplayCaptureState.traceCalls,$script:ReplayCaptureState.pages.Count-1);$script:ReplayCaptureState.traceCalls++;return @{data=@{trace=$script:ReplayCaptureState.pages[$i]}}};throw 'Unexpected test RPC'}
		function Coast-Wait($Owner,$Stage,$Check,$Seconds){for($i=0;$i -lt $script:ReplayCaptureState.bound;$i++){$answer=& $Check;if($answer){return $answer}};throw 'Bounded test wait'}
		$owner=@{};$s=@{};$minimumFrame=1UL;$row=@{queuedPoseSequence='3'};$cap=$null;$failure=$null
		try{Invoke-Expression $text}catch{$failure=$_.Exception.Message}
		return @{cap=$cap;failure=$failure;wait=$row.captureWait}
	} $block $state $commission
	if($timeout){if(!$r.failure -or $null -ne $r.cap){throw 'Incomplete exact UI fence was upgraded'}}else{if($r.failure -or !$r.cap -or !$r.cap.poseJoin.uiCompletionObserved){throw ('Exact candidate did not complete: '+$r.failure)}}
	return @{result=$r;state=$state}
}
$checks=@();$r=Run @($capture) @($first,$later);if($r.state.captureCalls -ne 1 -or $r.state.traceCalls -ne 2 -or [string]$r.result.cap.data.frameId -cne [string]$capture.frameId){throw 'Latest-image chase or wrong capture frame'};$checks+='held exact candidate drains later UI fence without recapture'
$r=Run @($capture) @($first) $true;if($r.state.captureCalls -ne 1){throw 'Incomplete candidate was replaced'};$checks+='incomplete UI completion remains unavailable at bounded timeout'
$bad=Copy-LifecycleValue $capture;$bad.backendTarget.targetGeneration=999;$r=Run @($bad,$capture) @($first,$first,$later);if($r.state.captureCalls -ne 2 -or [string]$r.result.cap.data.backendTarget.targetGeneration -cne [string]$capture.backendTarget.targetGeneration){throw 'Wrong target froze or qualified'};$checks+='wrong exact target is not frozen or accepted'
$old=Copy-LifecycleValue $first;foreach($e in $old.events){foreach($s in $e.samples){if($s.content){$s.content.poseSequence='2'}}};$r=Run @($capture,$capture) @($old,$first,$later);if($r.state.captureCalls -ne 2){throw 'Old pose stalled queued pose admission'};$checks+='old submitted pose does not hold newer queued pose'
$report=@{schemaVersion=1;scope='Source-level mocked polling plus optional read-only native archive; no current native/GPU image acceptance';passed=$checks.Count;checks=$checks;coastSourceSha256=(Get-FileHash $coastPath -Algorithm SHA256).Hash.ToLowerInvariant();archive=$archivePin};if($Output){$report|ConvertTo-Json -Depth 10|Set-Content -LiteralPath $Output -Encoding utf8};$report|ConvertTo-Json -Depth 10

