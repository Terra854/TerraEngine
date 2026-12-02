#requires -Version 7.4
# Offline replay evidence reader. Generic graphics reports retain their original
# scope: they cannot supply a missing Water event, phase, or coverage owner.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function R-Need($ok,$why){if(!$ok){throw ('Missing|'+$why)}}
function R-Fail($ok,$why){if(!$ok){throw ('Failed|'+$why)}}
function R-Init($path){$script:RFiles=Import-Module (Resolve-Path -LiteralPath $path).Path -PassThru}
function R-Art($root,$path,$hash){$a=& $script:RFiles {param($r,$p) Get-WaterProbeArtifact $r $p} $root $path;R-Need ($null -ne $a) ('Missing artifact '+$path);R-Fail ($a.sha256 -ceq $hash) ('Artifact hash mismatch '+$path);return $a}
function R-Read($root,$path){return & $script:RFiles {param($p) Read-WaterProbeJson $p} (Join-Path $root $path)}
function R-Unit($value){return $null -ne $value -and $value -isnot [bool] -and $value -isnot [string] -and [double]::IsFinite([double]$value) -and [double]$value -ge 0 -and [double]$value -le 1}
function Get-WaterReplay {
	[CmdletBinding()]param(
		[Parameter(Mandatory)][string]$RunRoot,
		[Parameter(Mandatory)][string]$RunNonce,
		[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,
		[Parameter(Mandatory)][string]$ProbeFilesModule,
		[Parameter(Mandatory)]$Qualification)
	R-Init $ProbeFilesModule
	R-Need ($Qualification.fixtureId -ceq 'water-native-qualification-v1' -and $Qualification.runNonce -ceq $RunNonce -and $Qualification.adapterUuid -ceq $AdapterUuid -and $Qualification.rows.Count -eq 48) 'Exact 48-row native qualification required'
	$result=@{schemaVersion=1;fixtureId='water-replay-evidence-v1';runNonce=$RunNonce;adapterUuid=$AdapterUuid;grade='Unverified';rows=@();scope='Offline immutable native/report references; no event or manual acceptance inferred'}
	$seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
	foreach($q in $Qualification.rows){
		R-Need ($q.host -cin @('EditorGameView','ExportedRuntime') -and $q.caseId -cmatch '^[a-z0-9-]+$' -and $seen.Add($q.host+'/'+$q.caseId)) 'Unsafe/duplicate qualification row'
		$row=@{host=$q.host;caseId=$q.caseId;grade='Unverified';configurationGrade=$q.grade;genericQuality='Unverified';fixedCamera='Unverified';movingCamera='Unverified';currentOnly='Unverified';settledReference='Unverified';managedPrecedence='Unverified';authoredStartup='Unverified';independentSceneAA='Unverified';events=@();resets=@();missing=@()}
		foreach($route in @('fixed','moving')){foreach($kind in @('crest','wake','pour','splash')){$row.events+=@{kind=$kind;route=$route;grade='Unverified';reason='Actual native event/phase, current+reprojected previous coverage union, matched current-only and settled frames are not emitted by the generic matrix quality report'}}}
		foreach($kind in @('cut','resize','odd-resize')){$row.resets+=@{kind=$kind;genericReport='Unverified';waterHistory='Unverified'}}
		try{
			if($q.grade -ceq 'Failed'){$row.grade='Failed';$row.missing+='Native qualification contains an actual failed receipt/owner/validation check'}
			if($q.grade -ceq 'Unsupported'){$row.grade='Unsupported';$row.missing+='Typed unsupported native receipt is retained; moving-wave output quality remains separate'}
			R-Need ($q.Contains('matrix') -and $q.matrix.native.Contains('quality') -and $null -ne $q.matrix.native.quality) 'No independently scored image report'
			$n=$q.matrix.native;$lane=Join-Path $RunRoot $q.host;$ref=$n.quality;$art=R-Art $lane $ref.reportPath $ref.reportSha256;$report=R-Read $lane $ref.reportPath
			R-Fail ($report.fixtureId -ceq 'game-view-graphics-matrix-v1' -and $report.runNonce -ceq $RunNonce -and $report.caseId -ceq $q.caseId -and $report.hostType -ceq $q.host -and $report.hostManifestSha256 -ceq $n.hostManifestSha256) 'Independent report belongs to another run/case/host/manifest'
			R-Need ($report.status -cne 'Unverified') 'Independent scorer explicitly incomplete'
			R-Fail ($report.status -ceq 'Passed' -and $report.scorerVersion -ceq 'game-view-graphics-quality-v1' -and $report.sourceImageSha256 -ceq $q.matrix.capture.sha256) 'Independent report failed or source image changed'
			$null=R-Art $lane $q.matrix.capture.path $q.matrix.capture.sha256
			foreach($reset in $row.resets){
				$seq=@($report.sequences|Where-Object name -CEQ $reset.kind);R-Need ($seq.Count -eq 1 -and $seq[0].status -ceq 'Passed') ('No unique passed '+$reset.kind+' reset report');$s=$seq[0]
				$null=R-Art $lane $s.candidatePath $s.candidateSha256;$null=R-Art $lane $s.referencePath $s.referenceSha256
				R-Fail ((R-Unit $s.maximumLinearLuminanceDelta) -and [double]$s.maximumLinearLuminanceDelta -le (1.0/255.0)) 'Independent full-frame reset error exceeds 1/255'
				$reset.genericReport='ObservedIndependentGenericResetReport'
			}
			$row.genericQuality='ObservedIndependentGenericGraphicsReport';$row.reportArtifact=$art
			$row.missing+='Generic report has no Water event/body/phase or coverage ownership; Water recovery/reset remains Unverified'
		}catch{if($_.Exception.Message.StartsWith('Failed|')){$row.grade='Failed'};$row.missing+=,$_.Exception.Message}
		$result.rows+=,$row
	}
	$result.counts=@{};foreach($g in $result.rows|Group-Object grade){$result.counts[$g.Name]=$g.Count};if(@($result.rows|Where-Object grade -CEQ 'Failed').Count){$result.grade='Failed'};return $result
}
function Measure-WaterReplayPixels {
	# This is deliberately only a numeric helper, not a native evidence receipt.
	# The caller must separately qualify exact event, frame, pose, mask and phase.
	[CmdletBinding()]param(
		[Parameter(Mandatory)][string]$Root,[Parameter(Mandatory)]$Candidate,
		[Parameter(Mandatory)]$CurrentOnly,[Parameter(Mandatory)]$Settled,
		[Parameter(Mandatory)][AllowEmptyCollection()][int[]]$MaskIndices,
		[ValidateSet('Recovery','Reset')][string]$Kind='Recovery',
		[ValidateRange(1,100)][int]$FrameOffset=3,
		[Parameter(Mandatory)][string]$ProbeFilesModule)
	R-Init $ProbeFilesModule;$result=@{grade='Unverified';nativeOwnerGrade='Unverified';pixelCriterionSatisfied=$false;kind=$Kind;frameOffset=$FrameOffset}
	try{
		$items=@($Candidate,$CurrentOnly,$Settled);$pixels=@();$count=0
		foreach($item in $items){
			R-Need ($item.Contains('format') -and $item.format -ceq 'RGBA8') 'Only explicit RGBA8 byte artifacts are decoded by this helper; PNG requires the existing image scorer'
			R-Need ($item.completed -is [bool] -and $item.completed -and $item.backendReadback -is [bool] -and $item.backendReadback -and $item.deterministicFallback -is [bool] -and !$item.deterministicFallback) 'Actual completed native readback metadata missing'
			R-Fail ($item.extent.Count -eq 2 -and $item.extent[0] -is [int] -and $item.extent[1] -is [int] -and $item.extent[0] -gt 0 -and $item.extent[1] -gt 0 -and ($item.extent -join ',') -ceq ($Candidate.extent -join ',')) 'Readback extents differ/invalid'
			R-Need ($item.deliveredEncoding -is [int] -and $item.deliveredEncoding -in @(1,2)) 'Explicit Linear or sRGB transfer required; Legacy is not a known linear transform'
			$art=R-Art $Root $item.path $item.sha256;$count=[long]$item.extent[0]*$item.extent[1];R-Fail ($count -le 16777216 -and [long]$art.bytes -eq $count*4) 'RGBA8 bytes/extent differ or exceed 64 MiB'
			$bytes=[IO.File]::ReadAllBytes((Join-Path $Root $item.path));$luma=[double[]]::new($count)
			for($i=0;$i -lt $count;$i++){$rgb=[double[]]::new(3);for($c=0;$c -lt 3;$c++){$v=$bytes[$i*4+$c]/255.0;if($item.deliveredEncoding -eq 2){$v=if($v -le .04045){$v/12.92}else{[math]::Pow(($v+.055)/1.055,2.4)}};$rgb[$c]=$v};$luma[$i]=.2126*$rgb[0]+.7152*$rgb[1]+.0722*$rgb[2]};$pixels+=,$luma
		}
		$seen=[Collections.Generic.HashSet[int]]::new();R-Fail ($MaskIndices.Count -gt 0) 'Empty revealed/reset mask'
		foreach($i in $MaskIndices){R-Fail ($i -ge 0 -and $i -lt $count -and $seen.Add($i)) 'Mask duplicate/out of bounds'}
		if($Kind -ceq 'Reset'){R-Fail ($seen.Count -eq $count) 'Reset must compare the entire frame'}
		$max=0.0;$currentMax=0.0;$difference=0.0
		foreach($i in $MaskIndices){$difference=[math]::Max($difference,[math]::Abs($pixels[0][$i]-$pixels[1][$i]));if($Kind -ceq 'Recovery'){R-Need ($pixels[2][$i] -gt 0) 'Settled luminance must be strictly positive; no epsilon denominator';$error=[math]::Abs($pixels[0][$i]-$pixels[2][$i])/$pixels[2][$i];$currentMax=[math]::Max($currentMax,[math]::Abs($pixels[1][$i]-$pixels[2][$i])/$pixels[2][$i])}else{$error=[math]::Abs($pixels[0][$i]-$pixels[1][$i])};$max=[math]::Max($max,$error)}
		R-Need ($Kind -cne 'Recovery' -or $currentMax -le .1) 'Current-only frame does not match vacated settled reference'
		$result.grade='MeasuredPixelsOnly';$result.maximumPixelError=$max;$result.maximumCandidateCurrentOnlyAbsoluteDelta=$difference;$result.currentOnlySettledRelativeError=$currentMax;$result.pixelCount=$seen.Count
		$result.pixelCriterionSatisfied=if($Kind -ceq 'Recovery'){$max -le .1 -and $FrameOffset -le 3}else{$max -le (1.0/255.0)}
	}catch{if($_.Exception.Message.StartsWith('Failed|')){$result.grade='FailedInputs'};$result.reason=$_.Exception.Message};return $result
}
# Validate one real nested first-panel sample. Independent grades keep a
# correctly drawn control from being promoted into a missing GPU/Scene proof.
function Test-WaterPanelPublication {
	[CmdletBinding()]param([Parameter(Mandatory)]$NativeEvidence,$Admitted,$Completed,$SceneReference,$BeforeNativeEvidence)
	$r=@{grade='Unverified';firstPanel='Unverified';sealedPublication='Unverified';nativeFrame='Unverified';pendingSamples='Unverified';sceneIsolation='Unverified';compatibleUntouchedOverrides='Unverified';missing=@()}
	try {
		$n=$NativeEvidence;R-Need ($n.status -ceq 'Observed' -and $n.backendAvailable -is [bool] -and $n.backendAvailable) 'Actual qualified popup evidence missing'
		$a=$n.after;$p=$a.panel.firstPublicationUpdate;$receipt=$n.managedReceipt
		R-Need ($null -ne $p -and $receipt.state -ceq 'Applied') 'Actual nested first update / Applied native receipt missing'
		R-Fail ($p.firstAfterPublication -is [bool] -and $p.firstAfterPublication -and [ulong]$p.updateSerial -gt 0 -and [string]$p.gameRevision -ceq [string]$receipt.effectiveRevision -and [string]$a.game.revision -ceq [string]$receipt.effectiveRevision -and [ulong]$a.game.frameId -ge [ulong]$receipt.appliedFrameId -and [string]$p.previewRevision -ceq [string]$a.preview.revision) 'First panel publication differs from accepted receipt'
		foreach($id in $receipt.affectedSettings){
			$f=@($p.fields|Where-Object id -EQ $id);$v=@($a.game.values|Where-Object id -EQ $id)
			R-Need ($f.Count -eq 1 -and $v.Count -eq 1) ('Affected setting is not independently exposed by this drawn panel '+$id)
			R-Fail ($f[0].source -ceq 'ManagedGameplay' -and $null -eq $f[0].overrideValue -and $f[0].effective -ceq $v[0].value) ('Affected drawn field/source differs '+$id)
		}
		$r.firstPanel='ObservedExactNestedFirstUpdate'
		if($BeforeNativeEvidence){
			$untouched=@($BeforeNativeEvidence.after.preview.overrides|Where-Object {$_.id -notin $receipt.affectedSettings})
			foreach($override in $untouched){
				$active=@($a.preview.overrides|Where-Object id -EQ $override.id)
				R-Fail ($active.Count -eq 1 -and $active[0].value -ceq $override.value) ('Compatible untouched preview override changed '+$override.id)
				$effective=@($a.preview.effective.values|Where-Object id -EQ $override.id)
				R-Need ($effective.Count -eq 1) ('Compatible override missing from the effective snapshot '+$override.id)
				R-Fail ($effective[0].value -ceq $override.value) ('Compatible effective preview value changed '+$override.id)
				# The first popup must draw the affected settings checked above.
				# Other controls, such as exposure, can live outside that popup.
				$field=@($p.fields|Where-Object id -EQ $override.id)
				if($field.Count){
					R-Fail ($field.Count -eq 1 -and $field[0].source -ceq 'EditorPreview' -and $field[0].overrideValue -ceq $override.value) ('Untouched drawn preview source changed '+$override.id)
				}
			}
			if($untouched.Count){$r.compatibleUntouchedOverrides='ObservedExactUntouchedPreviewOverrides'}
		}
		$s=$p.sealedPublication;R-Need ($null -ne $s -and $s.proofScope -ceq 'SealedCpuPublication') 'Exact retained CPU publication missing'
		R-Fail ([ulong]$s.frameId -gt 0 -and [string]$s.settingsRevision -ceq [string]$a.preview.effective.revision -and [string]$s.settingsSnapshotFrameId -ceq [string]$a.preview.effective.frameId -and ($s.target|ConvertTo-Json -Depth 20 -Compress) -ceq ($a.preview.target|ConvertTo-Json -Depth 20 -Compress)) 'Retained publication settings owner/target/lifecycle differs'
		foreach($pair in @(@('projectGeneration','project'),@('playSessionGeneration','play'),@('rendererSessionGeneration','renderer'),@('backendResourceGeneration','backend'))){R-Fail ([string]$s.lifecycle[$pair[0]] -ceq [string]$a.preview.effective[$pair[1]]) ('Retained lifecycle differs '+$pair[1])}
		R-Fail ($null -eq $s.queueSubmission -and $null -eq $s.gpuCompletion) 'CPU publication incorrectly carries native completion claims'
		$r.sealedPublication='ObservedExactRetainedCpuOwner'
		if($Admitted -and $Completed){
			R-Fail ($Admitted.kind -ceq 'view-admitted' -and $Completed.kind -ceq 'water-completed') 'Wrong native record kinds'
			foreach($key in @('frame','renderer','backend','view','sourceTarget','waterTarget','frameSlot')){R-Fail ([string]$Admitted[$key] -ceq [string]$Completed[$key]) ('Native completion differs '+$key)}
			R-Fail ([string]$Admitted.frame -ceq [string]$s.frameId -and [string]$Admitted.renderer -ceq [string]$s.renderer -and [string]$Admitted.backend -ceq [string]$s.backend -and [string]$Admitted.view -ceq [string]$s.referenceViewId -and $Admitted.publicationIndex -eq $s.publicationIndex -and [string]$Admitted.settingsRevision -ceq [string]$s.settingsRevision -and $Admitted.outputKind -eq $s.target.view.outputKind) 'Native admission differs from retained exact view'
			R-Need ($s.waterDemand -and $s.waterBodies.Count -gt 0 -and $Admitted.waterRecorded -and [ulong]$Admitted.waterTarget -gt 0) 'No actual Water draw for retained view'
			foreach($pair in @(@('waterRevision','revision'),@('waterEpoch','epoch'),@('waterTick','tick'))){R-Fail ([string]$Admitted[$pair[0]] -ceq [string]$s.waterCurrent[$pair[1]] -and [string]$Completed[$pair[0]] -ceq [string]$s.waterCurrent[$pair[1]]) ('Native Water phase differs '+$pair[1])}
			R-Fail ([string]$Completed.sceneGeneration -ceq [string]$s.waterCurrent.sceneGeneration) 'Native completed Water scene differs'
			R-Fail ([ulong]$Completed.useEpoch -gt 0 -and [ulong]$Completed.observedEpoch -ge [ulong]$Completed.useEpoch) 'Native covering completion missing'
			$r.nativeFrame='ObservedExactWaterAdmissionAndFence'
		}else{$r.missing+='Exact native admitted/completed pair missing; CPU publication is not GPU proof'}
		if($n.Contains('pendingPanelObservations') -and $n.pendingPanelObservations.Count){
			$rows=@($n.pendingPanelObservations|Where-Object {[string]$_.requestId -ceq [string]$receipt.requestId})
			R-Need ($rows.Count -gt 0) 'No actual pending sample for managed request'
			foreach($row in $rows){R-Need ($row.referenceAvailable -is [bool] -and $row.referenceAvailable) 'Pending accepted baseline missing';R-Fail ($row.proofScope -ceq 'ActualPendingPanelSample' -and $row.acceptedValuesPreserved -is [bool] -and $row.acceptedValuesPreserved -and $row.receipt.state -cin @('Submitted','Accepted','PendingRebuild')) 'Pending sampled panel changed accepted values'}
			$r.pendingSamples='ObservedActualPendingSamplesOnly'
		}
		if($SceneReference){
			$scene=$n.sceneSettings;R-Need ($scene.available -and $SceneReference.available -and $scene.proofScope -ceq 'RetainedAcceptedSettings') 'Retained independent Scene state missing'
			foreach($key in @('target','lifecycle')){R-Fail (($scene[$key]|ConvertTo-Json -Depth 30 -Compress) -ceq ($SceneReference[$key]|ConvertTo-Json -Depth 30 -Compress)) ('Scene owner changed '+$key)}
			# The merged frame revision includes inherited Game settings. Verify the
			# independently accepted Scene controls as well as the effective tuple.
			R-Need ([string]$scene['localRevision'] -match '^\d+$' -and [string]$SceneReference['localRevision'] -match '^\d+$') 'Independent Scene revision unavailable'
			R-Fail ([string]$scene.localRevision -ceq [string]$SceneReference.localRevision) 'Scene accepted controls advanced their own revision'
			foreach($key in @('values','internalExtent','outputExtent')){R-Fail (($scene.effective[$key]|ConvertTo-Json -Depth 30 -Compress) -ceq ($SceneReference.effective[$key]|ConvertTo-Json -Depth 30 -Compress)) ('Scene accepted setting changed '+$key)}
			$r.sceneIsolation='ObservedRetainedSceneSettingsOnly'
		}
	}catch{if($_.Exception.Message.StartsWith('Failed|')){$r.grade='Failed'};$r.missing+=,$_.Exception.Message}
	return $r
}
# Join real opt-in replay copies to separately collected native records. This
# proves only the emitted subset: absent native camera lifetime/event masks are
# deliberately not reconstructed from a position, a tick or a nearby frame.
function Test-WaterReplayFrame {
	[CmdletBinding()]param([Parameter(Mandatory)]$ManagedObservation,
		[Parameter(Mandatory)]$Admitted,[Parameter(Mandatory)]$Completed,
		[Parameter(Mandatory)]$ColorOutput,[Parameter(Mandatory)][string]$RunRoot,
		[Parameter(Mandatory)][string]$ProbeFilesModule,
		[ValidateSet('Candidate','CurrentOnly','Settled')][string]$ReferenceKind='Candidate')
	$r=@{grade='Unverified';nativeSubset='Unverified';cameraLifetime='Unverified';eventCoverage='Unverified';referenceKind=$ReferenceKind;missing=@()}
	try {
		R-Init $ProbeFilesModule;$m=$ManagedObservation;$a=$Admitted;$c=$Completed;$o=$ColorOutput
		R-Fail ($a.kind -ceq 'view-admitted' -and $c.kind -ceq 'water-completed' -and $o.kind -ceq 'water-output-completed') 'Wrong actual record kinds'
		foreach($key in @('frame','renderer','backend','frameSlot')){R-Fail ([string]$a[$key] -ceq [string]$c[$key] -and [string]$a[$key] -ceq [string]$o[$key]) ('Completed native frame tuple differs '+$key)}
		foreach($key in @('view','sourceTarget','waterTarget')){R-Fail ([string]$a[$key] -ceq [string]$c[$key]) ('Completed Water owner differs '+$key)}
		foreach($key in @('publicationIndex','settingsRevision','presentationTarget')){R-Fail ([string]$a[$key] -ceq [string]$o[$key]) ('Completed color owner differs '+$key)}
		R-Fail ([ulong]$c.useEpoch -gt 0 -and [ulong]$c.observedEpoch -ge [ulong]$c.useEpoch -and [ulong]$o.readbackSerial -gt 0 -and $o.imageStage -ceq 'Composited') 'Actual covering fence/readback missing'
		R-Need ([string]$o.deviceUuid -cmatch '^[0-9a-f]{32}$') 'Actual copied device UUID missing'
		R-Need ($a.waterRecorded -and [ulong]$a.waterTarget -gt 0 -and $m.wet -and [string]$m.bodyId -cmatch '^[0-9a-f]{32}$') 'No positive real Water body observation'
		foreach($pair in @(@('waterRevision','revision'),@('waterEpoch','epoch'),@('waterTick','tick'))){R-Fail ([string]$a[$pair[0]] -ceq [string]$m.water[$pair[1]] -and [string]$c[$pair[0]] -ceq [string]$m.water[$pair[1]]) ('Copied/native Water phase differs '+$pair[1])}
		R-Fail ([string]$c.sceneGeneration -ceq [string]$m.water.sceneGeneration -and [string]$a.renderer -ceq [string]$m.graphics.renderer -and [string]$a.backend -ceq [string]$m.graphics.backend -and [string]$a.settingsRevision -ceq [string]$m.graphics.revision -and [ulong]$a.frame -ge [ulong]$m.graphics.frameId -and $a.outputKind -eq $m.graphics.outputKind) 'Copied/native settings lifecycle differs'
		R-Need ($a.cameraLocal.Count -eq 3 -and $a.referenceCell.Count -eq 3 -and $a.referenceOffsetMetres.Count -eq 3 -and [ulong]$a.cameraRasterHash -gt 0) 'Actual consumed canonical camera/raster proof missing'
		for($axis=0;$axis -lt 3;$axis++){
			# Subtract exact integer cells before converting the bounded delta;
			# huge world addresses are never flattened into imprecise doubles.
			$delta=[decimal]$m.cameraPosition.cell[$axis]-[decimal]$a.referenceCell[$axis]
			R-Fail ([math]::Abs($delta) -le 1) 'Native camera reference is not the copied canonical position'
			$expected=[double]$delta*65536.0+[double]$m.cameraPosition.offsetMetres[$axis]
			$actual=[double]$a.referenceOffsetMetres[$axis]+[double]$a.cameraLocal[$axis]
			R-Fail ([double]::IsFinite($expected) -and [double]::IsFinite($actual) -and $expected -ceq $actual) 'Actual consumed canonical camera position differs'
		}
		foreach($pair in @(@('aaMode',64),@('upscalingMode',89))){$value=@($m.graphics.values|Where-Object id -EQ $pair[1]);R-Fail ($value.Count -eq 1 -and $a[$pair[0]] -eq $value[0].value) ('Actual mode differs '+$pair[0])}
		R-Fail ($a.samples -eq $m.graphics.samples -and $a.internalWidth -eq $m.graphics.internalExtent[0] -and $a.internalHeight -eq $m.graphics.internalExtent[1] -and $o.width -eq $m.graphics.outputExtent[0] -and $o.height -eq $m.graphics.outputExtent[1]) 'Native scale/sample/output extent differs'
		if($ReferenceKind -ceq 'CurrentOnly'){R-Fail ($a.waterCurrentOnly -is [bool] -and $a.waterCurrentOnly -and $a.waterHistoryFallbackReason -ceq 'CurrentOnlyReference') 'Current-only reference was not explicitly recorded'}
		R-Need ($a.Contains('waterHistoryCurrentEffectDraws') -and $a.Contains('waterHistoryPreviousEffectDraws') -and $a.Contains('waterHistoryFallbackReason')) 'Actual current/prior effect history counters missing'
		R-Fail ([long]$a.waterHistoryCurrentEffectDraws -ge 0 -and [long]$a.waterHistoryPreviousEffectDraws -ge 0) 'Invalid actual effect counters'
		$art=& $script:RFiles {param($root,$path) Get-WaterProbeArtifact $root $path} $RunRoot $o.path
		R-Need ($art -and [long]$art.bytes -eq [long]$o.width*$o.height*4 -and [long]$o.bytes -eq [long]$art.bytes -and $o.encoding -in @(1,2)) 'Actual raw color bytes/transfer missing'
		$r.nativeSubset='ObservedCanonicalPositionSettingsWaterFenceAndColor';$r.routeClass=$m.routeClass;$r.stepId=$m.stepId
		$r.cameraRasterHash=[string]$a.cameraRasterHash;$r.deviceUuid=$o.deviceUuid;$r.water=$m.water;$r.bodyId=$m.bodyId;$r.admission=$a;$r.completion=$c;$r.colorOutput=$o
		$r.effectHistory=@{current=$a.waterHistoryCurrentEffectDraws;previous=$a.waterHistoryPreviousEffectDraws;currentOnly=$a.waterCurrentOnly;fallbackReason=$a.waterHistoryFallbackReason}
		$r.artifactRoot=[IO.Path]::GetFullPath($RunRoot)
		$r.pixels=@{format='RGBA8';completed=$true;backendReadback=$true;deterministicFallback=$false;extent=@($o.width,$o.height);deliveredEncoding=[int]$o.encoding;path=$art.path;sha256=$art.sha256}
		$r.missing+='Native camera UUID/view-lifetime, absolute projection/rotation correlation and transient event/current+previous coverage still need independent exact proof'
	}catch{if($_.Exception.Message.StartsWith('Failed|')){$r.grade='Failed'};$r.missing+=,$_.Exception.Message}
	return $r
}
function Compare-WaterReplayFrames {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$Root,
		[Parameter(Mandatory)]$Candidate,[Parameter(Mandatory)]$CurrentOnly,[Parameter(Mandatory)]$Settled,
		[Parameter(Mandatory)][int[]]$MaskIndices,[ValidateSet('Recovery','Reset')][string]$Kind='Recovery',
		[ValidateRange(1,100)][int]$FrameOffset=3,[Parameter(Mandatory)][string]$ProbeFilesModule)
	$r=@{grade='Unverified';nativeOwnerGrade='Unverified';pixelCriterionSatisfied=$false;missing=@()}
	try {
		$items=@($Candidate,$CurrentOnly,$Settled);$images=@()
		R-Need ($CurrentOnly.referenceKind -ceq 'CurrentOnly' -and $CurrentOnly.effectHistory.currentOnly -and $CurrentOnly.effectHistory.fallbackReason -ceq 'CurrentOnlyReference') 'Explicit recorded current-only reference required'
		foreach($item in $items){
			R-Need ($item.grade -cne 'Failed' -and $item.nativeSubset -ceq 'ObservedCanonicalPositionSettingsWaterFenceAndColor') 'Native frame subset is not qualified'
			R-Fail ($item.cameraRasterHash -ceq $Candidate.cameraRasterHash -and $item.bodyId -ceq $Candidate.bodyId -and $item.deviceUuid -ceq $Candidate.deviceUuid) 'Reference camera raster/body/device differs'
			foreach($key in @('sceneGeneration','revision','epoch','tick')){R-Fail ([string]$item.water[$key] -ceq [string]$Candidate.water[$key]) ('Reference Water phase differs '+$key)}
			foreach($key in @('aaMode','upscalingMode','samples','internalWidth','internalHeight')){R-Fail ([string]$item.admission[$key] -ceq [string]$Candidate.admission[$key]) ('Same-mode reference differs '+$key)}
			$copy=@{};foreach($key in $item.pixels.Keys){$copy[$key]=$item.pixels[$key]}
			$copy.path=[IO.Path]::GetRelativePath([IO.Path]::GetFullPath($Root),(Join-Path $item.artifactRoot $item.pixels.path)).Replace('\','/')
			$images+=,$copy
		}
		$r.pixels=Measure-WaterReplayPixels -Root $Root -Candidate $images[0] -CurrentOnly $images[1] -Settled $images[2] -MaskIndices $MaskIndices -Kind $Kind -FrameOffset $FrameOffset -ProbeFilesModule $ProbeFilesModule
		$r.pixelCriterionSatisfied=$r.pixels.pixelCriterionSatisfied
		if($r.pixels.grade -ceq 'FailedInputs'){$r.grade='Failed'}
		$r.missing+='Measured pixels and exact phase do not certify supplied mask provenance or a transient event; full Water quality remains Unverified'
	}catch{if($_.Exception.Message.StartsWith('Failed|')){$r.grade='Failed'};$r.missing+=,$_.Exception.Message}
	return $r
}
Export-ModuleMember -Function Get-WaterReplay,Measure-WaterReplayPixels,Test-WaterPanelPublication,Test-WaterReplayFrame,Compare-WaterReplayFrames
