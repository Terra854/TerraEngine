#requires -Version 7.4
# Read-only supporting evidence. This module launches no host and creates no native facts.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1')
function Assert-Optical($Condition,[string]$Message) { if(!$Condition){throw $Message} }
function Test-OpticalEqual($A,$B) {
	# JSON numbers can roundtrip as integer or double; compare finite numeric values,
	# but never coerce booleans, strings, missing fields, or array ordering.
	if($null -eq $A -or $null -eq $B){return $null -eq $A -and $null -eq $B}
	if($A -is [Collections.IDictionary] -or $B -is [Collections.IDictionary]){
		if($A -isnot [Collections.IDictionary] -or $B -isnot [Collections.IDictionary] -or $A.Count -ne $B.Count){return $false}
		foreach($k in $A.Keys){if(!$B.Contains($k) -or !(Test-OpticalEqual $A[$k] $B[$k])){return $false}};return $true
	}
	if($A -is [array] -or $B -is [array]){
		if($A -isnot [array] -or $B -isnot [array] -or $A.Count -ne $B.Count){return $false}
		for($i=0;$i -lt $A.Count;$i++){if(!(Test-OpticalEqual $A[$i] $B[$i])){return $false}};return $true
	}
	if($A -is [bool] -or $B -is [bool]){return $A -is [bool] -and $B -is [bool] -and $A -eq $B}
	if($A -is [string] -or $B -is [string]){return $A -is [string] -and $B -is [string] -and $A -ceq $B}
	return [double]::IsFinite([double]$A) -and [double]::IsFinite([double]$B) -and [double]$A -eq [double]$B
}
function Test-OpticalToken($Row,$Admitted) {
	# These are Water-ledger epochs, not UI submission or readback serials.
	foreach($k in @('frame','renderer','backend','view','sourceTarget','waterTarget','waterRevision','waterEpoch','waterTick')){
		if(!$Row.Contains($k) -or !$Admitted.Contains($k) -or [string]$Row[$k] -cne [string]$Admitted[$k]){return $false}
	};return $true
}
function Get-OpticalVolumeGrade($Class,$Admitted,$Completed) {
	Assert-Optical ($Admitted.Contains('waterVolumeRecorded') -and $Admitted.waterVolumeRecorded -is [bool]) 'Missing or non-boolean native waterVolumeRecorded'
	$matches=@($Completed|Where-Object {Test-OpticalToken $_ $Admitted})
	foreach($c in $matches){
		Assert-Optical ($c.schemaVersion -eq 1 -and $c.Contains('useEpoch') -and $c.Contains('observedEpoch') -and $c.Contains('frameSlot')) 'Unsupported volume completion schema'
		Assert-Optical ([uint64]$c.useEpoch -gt 0 -and [uint64]$c.observedEpoch -ge [uint64]$c.useEpoch) 'Invalid Water completion epoch coverage'
	}
	if($Class -eq 'BoundaryBand'){return 'UnverifiedBoundaryBand'}
	$inside=$Class -eq 'Wet'
	Assert-Optical ($inside -or $Class -in @('Above','SideDry','BottomDry','CutoutDry','Disabled')) 'Unsupported geometric route class'
	if($Admitted.waterVolumeRecorded){
		Assert-Optical ([uint64]$Admitted.waterTarget -gt 0 -and [uint64]$Admitted.waterRevision -gt 0 -and [uint64]$Admitted.waterEpoch -gt 0) 'Invalid recorded volume ownership'
		if(!$matches.Count){return 'UnverifiedCompletion'}
		if($inside){return 'ObservedFiniteInside'};return 'FailedUnexpectedVolume'
	}
	Assert-Optical (!$matches.Count) 'Contradictory culled admission and completed volume'
	if($inside){return 'FailedRequiredVolumeCulled'};return 'ObservedFiniteExitCulled'
}
function Read-OpticalOwnedJson([string]$Root,[string]$Relative) {
	$a=Get-WaterProbeArtifact $Root $Relative;Assert-Optical ($null -ne $a) "Missing $Relative"
	return Read-WaterProbeJson (Join-Path $Root $Relative)
}
function Assert-OpticalCanonical($Actual,$Expected) {
	Assert-Optical ($Actual -is [Collections.IDictionary] -and $Actual.Contains('cell') -and $Actual.Contains('offsetMetres')) 'Missing canonical camera endpoint'
	# Current Pool routes are explicitly zero-cell authored coordinates. Reject a
	# changed cell instead of flattening a potentially enormous absolute position.
	foreach($axis in @('x','y','z')){Assert-Optical ([string]$Actual.cell[$axis] -ceq '0') 'Route camera cell differs from pinned zero-cell fixture'}
	Assert-Optical (Test-OpticalEqual $Actual.offsetMetres $Expected) 'Camera endpoint differs from pinned route'
}
function Get-WaterPoolOpticalEvidence {
	[CmdletBinding()]
	param([Parameter(Mandatory)][string]$RunRoot,[Parameter(Mandatory)][string]$FixtureRoot,[string]$OutputRelative,[string]$SourceFilesSha256='b1bdfc7439c92883af5afa40f45ba926daac1ce4379e550af57b476ba73b8b75')
	$report=[ordered]@{schemaVersion=1;fixtureFamily='water-pool-optical-support-v1';grade='Unverified';samples=@();missing=@();quality=@{finiteExits='Unverified';gpuStillness='Unverified';rippleResponse='Unverified';opticalQuality='Unverified';fullRouteReplay='Unverified'};scope='Supporting native finite-volume evidence only; no final Water acceptance.'}
	try {
		Assert-WaterProbeNoReparseAncestor $RunRoot;Assert-WaterProbeNoReparseAncestor $FixtureRoot
		$plan=Read-OpticalOwnedJson $RunRoot 'pool-plan.json'
		$manifest=Get-WaterProbeArtifact $FixtureRoot 'fixture-manifest.json'
		Assert-Optical ($null -ne $manifest -and $manifest.sha256 -ceq $plan.fixtureManifestSha256) 'Pinned Pool manifest differs'
		$sourceListArtifact=Get-WaterProbeArtifact $FixtureRoot 'source-files.json'
		Assert-Optical ($null -ne $sourceListArtifact -and $sourceListArtifact.sha256 -ceq $SourceFilesSha256) 'Pool source inventory differs from independently supplied pin'
		$sourceList=Read-OpticalOwnedJson $FixtureRoot 'source-files.json'
		foreach($pin in $sourceList.files){$actual=Get-WaterProbeArtifact $FixtureRoot $pin.path;Assert-Optical ($null -ne $actual -and $actual.sha256 -ceq $pin.sha256 -and $actual.bytes -ceq [string]$pin.bytes) ('Fixture source pin differs: '+$pin.path)}
		$fixtureRoute=Read-OpticalOwnedJson $FixtureRoot ($plan.selected.metadataDirectory+'/camera-route.json')
		$route=Read-OpticalOwnedJson $RunRoot $plan.cameraRoute
		Assert-Optical (Test-OpticalEqual $route $fixtureRoute) 'Route input differs from pinned fixture'
		$support=Read-OpticalOwnedJson $RunRoot 'Editor/CameraRoute/route-support.json'
		$journalPath=Get-WaterProbeArtifact $RunRoot 'Editor/rpc.jsonl';Assert-Optical ($null -ne $journalPath) 'Missing actual RPC journal'
		$journal=@(Get-Content -LiteralPath (Join-Path $RunRoot $journalPath.path)|ForEach-Object {$_|ConvertFrom-Json -AsHashtable -Depth 100})
		$log=Get-WaterProbeArtifact $RunRoot 'Editor/stderr.log';Assert-Optical ($null -ne $log) 'Missing native trace log'
		$native=@(Get-Content -LiteralPath (Join-Path $RunRoot $log.path)|Where-Object {$_.StartsWith('WATER_NATIVE ')}|ForEach-Object {$_.Substring(13)|ConvertFrom-Json -AsHashtable -Depth 100})
		$adapters=@($native|Where-Object {$_.kind -ceq 'adapter-selected' -and $_.schemaVersion -eq 1 -and $_.deviceUuid -ceq $plan.adapterUuid})
		Assert-Optical ($adapters.Count -eq 1) 'Missing or ambiguous selected native adapter UUID'
		$report.adapter=$adapters[0]
		$report.inputs=@{manifest=$manifest;route=Get-WaterProbeArtifact $RunRoot $plan.cameraRoute;nativeLog=$log;rpcJournal=$journalPath}
		foreach($s in $support.samples){
			$row=[ordered]@{inputIndex=$s.inputIndex;grade='Unverified';missing=@();geometricClass=$null;volumeCompletion=$null;sourceBody=$plan.selected.waterObjectId;nativeBodyIdentity='Unavailable';quality='Unverified'}
			try {
				Assert-Optical ($s.inputIndex -is [long] -or $s.inputIndex -is [int]) 'Invalid route index'
				Assert-Optical ($s.inputIndex -ge 0 -and $s.inputIndex -lt $route.poses.Count) 'Route index outside pinned input'
				$pose=$route.poses[$s.inputIndex];$row.geometricClass=$pose.expectedGeometricVolumeClass
				$cap=$s.capture
				Assert-Optical ($cap.backendReadback -is [bool] -and $cap.backendReadback -and $cap.deterministicFallback -is [bool] -and !$cap.deterministicFallback -and !$cap.backendTarget.dedicatedCaptureTarget -and $cap.imageStage -ceq 'composited' -and $cap.sourceKind -ceq 'scene_view' -and $cap.viewType -ceq 'Scene') 'Not an actual normal Scene composited readback'
				$artifact=Get-WaterProbeArtifact $RunRoot $s.artifact.path
				Assert-Optical ($null -ne $artifact -and $artifact.sha256 -ceq $s.artifact.sha256 -and $artifact.bytes -ceq [string]$s.artifact.bytes) 'Capture artifact hash/size mismatch'
				$png=[IO.File]::ReadAllBytes((Join-Path $RunRoot $artifact.path))
				Assert-Optical ($png.Length -ge 24 -and [Convert]::ToHexString($png[0..7]) -ceq '89504E470D0A1A0A' -and [Text.Encoding]::ASCII.GetString($png,12,4) -ceq 'IHDR') 'Unsupported PNG capture'
				$w=[uint32]0;$h=[uint32]0;foreach($i in 16..19){$w=($w -shl 8) -bor $png[$i]};foreach($i in 20..23){$h=($h -shl 8) -bor $png[$i]}
				Assert-Optical ($w -eq $cap.width -and $h -eq $cap.height -and $w -gt 0 -and $h -gt 0) 'PNG extent differs from native capture'
				$ci=-1;for($i=0;$i -lt $journal.Count;$i++){if($journal[$i].operation -ceq 'scene_view.capture' -and $journal[$i].envelope.ok -and $journal[$i].envelope.requestId -ceq $cap.requestId){$ci=$i}}
				Assert-Optical ($ci -ge 0 -and (Test-OpticalEqual $journal[$ci].envelope.data $cap)) 'Capture RPC does not match copied capture metadata'
				$camera=$null;$opened=$null;$component=$null
				for($i=0;$i -lt $ci;$i++){
					$j=$journal[$i];if(!$j.envelope.ok){continue}
					if($j.operation -ceq 'scene.open'){$opened=$j;$component=$null;$camera=$null}
					elseif($j.operation -ceq 'component.get' -and $j.arguments.object -ceq $plan.selected.waterObjectId -and $j.arguments.component -ceq 'WaterBodyComponent'){$component=$j}
					elseif($j.operation -ceq 'scene_view.camera.set' -and [string]$j.envelope.data.state.queuedPoseSequence -ceq [string]$s.queuedPoseSequence){$camera=$j}
					elseif($j.operation -match '^(scene|object|component)\.' -and $j.operation -notmatch '\.(get|state|list)$'){$component=$null;$camera=$null}
				}
				Assert-Optical ($null -ne $opened -and $null -ne $camera -and $null -ne $component) 'Missing unmodified scene/component/camera chronology'
				Assert-Optical ($opened.envelope.data.path -cin @($plan.selected.scene,$plan.selected.disabledScene)) 'Opened scene differs from selected fixture'
				$disabled=$opened.envelope.data.path -ceq $plan.selected.disabledScene
				$sceneRelative=$opened.envelope.data.path
				$source=Get-WaterProbeArtifact $FixtureRoot ('project/'+$sceneRelative);$copy=Get-WaterProbeArtifact $RunRoot ('project/'+$sceneRelative)
				Assert-Optical ($null -ne $source -and $null -ne $copy -and $source.sha256 -ceq $copy.sha256) 'Authored scene bytes differ from pinned fixture'
				$props=$component.envelope.data.properties
				Assert-Optical ($props.active -is [bool] -and $props.active -eq !$disabled -and $props.preset -eq 0 -and $props.schemaVersion -eq 1) 'Actual authored Pool active/preset/schema mismatch'
				# The original route classifier is bound to this exact fixture and its
				# source scene. Source drift or alternate codec fields cannot substitute.
				$scene=Read-OpticalOwnedJson $FixtureRoot ('project/'+$sceneRelative)
				$body=@($scene.objects|Where-Object uuid -CEQ $plan.selected.waterObjectId)
				Assert-Optical ($body.Count -eq 1) 'Missing or ambiguous authored Water body'
				$authored=@{expected=$body[0].components.WaterBodyComponent}
				foreach($k in @('boundary','preset','schemaVersion')){Assert-Optical (Test-OpticalEqual $props[$k] $authored.expected[$k]) 'Actual component geometry differs from authored control'}
				foreach($endpoint in @('position','focus')){
					$expected=if($endpoint -eq 'position'){$pose.positionMetres}else{$pose.lookAtMetres}
					Assert-OpticalCanonical $camera.arguments[$endpoint] $expected
					Assert-OpticalCanonical $camera.envelope.data.state.camera[$endpoint] $expected
				}
				$trace=Read-OpticalOwnedJson $RunRoot ('Editor/CameraRoute/pose-'+$s.inputIndex+'-trace.json')
				Assert-Optical ($trace.schemaVersion -eq 1 -and $trace.droppedCount -eq 0) 'Unsupported or dropped presentation trace'
				$joined=@()
				foreach($e in $trace.events){foreach($sample in $e.samples){
					if(!$sample.content){continue};$c=$sample.content
					if([string]$c.frameId -cne [string]$cap.frameId -or [string]$c.poseSequence -cne [string]$s.queuedPoseSequence){continue}
					Assert-Optical ($sample.sampledByAcceptedUiSubmit -is [bool] -and $sample.sampledByAcceptedUiSubmit -and $sample.submittedDescriptorUse -and $c.outputKind -eq 1 -and $c.viewType -eq 1 -and $c.outputId -eq 1 -and $c.imageStage -ceq 'composited') 'Invalid accepted Scene content sample'
					Assert-Optical ([string]$c.settingsRevision -ceq [string]$cap.settingsRevision -and [string]$c.rendererSessionGeneration -ceq [string]$cap.backendTarget.rendererSessionGeneration -and [string]$c.targetGeneration -ceq [string]$cap.backendTarget.targetGeneration -and $c.outputWidth -eq $w -and $c.outputHeight -eq $h) 'Presentation/capture ownership mismatch'
					$done=@($trace.events|Where-Object {$_.Contains('lifecycle') -and $null -ne $_.lifecycle -and $_.lifecycle.Contains('rendererSessionGeneration') -and [string]$_.lifecycle.rendererSessionGeneration -ceq [string]$c.rendererSessionGeneration -and [string]$_.lifecycle.backendResourceGeneration -ceq [string]$c.backendResourceGeneration -and [uint64]$_.completedUiSubmissionSerial -ge [uint64]$e.submissionSerial -and [uint64]$e.submissionSerial -gt 0})
					Assert-Optical ($done.Count -gt 0) 'No actual covering UI completion'
					$joined+=,@{content=$c;submissionSerial=$e.submissionSerial;completedUiSubmissionSerial=$done[0].completedUiSubmissionSerial}
				}}
				Assert-Optical ($joined.Count -gt 0) 'Missing exact accepted/completed camera content'
				$c=$joined[0].content
				$admitted=@($native|Where-Object {$_.kind -ceq 'view-admitted' -and [string]$_.frame -ceq [string]$c.frameId -and [string]$_.renderer -ceq [string]$c.rendererSessionGeneration -and [string]$_.backend -ceq [string]$c.backendResourceGeneration -and [string]$_.sourceTarget -ceq [string]$c.targetGeneration -and [string]$_.settingsRevision -ceq [string]$c.settingsRevision -and $_.view -eq $c.outputId -and $_.outputKind -eq $c.outputKind})
				Assert-Optical ($admitted.Count -eq 1 -and $admitted[0].schemaVersion -eq 1) 'Missing/ambiguous exact admitted native frame'
				$a=$admitted[0];Assert-Optical ($a.internalWidth -eq $c.internalWidth -and $a.internalHeight -eq $c.internalHeight -and [string]$a.waterTarget -ceq [string]$c.postProcessTargetGeneration) 'Native target/extent mismatch'
				$class=if($disabled){'Disabled'}else{$pose.expectedGeometricVolumeClass}
				$row.geometricClass=$class;$row.capture=$artifact;$row.presentation=$joined[0];$row.admission=$a
				$completed=@($native|Where-Object {$_.kind -ceq 'water-volume-completed'})
				$row.grade=Get-OpticalVolumeGrade $class $a $completed
				$row.volumeCompletion=@($completed|Where-Object {Test-OpticalToken $_ $a})
			} catch {$row.grade='Unverified';$row.missing+=,$_.Exception.Message}
			$report.samples+=,$row
		}
		if(@($report.samples|Where-Object {$_.grade -like 'Failed*'}).Count){$report.grade='FailedFiniteVolume'}
		elseif($report.samples.Count -gt 0 -and !@($report.samples|Where-Object {$_.grade -notlike 'ObservedFinite*'}).Count){$report.grade='ObservedFiniteSamples'}
		$classes=@($report.samples|Where-Object {$_.grade -like 'ObservedFinite*'}|ForEach-Object geometricClass|Sort-Object -Unique)
		$required=@('Wet','Above','SideDry','BottomDry');if($plan.selected.id -eq 'pool-concave-cutout'){$required+='CutoutDry'}
		$report.quality.finiteExits=if(!@($required|Where-Object {$_ -notin $classes}).Count){'ObservedRequiredClasses'}else{'Unverified'}
		$report.requiredClasses=$required;$report.observedClasses=$classes
	} catch {$report.missing+=,$_.Exception.Message}
	if($OutputRelative){
		# Validate an output leaf without weakening the shared lexical/reparse guard.
		$null=Get-WaterProbeArtifact $RunRoot $OutputRelative
		Write-WaterProbeJson (Join-Path $RunRoot $OutputRelative) $report
	};return $report
}
Export-ModuleMember -Function Get-WaterPoolOpticalEvidence
