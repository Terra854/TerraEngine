#requires -Version 7.4
# Offline native HDR evidence. A same-command pair is a reference observation,
# never a substitute for a positive vacated region or independently settled ROI.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function HB-Need($condition,$reason){if(!$condition){throw $reason}}
function HB-Json($v){if($v -is [Collections.IDictionary]){$o=[ordered]@{};foreach($k in @($v.Keys|Sort-Object -CaseSensitive)){$o[$k]=HB-Json $v[$k]};return $o};if($v -is [Collections.IEnumerable] -and $v -isnot [string]){$a=@();foreach($x in $v){$a+=,(HB-Json $x)};return ,$a};return $v}
function HB-Key($v){ConvertTo-Json -InputObject (HB-Json $v) -Compress -Depth 90}
function HB-FixedKey($f){HB-Key @($f.proof.cameraLocal,$f.proof.referenceCell,$f.proof.referenceOffsetMetres,$f.proof.viewMatrixColumnMajor,$f.proof.projectionMatrixColumnMajor,$f.proof.samples,$f.proof.aaMode,$f.proof.upscalingMode,$f.proof.internalExtent,$f.proof.outputExtent,$f.authoredInputKey)}
function HB-LifetimeKey($f){HB-Key @('project','play','renderer','backend','scene','cameraId','objectGeneration','componentGeneration','bindingGeneration','viewLifetime','referenceViewId','settingsRevision','waterEpoch'|ForEach-Object {$f.scope[$_]})}
function HB-Luma($frame,[int[]]$indices,[string]$which,$files){
	$artifact=$frame[$which];$current=& $files {param($r,$p) Get-WaterProbeArtifact $r $p} $frame.root $artifact.path
	HB-Need ($current -and $current.sha256 -ceq $artifact.sha256) 'HDR path/hash changed before byte read'
	$bytes=[IO.File]::ReadAllBytes((Join-Path $frame.root $artifact.path))
	HB-Need ($artifact.sha256 -ceq [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)).ToLowerInvariant()) 'HDR bytes changed after receipt analysis'
	$half=$frame.boundary.format -eq 97;$stride=if($half){8}else{16};$out=[double[]]::new($indices.Count)
	for($i=0;$i -lt $indices.Count;$i++){
		HB-Need ($indices[$i] -ge 0 -and $indices[$i] -lt $frame.boundary.width*$frame.boundary.height) 'HDR ROI index outside native extent'
		$rgb=[double[]]::new(3);for($channel=0;$channel -lt 3;$channel++){$offset=$indices[$i]*$stride+$channel*($stride/4);$v=if($half){[double][BitConverter]::UInt16BitsToHalf([BitConverter]::ToUInt16($bytes,$offset))}else{[double][BitConverter]::ToSingle($bytes,$offset)};HB-Need ([double]::IsFinite($v)) 'Nonfinite actual HDR pixel';$rgb[$channel]=$v};$out[$i]=.2126*$rgb[0]+.7152*$rgb[1]+.0722*$rgb[2]
	};return ,$out
}
function Get-WaterTemporalBoundaryEvidence {
	[CmdletBinding()]param([Parameter(Mandatory)]$Lane,[Parameter(Mandatory)][string]$ProbeFilesModule)
	$files=Import-Module $ProbeFilesModule -PassThru;$root=$Lane.root
	$r=@{schemaVersion=1;fixtureId='water-temporal-boundary-evidence-v1';grade='Unverified';frames=@();rejected=@();positiveVacatedEvents=0;missing=@();root=$root;eventKind=$Lane.eventKind;sourceId=$Lane.sourceId}
	if(($Lane.Contains('grade') -and $Lane.grade -ceq 'Failed') -or ($Lane.Contains('validationErrors') -and $Lane.validationErrors -gt 0)){$r.grade='Failed';$r.missing+='Actual lane validation/owner failure forbids HDR acceptance';return $r}
	foreach($line in [IO.File]::ReadLines((Join-Path $root 'stderr.log'))){
		if(!$line.StartsWith('WATER_NATIVE {',[StringComparison]::Ordinal) -or !$line.Contains('water-temporal-boundary-pair-completed')){continue}
		$b=ConvertFrom-Json $line.Substring(13) -AsHashtable -Depth 90
		try{
			HB-Need ($b.schemaVersion -eq 1 -and $b.proofScope -ceq 'SameCommandTemporalBoundaryHDR' -and [uint64]$b.coveringFenceEpoch -gt 0 -and [uint64]$b.submissionSerial -gt 0) 'Missing actual same-command HDR completion'
			# HDR and color fence counters have different owners. Do not equate
			# their numeric values: require one unique consumed native view instead.
			$matches=@($Lane.frames|Where-Object {[string]$_.color.frame -ceq [string]$b.frame -and [string]$_.color.publicationIndex -ceq [string]$b.publicationIndex -and [string]$_.admission.waterTarget -ceq [string]$b.waterTarget -and [string]$_.scope.waterRevision -ceq [string]$b.waterRevision -and [string]$_.scope.waterEpoch -ceq [string]$b.waterEpoch -and [string]$_.scope.waterTick -ceq [string]$b.waterTick})
			HB-Need ($matches.Count -eq 1) 'No unique independently qualified color/native view for HDR pair';$f=$matches[0]
			HB-Need ($f.color.frameSlot -eq $b.frameSlot -and [string]$f.proof.temporalRecordingId -ceq [string]$b.temporalRecording -and [string]$f.proof.temporalPreviousFrameId -ceq [string]$b.normalPreviousFrame -and $f.proof.temporalJitterPhase -eq $b.jitterPhase -and $f.color.width -eq $b.width -and $f.color.height -eq $b.height -and $b.format -in @(97,109)) 'HDR actual recording/predecessor/jitter/extent differs'
			$normal=& $files {param($r,$p) Get-WaterProbeArtifact $r $p} $root $b.normalPath;$current=& $files {param($r,$p) Get-WaterProbeArtifact $r $p} $root $b.currentOnlyPath
			$stride=if($b.format -eq 97){8}else{16};$expected=[long]$b.width*$b.height*$stride
			HB-Need ($normal -and $current -and [long]$normal.bytes -eq $expected -and [long]$current.bytes -eq $expected -and [long]$b.normalBytes -eq $expected -and [long]$b.currentOnlyBytes -eq $expected) 'Actual native HDR byte sizes/path differ'
			$regions=@($Lane.eventFrames|Where-Object {[string]$_.color.frame -ceq [string]$b.frame})
			$row=@{grade='ObservedSameCommandHDRArtifactPair';boundary=$b;nativeFrame=$f;root=$root;normal=$normal;currentOnly=$current;normalAcceptedHistory=([uint64]$b.normalPreviousFrame -gt 0);perPixelHistoryValidity='RequiresActualLocalCoverage';byteIdentical=($normal.sha256 -ceq $current.sha256);regions=$regions;vacated=@();settledVisualComparability='Unverified'}
			foreach($event in $regions){
				HB-Need (($event.region.receipt.currentJitterUV -join ',') -ceq ($b.currentJitterUV -join ',')) 'Event mask and HDR pair raster jitter differs'
				if(!$event.region.vacated.Count){continue};$r.positiveVacatedEvents++
				$indices=[int[]]$event.region.vacated;$a=HB-Luma $row $indices normal $files;$c=HB-Luma $row $indices currentOnly $files;$max=0.0;$min=[double]::PositiveInfinity
				for($i=0;$i -lt $indices.Count;$i++){$max=[Math]::Max($max,[Math]::Abs($a[$i]-$c[$i]));$min=[Math]::Min($min,$c[$i])}
				$row.vacated+=,@{eventKey=$event.region.eventKey;pixels=$indices.Count;minimumCurrentOnlyLuminance=$min;maximumSameCommandLuminanceDifference=$max;recovery='Unverified';reason='Same-command input reference is not an independently settled baseline'}
			}
			$r.frames+=,$row
		}catch{$r.rejected+=,@{frame=$b.frame;reason=$_.Exception.Message}}
	}
	$r.missing+='No optical acceptance from identical pairs or zero vacated mask. HDR is not composited/displayed RGBA8.'
	return $r
}
function Measure-WaterTemporalBoundaryRecovery {
	[CmdletBinding()]param([Parameter(Mandatory)]$Evidence,[Parameter(Mandatory)][uint64]$SettledMinimumWaterTick,[Parameter(Mandatory)][string]$ProbeFilesModule,[ValidateSet(1,3)][int]$SettledReplicatesPerPhase=1)
	$files=Import-Module $ProbeFilesModule -PassThru;$r=@{schemaVersion=1;fixtureId='water-temporal-boundary-recovery-v1';grade='Unverified';anchors=0;sequences=@();missing=@()}
	if($Evidence.Contains('grade') -and $Evidence.grade -ceq 'Failed'){$r.grade='Failed';$r.missing+='Failed native boundary lane';return $r}
	foreach($anchor in $Evidence.frames){foreach($event in $anchor.regions){
		if(!$event.region.vacated.Count -or [uint64]$anchor.boundary.waterTick -ge $SettledMinimumWaterTick){continue};$r.anchors++
		try{
			$frames=@($anchor);for($i=1;$i -lt 3;$i++){$next=@($Evidence.frames|Where-Object {[string]$_.boundary.normalPreviousFrame -ceq [string]$frames[$i-1].boundary.frame});HB-Need ($next.Count -eq 1) 'Three consecutive accepted same-command HDR pairs missing';$frames+=,$next[0]}
			$indices=[int[]]$event.region.vacated;$key=HB-Key $event.region.eventKey;$quiet=@();$used=[Collections.Generic.HashSet[string]]::new();$measure=@();$lateLuma=@();$restGroups=@();$phaseVariation=0.0;$firstRecovered=$null
			foreach($frame in $frames){
				HB-Need ($frame.Contains('normalAcceptedHistory') -and $frame.normalAcceptedHistory) 'Normal HDR path lacks actual accepted previous history'
				HB-Need ((HB-LifetimeKey $frame.nativeFrame) -ceq (HB-LifetimeKey $anchor.nativeFrame)) 'Accepted HDR history changed physical view/lifetime/settings'
				HB-Need ((HB-FixedKey $frame.nativeFrame) -ceq (HB-FixedKey $anchor.nativeFrame)) 'Camera/mode/jitter changed; no carried ROI proof'
				$region=@($frame.regions|Where-Object {(HB-Key $_.region.eventKey) -ceq $key})
				if(!$region.Count){foreach($enum in $frame.nativeFrame.enumeration){$e=Get-WaterTemporalEventElision $frame.nativeFrame $enum $event.region.eventKey $Evidence.eventKind;if($e.grade -ceq 'ObservedNativeEventElision'){$region=@(@{region=$e});break}}}
				HB-Need ($region.Count -eq 1) 'Selected native event mask/elision missing';foreach($pixel in $indices){HB-Need ($pixel -notin $region[0].region.current) 'Anchor ROI is no longer revealed'}
				$possible=@($Evidence.frames|Where-Object {[uint64]$_.boundary.waterTick -ge $SettledMinimumWaterTick -and $_.nativeFrame.authoredInputKey -and $_.nativeFrame.authoredInputKey -ceq $frame.nativeFrame.authoredInputKey -and $_.nativeFrame.settledVisualKey -ceq $frame.nativeFrame.settledVisualKey -and [string]$_.boundary.frame -cnotin $used}|Sort-Object {[uint64]$_.boundary.frame})
				$settledSet=@();foreach($q in $possible){if((HB-LifetimeKey $q.nativeFrame) -cne (HB-LifetimeKey $frame.nativeFrame)){continue};if($q.nativeFrame.admission.waterCurrentOnly -or !$q.nativeFrame.admission.Contains('waterContacts') -or $q.nativeFrame.admission.waterContacts){continue};foreach($enum in $q.nativeFrame.enumeration){$e=Get-WaterTemporalEventElision $q.nativeFrame $enum $event.region.eventKey $Evidence.eventKind;if($e.grade -ceq 'ObservedNativeEventElision'){$settledSet+=,$q;break}};if($settledSet.Count -eq $SettledReplicatesPerPhase){break}}
				HB-Need ($settledSet.Count -eq $SettledReplicatesPerPhase -and @($settledSet.boundary.frame|Select-Object -Unique).Count -eq $SettledReplicatesPerPhase) 'Distinct same-jitter native settled observations missing';$settled=$settledSet[0]
				HB-Need ($null -ne $settled) 'No later same-mode authored/camera/jitter native event-elided HDR baseline';$null=$used.Add([string]$settled.boundary.frame);$quiet+=,$settled.boundary.frame
				$a=HB-Luma $frame $indices normal $files;$c=HB-Luma $frame $indices currentOnly $files;$s=HB-Luma $settled $indices normal $files;$lateLuma+=,$s
				# Rest is tested within identical raster phases. A different phase can
				# quantize the same static surface differently; it is not motion.
				$localVariation=0.0;foreach($replica in $settledSet|Select-Object -Skip 1){$v=HB-Luma $replica $indices normal $files;for($j=0;$j -lt $indices.Count;$j++){$localVariation=[Math]::Max($localVariation,[Math]::Abs($v[$j]-$s[$j]))}}
				$phaseVariation=[Math]::Max($phaseVariation,$localVariation);$restGroups+=,@{candidateFrame=$frame.boundary.frame;jitterPhase=$frame.boundary.jitterPhase;frames=@($settledSet|ForEach-Object {$_.boundary.frame});maximumVariation=$localVariation}
				$error=0.0;$referenceError=0.0
				for($i=0;$i -lt $indices.Count;$i++){HB-Need ($s[$i] -gt 0) 'Settled HDR luminance must be strictly positive';$error=[Math]::Max($error,[Math]::Abs($a[$i]-$s[$i])/$s[$i]);$referenceError=[Math]::Max($referenceError,[Math]::Abs($c[$i]-$s[$i])/$s[$i])}
				HB-Need ($referenceError -le .1) 'Actual current-only revealed ROI differs from settled scene';$offset=$measure.Count+1;if($error -le .1 -and $null -eq $firstRecovered){$firstRecovered=$offset};$measure+=,@{frame=$frame.boundary.frame;acceptedViewOffset=$offset;normalRelativeError=$error;currentOnlyRelativeError=$referenceError;settledFrame=$settled.boundary.frame;pixelCount=$indices.Count}
			}
			$variation=$phaseVariation;if($SettledReplicatesPerPhase -eq 1){for($i=0;$i -lt $indices.Count;$i++){for($j=1;$j -lt 3;$j++){$variation=[Math]::Max($variation,[Math]::Abs($lateLuma[$j][$i]-$lateLuma[0][$i]))}}}
			HB-Need ($variation -eq 0) 'Later HDR ROI not independently stationary across three distinct images'
			$r.sequences+=,@{grade=if($null -ne $firstRecovered){'ObservedFixedCameraHDRRecoverySubset'}else{'Failed'};eventKey=$event.region.eventKey;anchorFrame=$anchor.boundary.frame;recoveredAtAcceptedView=$firstRecovered;settledFrames=$quiet;settledReplicatesPerPhase=$SettledReplicatesPerPhase;settledObservationGroups=$restGroups;stationarityDomain=$(if($SettledReplicatesPerPhase -eq 3){'ThreeDistinctIdenticalJitterObservationsPerCandidate'}else{'ThreeDistinctLateImages'});maximumSettledVariation=$variation;measures=$measure}
		}catch{$r.sequences+=,@{grade='Unverified';eventKey=$event.region.eventKey;anchorFrame=$anchor.boundary.frame;reason=$_.Exception.Message}}
	}}
	$r.missing+='This is the exact fixed-camera HDR subset, not composited presentation, moving-camera carried regions, other event classes or absent crest isolation.'
	return $r
}
Export-ModuleMember -Function Get-WaterTemporalBoundaryEvidence,Measure-WaterTemporalBoundaryRecovery
