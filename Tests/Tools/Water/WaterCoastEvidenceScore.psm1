#requires -Version 7.4
# Offline only: inspect existing Coast archives without loading an editor or GPU.
# Usage: Import-Module ./Tests/Tools/Water/WaterCoastEvidenceScore.psm1
# Get-WaterCoastEvidenceScore -Root <completed-coast-run> | ConvertTo-Json -Depth 30
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function Assert-CoastScore($Condition,[string]$Message){if(!$Condition){throw $Message}}
function Test-WaterCoastFrameEvidence {
	[CmdletBinding()]param([Parameter(Mandatory)]$Scene,[Parameter(Mandatory)]$Trace,[Parameter(Mandatory)][byte[]]$Png)
	# These are observations of one archived native frame, never a spatial or
	# temporal coverage measurement. Receipt fields are checked against actual
	# UI events, rather than trusting the summary's precomputed grade strings.
	$r=[ordered]@{id=$Scene.id;frameSupport='Unverified';frameId=$null;waterTick=$null;waterTriangles=$null;imageSha256=$null;missing=@()}
	try{
		$c=$Scene.capture;$n=$Scene.native.admission;$f=$Scene.native.completion
		Assert-CoastScore ($c.backendReadback -is [bool] -and $c.backendReadback -and $c.deterministicFallback -is [bool] -and !$c.deterministicFallback -and $c.backendTarget.dedicatedCaptureTarget -is [bool] -and !$c.backendTarget.dedicatedCaptureTarget) 'Missing ordinary real native capture'
		Assert-CoastScore ($c.sourceKind -ceq 'scene_view' -and $c.imageStage -ceq 'composited' -and $c.width -gt 0 -and $c.height -gt 0) 'Capture is outside the recorded Scene compositor scope'
		$sha=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($Png)).ToLowerInvariant()
		Assert-CoastScore ($sha -ceq $Scene.artifact.sha256 -and [uint64]$Png.Length -eq [uint64]$Scene.artifact.bytes) 'PNG bytes/hash differ from archived native capture'
		Assert-CoastScore ($Png.Length -ge 24 -and [Convert]::ToHexString($Png[0..7]) -ceq '89504E470D0A1A0A' -and [Text.Encoding]::ASCII.GetString($Png,12,4) -ceq 'IHDR') 'Invalid PNG signature/IHDR'
		$w=[uint64]$Png[16]*16777216+[uint64]$Png[17]*65536+[uint64]$Png[18]*256+$Png[19]
		$h=[uint64]$Png[20]*16777216+[uint64]$Png[21]*65536+[uint64]$Png[22]*256+$Png[23]
		Assert-CoastScore ($w -eq $c.width -and $h -eq $c.height -and $w -eq $c.backendTarget.sourceWidth -and $h -eq $c.backendTarget.sourceHeight) 'PNG header/native extent mismatch'
		Assert-CoastScore ($Trace.schemaVersion -eq 1 -and [uint64]$Trace.droppedCount -eq 0) 'UI trace is missing or truncated'
		$matches=@();foreach($e in $Trace.events){foreach($s in $e.samples){$o=$s.content
			if([string]$o.frameId -cne [string]$c.frameId){continue}
			if($s.sampledByAcceptedUiSubmit -isnot [bool] -or !$s.sampledByAcceptedUiSubmit -or $s.submittedDescriptorUse -isnot [bool] -or !$s.submittedDescriptorUse -or $s.staleGraphics -isnot [bool] -or $s.staleGraphics -or $s.stalePose -isnot [bool] -or $s.stalePose -or $e.sampleOverflow -ne 0 -or $e.presentationDiscarded -isnot [bool] -or $e.presentationDiscarded){continue}
			if([string]$o.poseSequence -cne [string]$Scene.queuedPoseSequence -or [string]$o.settingsRevision -cne [string]$c.settingsRevision -or [string]$o.rendererSessionGeneration -cne [string]$c.backendTarget.rendererSessionGeneration -or [string]$o.targetGeneration -cne [string]$c.backendTarget.targetGeneration){continue}
			if($o.outputKind -ne 1 -or $o.viewType -ne 1 -or $o.outputWidth -ne $w -or $o.outputHeight -ne $h -or $o.imageStage -cne $c.imageStage){continue}
			$completed=@($Trace.events|Where-Object {[uint64]$_.completedUiSubmissionSerial -ge [uint64]$e.submissionSerial})
			if([uint64]$e.submissionSerial -gt 0 -and $completed.Count){$matches+=,@{event=$e;content=$o}}
		}}
		Assert-CoastScore ($matches.Count -gt 0) 'Exact captured pose image was not sampled by an observed completed UI submission'
		$o=$matches[0].content
		Assert-CoastScore ($n.kind -ceq 'view-admitted' -and $f.kind -ceq 'water-completed' -and $n.waterRecorded -is [bool] -and $n.waterRecorded -and $n.waterDemand -and $n.waterTriangles -gt 0) 'No actual Water draw receipt for capture'
		Assert-CoastScore ([string]$n.frame -ceq [string]$c.frameId -and [string]$n.renderer -ceq [string]$o.rendererSessionGeneration -and [string]$n.backend -ceq [string]$o.backendResourceGeneration -and [string]$n.sourceTarget -ceq [string]$o.targetGeneration -and [string]$n.settingsRevision -ceq [string]$o.settingsRevision -and [string]$n.waterTarget -ceq [string]$o.postProcessTargetGeneration -and $n.outputKind -eq 1) 'Water receipt aliases another native view/target/settings'
		foreach($key in @('frame','renderer','backend','frameSlot','sourceTarget','view','waterTarget','waterEpoch','waterRevision','waterTick','samples')){Assert-CoastScore ([string]$n[$key] -ceq [string]$f[$key]) ('Water fence differs: '+$key)}
		Assert-CoastScore ([uint64]$f.useEpoch -gt 0 -and [uint64]$f.observedEpoch -ge [uint64]$f.useEpoch -and $n.waterTriangles -eq $f.triangles) 'Water fence/geometry count is incomplete'
		$r.frameSupport='ObservedArchivedNativeFrameAndCompletedUiJoin';$r.frameId=[string]$c.frameId;$r.waterTick=[string]$n.waterTick;$r.waterTriangles=$n.waterTriangles;$r.imageSha256=$sha
	}catch{$r.missing+=,$_.Exception.Message}
	return $r
}
function Get-WaterCoastEvidenceScore {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$Root)
	# Input archives remain untouched. No grade is inferred from a picture's
	# colors, a draw count, authored scene bounds, or a CPU spectrum prediction.
	$rootPath=(Resolve-Path -LiteralPath $Root).Path
	$summary=Get-Content -LiteralPath (Join-Path $rootPath 'coast-pilot-summary.json') -Raw | ConvertFrom-Json -AsHashtable
	$rows=@();foreach($scene in $summary.scenes){
		try{
			Assert-CoastScore ($scene.id -is [string] -and $scene.id -cmatch '^[A-Za-z0-9_-]+$') 'Scene ID must be a direct archived basename'
			$name=$scene.artifact.path;Assert-CoastScore ($name -is [string] -and $name -cmatch '^[A-Za-z0-9_-]+\.png$') 'Artifact must be a direct archived PNG basename'
			$image=Join-Path $rootPath ('Editor/'+$name);$tracePath=Join-Path $rootPath ('Editor/'+$scene.id+'-trace.json')
			$trace=Get-Content -LiteralPath $tracePath -Raw | ConvertFrom-Json -AsHashtable
			$rows+=Test-WaterCoastFrameEvidence $scene $trace ([IO.File]::ReadAllBytes($image))
		}catch{$rows+=@{id=$scene.id;frameSupport='Unverified';missing=@($_.Exception.Message)}}
	}
	return [ordered]@{schemaVersion=1;fixtureId='water-coast-offline-evidence-score-v1';acceptance='Unverified';scope='Read-only existing ordinary Scene captures; embedded native receipts cross-checked against archived image and UI trace';frames=$rows;measurements=@(
		@{name='stitchedHorizonCoverage';grade='Unverified';requiredProducer='Completed native WATR coverage/depth over a predeclared wide-view ray domain, exact camera/mesh/exclusion/reference and stitched edge owners. Preserve horizon reach and inspect holes/T-junctions; triangle counts and composited colors do not identify Water coverage.'},
		@{name='swellDispersion';grade='Unverified';requiredProducer='Timed native same-component phase anchors at fixed canonical cross-sections for isolated long/short controls, retaining field/body/time/frame owners and visible geometry. Group/envelope speed requires a packet-envelope producer; component phase speed cannot substitute.'},
		@{name='trackedShoreTransformation';grade='Unverified';requiredProducer='Five conserved actual crest ordinals at deep/shallow fixed sections with exact native time/field owner, phase gradient/wavelength, height/steepness and direction; four of five must slow/shorten/steepen/turn, then joined visible spill and foam in the breaking band. Independent cameras or a held tick-zero parity set are not crest tracks.'}
	);limitations=@('PNG signature/hash/extent checked; pixels are not segmented or interpreted as coverage.','Embedded Water receipts are archived observations, not a newly queried renderer.','A single image/tick cannot prove a 30-second route, group speed, whitecap comparison, transport or decay.')}
}
Export-ModuleMember -Function Test-WaterCoastFrameEvidence,Get-WaterCoastEvidenceScore
