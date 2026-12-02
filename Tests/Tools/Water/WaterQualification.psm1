#requires -Version 7.4
# Offline only. Freeze completed host artefacts before grading. No launches or
# synthetic ACKs; native configuration is separate from Water replay quality.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$script:QMsaa=$null
function Q-Need($v,$why){if(!$v){throw ('Missing|'+$why)}}
function Q-Fail($v,$why){if(!$v){throw ('Failed|'+$why)}}
function Q-U($v){Q-Need ($v -is [string] -or $v -is [int] -or $v -is [long] -or $v -is [uint] -or $v -is [ulong] -or $v -is [Numerics.BigInteger]) 'Nonintegral counter/identity';$s=[string]$v;Q-Need ($s -cmatch '^(0|[1-9][0-9]*)$') 'Invalid decimal identity';return [ulong]::Parse($s,[Globalization.CultureInfo]::InvariantCulture)}
function Q-B($v,[bool]$want){return $v -is [bool] -and $v -eq $want}
function Q-V($a,$b){if($a -is [bool] -or $b -is [bool]){return $a -is [bool] -and $b -is [bool] -and $a -eq $b};if($null -eq $a -or $null -eq $b -or $a -is [string] -or $b -is [string]){return $false};return [double]::IsFinite([double]$a) -and [double]::IsFinite([double]$b) -and [double]$a -eq [double]$b}
function Q-Same($a,$b,$keys){foreach($key in $keys){if(!$a.Contains($key) -or !$b.Contains($key) -or [string]$a[$key] -cne [string]$b[$key]){return $false}};return $true}
function Q-One($a,$why){$v=@($a);Q-Need ($v.Count -eq 1) $why;return $v[0]}
function Q-Init($module){$script:QFiles=Import-Module (Resolve-Path -LiteralPath $module).Path -PassThru}
function Q-Art($root,$rel,$hash=''){$v=& $script:QFiles {param($r,$p) Get-WaterProbeArtifact $r $p} $root $rel;Q-Need ($null -ne $v) ('Artifact absent '+$rel);if($hash){Q-Fail ($v.sha256 -ceq $hash) ('Artifact hash mismatch '+$rel)};return $v}
function Q-Read($root,$rel){$null=Q-Art $root $rel;return & $script:QFiles {param($p) Read-WaterProbeJson $p} (Join-Path $root $rel)}
function Q-Tuple($a,$b){foreach($k in @('aaMode','upscalingMode')){Q-Fail ((Q-U $a[$k]) -eq (Q-U $b[$k])) ('Actual '+$k+' differs')};foreach($k in @('vrsEnabled','internalScale','sharpness')){Q-Fail (Q-V $a[$k] $b[$k]) ('Actual '+$k+' differs')}}
function Q-Managed($case,$a){
	Q-Fail ($a.caseId -ceq $case.caseId -and (Q-U $a.requestId) -gt 0 -and [string]$a.requestId -ceq [string]$a.receipt.requestId) 'Managed request/case/receipt identity mismatch'
	Q-Tuple $a $case.requested;$r=$a.receipt;$e=$a.effective
	Q-Need ($r.state -cin @('Applied','Rejected')) 'No settled applied/rejected receipt'
	if($r.state -ceq 'Rejected'){
		Q-Fail ($r.reason -ceq 'Unsupported') ('Request rejected for '+$r.reason+', not typed Unsupported')
		Q-Fail (Q-Same $e $a.before @('revision','project','play','renderer','backend','postProcessResourceGeneration','sampleCount')) 'Rejected request changed previous owner/revision/sample count';Q-Tuple $e $a.before
		foreach($k in @('internalExtent','outputExtent')){Q-Fail (($e[$k] -join ',') -ceq ($a.before[$k] -join ',')) 'Rejected request changed extents'}
		return 'ObservedRejectedUnsupportedRetainedSettings'
	}
	Q-Fail ((Q-U $r.appliedFrameId) -gt 0 -and (Q-U $r.effectiveRevision) -gt 0 -and [string]$e.revision -ceq [string]$r.effectiveRevision -and (Q-U $e.frameId) -ge (Q-U $r.appliedFrameId)) 'Applied effective publication does not match receipt'
	Q-Tuple $e $case.requested;Q-Fail ((Q-U $e.sampleCount) -eq (Q-U $case.sampleCount)) 'Applied sample count differs'
	foreach($k in @('internalExtent','outputExtent')){Q-Fail (($e[$k] -join ',') -ceq ($case[$k] -join ',')) 'Applied extent differs'}
	return 'ObservedAppliedEffectiveSettings'
}
function Q-Trace($lane){
	$before=Q-Art $lane 'stderr.log';$images=[Collections.Generic.List[object]]::new();$frames=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal);$errors=0
	# The engine logger can place validation errors in stdout without a VUID.
	$validationError='\[ERROR\].*\[Vulkan\]|VUID-|Validation Error|SYNC-HAZARD-'
	# Two streaming passes retain only actual captured frames, avoiding a
	# sample-times-entire-log scan and unbounded storage of every admitted view.
	foreach($line in [IO.File]::ReadLines((Join-Path $lane 'stderr.log'))){if($line -match $validationError){$errors++};if($line.StartsWith('WATER_NATIVE {') -and $line -match '"kind"\s*:\s*"water-output-completed"'){try{$v=$line.Substring(13)|ConvertFrom-Json -AsHashtable -Depth 100;$images.Add($v);$null=$frames.Add([string]$v.frame)}catch{throw 'Missing|Malformed completed output trace'}}}
	$rows=[Collections.Generic.List[object]]::new();foreach($v in $images){$rows.Add($v)}
	foreach($line in [IO.File]::ReadLines((Join-Path $lane 'stderr.log'))){if(!$line.StartsWith('WATER_NATIVE {')){continue};if($line -match '"kind"\s*:\s*"adapter-selected"'){$rows.Add(($line.Substring(13)|ConvertFrom-Json -AsHashtable -Depth 100));continue};if($line -notmatch '"frame"\s*:\s*"?([0-9]+)"?' -or !$frames.Contains($Matches[1])){continue};if($line -match '"kind"\s*:\s*"(view-admitted|water-completed|runtime-present|water-fine-rate-completed|water-opaque-coarse-completed|water-motion-completed|water-samples-completed)"'){$rows.Add(($line.Substring(13)|ConvertFrom-Json -AsHashtable -Depth 100))}}
	if(Test-Path (Join-Path $lane 'stdout.log')){$stdout=Q-Art $lane 'stdout.log';foreach($line in [IO.File]::ReadLines((Join-Path $lane 'stdout.log'))){if($line -match $validationError){$errors++}};Q-Need ((Q-Art $lane 'stdout.log').sha256 -ceq $stdout.sha256) 'Live stdout changed'}
	Q-Need ((Q-Art $lane 'stderr.log').sha256 -ceq $before.sha256) 'Live stderr changed; freeze producer first'
	return @{rows=$rows.ToArray();log=$before;validationErrors=$errors}
}
function Q-Raw($case,$a,$managed,$trace,$lane,$uuid,$retainedNativeOwner=$null){
	$observed=@();$missing=@();$failed=@();$keys=@('frame','renderer','backend','publicationIndex','settingsRevision');$kind=if($case.host -ceq 'EditorGameView'){0}else{2}
	foreach($image in $trace.rows|Where-Object kind -CEQ 'water-output-completed'){
		if([string]$image.renderer -cne [string]$a.effective.renderer -or [string]$image.backend -cne [string]$a.effective.backend -or (Q-U $image.frame) -lt (Q-U $a.effective.frameId)){continue}
		$views = @($trace.rows | Where-Object {
			$_.kind -ceq 'view-admitted' -and (Q-Same $_ $image $keys) -and (Q-U $_.outputKind) -eq $kind -and
			(!$_.Contains('frameSlot') -or [string]$_.frameSlot -ceq [string]$image.frameSlot)
		})
		if (!$views.Count) { continue }
		# A Game scope receipt and the projection used by one camera can have
		# different revision numbers. Use the real accepted command owner when
		# present, with the original exact-revision rule for older traces.
		$matches = @($views | Where-Object {
			if ($a.receipt.state -ceq 'Applied' -and $_.Contains('acceptedManagedRequestId') -and [string]$_.acceptedManagedRequestId -cne '0') {
				[string]$_.acceptedManagedRequestId -ceq [string]$a.requestId
			} elseif ($a.receipt.state -ceq 'Rejected' -and $null -ne $retainedNativeOwner) {
				# The independently completed matrix owns this retained camera
				# projection. Its revision need not equal canonical Game revision.
				(Q-Same $_ $retainedNativeOwner @('renderer','backend','publicationIndex','settingsRevision','outputKind')) -and
				[string]$_.frame -ceq [string]$retainedNativeOwner.frameId -and
				[string]$_.rasterTarget -ceq [string]$retainedNativeOwner.rasterTargetGeneration
			} else { [string]$_.settingsRevision -ceq [string]$a.effective.revision }
		})
		if (!$matches.Count) { continue }
		# Legacy traces can repeat an unchanged publication on another native
		# frame slot. Collapse only byte-equivalent admission payloads. The
		# underlying readback and completion must still share one exact slot.
		$matches = @($matches | Group-Object { ConvertTo-Json -InputObject $_ -Depth 30 -Compress } | ForEach-Object { $_.Group[0] })
		try{
			$v=Q-One $matches 'No unique exact ordinary admitted output'
			Q-Need (Q-B $v.waterDemand $true) 'No visible Water obligation in sampled view'
			Q-Fail ((Q-B $v.waterRecorded $true) -and (Q-U $v.waterTriangles) -gt 0 -and (Q-U $v.waterTarget) -gt 0) 'Native admitted visible Water obligation was not recorded'
			Q-Fail (Q-B $v.opaqueRateAttachment ([bool]$a.effective.vrsEnabled)) 'Native VRS attachment differs from retained/applied effective settings'
			Q-Fail ((Q-U $v.samples) -eq (Q-U $a.effective.sampleCount) -and (Q-U $v.aaMode) -eq (Q-U $a.effective.aaMode) -and (Q-U $v.upscalingMode) -eq (Q-U $a.effective.upscalingMode)) 'Native Water samples/modes differ from effective state'
			Q-Fail ((@($v.internalWidth,$v.internalHeight) -join ',') -ceq ($a.effective.internalExtent -join ',') -and (@($image.width,$image.height) -join ',') -ceq ($a.effective.outputExtent -join ',')) 'Native actual internal/output extent differs'
			Q-Fail ($image.deviceUuid -ceq $uuid -and $image.imageStage -ceq 'Composited' -and (Q-U $image.readbackSerial) -gt 0 -and [string]$image.presentationTarget -ceq [string]$v.presentationTarget) 'Completed selected-device normal presentation readback differs'
			$done=Q-One @($trace.rows|Where-Object {$_.kind -ceq 'water-completed' -and (Q-Same $_ $v @('frame','renderer','backend','view','sourceTarget','waterTarget','waterRevision','waterEpoch','waterTick')) -and [string]$_.frameSlot -ceq [string]$image.frameSlot}) 'No unique exact completed Water borrower'
			Q-Fail ((Q-U $done.useEpoch) -gt 0 -and (Q-U $done.observedEpoch) -ge (Q-U $done.useEpoch) -and (Q-U $done.samples) -eq (Q-U $v.samples) -and (Q-U $done.triangles) -eq (Q-U $v.waterTriangles)) 'Water completion/fence/geometry differs'
			if($kind -eq 2){$present=Q-One @($trace.rows|Where-Object {$_.kind -ceq 'runtime-present' -and (Q-Same $_ $image @('frame','renderer','backend','presentationTarget','frameSlot')) -and $_.result -eq 0}) 'No exact normal runtime present'}
			$bytes=Q-Art $lane ('Frames/'+$image.path);Q-Fail ((Q-U $bytes.bytes) -eq (Q-U $image.bytes) -and (Q-U $bytes.bytes) -eq (Q-U $image.width)*(Q-U $image.height)*4) 'Native readback bytes corrupt/truncated'
			$o=@{frame=[string]$v.frame;settingsRevision=[string]$v.settingsRevision;admission=$v;completion=$done;image=$image;artifact=$bytes;imageGrade='ObservedCompletedNormalWaterReadback';vrsGrade=$(if($a.effective.vrsEnabled){'Unverified'}else{'NotRequested'});motionGrade='Unverified';cameraBodyGrade='Unverified';missing=@()}
			if($a.receipt.state -ceq 'Applied' -and (Q-B $a.effective.vrsEnabled $true)){
				try{
					$f=Q-One @($trace.rows|Where-Object {$_.kind -ceq 'water-fine-rate-completed' -and (Q-Same $_ $v $keys) -and (Q-Same $_ $v @('sourceTarget','waterTarget','waterRevision','waterEpoch','waterTick','view'))}) 'No separate fine Water witness'
					$c=Q-One @($trace.rows|Where-Object {$_.kind -ceq 'water-opaque-coarse-completed' -and (Q-Same $_ $v $keys)}) 'No separate eligible opaque witness'
					Q-Fail ((Q-Same $f $managed @('runNonce','bootId','hostType')) -and $f.caseId -ceq $case.caseId -and $f.deviceUuid -ceq $uuid) 'Fine histogram belongs to another request/run/device'
					Q-Need (Q-B $f.actualFenceComplete $true) 'Fine histogram covering fence incomplete'
					Q-Fail ((Q-B $f.positiveFine $true) -and (Q-U $f.eligibleInvocations) -gt 0 -and (Q-U $f.coarseInvocations) -eq 0 -and (Q-U $f.invalidRateInvocations) -eq 0) 'Completed sensitive Water histogram is not positive fine-only'
					$scopeArt=Q-Art $lane 'water-fine-scope.json' $f.hostManifestSha256
					$histArt=Q-Art $lane ('Frames/'+$c.artifact);$h=Q-Read $lane $histArt.path
					Q-Fail ($c.status -ceq 'PositiveOpaqueCoarse' -and (Q-B $c.normalReadbackMatched $true) -and (Q-B $h.actualGpuSourceOwnerMatched $true) -and (Q-U $h.eligibleFragments) -gt 0 -and (Q-U $h.coarseFragments) -gt 0 -and (Q-U $h.invalidRateInvocations) -eq 0 -and $h.deviceUuid -ceq $uuid) 'Completed eligible witness has zero/invalid coarse execution'
					Q-Fail ((Q-Same $h $v $keys) -and [string]$h.rateImageGeneration -ceq [string]$f.opaqueRateGeneration -and [string]$h.rateInputFrame -ceq [string]$f.inputColorFrame -and [string]$h.viewLifetime -ceq [string]$f.nativeViewLifetime -and [string]$h.coveringFenceEpoch -ceq [string]$c.coveringFenceEpoch -and [string]$h.submissionSerial -ceq [string]$c.submissionSerial) 'GPU rate owner/submit/fence differs'
					# Water and normal readback have independent submission ledgers.
					# Join each to its own covering fence, never equate a readback
					# serial with the Water target useEpoch just because both increase.
					Q-Fail ((Q-Same $f $v @('frameSlot')) -and (Q-Same $f $image @('frameSlot')) -and (Q-Same $h $image @('frameSlot')) -and [string]$f.useEpoch -ceq [string]$done.useEpoch) 'Physical rate frame-slot/Water fence differs'
					Q-Fail ((Q-U $f.histogramRecordingId) -gt 0 -and (Q-U $f.useEpoch) -gt 0 -and [string]$h.coveringFenceEpoch -ceq [string]$image.coveringFenceEpoch -and [string]$h.submissionSerial -ceq [string]$image.readbackSerial) 'Physical rate normal readback fence/submit differs'
					Q-Fail ((Q-Same $h $managed @('runNonce','bootId','hostType')) -and $h.caseId -ceq $case.caseId -and [string]$h.requestId -ceq [string]$a.requestId -and [string]$f.requestId -ceq [string]$a.requestId -and [string]$v.acceptedManagedRequestId -ceq [string]$a.requestId -and [string]$image.acceptedManagedRequestId -ceq [string]$a.requestId) 'Physical rate request/normal output intent differs'
					Q-Fail ([string]$h.rasterTarget -ceq [string]$v.rasterTarget -and [string]$c.rasterTarget -ceq [string]$v.rasterTarget -and (Q-U $f.rasterSamples) -eq (Q-U $v.samples) -and (Q-U $h.rasterSamples) -eq (Q-U $v.samples) -and ($f.rasterExtent -join ',') -ceq (@($v.internalWidth,$v.internalHeight) -join ',') -and ($h.rasterExtent -join ',') -ceq ($f.rasterExtent -join ',')) 'Physical rate raster owner/sample/extent differs'
					Q-Fail ($f.cameraId -ceq $case.cameraObjectId -and $f.waterObjectId -ceq $case.waterObjectId -and $h.independentInputs.waterBody -ceq $case.waterObjectId -and (Q-Same $h.independentInputs $f @('runNonce','bootId','hostType','caseId','hostManifestSha256','cameraId'))) 'Independent rate camera/body mask differs'
					foreach($pair in @(@('waterPublicationRevision','waterRevision'),@('waterEpoch','waterEpoch'),@('waterTick','waterTick'))){Q-Fail ([string]$h.independentInputs[$pair[0]] -ceq [string]$v[$pair[1]]) 'Independent Water phase differs'}
					foreach($key in @('waterScene','waterObjectGeneration','waterComponentGeneration','waterAuthoredRevision')){Q-Need ((Q-U $h.independentInputs[$key]) -gt 0) 'Native Water body generation missing'}
					foreach($pair in @(@('cameraScene','cameraSceneGeneration'),@('cameraObjectGeneration','cameraObjectLifetime'),@('cameraComponentGeneration','cameraComponentGeneration'),@('cameraBindingGeneration','cameraBindingGeneration'))){Q-Fail ([string]$h.independentInputs[$pair[0]] -ceq [string]$f[$pair[1]]) 'Independent camera generation differs'}
					Q-Fail ([string]$f.projectGeneration -ceq [string]$a.effective.project -and [string]$f.playSessionGeneration -ceq [string]$a.effective.play -and (Q-B $v.opaqueRateAttachment $true)) 'Actual VRS attachment/managed lifetime differs'
					$o.vrsGrade='ObservedPositiveOpaqueCoarseAndFineWater';$o.cameraBodyGrade='ObservedExactProjectedCameraAndBodyOwner';$o.fine=$f;$o.coarseArtifact=$histArt;$o.fineScopeArtifact=$scopeArt
				}catch{if($_.Exception.Message.StartsWith('Failed|')){throw};$o.missing+=,$_.Exception.Message}
			}
			$observed+=,$o
		}catch{if($_.Exception.Message.StartsWith('Failed|')){$failed+=,$_.Exception.Message}else{$missing+=,$_.Exception.Message}}
	}
	return @{observations=$observed;missing=$missing;failed=$failed}
}
function Q-Matrix($case,$a,$m,$lane){
	$rel='matrix-native-'+$case.caseId+'.json';if(!(Test-Path (Join-Path $lane $rel))){return $null};$n=Q-Read $lane $rel
	Q-Need ($n.schemaVersion -eq 1 -and $n.fixtureId -ceq 'game-view-graphics-native-v1' -and (Q-Same $n $m @('runNonce','bootId','hostType')) -and $n.caseId -ceq $case.caseId -and [string]$n.requestId -ceq [string]$a.requestId) 'Exact matrix request/host/boot identity absent'
	$manifest=Q-Art $lane 'host-manifest.json' $n.hostManifestSha256;$o=$n.owner;$s=$n.submission;$e=$n.execution;$c=$n.configuration
	Q-Need ((Q-B $n.normalOutput $true) -and (Q-B $s.accepted $true) -and (Q-B $s.completed $true)) 'No completed normal output submission'
	Q-Fail ((Q-U $s.serial) -gt 0 -and (Q-U $s.completionSerial) -ge (Q-U $s.serial) -and (Q-U $s.commandSerial) -gt 0) 'Invalid exact native submit/completion ownership'
	Q-Fail ([string]$o.renderer -ceq [string]$a.effective.renderer -and [string]$o.backend -ceq [string]$a.effective.backend -and [string]$o.canonicalGameRevision -ceq [string]$a.effective.revision -and (Q-U $o.frameId) -ge (Q-U $a.effective.frameId) -and $o.cameraId -ceq $case.cameraObjectId -and (Q-U $o.viewLifetime) -gt 0 -and (Q-U $o.outputKind) -eq $(if($case.host -ceq 'EditorGameView'){0}else{2})) 'Native owner/camera/view differs from effective request'
	Q-Need ((Q-B $n.validation.requested $true) -and (Q-B $n.validation.enabled $true) -and $null -ne $n.validation.errorCount) 'Native validation not observed';Q-Fail ((Q-U $n.validation.errorCount) -eq 0) 'Native Vulkan validation error'
	foreach($k in @('aaMode','upscalingMode')){Q-Fail ((Q-U $c[$k]) -eq (Q-U $a.effective[$k])) 'Native config mode differs'};foreach($k in @('vrsEnabled','sharpness')){Q-Fail (Q-V $c[$k] $a.effective[$k]) 'Native config value differs'};foreach($k in @('internalExtent','outputExtent')){Q-Fail (($c[$k] -join ',') -ceq ($a.effective[$k] -join ',')) 'Native config extent differs'}
	$cap=Q-Read $lane $n.capability.recordPath;$null=Q-Art $lane $n.capability.recordPath $n.capability.recordSha256
	Q-Need ($cap.schemaVersion -eq 1 -and $cap.fixtureId -ceq 'game-view-graphics-capabilities-v1' -and (Q-Same $cap $m @('runNonce','bootId','hostType')) -and [string]$cap.renderer -ceq [string]$o.renderer -and [string]$cap.backend -ceq [string]$o.backend) 'Capability record not exact baseline lifetime'
	$capRow=Q-One @($cap.cases|Where-Object caseId -CEQ $case.caseId) 'No unique native capability tuple'
	Q-Need ((Q-B $capRow.known $true) -and (Q-B $n.capability.known $true) -and $capRow.supported -is [bool] -and $n.capability.supported -is [bool]) 'Native support unknown'
	Q-Fail ($capRow.supported -eq $n.capability.supported -and $capRow.reason -ceq $n.capability.reason) 'Capability copy differs from frozen record'
	if($a.receipt.state -ceq 'Rejected'){Q-Fail (!$capRow.supported -and ![string]::IsNullOrWhiteSpace($capRow.reason)) 'Unsupported receipt lacks exact unsupported native qualification'}else{Q-Fail ($capRow.supported) 'Applied tuple contradicts captured native unsupported result'}
	foreach($k in @('aaMode','upscalingMode','vrsEnabled')){Q-Fail (Q-V $capRow[$k] $case.requested[$k]) 'Capability row is another tuple'}
	$captures=@($n.captures|Where-Object {$_.stage -cin @('processed','composited','legacy')});$capture=Q-One $captures 'No unique completed normal output image'
	Q-Fail ((Q-B $capture.backendReadback $true) -and (Q-B $capture.deterministicFallback $false) -and (Q-B $capture.completed $true) -and [string]$capture.frameId -ceq [string]$o.frameId -and [string]$capture.settingsRevision -ceq [string]$o.settingsRevision -and [string]$capture.targetGeneration -ceq [string]$o.displayTargetGeneration -and [string]$capture.processingTargetGeneration -ceq [string]$o.processingTargetGeneration -and ($capture.extent -join ',') -ceq ($c.outputExtent -join ',')) 'Image is stale, dedicated or differently owned'
	$null=Q-Art $lane $capture.path $capture.sha256;$null=Q-Art $lane $capture.nativePath $capture.nativeSha256
	if($case.host -ceq 'EditorGameView'){$d=$n.display;Q-Need ($null -ne $d) 'No exact GameView UI sampling';Q-Fail ([string]$d.sampledGeneration -ceq [string]$o.displayTargetGeneration -and (Q-U $d.contentSerial) -gt 0 -and (Q-U $d.submitSerial) -gt 0 -and (Q-U $d.completionSerial) -ge (Q-U $d.submitSerial)) 'GameView display owner/completion differs'}
	return @{native=$n;capture=$capture;capability=$capRow;artifact=(Q-Art $lane $rel);submissionGrade='ObservedCompletedNormalCameraSubmission';validationGrade='ObservedEnabledZeroErrors';displayGrade=$(if($case.host -ceq 'EditorGameView'){'ObservedCompletedGameViewSample'}else{'NotApplicable'})}
}
function Q-Extra($observation,$rows,$lane){
	$v=$observation.admission;$done=$observation.completion;$image=$observation.image;$extra=@{physicalIdentity4='NotApplicable';physicalColorDepth4='NotApplicable';motion='NotRequested';missing=@()}
	if((Q-U $v.samples) -eq 4){
		$extra.physicalIdentity4='Unverified';$extra.physicalColorDepth4='Unverified'
		$edges=@($rows|Where-Object {$_.kind -ceq 'water-samples-completed' -and (Q-Same $_ $v @('frame','renderer','backend','view','sourceTarget','waterTarget','waterRevision','waterEpoch','waterTick')) -and [string]$_.useEpoch -ceq [string]$done.useEpoch})
		if($edges.Count -eq 1){
			$edge=$edges[0];Q-Need (Q-B $edge.standardSampleLocations $true) 'Actual standard sample positions absent'
			$mixed=0;$optical=@()
			foreach($pixel in $edge.pixels){
				Q-Fail ($pixel.physicalSamples.Count -eq 4 -and $pixel.resolved.Count -eq 4 -and ($pixel.resolved -join ',') -ceq ($pixel.physicalSamples[0] -join ',')) 'Identity resolve differs from ordered sample0'
				$water=@($pixel.physicalSamples|Where-Object {(Q-U $_[1]) -ge 2147483648 -and (Q-U $_[3]) -eq 1463899218})
				$opaque=@($pixel.physicalSamples|Where-Object {(Q-U $_[1]) -gt 0 -and (Q-U $_[1]) -lt 2147483648})
				if($water.Count -and $opaque.Count){$mixed++}
				# Legacy identity-only rows cannot certify color/depth. Reuse the
				# existing format-aware numeric kernel only with the new payload.
				if($pixel.Contains('witnessHeader') -and $pixel.Contains('physicalColor') -and $pixel.Contains('physicalDepth') -and $pixel.Contains('resolvedColor') -and $pixel.Contains('resolvedDepth') -and $edge.Contains('colorFormat') -and $edge.Contains('depthFormat')){
					try {
						if(!$script:QMsaa){$script:QMsaa=Import-Module (Join-Path $PSScriptRoot 'WaterPickingSupport.psm1') -PassThru}
						$resolve=& $script:QMsaa {param($p,$c,$d) Measure-WaterMsaaResolve $p $c $d} $pixel $edge.colorFormat $edge.depthFormat
						if($water.Count -and $opaque.Count -and $resolve.colorHasContrast -and $resolve.depthHasContrast){$optical+=,@{pixel=$pixel;resolve=$resolve}}
					}catch{if($_.Exception.Message.StartsWith('Missing native')){$extra.missing+=,$_.Exception.Message}else{throw ('Failed|Physical four-sample resolve: '+$_.Exception.Message)}}
				}
			}
			if($mixed -gt 0){$extra.physicalIdentity4='ObservedMixedWaterOpaqueSampleZeroIdentity'}
			if($optical.Count -gt 0){$extra.physicalColorDepth4='ObservedMixedWaterOpaqueColorDepthResolve';$extra.physicalSamples=$edge;$extra.resolveComparisons=$optical}
		}
		if($extra.physicalColorDepth4 -ceq 'Unverified'){$extra.missing+='Exact same-owner mixed Water/opaque physical color/depth resolve proof unavailable'}
	}
	if((Q-U $v.temporalResolveCount) -eq 1){
		$extra.motion='Unverified';$motion=@($rows|Where-Object {$_.kind -ceq 'water-motion-completed' -and (Q-Same $_ $image @('frame','renderer','backend','publicationIndex','settingsRevision','readbackSerial','frameSlot'))})
		if($motion.Count -eq 1 -and $observation.Contains('fine') -and (Q-U $done.previousWaterFrame) -gt 0 -and (Q-U $done.previousWaterFrame) -lt (Q-U $v.frame)){
			$m=$motion[0];if((Q-U $v.samples) -eq 4){Q-Fail (Q-B $m.sampleZero $true) 'Four-sample motion is not sample0'};Q-Fail ([string]$m.rasterTarget -ceq [string]$v.rasterTarget -and (@($m.width,$m.height) -join ',') -ceq (@($v.internalWidth,$v.internalHeight) -join ',')) 'Motion raster target/extent differs'
			$art=Q-Art $lane ('Frames/'+$m.path);Q-Fail ((Q-U $art.bytes) -eq (Q-U $m.width)*(Q-U $m.height)*16) 'Motion payload byte count corrupt';$data=[IO.File]::ReadAllBytes((Join-Path $lane $art.path));$eligible=0;$valid=0
			for($wi=0;$wi -lt $observation.fine.maskWords.Count;$wi++){[ulong]$bits=Q-U $observation.fine.maskWords[$wi];for($bit=0;$bit -lt 32;$bit++){$index=$wi*32+$bit;if($index -ge $m.width*$m.height -or !($bits -band (1L -shl $bit))){continue};$eligible++;$offset=$index*16;$x=[BitConverter]::ToSingle($data,$offset);$y=[BitConverter]::ToSingle($data,$offset+4);$z=[BitConverter]::ToSingle($data,$offset+8);$w=[BitConverter]::ToSingle($data,$offset+12);if([single]::IsFinite($x) -and [single]::IsFinite($y) -and [single]::IsFinite($z) -and [single]::IsFinite($w) -and $z -ge 0 -and $z -le 1 -and $w -ge .99){$valid++}}}
			if($eligible -gt 0 -and $valid -eq $eligible){$extra.motion='ObservedValidAcceptedPreviousWaterMotion';$extra.motionArtifact=$art;$extra.previousWaterFrame=[string]$done.previousWaterFrame}else{$extra.missing+='Decoded motion is not valid over every predeclared eligible Water pixel'}
		}
	}
	return $extra
}
function Get-WaterQualification {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$FixtureRoot,[Parameter(Mandatory)][string]$RunRoot,[Parameter(Mandatory)][string]$RunNonce,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,[Parameter(Mandatory)][string]$ProbeFilesModule)
	Q-Init $ProbeFilesModule
	# Reuse the batch runner's registered original-source inventory. A grader
	# must not quietly redefine the requested 48 rows after native collection.
	$inventory=Q-Art $FixtureRoot 'source-files.json' 'b70f551e7e4dfeeb787ce16106fbe9c3e98f15781a81950a43eebc0326c43bf1'
	foreach($pin in (Q-Read $FixtureRoot 'source-files.json').files){$actual=Q-Art $FixtureRoot $pin.path $pin.sha256;Q-Fail ([string]$actual.bytes -ceq [string]$pin.bytes) ('Source inventory size differs '+$pin.path)}
	$definition=Q-Read $FixtureRoot 'camera-matrix.json';Q-Need ($definition.schemaVersion -eq 1 -and $definition.fixtureId -ceq 'water-graphics-camera-matrix-v1' -and $definition.rows.Count -eq 48) 'Original 48-row Water matrix required'
	$seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal);$cache=@{};$result=@{schemaVersion=1;fixtureId='water-native-qualification-v1';grade='Unverified';runNonce=$RunNonce;adapterUuid=$AdapterUuid;definition=(Q-Art $FixtureRoot 'camera-matrix.json');rows=@();scope='Completed configuration/image/Water observations; whole replay/manual quality remains separate'}
	foreach($case in $definition.rows){
		Q-Need ($case.host -cin @('EditorGameView','ExportedRuntime') -and $case.caseId -cmatch '^[a-z0-9-]+$' -and $seen.Add($case.host+'/'+$case.caseId)) 'Unsafe/duplicate requested row'
		$row=@{host=$case.host;caseId=$case.caseId;requested=$case.requested;grade='Unverified';managed='Unverified';validation='Unverified';native='Unverified';image='Unverified';display='Unverified';cameraBody='Unverified';physical4x=$(if($case.sampleCount -eq 4){'Unverified'}else{'NotApplicable'});temporal=$(if($case.motionRequired){'Unverified'}else{'NotRequested'});vrs=$(if($case.requested.vrsEnabled){'Unverified'}else{'NotRequested'});observations=@();missing=@()}
		try{
			$lane=Join-Path $RunRoot $case.host;$paths=@('water-combined-observation.json','matrix-observation.json')|Where-Object {Test-Path (Join-Path $lane $_)};$path=Q-One @($paths) 'No unique actual managed checkpoint';$m=Q-Read $lane $path
			Q-Need ($m.schemaVersion -eq 1 -and $m.fixtureId -cin @('water-combined-route-v1','game-view-graphics-matrix-v1') -and $m.runNonce -ceq $RunNonce -and $m.hostType -ceq $case.host -and $m.bootId -cmatch '^[0-9a-f]{32}$') 'Managed run/boot/host does not match'
			$a=Q-One @($m.attempts|Where-Object caseId -CEQ $case.caseId) 'No unique actual attempt for requested row';$row.managed=Q-Managed $case $a;$row.requestId=[string]$a.requestId;$row.receipt=$a.receipt;$row.effective=$a.effective
			if(!$cache.Contains($lane)){$cache[$lane]=Q-Trace $lane};$trace=$cache[$lane];$row.nativeLog=$trace.log;Q-Fail ($trace.validationErrors -eq 0) 'Vulkan validation error retained in host logs'
			$device=Q-One @($trace.rows|Where-Object kind -CEQ 'adapter-selected') 'Actual device/validation selection receipt missing';Q-Fail ($device.deviceUuid -ceq $AdapterUuid) 'Actual physical device differs';Q-Need (Q-B $device.validationEnabled $true) 'Actual Vulkan validation not enabled';$row.validation='ObservedEnabledZeroErrors'
			$retainedMatrix=$null;if($a.receipt.state -ceq 'Rejected'){$retainedMatrix=Q-Matrix $case $a $m $lane;Q-Need ($null -ne $retainedMatrix) 'Unsupported request lacks exact native retained output'}
			$raw=Q-Raw $case $a $m $trace $lane $AdapterUuid $(if($retainedMatrix){$retainedMatrix.native.owner}else{$null});Q-Fail ($raw.failed.Count -eq 0) ($raw.failed -join '; ');$row.observations=$raw.observations;$row.missing+=$raw.missing
			if($row.observations.Count){$row.native='ObservedCompletedWaterBorrower';$row.image='ObservedCompletedNormalWaterReadback';$eligible=@($row.observations|Where-Object vrsGrade -CEQ 'ObservedPositiveOpaqueCoarseAndFineWater');if($eligible.Count){$row.vrs='ObservedPositiveOpaqueCoarseAndFineWater';$row.cameraBody='ObservedExactProjectedCameraAndBodyOwner'};foreach($o in $row.observations){$o.extra=Q-Extra $o $trace.rows $lane;if($o.extra.motion -ceq 'ObservedValidAcceptedPreviousWaterMotion'){$row.temporal=$o.extra.motion}}}
			$matrix=if($retainedMatrix){$retainedMatrix}else{Q-Matrix $case $a $m $lane};Q-Need ($null -ne $matrix) 'Full native request/capability/camera/display groups unavailable';$row.matrix=$matrix
			$matched=@($row.observations|Where-Object {[string]$_.frame -ceq [string]$matrix.native.owner.frameId -and [string]$_.admission.rasterTarget -ceq [string]$matrix.native.owner.rasterTargetGeneration});Q-Need ($matched.Count -eq 1) 'Matrix and Water output do not share exact completed frame';$row.display=$matrix.displayGrade
			# Final row grades belong to the same exact matrix/Water frame, not
			# an unrelated successful observation later in the closed host log.
			if($a.receipt.state -ceq 'Applied' -and (Q-B $a.effective.vrsEnabled $true)){
				$row.vrs=$matched[0].vrsGrade;$row.cameraBody=$matched[0].cameraBodyGrade
			}
			if($case.motionRequired){$row.temporal=$matched[0].extra.motion}
			if($case.sampleCount -eq 4 -and $matched[0].extra.physicalColorDepth4 -ceq 'ObservedMixedWaterOpaqueColorDepthResolve'){$row.physical4x=$matched[0].extra.physicalColorDepth4}
			if($a.receipt.state -ceq 'Rejected'){$row.grade='Unsupported';$row.capabilityReason=$matrix.capability.reason;$row.missing+='Moving-wave continuity and retained-output quality need separate replay proof'}else{
				$e=$matrix.native.execution;Q-Fail ((Q-U $e.meshTaskDrawCount) -gt 0 -and (Q-U $e.indexedDrawCount) -eq 0 -and (Q-U $e.coverageSamples) -eq (Q-U $case.sampleCount) -and (Q-U $e.temporalResolveCount) -eq (Q-U $case.temporalResolveCount) -and (Q-U $e.spatialFilterCount) -eq (Q-U $case.spatialFilterCount)) 'Accepted native geometry/sample/pass route differs'
				if($case.sampleCount -eq 4){Q-Need ($e.colorResolveMode -ceq 'Hardware' -and $e.depthResolveMode -ceq 'SampleZero' -and $e.identityResolveMode -ceq 'SampleZero') 'Four-sample resolve modes missing';$row.resolveModes='ObservedNativeResolveModes'}
				Q-Need ($row.cameraBody -ceq 'ObservedExactProjectedCameraAndBodyOwner') 'Exact retained Water/camera/body owner proof missing'
				if($case.motionRequired){Q-Need ($row.temporal -ceq 'ObservedValidAcceptedPreviousWaterMotion') 'Accepted previous Water motion/validity pixels missing'}
				if($case.requested.vrsEnabled){Q-Need ($row.vrs -ceq 'ObservedPositiveOpaqueCoarseAndFineWater') 'Positive eligible coarse plus separate fine Water missing'}
				Q-Need ($case.sampleCount -ne 4 -or $row.physical4x -ceq 'ObservedMixedWaterOpaqueColorDepthResolve') 'Exact mixed physical four-sample color/depth resolve proof unavailable';$row.grade='ObservedQualifiedNativeFrame'
			}
		}catch{if($_.Exception.Message.StartsWith('Failed|')){$row.grade='Failed'};$row.missing+=,$_.Exception.Message}
		$result.rows+=,$row
	}
	$result.counts=@{};foreach($group in $result.rows|Group-Object grade){$result.counts[$group.Name]=$group.Count};if(@($result.rows|Where-Object grade -CEQ 'Failed').Count){$result.grade='Failed'};return $result
}

# Live coordination only. The final grader rereads the immutable closed log;
# this handoff never claims quality, display timing, or capability support.
# Optional physical edge observation is a completion handshake only. Numerical
# color/depth resolve and optical quality remain the final independent grader's
# responsibility; a GPU-written payload header does not prove either optical
# contrast or per-pixel Water ownership (Game may omit the identity attachment).
function Q-EdgeCheckpoint($sample,$rows) {
	$v=$sample.admission;$done=$sample.completion
	Q-Need ((Q-U $v.samples) -eq 4) 'Physical sample handoff requires an actual ordinary four-sample view'
	$edge=Q-One @($rows|Where-Object {$_.kind -ceq 'water-samples-completed' -and (Q-Same $_ $v @('frame','renderer','backend','view','sourceTarget','waterTarget','waterRevision','waterEpoch','waterTick')) -and [string]$_.useEpoch -ceq [string]$done.useEpoch}) 'No unique same-frame completed physical sample witness'
	Q-Need ((Q-B $edge.standardSampleLocations $true) -and (Q-U $edge.colorFormat) -gt 0 -and (Q-U $edge.depthFormat) -gt 0 -and $edge.pixels.Count -gt 0 -and $edge.pixels.Count -le 8) 'Physical sample locations/formats/payload absent'
	foreach($pixel in $edge.pixels){
		Q-Fail ($pixel.pixel.Count -eq 2 -and (Q-U $pixel.pixel[0]) -lt (Q-U $v.internalWidth) -and (Q-U $pixel.pixel[1]) -lt (Q-U $v.internalHeight)) 'Physical sample pixel outside actual raster'
		Q-Fail ($pixel.witnessHeader.Count -eq 4 -and ($pixel.witnessHeader -join ',') -ceq (@($pixel.pixel[0],$pixel.pixel[1],4,1463898932) -join ',')) 'Physical sample exact GPU-written header differs'
		Q-Fail ($pixel.physicalSamples.Count -eq 4 -and $pixel.resolved.Count -eq 4 -and $pixel.physicalColor.Count -eq 4 -and $pixel.physicalDepth.Count -eq 4 -and $pixel.resolvedColor.Count -eq 4) 'Physical sample payload shape differs'
		foreach($identity in $pixel.physicalSamples){Q-Fail ($identity.Count -eq 4) 'Physical identity sample shape differs';foreach($word in $identity){$null=Q-U $word}}
		foreach($color in $pixel.physicalColor){Q-Fail ($color.Count -eq 4) 'Physical color sample shape differs';foreach($value in $color){Q-Fail ($value -isnot [string] -and $null -ne $value -and [double]::IsFinite([double]$value)) 'Nonfinite physical color'}}
		foreach($value in $pixel.resolvedColor){Q-Fail ($value -isnot [string] -and $null -ne $value -and [double]::IsFinite([double]$value)) 'Nonfinite resolved color'}
		foreach($value in @($pixel.physicalDepth)+@($pixel.resolvedDepth)){Q-Fail ($value -isnot [string] -and $null -ne $value -and [double]::IsFinite([double]$value) -and [double]$value -ge 0 -and [double]$value -le 1) 'Nonfinite or non-normalized physical depth'}
	}
	return $edge
}
function Get-WaterCompletedGraphicsCheckpoint {
	[CmdletBinding()]
	param([string]$LaneRoot, $Case, $Checkpoint, [string]$AdapterUuid, [string]$ProbeFilesModule, [switch]$RequireEdgeSamples)
	if ($Checkpoint.phase -cne 'NativeEvidence' -or !$Checkpoint.receipt -or $Checkpoint.receipt.state -cnotin @('Applied','Rejected')) { return }
	try {
		Q-Init $ProbeFilesModule
		Q-Need ($Checkpoint.schemaVersion -eq 1 -and $Checkpoint.fixtureId -cin @('water-combined-route-v1','game-view-graphics-matrix-v1') -and $Checkpoint.hostType -ceq $Case.host -and $Checkpoint.caseId -ceq $Case.caseId -and $Checkpoint.runNonce -cmatch '^[0-9a-f]{32}$' -and $Checkpoint.bootId -cmatch '^[0-9a-f]{32}$') 'Checkpoint belongs to another case/host/boot'
		$requested=Q-One @($Checkpoint.cases|Where-Object caseId -CEQ $Case.caseId) 'No unique actual requested checkpoint tuple'
		Q-Tuple $requested $Case.requested
		$attempt=@{caseId=$Case.caseId;requestId=$Checkpoint.requestId;receipt=$Checkpoint.receipt;effective=$Checkpoint.effective;before=$Checkpoint.before}
		foreach($key in @('aaMode','upscalingMode','internalScale','sharpness','vrsEnabled')){$attempt[$key]=$requested[$key]}
		$managedGrade=Q-Managed $Case $attempt
		$log = Join-Path $LaneRoot 'stderr.log'
		$rows = @(Get-Content -LiteralPath $log -Tail 1200 | ForEach-Object {
			if ($_.StartsWith('WATER_NATIVE {')) {
				try { $_.Substring(13) | ConvertFrom-Json -AsHashtable -Depth 100 } catch [System.ArgumentException] {}
			}
		})
		$rejected=$Checkpoint.receipt.state -ceq 'Rejected'
		$physicalVrs=!$rejected -and (Q-B $attempt.effective.vrsEnabled $true)
		# Every applied VRS-On row waits for its own physical histograms and
		# native normal output. A case-name suffix is never support authority.
		$matrix=$null
		if($rejected -or ($physicalVrs -and (Test-Path -LiteralPath (Join-Path $LaneRoot ('matrix-native-'+$Case.caseId+'.json'))))){
			# Ordinary Water batches do not enable the separate generic matrix
			# producer. Enforce that independent artifact when it exists; its
			# absence cannot replace the actual Water readback/coarse/fine trio.
			$matrix=Q-Matrix $Case $attempt $Checkpoint $LaneRoot
			Q-Need ($null -ne $matrix) 'Exact native capability and normal retained output unavailable'
		}
		$raw = Q-Raw $Case $attempt $Checkpoint @{rows=$rows} $LaneRoot $AdapterUuid $(if($rejected){$matrix.native.owner}else{$null})
		if ($raw.failed.Count -or !$raw.observations.Count) { return }
		$samples=@($raw.observations|Where-Object {
			(!$physicalVrs -or $_.vrsGrade -ceq 'ObservedPositiveOpaqueCoarseAndFineWater') -and
			($null -eq $matrix -or ([string]$_.frame -ceq [string]$matrix.native.owner.frameId -and [string]$_.admission.rasterTarget -ceq [string]$matrix.native.owner.rasterTargetGeneration))
		})
		if(!$samples.Count){return}
		$sample=$samples[0];$edge=$null
		if($RequireEdgeSamples -and !$rejected){$edge=Q-EdgeCheckpoint $sample $rows}
		$result=@{
			schemaVersion=1; fixtureId='water-combined-native-v1'; runNonce=$Checkpoint.runNonce
			bootId=$Checkpoint.bootId; hostType=$Checkpoint.hostType; caseId=$Case.caseId; requestId=$Checkpoint.requestId
			scope=$(if($rejected){'ObservedUnsupportedRetainedNormalWaterReadback'}else{'ObservedCompletedWaterReadback'})
			managedGrade=$managedGrade; admission=$sample.admission; completion=$sample.completion
			image=$sample.image; artifact=$sample.artifact
		}
		if($matrix){$result.matrixArtifact=$matrix.artifact;$result.capability=$matrix.capability}
		if($physicalVrs){$result.physicalVrs=@{scope='ObservedCompletedSameFrameOpaqueCoarseAndFineWater';fine=$sample.fine;coarseArtifact=$sample.coarseArtifact;scopeArtifact=$sample.fineScopeArtifact}}
		if($edge){$result.edgeSamples=@{scope='ObservedCompletedFourSamplePayloadOnly';observation=$edge}}
		return $result
	} catch [System.IO.IOException] { return }
	catch {if($_.Exception.Message -cmatch '^(Missing|Failed)\|'){return};throw}
}

Export-ModuleMember -Function Get-WaterQualification, Get-WaterCompletedGraphicsCheckpoint
