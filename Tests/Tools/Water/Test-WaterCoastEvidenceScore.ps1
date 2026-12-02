#requires -Version 7.4
# Pure algorithm regressions only. No editor, shader, GPU or fixture is launched.
# Run: & ./Tests/Tools/Water/Test-WaterCoastEvidenceScore.ps1
[CmdletBinding()]param([string]$ArchivedRun)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'WaterCoastEvidenceScore.psm1') -Force
function Need($v,[string]$message){if(!$v){throw $message}}
function Copy-ScoreInput($v){return ($v|ConvertTo-Json -Depth 30|ConvertFrom-Json -AsHashtable)}
# A deliberately tiny header tests envelope checks, never real PNG decoding or
# native acceptance. Live archives use their real full PNG byte stream.
[byte[]]$png=0x89,0x50,0x4e,0x47,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,8,0,0,0,4
$hash=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($png)).ToLowerInvariant()
$content=@{frameId='12';poseSequence='3';settingsRevision='7';rendererSessionGeneration='2';backendResourceGeneration='4';targetGeneration='5';postProcessTargetGeneration='6';outputKind=1;viewType=1;outputWidth=8;outputHeight=4;imageStage='composited'}
$admission=@{kind='view-admitted';frame=12;renderer=2;backend=4;frameSlot=1;sourceTarget=5;settingsRevision=7;waterTarget=6;view=1;waterEpoch=9;waterRevision=10;waterTick=11;samples=1;outputKind=1;waterDemand=$true;waterRecorded=$true;waterTriangles=20}
$fence=Copy-ScoreInput $admission;$fence.kind='water-completed';$fence.triangles=20;$fence.useEpoch=3;$fence.observedEpoch=3
$scene=@{id='algorithm-only';queuedPoseSequence='3';artifact=@{sha256=$hash;bytes=24};capture=@{backendReadback=$true;deterministicFallback=$false;sourceKind='scene_view';imageStage='composited';width=8;height=4;frameId=12;settingsRevision=7;backendTarget=@{dedicatedCaptureTarget=$false;sourceWidth=8;sourceHeight=4;rendererSessionGeneration=2;targetGeneration=5}};native=@{admission=$admission;completion=$fence}}
$trace=@{schemaVersion=1;droppedCount='0';events=@(@{submissionSerial='15';completedUiSubmissionSerial='15';presentationDiscarded=$false;sampleOverflow=0;samples=@(@{content=$content;sampledByAcceptedUiSubmit=$true;submittedDescriptorUse=$true;staleGraphics=$false;stalePose=$false})})}
$cases=@(
	@{name='exact envelope';change={param($s,$t)};pass=$true},
	@{name='native frame alias';change={param($s,$t)$s.native.admission.frame=13};pass=$false},
	@{name='native fence epoch pending';change={param($s,$t)$s.native.completion.observedEpoch=2};pass=$false},
	@{name='UI completion pending';change={param($s,$t)$t.events[0].completedUiSubmissionSerial='14'};pass=$false},
	@{name='UI stale pose';change={param($s,$t)$t.events[0].samples[0].stalePose=$true};pass=$false},
	@{name='wrong target';change={param($s,$t)$t.events[0].samples[0].content.targetGeneration='99'};pass=$false},
	@{name='changed PNG hash';change={param($s,$t)$s.artifact.sha256='0'*64};pass=$false},
	@{name='different pose';change={param($s,$t)$s.queuedPoseSequence='4'};pass=$false},
	@{name='truncated trace';change={param($s,$t)$t.droppedCount='1'};pass=$false},
	@{name='text boolean is invalid';change={param($s,$t)$t.events[0].samples[0].sampledByAcceptedUiSubmit='true'};pass=$false},
	@{name='native fallback';change={param($s,$t)$s.capture.deterministicFallback=$true};pass=$false},
	@{name='header extent differs';change={param($s,$t)$s.capture.width=9};pass=$false},
	@{name='fence owner differs';change={param($s,$t)$s.native.completion.waterRevision=11};pass=$false}
)
foreach($case in $cases){$s=Copy-ScoreInput $scene;$t=Copy-ScoreInput $trace;& $case.change $s $t;$r=Test-WaterCoastFrameEvidence $s $t $png;Need (($r.frameSupport -ceq 'ObservedArchivedNativeFrameAndCompletedUiJoin') -eq $case.pass) ('Failed '+$case.name+': '+($r|ConvertTo-Json -Compress));Write-Output ('PASS '+$case.name)}
if($ArchivedRun){
	$r=Get-WaterCoastEvidenceScore -Root $ArchivedRun
	Need ($r.acceptance -ceq 'Unverified' -and @($r.measurements|Where-Object grade -CNE 'Unverified').Count -eq 0) 'Archive audit must not manufacture coast acceptance'
	$r.frames|ConvertTo-Json -Depth 10
}
Write-Output ($cases.Count.ToString()+' pure cases passed; no native acceptance claimed')
