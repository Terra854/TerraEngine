#requires -Version 7.4
# Offline contract test only: no host, GPU, or native acceptance is exercised.
param([string]$Module=(Join-Path $PSScriptRoot 'WaterReplay.psm1'))
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
Import-Module $Module -Force
$checks=0
function Check($ok,$why){if(!$ok){throw $why};$script:checks++}
function Clone($v){$v|ConvertTo-Json -Depth 70|ConvertFrom-Json -AsHashtable}
# Synthetic contract fixtures exercise rejection only; this is not native proof.
$life=@{projectGeneration='1';playSessionGeneration='2';rendererSessionGeneration='3';backendResourceGeneration='4'}
$target=@{scope=1;camera=@{cameraId='b';bindingGeneration='1'};view=@{outputKind=0;outputId=2;viewType=0;lifetimeGeneration='5'}}
$snapshot=@{revision='7';frameId='20';project='1';play='2';renderer='3';backend='4';target=$target;values=@(@{id=64;value=1});internalExtent=@(64,36);outputExtent=@(64,36)}
$sealed=@{proofScope='SealedCpuPublication';frameId='22';publicationIndex=0;renderer='3';backend='4';referenceViewId='2';target=$target;settingsRevision='7';settingsSnapshotFrameId='20';lifecycle=$life;waterDemand=$true;waterBodies=@(@{objectId='body'});waterCurrent=@{sceneGeneration='8';revision='30';epoch='2';tick='9'};queueSubmission=$null;gpuCompletion=$null}
$panel=@{firstAfterPublication=$true;updateSerial='8';gameRevision='6';previewRevision='7';fields=@(@{id=64;source='ManagedGameplay';overrideValue=$null;effective=1});sealedPublication=$sealed}
$scene=@{proofScope='RetainedAcceptedSettings';available=$true;target=$target;lifecycle=$life;effective=$snapshot;localRevision='0'}
$n=@{status='Observed';backendAvailable=$true;managedReceipt=@{state='Applied';requestId='99';effectiveRevision='6';appliedFrameId='19';affectedSettings=@(64)};after=@{game=(Clone $snapshot);preview=@{revision='7';target=$target;effective=$snapshot};panel=@{firstPublicationUpdate=$panel}};pendingPanelObservations=@();sceneSettings=$scene};$n.after.game.revision='6'
$a=@{kind='view-admitted';frame='22';renderer='3';backend='4';view='2';sourceTarget='10';waterTarget='11';frameSlot=1;publicationIndex=0;settingsRevision='7';outputKind=0;waterRecorded=$true;waterRevision='30';waterEpoch='2';waterTick='9'}
$c=@{kind='water-completed';frame='22';renderer='3';backend='4';view='2';sourceTarget='10';waterTarget='11';frameSlot=1;sceneGeneration='8';waterRevision='30';waterEpoch='2';waterTick='9';useEpoch='6';observedEpoch='6'}
$r=Test-WaterPanelPublication $n $a $c $scene
Check ($r.firstPanel -ceq 'ObservedExactNestedFirstUpdate' -and $r.nativeFrame -ceq 'ObservedExactWaterAdmissionAndFence' -and $r.sceneIsolation -ceq 'ObservedRetainedSceneSettingsOnly' -and $r.grade -ceq 'Unverified') ('Good unit contract rejected: '+($r|ConvertTo-Json -Depth 5))
$rebased=Clone $n;$rebased.sceneSettings.effective.revision='12'
Check ((Test-WaterPanelPublication $rebased $a $c $scene).sceneIsolation -ceq 'ObservedRetainedSceneSettingsOnly') 'Inherited frame revision hid valid independent Scene controls'
$rebased.sceneSettings.localRevision='1'
Check ((Test-WaterPanelPublication $rebased $a $c $scene).grade -ceq 'Failed') 'Changed local Scene revision accepted'
$rebased.sceneSettings.Remove('localRevision')
Check ((Test-WaterPanelPublication $rebased $a $c $scene).sceneIsolation -ceq 'Unverified') 'Missing local Scene revision promoted'
foreach($field in @('frame','view','sourceTarget','waterTarget','waterTick','backend','frameSlot','sceneGeneration')){$bad=Clone $c;$bad[$field]='999';$r=Test-WaterPanelPublication $n $a $bad;Check ($r.grade -ceq 'Failed') ('Wrong completion accepted '+$field)}
foreach($field in @('frame','view','publicationIndex','settingsRevision','outputKind')){$bad=Clone $a;$bad[$field]=999;$r=Test-WaterPanelPublication $n $bad $c;Check ($r.grade -ceq 'Failed') ('Wrong admission accepted '+$field)}
$bad=Clone $n;$bad.after.panel.firstPublicationUpdate.firstAfterPublication=$false;Check ((Test-WaterPanelPublication $bad).grade -ceq 'Failed') 'Later panel substituted'
$bad=Clone $n;$bad.after.panel.firstPublicationUpdate.fields[0].source='EditorPreview';Check ((Test-WaterPanelPublication $bad).grade -ceq 'Failed') 'Wrong nested source accepted'
$bad=Clone $n;$bad.after.panel.firstPublicationUpdate.Remove('sealedPublication');$r=Test-WaterPanelPublication $bad;Check ($r.firstPanel -ceq 'ObservedExactNestedFirstUpdate' -and $r.sealedPublication -ceq 'Unverified') 'Missing sealed root promoted'
$bad=Clone $n;$bad.after.panel.firstPublicationUpdate.sealedPublication.lifecycle.backendResourceGeneration='999';Check ((Test-WaterPanelPublication $bad).grade -ceq 'Failed') 'Stale lifecycle accepted'
$bad=Clone $n;$bad.pendingPanelObservations=@(@{proofScope='ActualPendingPanelSample';requestId='99';referenceAvailable=$true;acceptedValuesPreserved=$false;receipt=@{state='PendingRebuild'}});Check ((Test-WaterPanelPublication $bad $a $c).grade -ceq 'Failed') 'Changed pending state accepted'
$bad=Clone $n;$bad.sceneSettings.effective.outputExtent=@(32,32);Check ((Test-WaterPanelPublication $bad $a $c $scene).grade -ceq 'Failed') 'Scene extent drift accepted'
$before=Clone $n;$before.after.preview.overrides=@(@{id=65;value=.25});$survivor=Clone $n
$survivor.after.preview.overrides=@(@{id=65;value=.25})
$survivor.after.preview.effective.values+=,@{id=65;value=.25}
Check ((Test-WaterPanelPublication $survivor $a $c $scene $before).compatibleUntouchedOverrides -ceq 'ObservedExactUntouchedPreviewOverrides') 'Compatible effective override outside the popup was not verified'
$bad=Clone $survivor;$bad.after.preview.effective.values[1].value=.5
Check ((Test-WaterPanelPublication $bad $a $c $scene $before).grade -ceq 'Failed') 'Untouched effective value drift accepted'
$survivor.after.panel.firstPublicationUpdate.fields+=,@{id=65;source='EditorPreview';overrideValue=.25;effective=.25}
Check ((Test-WaterPanelPublication $survivor $a $c $scene $before).compatibleUntouchedOverrides -ceq 'ObservedExactUntouchedPreviewOverrides') 'Compatible override not preserved'
$survivor.after.preview.overrides[0].value=.5;Check ((Test-WaterPanelPublication $survivor $a $c $scene $before).grade -ceq 'Failed') 'Untouched override drift accepted'
# Real byte storage with synthetic native DTOs tests schema joins, not GPU work.
$rawRoot=Join-Path ([IO.Path]::GetTempPath()) ('WaterReplayContract-'+[guid]::NewGuid().ToString('N'));$null=[IO.Directory]::CreateDirectory($rawRoot);[IO.File]::WriteAllBytes((Join-Path $rawRoot 'pixel.rgba'),[byte[]]@(128,128,128,255))
$managed=@{stepId='fixed';routeClass='Fixed';wet=$true;bodyId=('b'*32);cameraPosition=@{cell=@('0','0','0');offsetMetres=@(0,4.5,8)};water=@{sceneGeneration='8';revision='30';epoch='2';tick='9'};graphics=@{renderer='3';backend='4';revision='7';frameId='20';outputKind=0;samples=1;internalExtent=@(1,1);outputExtent=@(1,1);values=@(@{id=64;value=0},@{id=89;value=0})}}
$admission=Clone $a;$admission.cameraLocal=@(0,0,0);$admission.referenceCell=@('0','0','0');$admission.referenceOffsetMetres=@(0,4.5,8);$admission.cameraRasterHash='55';$admission.aaMode=0;$admission.upscalingMode=0;$admission.samples=1;$admission.internalWidth=1;$admission.internalHeight=1;$admission.waterCurrentOnly=$true;$admission.waterHistoryFallbackReason='CurrentOnlyReference';$admission.waterHistoryCurrentEffectDraws=1;$admission.waterHistoryPreviousEffectDraws=0;$admission.presentationTarget='10'
$color=@{kind='water-output-completed';frame='22';renderer='3';backend='4';frameSlot=1;publicationIndex=0;settingsRevision='7';presentationTarget='10';readbackSerial='2';imageStage='Composited';width=1;height=1;path='pixel.rgba';bytes=4;encoding=1;deviceUuid=('a'*32)}
$files=Join-Path $PSScriptRoot 'WaterProbeFiles.psm1'
try {
 $frame=Test-WaterReplayFrame $managed $admission $c $color $rawRoot $files -ReferenceKind CurrentOnly
 Check ($frame.nativeSubset -ceq 'ObservedCanonicalPositionSettingsWaterFenceAndColor' -and $frame.grade -ceq 'Unverified') ('Frame subset input rejected '+($frame|ConvertTo-Json -Depth 4))
 foreach($field in @('frame','frameSlot','publicationIndex','settingsRevision','presentationTarget','width','deviceUuid')){$bad=Clone $color;$bad[$field]=999;$r=Test-WaterReplayFrame $managed $admission $c $bad $rawRoot $files -ReferenceKind CurrentOnly;Check ($r.nativeSubset -ceq 'Unverified') ('Wrong color accepted '+$field)}
 $bad=Clone $admission;$bad.referenceOffsetMetres[0]=1;Check ((Test-WaterReplayFrame $managed $bad $c $color $rawRoot $files).grade -ceq 'Failed') 'Wrong native pose accepted'
 $bad=Clone $admission;$bad.waterHistoryFallbackReason='MissingResources';Check ((Test-WaterReplayFrame $managed $bad $c $color $rawRoot $files -ReferenceKind CurrentOnly).grade -ceq 'Failed') 'Fallback substituted for current-only reference'
 $comparison=Compare-WaterReplayFrames $rawRoot $frame $frame $frame @(0) -Kind Recovery -ProbeFilesModule $files
 Check ($comparison.pixelCriterionSatisfied -and $comparison.grade -ceq 'Unverified') 'Strict comparison inputs differ'
 $bad=Clone $frame;$bad.water.tick='10';Check ((Compare-WaterReplayFrames $rawRoot $frame $bad $frame @(0) -ProbeFilesModule $files).grade -ceq 'Failed') 'Mismatched Water phase compared'
} finally {[IO.File]::Delete((Join-Path $rawRoot 'pixel.rgba'));[IO.Directory]::Delete($rawRoot)}
Write-Output "PASS $checks bounded contract/adversarial checks; synthetic fixtures are not native evidence"
