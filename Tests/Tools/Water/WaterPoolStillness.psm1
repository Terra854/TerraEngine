#requires -Version 7.4
<#
Testing-only installed fixed-pose calm Pool support. Import launches nothing.
Usage after the ordinary disposable Pool plan/editor setup has succeeded:
 Import-Module <this-module-path> -Force
 Invoke-WaterPoolStillnessReplay -Plan $plan -Session $session
The existing installed WaterPoolReplay RPC/lifecycle helpers and original route
pose zero remain authoritative. This module owns no app launch/close/install.
Native surface height is not fabricated: exact CPU stillness, actual boundary
route topology and sampled completed PNG color have separate grades. Even a
passing color row does not prove every unsampled frame or numerical flatness.
#>
Set-StrictMode -Version Latest

function Test-WaterStillFields($Row,[string[]]$Names) {
	if ($Row -isnot [Collections.IDictionary]) { return $false }
	foreach ($name in $Names) { if (!$Row.Contains($name)) { return $false } }
	return $true
}
function Get-WaterStillKey($Row,[string[]]$Names) {
	if (!(Test-WaterStillFields $Row $Names)) { return $null }
	return (($Names | ForEach-Object { [string]$Row[$_] }) -join '|')
}
function Invoke-WaterStillRpc($Replay,$Session,[string]$Operation,[hashtable]$Arguments=@{}) {
	return & $Replay { param($port,$operation,$arguments,$log)
		Invoke-WaterPoolTool $port $operation $arguments $log
	} $Session.port $Operation $Arguments $Session.rpcLog
}
function Write-WaterStillJson([string]$Path,$Value) {
	[IO.File]::WriteAllText($Path,($Value | ConvertTo-Json -Depth 100),[Text.UTF8Encoding]::new($false))
}
function Get-WaterPoolStillnessPngIdentity {
	[CmdletBinding()]
	param([Parameter(Mandatory)][byte[]]$Bytes,[int]$ExpectedWidth=0,[int]$ExpectedHeight=0)
	$hash=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($Bytes)).ToLowerInvariant()
	$signature=[byte[]]@(137,80,78,71,13,10,26,10)
	if ($Bytes.Length -lt 33) { throw 'Actual capture is too short to be a PNG.' }
	for ($i=0;$i -lt 8;$i++) { if ($Bytes[$i] -ne $signature[$i]) { throw 'Actual capture PNG signature is invalid.' } }
	$read32={param([int]$offset) [long]$Bytes[$offset]*16777216L+[long]$Bytes[$offset+1]*65536L+[long]$Bytes[$offset+2]*256L+[long]$Bytes[$offset+3]}
	if ((& $read32 8) -ne 13 -or [Text.Encoding]::ASCII.GetString($Bytes,12,4) -cne 'IHDR') { throw 'Actual capture omitted the standard PNG IHDR.' }
	$width=& $read32 16; $height=& $read32 20
	if ($width -lt 1 -or $height -lt 1 -or $width -gt 32768 -or $height -gt 32768 -or ($ExpectedWidth -and $width -ne $ExpectedWidth) -or ($ExpectedHeight -and $height -ne $ExpectedHeight)) { throw 'Actual PNG extent does not match its native readback metadata.' }
	$result=@{width=$width;height=$height;bytes=[string]$Bytes.Length;encodedSha256=$hash;decodedSha256=$null;decodedBytes=$null;pixelGrade='EncodedOnly';decoder='Unavailable';crcGrade='NoIndependentChunkCrcValidator';assumption='Identical encoded SHA256 is a sufficient pixel-identity condition for the same valid native PNG producer; unequal encodings do not prove unequal pixels.'}
	# GDI+ is used only as a decoder on Windows. LockBits hashes every decoded
	# BGRA8 channel, including alpha, with its signed stride and no resize/ROI.
	$stream=$null; $image=$null; $bitmap=$null; $locked=$null; $digest=$null
	try {
		Add-Type -AssemblyName System.Drawing.Common -ErrorAction Stop
		$stream=[IO.MemoryStream]::new($Bytes,$false)
		$image=[Drawing.Image]::FromStream($stream,$false,$true)
		if ($image.Width -ne $width -or $image.Height -ne $height) { throw 'Decoded PNG extent changed.' }
		$bitmap=[Drawing.Bitmap]::new($image)
		$rectangle=[Drawing.Rectangle]::new(0,0,[int]$width,[int]$height)
		$locked=$bitmap.LockBits($rectangle,[Drawing.Imaging.ImageLockMode]::ReadOnly,[Drawing.Imaging.PixelFormat]::Format32bppArgb)
		$digest=[Security.Cryptography.IncrementalHash]::CreateHash([Security.Cryptography.HashAlgorithmName]::SHA256)
		$row=[byte[]]::new([int]$width*4)
		for ($y=0;$y -lt $height;$y++) {
			[Runtime.InteropServices.Marshal]::Copy([IntPtr]::Add($locked.Scan0,[int]($y*$locked.Stride)),$row,0,$row.Length)
			$digest.AppendData($row)
		}
		$result.decodedSha256=[Convert]::ToHexString($digest.GetHashAndReset()).ToLowerInvariant()
		$result.decodedBytes=[string]([long]$width*$height*4L); $result.pixelGrade='DecodedFullBgra8'; $result.decoder='System.Drawing GDI+ validateImageData=true, BGRA8 LockBits, no color management, same decoder pipeline'
	} catch { $result.decoderFailure=$_.Exception.Message }
	finally {
		if ($locked -and $bitmap) { $bitmap.UnlockBits($locked) }
		if ($digest) { $digest.Dispose() }; if ($bitmap) { $bitmap.Dispose() }; if ($image) { $image.Dispose() }; if ($stream) { $stream.Dispose() }
	}
	return $result
}
function Compare-WaterPoolStillnessImages($Samples) {
	$rows=@($Samples); if ($rows.Count -lt 2) { return @{grade='Unverified';reason='At least two actual native readbacks are required.'} }
	$baseline=$rows[0].png; $allDecoded=$true; $allEncoded=$true
	foreach ($row in $rows) {
		if ($row.png.width -ne $baseline.width -or $row.png.height -ne $baseline.height) { return @{grade='Failed';reason='Captured output extent changed.'} }
		if (!$row.png.decodedSha256 -or !$baseline.decodedSha256) { $allDecoded=$false }
		elseif ($row.png.decodedSha256 -cne $baseline.decodedSha256) { return @{grade='Failed';reason='Actual full decoded pixel bytes changed.';sample=$row.index} }
		if ($row.png.encodedSha256 -cne $baseline.encodedSha256) { $allEncoded=$false }
	}
	if ($allDecoded) { return @{grade='ObservedSampledExactPixelIdentity';sampleCount=$rows.Count;basis='Every sampled full decoded BGRA8 byte, not an ROI or numerical source height';continuousAllFrames=$false} }
	if ($allEncoded) { return @{grade='ObservedSampledIdenticalEncodedPng';sampleCount=$rows.Count;basis='Identical SHA256 of full encoded native PNG; valid-producer/cryptographic identity assumption explicit';decodedPixelGrade='Unverified';continuousAllFrames=$false} }
	return @{grade='Unverified';reason='PNG encodings differ and decoded pixel identity was unavailable; no visual failure or success inferred.'}
}
function Get-WaterPoolStillnessNativeCohort {
	[CmdletBinding()]
	param([Parameter(Mandatory)]$NativeTrace,[Parameter(Mandatory)]$SceneTrace,[Parameter(Mandatory)]$First,[Parameter(Mandatory)]$Last,[Parameter(Mandatory)][string]$PoseSequence)
	$report=@{grade='Unverified';fullUiCoverageGrade='Unverified';missingUiFrameCount=0;rows=@();missing=@();tickDelta='0';nativeSeconds=$null;flatHeightGrade='Unverified';flatHeightReason='Trace has no completed native vertex-height/tile readback. Two-triangle boundary topology is not a numerical height measurement.'}
	$completed=@{}; $ui=@{}; $done=@{}
	$waterNames=@('frame','renderer','backend','view','sourceTarget','waterTarget','waterRevision','waterEpoch','waterTick')
	foreach ($row in $NativeTrace) { if ($row.kind -ceq 'water-completed') { $key=Get-WaterStillKey $row $waterNames; if ($key) { if (!$completed.ContainsKey($key)) { $completed[$key]=[Collections.Generic.List[object]]::new() }; $completed[$key].Add($row) } } }
	foreach ($event in $SceneTrace.events) {
		if ($event.lifecycle) {
			$key=Get-WaterStillKey $event.lifecycle @('rendererSessionGeneration','backendResourceGeneration')
			if ($key) { $value=[uint64]$event.completedUiSubmissionSerial; if (!$done.ContainsKey($key) -or $value -gt $done[$key]) { $done[$key]=$value } }
		}
		foreach ($sample in $event.samples) {
			if (!$sample.sampledByAcceptedUiSubmit -or !$sample.content) { continue }
			$content=$sample.content; $key=Get-WaterStillKey $content @('frameId','rendererSessionGeneration','backendResourceGeneration','targetGeneration','settingsRevision')
			if ($key) { if (!$ui.ContainsKey($key)) { $ui[$key]=[Collections.Generic.List[object]]::new() }; $ui[$key].Add(@{event=$event;content=$content}) }
		}
	}
	$views=@($NativeTrace | Where-Object { $_.kind -ceq 'view-admitted' -and $_.outputKind -eq 1 -and [uint64]$_.frame -ge [uint64]$First.capture.frameId -and [uint64]$_.frame -le [uint64]$Last.capture.frameId } | Sort-Object {[uint64]$_.frame})
	if ($views.Count -lt 30) { $report.missing+=,'Fewer than thirty actual admitted Scene frames in the held cohort.' }
	$baseline=$null; $lastTick=0UL; $admittedUiKeys=[Collections.Generic.HashSet[string]]::new(); $seen=[Collections.Generic.HashSet[string]]::new()
	foreach ($view in $views) {
		if (!(Test-WaterStillFields $view ($waterNames+@('settingsRevision','presentationTarget','waterDemand','waterRecorded','waterTriangles','internalWidth','internalHeight','samples','aaMode','upscalingMode','opaqueRateAttachment','waterMotionRecorded','temporalResolveCount')))) { $report.missing+=,'Native admitted row omitted required fields.'; continue }
		$key=Get-WaterStillKey $view @('frame','renderer','backend','view')
		if (!$seen.Add($key)) { $report.missing+=,"Duplicate admitted frame tuple: $key"; continue }
		if (!$baseline) { $baseline=$view }
		if (!$view.waterDemand -or !$view.waterRecorded -or $view.waterTriangles -le 0) { $report.missing+=,"Observed out-of-water-coverage frame $($view.frame)" }
		foreach ($field in @('renderer','backend','view','settingsRevision','presentationTarget','sourceTarget','waterTarget','waterEpoch','internalWidth','internalHeight')) { if ([string]$view[$field] -cne [string]$baseline[$field]) { $report.missing+=,"Held cohort changed $field at frame $($view.frame)" } }
		if ($view.waterTriangles -ne 2 -or $view.samples -ne 1 -or $view.aaMode -ne 0 -or $view.upscalingMode -ne 0 -or $view.opaqueRateAttachment -or $view.waterMotionRecorded -or $view.temporalResolveCount -ne 0) { $report.missing+=,"Native calm commissioned boundary route changed at frame $($view.frame)" }
		if ([uint64]$view.waterTick -lt $lastTick) { $report.missing+=,'Logical Water tick moved backwards.' }; $lastTick=[uint64]$view.waterTick
		$matches=@(); $nativeKey=Get-WaterStillKey $view $waterNames
		if ($completed.ContainsKey($nativeKey)) { $matches=@($completed[$nativeKey] | Where-Object { $_.triangles -eq $view.waterTriangles -and $_.samples -eq $view.samples -and [uint64]$_.useEpoch -gt 0 -and [uint64]$_.observedEpoch -ge [uint64]$_.useEpoch }) }
		if ($matches.Count -ne 1) { $report.missing+=,"Missing/ambiguous exact Water fence completion: $($view.frame)" }
		$uiKey=('{0}|{1}|{2}|{3}|{4}' -f $view.frame,$view.renderer,$view.backend,$view.sourceTarget,$view.settingsRevision)
		$null=$admittedUiKeys.Add($uiKey)
		$joins=@(); if ($ui.ContainsKey($uiKey)) {
			$joins=@($ui[$uiKey] | Where-Object {
				$entry=$_; $content=$entry.content; $event=$entry.event
				$scopeKey=('{0}|{1}' -f $content.rendererSessionGeneration,$content.backendResourceGeneration)
				[string]$content.poseSequence -ceq $PoseSequence -and $content.aaMode -eq 0 -and [string]$content.imageStage -ceq [string]$First.capture.imageStage -and $content.outputWidth -eq $First.capture.width -and $content.outputHeight -eq $First.capture.height -and $content.internalWidth -eq $view.internalWidth -and $content.internalHeight -eq $view.internalHeight -and [string]$content.postProcessTargetGeneration -ceq [string]$view.waterTarget -and $event.wsiEnqueued -and !$event.sampleOverflow -and $event.submissionSerial -and $done.ContainsKey($scopeKey) -and $done[$scopeKey] -ge [uint64]$event.submissionSerial
			})
		}
		# The UI can legitimately skip a rendered frame. Track this distinctly
		# from the required fence proof and exact joins for retained images.
		if (!$joins.Count) { ++$report.missingUiFrameCount }
		$report.rows+=,@{view=$view;completedWater=$matches;completedUiJoinCount=$joins.Count}
	}
	# Positive closure: a displayed native Scene frame inside the cohort cannot
	# disappear merely because stderr omitted its admission or Water evidence.
	if ($baseline) {
		foreach ($key in $ui.Keys) { foreach ($entry in $ui[$key]) {
			$c=$entry.content
			if ([uint64]$c.frameId -ge [uint64]$First.capture.frameId -and [uint64]$c.frameId -le [uint64]$Last.capture.frameId -and [string]$c.rendererSessionGeneration -ceq [string]$baseline.renderer -and [string]$c.backendResourceGeneration -ceq [string]$baseline.backend -and [string]$c.targetGeneration -ceq [string]$baseline.sourceTarget -and !$admittedUiKeys.Contains($key)) { $report.missing+=,"Displayed Scene frame has no native admitted counterpart: $($c.frameId)" }
		} }
	}
	if ($baseline -and $views.Count -and [uint64]$views[-1].waterTick -ge [uint64]$baseline.waterTick) { $report.tickDelta=[string]([uint64]$views[-1].waterTick-[uint64]$baseline.waterTick) }
	if ([string]$First.qpcFrequency -notmatch '^[1-9][0-9]*$' -or [string]$First.qpcFrequency -cne [string]$Last.qpcFrequency -or [uint64]$Last.presentQpc -le [uint64]$First.presentQpc) { $report.missing+=,'Native QPC provenance is incompatible.' }
	else { $report.nativeSeconds=([double]([uint64]$Last.presentQpc-[uint64]$First.presentQpc))/[double]$First.qpcFrequency }

	if ([uint64]$report.tickDelta -lt 1800) { $report.missing+=,'Actual logical tick difference is less than1800.' }
	if ($report.nativeSeconds -lt 30.0) { $report.missing+=,'Actual native present timestamps span less than30seconds.' }
	if ($report.missing.Count -eq 0) {
		$report.grade='ObservedCompletedFixedPoseBoundaryCohort'
		$report.scope='Completed native Water frames between exact fixed-pose UI readbacks.'
		if (!$report.missingUiFrameCount) { $report.fullUiCoverageGrade='ObservedEveryAdmittedFrameInUi' }
	}
	return $report
}
function Invoke-WaterPoolStillnessReplay {
	[CmdletBinding()]
	param([Parameter(Mandatory)]$Plan,[Parameter(Mandatory)]$Session,[string]$ReplayModulePath='',
		[ValidateRange(45,300)][int]$TimeoutSeconds=150,[ValidateRange(250,2000)][int]$PollMilliseconds=1000)
	if (!$ReplayModulePath) { $ReplayModulePath=Join-Path $Plan.install 'Tests/Tools/Water/WaterPoolReplay.psm1' }
	$replay=Import-Module -Name $ReplayModulePath -PassThru
	& $replay { param($plan) Assert-WaterPoolNativeOptIn; Assert-WaterPoolInstalledPins $plan } $Plan
	if ($Plan.fixtureId -cne 'pool-plunge') { throw 'This frozen stillness recipe only supports the original two-triangle pool-plunge fixture.' }
	$component=(Invoke-WaterStillRpc $replay $Session 'component.get' @{object=$Plan.selected.waterObjectId;component='WaterBodyComponent'}).data
	if (!(& $replay { param($expected,$actual) Test-WaterPoolAuthoredSubset $expected $actual } $Plan.expectedComponent $component.properties)) { throw 'The actual loaded Water component differs from the frozen calm Pool recipe.' }
	$directory=Join-Path $Session.root 'FixedPoseStillness'
	& $replay { param($path) Assert-WaterProbeNoReparseAncestor $path } $directory
	if (Test-Path -LiteralPath $directory) { throw 'Stillness evidence directory must be fresh.' }; $null=[IO.Directory]::CreateDirectory($directory)
	$route=& $replay { param($path) Read-WaterProbeJson $path } (Join-Path $Plan.root $Plan.cameraRoute)
	$pose=$route.poses[0]; if ($pose.sampleIndex -ne 0 -or $pose.relativeTimeSeconds -ne 0) { throw 'Original Pool route first pose is not the frozen sample zero.' }
	$report=@{schemaVersion=1;scope='InstalledFixedPosePoolStillnessSupport';grade='Unverified';fixtureId=$Plan.fixtureId;runNonce=$Plan.runNonce;minimumLogicalTickDelta='1800';minimumNativeSeconds=30;completionDrainMaximumSeconds=10;rpcTimeoutSeconds=20;traceRingGaps=0;deadlinePolicy='Checked between bounded RPCs; no process lifecycle owned';cameraRoute=$Plan.cameraRoute;pose=$pose;decoderPolicy='Full decoded BGRA8 SHA256 when available; otherwise full encoded SHA256 with explicit valid-producer assumption';samples=@();missing=@();cpuExactStillness=@{grade='SeparateEvidenceRequired';source='Actual WaterPoolTests CPU stillness/settling regressions; no height fabricated here'};nativeFlatHeight=@{grade='Unverified';reason='No completed numerical vertex-height or active-tile evidence in this trace API.'}}
	$clock=[Diagnostics.Stopwatch]::StartNew(); $traceStarted=$false; $events=[Collections.Generic.List[object]]::new(); $cursor=0UL; $traceSession=''; $lastFrame=0UL; $lastCaptureAt=-100.0; $finalSample=$null; $drainDeadline=0.0; $lastCohortReadAt=-100.0; $havePose=$false
	try {
		$graphics=(Invoke-WaterStillRpc $replay $Session 'scene_view.graphics.get').data
		$request=(Invoke-WaterStillRpc $replay $Session 'scene_view.graphics.request' @{lifecycle=$graphics.lifecycle;view=$graphics.view;baseRevision=$graphics.revision;values=@(@{id=64;value=0})}).data.receipt
		do {
			if ($clock.Elapsed.TotalSeconds -gt $TimeoutSeconds -or $Session.owner.process.HasExited) { throw 'Stillness owner exited or exceeded its bounded deadline.' }
			$receipt=(Invoke-WaterStillRpc $replay $Session 'scene_view.graphics.receipt' @{graphicsRequestId=$request.graphicsRequestId}).data.receipt
			if ($receipt.reason -ne 0) { throw "Scene AAOff rejected: $($receipt.detail)" }; if ([uint64]$receipt.appliedFrameId -gt 0) { break }; Start-Sleep -Milliseconds 150
		} while ($true)
		$existing=(Invoke-WaterStillRpc $replay $Session 'scene_view.trace.get').data.trace
		if ($existing.enabled) { throw 'Stillness requires exclusive ownership of a currently stopped Scene trace.' }
		$started=(Invoke-WaterStillRpc $replay $Session 'scene_view.trace.start').data.trace; $traceStarted=$true; $traceSession=[string]$started.traceSession
		$cell=@{x='0';y='0';z='0'}
		$camera=(Invoke-WaterStillRpc $replay $Session 'scene_view.camera.set' @{position=@{cell=$cell;offsetMetres=$pose.positionMetres};focus=@{cell=$cell;offsetMetres=$pose.lookAtMetres}}).data.state
		$poseSequence=[string]$camera.queuedPoseSequence; $report.queuedPoseSequence=$poseSequence
		while ($true) {
			$newSample=$false
			if ($clock.Elapsed.TotalSeconds -gt $TimeoutSeconds -or $Session.owner.process.HasExited) { throw 'Stillness owner exited or exceeded its bounded deadline.' }
			$page=(Invoke-WaterStillRpc $replay $Session 'scene_view.trace.get' @{afterSequence=[string]$cursor;limit=1024}).data.trace
			if ([string]$page.traceSession -cne $traceSession) { throw 'The actual Scene trace session changed.' }
			if ([string]$page.readObservation.queuedPoseSequence -cne $poseSequence) {
				if (!$havePose -and [uint64]$page.readObservation.queuedPoseSequence -lt [uint64]$poseSequence) { Start-Sleep -Milliseconds 150; continue }
				throw 'The actual queued fixed pose changed after ownership was established.'
			}
			$havePose=$true
			if ($cursor -gt 0 -and [uint64]$page.oldestSequence -gt $cursor+1UL) { ++$report.traceRingGaps }
			foreach ($event in $page.events) { if ([uint64]$event.eventSequence -gt $cursor) { $events.Add($event); $cursor=[uint64]$event.eventSequence } }
			if ($events.Count -gt 60000) { throw 'Bounded stillness trace event budget exceeded.' }
			if (!$finalSample -and $clock.Elapsed.TotalSeconds-$lastCaptureAt -ge $PollMilliseconds/1000.0) {
				$r=Invoke-WaterStillRpc $replay $Session 'scene_view.capture' @{freshness='latestCompleted';imageStage='composited';includeOverlays=$false}; $c=$r.data
				if ($c.backendReadback -and !$c.deterministicFallback -and $c.backendTarget -and !$c.backendTarget.dedicatedCaptureTarget -and $c.sourceKind -ceq 'scene_view' -and [uint64]$c.frameId -gt $lastFrame -and [uint64]$c.frameId -ge [uint64]$receipt.appliedFrameId -and $r.images.Count -eq 1 -and $c.width -ge 100 -and $c.height -ge 100 -and $c.width -eq $c.backendTarget.sourceWidth -and $c.height -eq $c.backendTarget.sourceHeight) {
					# Capture can return a frame newer than the earlier trace page.
					# Read the next page before insisting on its exact UI sample.
					$afterCapture=(Invoke-WaterStillRpc $replay $Session 'scene_view.trace.get' @{afterSequence=[string]$cursor;limit=1024}).data.trace
					if ([string]$afterCapture.traceSession -cne $traceSession -or [string]$afterCapture.readObservation.queuedPoseSequence -cne $poseSequence) {
						throw 'The fixed Scene trace or camera changed during capture.'
					}
					if ($cursor -gt 0 -and [uint64]$afterCapture.oldestSequence -gt $cursor+1UL) {
						++$report.traceRingGaps
					}
					foreach ($event in $afterCapture.events) {
						if ([uint64]$event.eventSequence -gt $cursor) { $events.Add($event); $cursor=[uint64]$event.eventSequence }
					}
					$joined=@{events=$events.ToArray()}
					$join=& $replay { param($trace,$capture,$sequence) Find-WaterCommissionPoseJoin $trace $capture $sequence } $joined $c $poseSequence
					if ($join -and $join.uiCompletionObserved) {
						$event=@($events | Where-Object { [string]$_.eventSequence -ceq [string]$join.eventSequence })[0]
						if ($event.wsiEnqueued -and [string]$event.queuePresentBeginQpc -match '^[1-9][0-9]*$' -and [string]$event.qpcFrequency -match '^[1-9][0-9]*$') {
							$index=$report.samples.Count; $bytes=[Convert]::FromBase64String($r.images[0].data); $path=Join-Path $directory ("still-{0:D3}.png" -f $index)
							[IO.File]::WriteAllBytes($path,$bytes); $png=Get-WaterPoolStillnessPngIdentity $bytes $c.width $c.height
							$row=@{index=$index;capture=$c;nativePoseJoin=$join;presentQpc=[string]$event.queuePresentBeginQpc;qpcFrequency=[string]$event.qpcFrequency;elapsedSeconds=$clock.Elapsed.TotalSeconds;png=$png;path=[IO.Path]::GetRelativePath($Plan.root,$path).Replace('\','/')}
							$report.samples+=,$row; $newSample=$true; $lastFrame=[uint64]$c.frameId; $lastCaptureAt=$clock.Elapsed.TotalSeconds
							Write-WaterStillJson (Join-Path $directory ("still-{0:D3}.json" -f $index)) $row
						}
					}
				}
			}
			if (($finalSample -or ($newSample -and $report.samples.Count -ge 2 -and (([double]([uint64]$report.samples[-1].presentQpc-[uint64]$report.samples[0].presentQpc))/[double]$report.samples[0].qpcFrequency) -ge 30.0)) -and $clock.Elapsed.TotalSeconds-$lastCohortReadAt -ge 1.0) {
				$lastCohortReadAt=$clock.Elapsed.TotalSeconds
				$native=& $replay { param($path) Read-WaterPoolTrace $path } (Join-Path $Session.root 'stderr.log')
				$first=$report.samples[0]; $last=if ($finalSample) { $finalSample } else { $report.samples[-1] }
				$devices=@($native | Where-Object kind -ceq 'adapter-selected')
				if (!$devices.Count -or @($devices | Where-Object deviceUuid -cne $Plan.adapterUuid).Count) { throw 'Missing or mismatched actual native adapter admission.' }
				$report.adapterEvidence=$devices
				$cohort=Get-WaterPoolStillnessNativeCohort $native @{events=$events.ToArray()} $first $last $poseSequence
				if ($cohort.nativeSeconds -ge 30.0 -and [uint64]$cohort.tickDelta -ge 1800) {
					if (!$finalSample) { $finalSample=$last; $drainDeadline=$clock.Elapsed.TotalSeconds+10.0 }
					$report.nativeCohort=$cohort
					if ($report.traceRingGaps) { $cohort.fullUiCoverageGrade='UnverifiedTraceRingGaps' }
					if ($cohort.grade -ceq 'ObservedCompletedFixedPoseBoundaryCohort' -or $clock.Elapsed.TotalSeconds -ge $drainDeadline) { break }
				}
			}
			Start-Sleep -Milliseconds ([Math]::Min(250,$PollMilliseconds))
		}
		$report.trace=@{traceSession=$traceSession;lastCursor=[string]$cursor;events=$events.ToArray()}; $report.actualElapsedSeconds=$clock.Elapsed.TotalSeconds
		$report.nativeColor=Compare-WaterPoolStillnessImages $report.samples
		& $replay { param($plan) Assert-WaterPoolInstalledPins $plan } $Plan
		$finalComponent=(Invoke-WaterStillRpc $replay $Session 'component.get' @{object=$Plan.selected.waterObjectId;component='WaterBodyComponent'}).data
		if (!(& $replay { param($expected,$actual) Test-WaterPoolAuthoredSubset $expected $actual } $Plan.expectedComponent $finalComponent.properties)) { $report.missing+=,'Authored Pool fields changed during the held run.' }
		if ($report.nativeCohort.grade -cne 'ObservedCompletedFixedPoseBoundaryCohort') { $report.missing+=@($report.nativeCohort.missing) }
		if ($report.nativeColor.grade -ceq 'Failed') { $report.grade='Failed' }
		elseif (!$report.missing.Count -and $report.nativeColor.grade -in @('ObservedSampledExactPixelIdentity','ObservedSampledIdenticalEncodedPng')) { $report.grade='ObservedThirtySecondNativeStillColorSupport' }
	} catch { $report.missing+=,$_.Exception.Message }
	finally {
		if ($traceStarted -and !$Session.owner.process.HasExited) { try { $null=Invoke-WaterStillRpc $replay $Session 'scene_view.trace.stop' } catch { $report.missing+=,"Could not stop owned trace: $($_.Exception.Message)" } }
		if ($report.missing.Count -and $report.grade -ceq 'ObservedThirtySecondNativeStillColorSupport') { $report.grade='Unverified' }
		Write-WaterStillJson (Join-Path $directory 'stillness-support.json') $report
	}
	return $report
}
Export-ModuleMember -Function Get-WaterPoolStillnessPngIdentity,Compare-WaterPoolStillnessImages,Get-WaterPoolStillnessNativeCohort,Invoke-WaterPoolStillnessReplay
