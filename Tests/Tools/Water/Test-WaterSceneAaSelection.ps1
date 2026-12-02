#requires -Version 7.4
# Fast offline adversarial contracts. These mocks prove only the consumer gates.
[CmdletBinding()]param()
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'WaterSceneAaSelection.psm1') -Force
$definition=Get-Content (Join-Path $PSScriptRoot '../../Fixtures/Water/Graphics/scene-aa.json') -Raw|ConvertFrom-Json -AsHashtable
function Clone($x){return $x|ConvertTo-Json -Depth 60 -Compress|ConvertFrom-Json -AsHashtable -Depth 60}
$count=0;function Need($value,$why){$script:count++;if(!$value){throw $why}}
function Reject([scriptblock]$body){try{$null=&$body;return $false}catch{return $true}}
$g=@{affectedScope='EditorSceneView';spatialModeMask=63;revision='2';view=@{outputKind=1;viewType=1;outputId=1;lifetimeGeneration='8'};lifecycle=@{projectGeneration='2';playSessionGeneration='0';rendererSessionGeneration='3';backendResourceGeneration='4'};effective=@{revision='9';values=@(@{id=64;value=1})}}
Need ((Get-WaterSceneAaModes $g $definition).Count -eq 6) 'Advertised six modes must all remain selected'
$bad=Clone $g;$bad.spatialModeMask=0;Need (Reject {Get-WaterSceneAaModes $bad $definition}) 'Empty discovery must fail'
$bad=Clone $g;$bad.spatialModeMask=127;Need (Reject {Get-WaterSceneAaModes $bad $definition}) 'Unknown advertised mode must fail'
$r=@{reason=0;detail='';effectiveRevision='2';appliedFrameId='17'}
Need (Test-WaterSceneAaApplied $g $r 1 $g) 'Applied local2 and merged9 must remain separate'
$bad=Clone $r;$bad.effectiveRevision='9';Need (!(Test-WaterSceneAaApplied $g $bad 1 $g)) 'Merged revision must not qualify local receipt'
$bad=Clone $g;$bad.view.lifetimeGeneration='9';Need (Reject {Test-WaterSceneAaApplied $bad $r 1 $g}) 'Changed exact view must fail'
$mode=@{aaMode=1;sampleCount=1};$pick=@{frameId='17';surfaceKind='Water';waterEpoch='6';waterIdentity=@{sceneGeneration='5'}}
$c=@{frameId='17';poseSequence='12';aaMode=1;imageStage='composited';sceneAaRevision='2';settingsRevision='9';rendererSessionGeneration='3';backendResourceGeneration='4';projectGeneration='2';playSessionGeneration='1';viewLifetimeGeneration='8';viewType=1;outputKind=1;outputId=1;targetGeneration='10';postProcessTargetGeneration='11';internalWidth=640;internalHeight=360;outputWidth=640;outputHeight=360}
$t=@{events=@(@{drawDataInspected=$true;sampleOverflow=0;submissionSerial='19';completedUiSubmissionSerial='19';lifecycle=$g.lifecycle;samples=@(@{sampledByAcceptedUiSubmit=$true;content=$c;descriptorSessionIdentity='1';resourceGeneration='10'})})}
$v=@{kind='view-admitted';outputKind=1;frame='17';renderer='3';backend='4';view='1';settingsRevision='9';sourceTarget='10';waterTarget='11';waterRevision='7';waterEpoch='6';waterTick='9';aaMode=1;samples=1;internalWidth=640;internalHeight=360;waterDemand=$true;waterRecorded=$true;waterTriangles=2;upscalingMode=0;opaqueRateAttachment=$false;temporalResolveCount=0}
$f=@{kind='water-completed';frame='17';renderer='3';backend='4';view='1';sourceTarget='10';waterTarget='11';waterRevision='7';waterEpoch='6';waterTick='9';samples=1;useEpoch='2';observedEpoch='2';sceneGeneration='5'}
$n=@($v,$f)
function Joined($trace=$t,$native=$n,$p=$pick,$pose='12') {return Find-WaterSceneAaPickJoin $trace $native $p $pose $g $mode 640 360}
Need ([bool](Joined)) 'Exact valid tuple must join including sourcePlay1 vs Scene ownerPlay0'
Need (!(Joined $t @($v))) 'Missing actual Water fence cannot qualify'
Need (!(Joined $t $n $pick '13')) 'Queued other pose cannot qualify'
$bad=Clone $t;$bad.events[0].samples[0].content.settingsRevision='2';Need (!(Joined $bad)) 'Local revision cannot replace merged render revision'
$bad=Clone $v;$bad.sourceTarget='99';Need (!(Joined $t @($bad,$f))) 'Wrong source target cannot qualify'
$bad=Clone $pick;$bad.waterEpoch='8';Need (!(Joined $t $n $bad)) 'Wrong actual Water epoch cannot qualify'
$bad=Clone $t;$bad.events[0].completedUiSubmissionSerial='18';Need (!(Joined $bad)) 'Uncompleted UI sampling cannot qualify'
$bad=Clone $t;$bad.events[0].samples[0].sampledByAcceptedUiSubmit=$false;Need (!(Joined $bad)) 'Unsubmitted descriptor cannot qualify'
$bad=Clone $t;$bad.events[0].samples[0].content.imageStage='raw';Need (!(Joined $bad)) 'Raw preview cannot qualify visible AA'
$bad=Clone $t;$bad.events[0].sampleOverflow=1;Need (!(Joined $bad)) 'Overflow cannot qualify'
$bad=Clone $t;$bad.events[0].samples[0].content.internalWidth=320;Need (!(Joined $bad)) 'Undeclared scaled view cannot qualify'
# Simulate a faster renderer that evicted the picked frame before the RPC
# returned. Its older fence must come from the original bytes after attach.
$log=[IO.Path]::GetTempFileName()
try{
	$prefix="WATER_NATIVE {`"kind`":`"view-admitted`",`"frame`":5}`n"
	$rows=foreach($i in 6..26){"WATER_NATIVE {`"kind`":`"view-admitted`",`"frame`":$i}`nWATER_NATIVE {`"kind`":`"water-completed`",`"frame`":$i}`n"}
	[IO.File]::WriteAllText($log,$prefix+($rows -join ''))
	$cache=New-WaterSceneAaNativeCache $log ([Text.Encoding]::UTF8.GetByteCount($prefix)) 8
	Need ((Read-WaterSceneAaNativeFrame $cache '26').Count -eq 2) 'Most recent exact frame must use the bounded cache'
	$older=Read-WaterSceneAaNativeFrame $cache '6'
	Need ($older.Count -eq 2 -and $older[0].frame -eq 6 -and $older[1].kind -ceq 'water-completed') 'Evicted exact frame must recover both original rows'
	Need ((Read-WaterSceneAaNativeFrame $cache '5').Count -eq 0) 'Disk recovery must never read before attach'
}finally{[IO.File]::Delete($log)}
# The exact sampled row can leave the RPC ring before pick readiness. Only an
# archived same-session row plus a real later same-lifecycle completion joins.
$live=Clone $t;$live.traceSession='4';$live.events[0].samples=@();$live.events[0].completedUiSubmissionSerial='20'
$arch=@{kind='scene-ui-presentation';frame='17';traceSession='4';event=$t.events[0]}
$arch.event=Clone $arch.event;$arch.event.completedUiSubmissionSerial='18'
$merged=Merge-WaterSceneAaArchivedTrace $live @($arch) '17'
Need ([bool](Joined $merged)) 'Evicted sampled event must join exact archived use with live completion'
$bad=Clone $arch;$bad.traceSession='3';Need (!(Joined (Merge-WaterSceneAaArchivedTrace $live @($bad) '17'))) 'Other trace session cannot supply UI use'
Need (!(Joined (Merge-WaterSceneAaArchivedTrace $live @($arch) '18'))) 'Neighbor native frame cannot replace an evicted exact frame'
$bad=Clone $arch;$bad.event.completedUiSubmissionSerial='18';$pending=Clone $live;$pending.events[0].completedUiSubmissionSerial='18'
Need (!(Joined (Merge-WaterSceneAaArchivedTrace $pending @($bad) '17'))) 'Archiving a UI submission does not complete its fence'
$log=[IO.Path]::GetTempFileName()
try{
	$lines=@($v,$f,$arch)|ForEach-Object {'WATER_NATIVE '+($_|ConvertTo-Json -Depth 40 -Compress)+"`n"}
	[IO.File]::WriteAllText($log,($lines -join ''))
	$cache=New-WaterSceneAaNativeCache $log 0 8;$rows=Read-WaterSceneAaNativeFrame $cache '17'
	Need ($rows.Count -eq 3) 'Native cache must retain exact UI row beside admission and completion'
	Need ([bool](Joined (Merge-WaterSceneAaArchivedTrace $live $rows '17') $rows)) 'Original appended bytes must preserve exact combined join'
	$tail=foreach($i in 18..40){'WATER_NATIVE '+(@{kind='view-admitted';frame=[string]$i}|ConvertTo-Json -Compress)+"`n"}
	[IO.File]::AppendAllText($log,($tail -join ''))
	$null=Read-WaterSceneAaNativeFrame $cache '40';$older=Read-WaterSceneAaNativeFrame $cache '17'
	Need ($older.Count -eq 3) 'Evicted native cache must recover original exact UI bytes too'
	Need ([bool](Joined (Merge-WaterSceneAaArchivedTrace $live $older '17') $older)) 'Exact disk fallback must join after both rings evict the source frame'
}finally{[IO.File]::Delete($log)}
$ready=Clone $t;$ready.traceSession='4';$ready.events[0].wsiEnqueued=$true
function Readiness($trace=$ready,[uint64]$after=18){return Get-WaterSceneAaCompletedUiReceipt $trace '12' $g $mode 640 360 $after}
Need ([bool](Readiness)) 'Strictly newer completed exact UI sample authorizes only a pick attempt'
Need (!(Readiness $ready 19)) 'Previously observed submission cannot authorize another attempt'
$bad=Clone $ready;$bad.events[0].completedUiSubmissionSerial='18';Need (!(Readiness $bad)) 'Incomplete UI use cannot pass readiness'
$bad=Clone $ready;$bad.events[0].wsiEnqueued=$false;Need (!(Readiness $bad)) 'Acquire timeout without presentation cannot pass readiness'
$bad=Clone $ready;$bad.events[0].samples[0].content.poseSequence='11';Need (!(Readiness $bad)) 'Earlier pose cannot pass readiness'
$bad=Clone $ready;$bad.events[0].samples[0].content.settingsRevision='8';Need (!(Readiness $bad)) 'Earlier settings cannot pass readiness'
$bad=Clone $ready;$bad.events[0].samples[0].content.outputWidth=639;Need (!(Readiness $bad)) 'Different output shape cannot pass readiness'
$bad=Clone $ready;$bad.events[0].drawDataInspected=$false;Need (!(Readiness $bad)) 'Uninspected UI cannot pass readiness'
Write-Output ('PASS '+$count+' offline Scene AA consumer checks; no native execution')
