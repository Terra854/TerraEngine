#requires -Version 7.4
# Offline event-bound collection only. No function launches a host, advances a
# provider, changes settings or promotes a missing native mask into acceptance.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function WT-Need($ok,$why){if(!$ok){throw ('Unverified|'+$why)}}
function WT-Fail($ok,$why){if(!$ok){throw ('Failed|'+$why)}}
function WT-Canonical($value){
	if($value -is [Collections.IDictionary]){$keys=[string[]]$value.Keys;[Array]::Sort($keys,[StringComparer]::Ordinal);$copy=[ordered]@{};foreach($key in $keys){$copy[$key]=WT-Canonical $value[$key]};return $copy}
	if($value -is [Collections.IEnumerable] -and $value -isnot [string]){$items=@();foreach($item in $value){$items+=,(WT-Canonical $item)};return ,$items};return $value
}
function WT-Json($value){ConvertTo-Json -InputObject (WT-Canonical $value) -Depth 80 -Compress}
function WT-Key($row,[string[]]$fields){(@($fields|ForEach-Object {[string]$row[$_]})) -join '|'}
function WT-Equal($a,$b,[string[]]$fields){foreach($k in $fields){if([string]$a[$k] -cne [string]$b[$k]){return $false}};return $true}
function WT-Artifact($root,$path,$files){& $files {param($r,$p) Get-WaterProbeArtifact $r $p} $root $path}
function WT-Hash($value){[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes((WT-Json $value)))).ToLowerInvariant()}
function WT-SortedEvents($rows){
	# Sort exact serialized keys, preserving duplicates: multiplicity is part of
	# the real submitted event set, never an opportunity to pair by source alone.
	return ,@($rows|ForEach-Object {WT-Json $_}|Sort-Object -CaseSensitive)
}
function Get-WaterTemporalLane {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$LaneRoot,
		[Parameter(Mandatory)][ValidateSet('Crest','Wake','Pour','Splash')][string]$EventKind,
		[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$SourceId,
		[Parameter(Mandatory)][string]$ProbeFilesModule,
		[ValidateSet('Candidate','CurrentOnly','Settled')][string]$Role='Candidate')
	$files=Import-Module (Resolve-Path $ProbeFilesModule).Path -PassThru
	$root=(Resolve-Path -LiteralPath $LaneRoot).Path
	& $files {param($p) Assert-WaterProbeNoReparseAncestor $p} $root
	# The copied authored closure is independent from frame/time counters.
	$authoredKey=$null;$planPath=Join-Path (Split-Path $root -Parent) 'kinematic-plan.json'
	if(Test-Path -LiteralPath $planPath){$plan=Get-Content -LiteralPath $planPath -Raw|ConvertFrom-Json -AsHashtable -Depth 80;$authoredKey=WT-Hash @($plan.inputs|Sort-Object path|ForEach-Object {@{path=$_.path;sha256=$_.sha256}})}
	$result=@{schemaVersion=1;fixtureId='water-temporal-lane-v1';role=$Role;root=$root;eventKind=$EventKind;sourceId=$SourceId;grade='Unverified';frames=@();rejected=@();missing=@();validationErrors=0;counts=@{}}
	$trace=Join-Path $root 'stderr.log';WT-Need ([IO.File]::Exists($trace)) 'Native trace absent'
	$admitted=@{};$water=@{};$contacts=@{};$effects=@{};$contactDraw=@{};$effectDraw=@{};$permits=@{};$outputs=[Collections.Generic.List[object]]::new();$coverage=[Collections.Generic.List[object]]::new();$enumerations=[Collections.Generic.List[object]]::new();$normalCoverage=[Collections.Generic.List[object]]::new()
	$owner=@('frame','renderer','backend','view','sourceTarget','waterTarget','waterRevision','waterEpoch','waterTick')
	$put={param($map,$key,$row) if($map.ContainsKey($key)){WT-Fail ((WT-Json $map[$key]) -ceq (WT-Json $row)) 'Conflicting exact native identity'}else{$map[$key]=$row}}
	foreach($line in [IO.File]::ReadLines($trace)){
		if($line.Contains('VUID-') -or $line.Contains('Validation Error')){$result.validationErrors++}
		if(!$line.StartsWith('WATER_NATIVE {',[StringComparison]::Ordinal)){continue}
		WT-Fail ($line.Length -le 8388608) 'Oversized native trace row'
		$row=ConvertFrom-Json -InputObject $line.Substring(13) -AsHashtable -Depth 100
		WT-Fail ($row.schemaVersion -eq 1) 'Unknown native trace schema'
		switch -CaseSensitive ($row.kind){
			'view-admitted' {& $put $admitted (WT-Key $row @('frame','renderer','backend','publicationIndex')) $row}
			'water-completed' {& $put $water (WT-Key $row $owner) $row}
			'water-contacts-completed' {& $put $contacts (WT-Key $row $owner) $row}
			'water-effects-completed' {& $put $effects (WT-Key $row $owner) $row}
			'water-contacts-submitted' {& $put $contactDraw (WT-Key $row $owner) $row}
			'water-effects-submitted' {& $put $effectDraw (WT-Key $row $owner) $row}
			'water-capture-permit-accepted' {& $put $permits (WT-Key $row @('runNonce','permitId','ordinal')) $row}
			'water-output-completed' {$outputs.Add($row)}
			'water-event-coverage-completed' {$coverage.Add($row)}
			'water-event-coverage-frame-completed' {$enumerations.Add($row)}
			'water-normal-history-coverage-completed' {$normalCoverage.Add($row)}
		}
	}
	$result.counts=@{completedColorRows=$outputs.Count;permitRows=$permits.Count;eventCoverageRows=$coverage.Count;normalCoverageRows=$normalCoverage.Count;qualifiedFrames=0;unmatchedFrames=0}
	foreach($output in $outputs){
		try {
			WT-Need ($output.capturePermit -and $output.captureProof -and $output.captureProof.scope) 'Only explicit permit captures qualify this event replay'
			$p=$output.capturePermit;$scope=$output.captureProof.scope;$proof=$output.captureProof
			$accept=$permits[(WT-Key $p @('runNonce','permitId','ordinal'))]
			WT-Need ($accept -and $accept.accepted -is [bool] -and $accept.accepted -and $p.queueAccepted -is [bool] -and $p.queueAccepted) 'No exact accepted capture permit'
			WT-Fail ((WT-Json $accept.scope) -ceq (WT-Json $scope)) 'Permit accepted a different immutable scope'
			$a=$admitted[(WT-Key $output @('frame','renderer','backend','publicationIndex'))]
			WT-Need ($null -ne $a) 'No exact admitted view'
			WT-Fail ((WT-Equal $a $output @('frame','renderer','backend','publicationIndex','settingsRevision','frameSlot','presentationTarget'))) 'Color/readback owner differs from admitted view'
			$w=$water[(WT-Key $a $owner)];WT-Need ($w -and [ulong]$w.useEpoch -gt 0 -and [ulong]$w.observedEpoch -ge [ulong]$w.useEpoch) 'No covering actual Water completion'
			WT-Fail ($a.frameSlot -eq $w.frameSlot -and [ulong]$output.coveringFenceEpoch -gt 0 -and [ulong]$output.readbackSerial -gt 0) 'Wrong completion slot/empty color fence'
			WT-Fail ((WT-Equal $scope @{frame=$a.frame;renderer=$a.renderer;backend=$a.backend;referenceViewId=$a.view;settingsRevision=$a.settingsRevision;waterRevision=$a.waterRevision;waterEpoch=$a.waterEpoch;waterTick=$a.waterTick} @('frame','renderer','backend','referenceViewId','settingsRevision','waterRevision','waterEpoch','waterTick'))) 'Copied camera scope/Water phase differs from admitted view'
			WT-Fail ($proof.samples -eq $a.samples -and $proof.aaMode -eq $a.aaMode -and $proof.upscalingMode -eq $a.upscalingMode -and ($proof.internalExtent -join ',') -ceq (@($a.internalWidth,$a.internalHeight) -join ',') -and ($proof.outputExtent -join ',') -ceq (@($output.width,$output.height) -join ',')) 'Actual raster/configuration differs'
			WT-Need ($output.imageStage -ceq 'Composited' -and $output.encoding -in @(1,2) -and [string]$output.deviceUuid -cmatch '^[0-9a-f]{32}$') 'Completed known-transfer normal color missing'
			if($Role -ceq 'CurrentOnly'){WT-Fail ($a.waterCurrentOnly -is [bool] -and $a.waterCurrentOnly -and $a.waterHistoryFallbackReason -ceq 'CurrentOnlyReference') 'Reference is not explicit native current-only reconstruction'}
			$events=@();$draw=$null;$done=$null
			if($EventKind -in @('Wake','Splash')){
				$draw=$contactDraw[(WT-Key $a $owner)];$done=$contacts[(WT-Key $a $owner)]
				if($draw){$events=@($draw.events|Where-Object {$_.objectId -ceq $SourceId -and (($EventKind -ceq 'Wake' -and $_.kind -eq 0) -or ($EventKind -ceq 'Splash' -and $_.kind -in @(1,2,3)))})}
			}elseif($EventKind -ceq 'Pour'){
				$draw=$effectDraw[(WT-Key $a $owner)];$done=$effects[(WT-Key $a $owner)]
				# The currently emitted source summary cannot authenticate every
				# parcel key. Preserve actual impact sequence keys as a subset only.
				if($draw){$events=@($draw.uploadedImpacts|Where-Object source -CEQ $SourceId)}
			}
			$maskRows=@($coverage|Where-Object {[string]$_.frame -ceq [string]$a.frame -and [string]$_.renderer -ceq [string]$a.renderer -and [string]$_.backend -ceq [string]$a.backend -and $_.Contains('sourceId') -and $_.sourceId -ceq $SourceId})
			$currentSubmitted=$draw -and $done -and [ulong]$done.useEpoch -gt 0 -and [ulong]$done.observedEpoch -ge [ulong]$done.useEpoch -and $events.Count -gt 0
			$enumerationRows=@($enumerations|Where-Object {[string]$_.frame -ceq [string]$a.frame -and [string]$_.renderer -ceq [string]$a.renderer -and [string]$_.backend -ceq [string]$a.backend})
			$explicitCurrentOnlyContactElision=$Role -ceq 'CurrentOnly' -and $EventKind -in @('Wake','Splash') -and $a.Contains('waterContacts') -and $a.waterContacts -is [bool] -and !$a.waterContacts
			$normalRows=@($normalCoverage|Where-Object {[string]$_.frame -ceq [string]$a.frame -and [string]$_.renderer -ceq [string]$a.renderer -and [string]$_.backend -ceq [string]$a.backend})
			WT-Need ($currentSubmitted -or $maskRows.Count -gt 0 -or $enumerationRows.Count -gt 0 -or $explicitCurrentOnlyContactElision -or ($EventKind -ceq 'Crest' -and $normalRows.Count -gt 0)) 'No selected current event submission/fence or actual per-event prior/settled mask receipt'
			# A prior-only selected event legitimately has no CURRENT draw row.
			# Its real mask is validated separately against this exact color fence;
			# no missing prior geometry or mask is replaced by a fabricated zero.
			if(!$currentSubmitted){$events=@()}
			$pairEvents=if($draw -and $EventKind -in @('Wake','Splash')){@($draw.events)}elseif($draw -and $EventKind -ceq 'Pour'){@($draw.uploadedImpacts)}else{@()}
			if($done -and $done.Contains('frameSlot')){WT-Fail ($done.frameSlot -eq $a.frameSlot) 'Effect completion slot differs'}
			$artifact=WT-Artifact $root $output.path $files
			WT-Need ($artifact -and [long]$artifact.bytes -eq [long]$output.bytes -and [long]$artifact.bytes -eq [long]$output.width*$output.height*4) 'Color bytes/extent missing'
			$ordered=WT-SortedEvents $pairEvents
			# Cross-run keys omit counter namespaces; physical conditions and exact
			# authored/native event keys remain. No tick/source-only shortcut exists.
			$camera=@($proof.cameraLocal,$proof.referenceCell,$proof.referenceOffsetMetres,$proof.viewMatrixColumnMajor,$proof.projectionMatrixColumnMajor)
			$jitterPhase=if($proof.Contains('temporalJitterPhase')){$proof.temporalJitterPhase}else{$null}
			$configuration=@($proof.samples,$proof.aaMode,$proof.upscalingMode,$proof.internalExtent,$proof.outputExtent,$output.encoding,$jitterPhase)
			$phase=@([string]$scope.waterEpoch,[string]$scope.waterTick,[string]$scope.waterRevision)
			$pair=WT-Hash @($output.deviceUuid,$camera,$configuration,$phase,$ordered)
			$result.frames+=,@{grade='ObservedNativeEventFrameSubset';role=$Role;eventKind=$EventKind;sourceId=$SourceId;authoredInputKey=$authoredKey;settledVisualKey=(WT-Hash @($output.deviceUuid,$camera,$configuration,$authoredKey));pairKey=$pair;cameraPhaseKey=(WT-Hash @($output.deviceUuid,$camera,$configuration,$phase));eventKeys=$ordered;scope=$scope;proof=$proof;admission=$a;completion=$w;eventCompletion=$done;color=$output;artifact=$artifact;root=$root;normalCoverage=$normalRows;enumeration=$enumerationRows;coverage=@($coverage|Where-Object {[string]$_.frame -ceq [string]$a.frame -and [string]$_.renderer -ceq [string]$a.renderer -and [string]$_.backend -ceq [string]$a.backend});eventCoverageGrade='Unverified';pixelGrade='Unverified'}
		}catch{if($_.Exception.Message.StartsWith('Failed|')){$result.grade='Failed'};$result.rejected+=,@{frame=$output.frame;reason=$_.Exception.Message}}
	}
	$result.counts.qualifiedFrames=$result.frames.Count;$result.counts.unmatchedFrames=$result.rejected.Count
	if($EventKind -ceq 'Crest'){$result.missing+='Combined normal history is correlated only as a surface subset; no unique conserved crest/closed ROI association is inferred'}
	if($EventKind -ceq 'Pour'){$result.missing+='Impact-sequence subset is observed; complete actual parcel/stream event identity still requires the native coverage producer'}
	if($result.validationErrors){$result.grade='Failed';$result.missing+='Actual Vulkan validation diagnostics present'}
	$result.missing+='Event-specific current/prior local mask, settled reference and predecessor-linked recovery require separate native proof'
	return $result
}
function Compare-WaterTemporalLanes {
	[CmdletBinding()]param([Parameter(Mandatory)]$Candidate,[Parameter(Mandatory)]$CurrentOnly,$Settled)
	$r=@{schemaVersion=1;fixtureId='water-temporal-sequence-v1';grade='Unverified';candidateCount=$Candidate.frames.Count;referenceCount=$CurrentOnly.frames.Count;cameraPhaseMatches=0;cameraPhaseMatchingFrames=0;exactEventMatches=0;exactEventPairs=0;pairs=@();missing=@()}
	WT-Fail ($Candidate.eventKind -ceq $CurrentOnly.eventKind -and $Candidate.sourceId -ceq $CurrentOnly.sourceId -and $Candidate.role -ceq 'Candidate' -and $CurrentOnly.role -ceq 'CurrentOnly') 'Lane role/event/source differs'
	$matchedCamera=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal);$matchedEvents=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
	$references=@{};$camera=@{};foreach($f in $CurrentOnly.frames){if(!$references.ContainsKey($f.pairKey)){$references[$f.pairKey]=[Collections.Generic.List[object]]::new()};$references[$f.pairKey].Add($f);$camera[$f.cameraPhaseKey]=$true}
	foreach($f in $Candidate.frames){
		if($camera.ContainsKey($f.cameraPhaseKey)){$r.cameraPhaseMatchingFrames++;$null=$matchedCamera.Add($f.cameraPhaseKey)}
		if(!$references.ContainsKey($f.pairKey)){continue}
		foreach($ref in $references[$f.pairKey]){$r.exactEventPairs++;$null=$matchedEvents.Add($f.pairKey);$r.pairs+=,@{pairKey=$f.pairKey;candidateFrame=$f.color.frame;referenceFrame=$ref.color.frame;waterTick=$f.scope.waterTick;eventKeys=$f.eventKeys;candidateArtifact=$f.artifact;referenceArtifact=$ref.artifact;localCoverage='Unverified';settledReference='Unverified';recovery='Unverified'}}
	}
	$r.cameraPhaseMatches=$matchedCamera.Count;$r.exactEventMatches=$matchedEvents.Count
	if($Candidate.grade -ceq 'Failed' -or $CurrentOnly.grade -ceq 'Failed' -or ($Settled -and $Settled.grade -ceq 'Failed')){$r.grade='Failed'}
	if(!$r.exactEventMatches){$r.missing+='No exact same-event/camera/settings/Water-phase image pair; camera/tick-only overlap is not acceptance'}
	$r.missing+='No local pixel grade without completed per-event current/prior native mask and independently paired positive settled reference'
	return $r
}
function Get-WaterTemporalEventRegion {
	# Consume the real per-event R32 receipt, never the combined surface mask.
	# Mapping uses the exact positive-weight 2x2 raster footprint of the temporal
	# resolve, preserving all physical sample lanes before selecting output pixels.
	[CmdletBinding()]param([Parameter(Mandatory)]$Frame,[Parameter(Mandatory)]$Receipt,
		[Parameter(Mandatory)][ValidateSet('Crest','Wake','Pour','Splash')][string]$EventKind,
		[Parameter(Mandatory)][string]$ProbeFilesModule)
	$r=@{grade='Unverified';current=@();prior=@();vacated=@();eventKey=$null;missing=@()}
	try {
		$m=$Receipt;$a=$Frame.admission;$o=$Frame.color
		WT-Need ($m.kind -ceq 'water-event-coverage-completed' -and $m.schemaVersion -eq 1 -and $m.eventScoped -is [bool] -and $m.eventScoped -and $m.surfaceIncluded -is [bool] -and !$m.surfaceIncluded) 'Actual isolated event mask unavailable'
		WT-Fail ((WT-Equal $m $o @('frame','renderer','backend','publicationIndex','settingsRevision','presentationTarget','frameSlot'))) 'Event mask/color immutable owner differs'
		WT-Fail ((WT-Equal $m $a @('view','sourceTarget','waterRevision','waterEpoch','waterTick')) -and [string]$m.sceneGeneration -ceq [string]$Frame.completion.sceneGeneration) 'Event mask/Water scope differs'
		WT-Fail ([ulong]$m.coveringFenceEpoch -gt 0 -and [string]$m.coveringFenceEpoch -ceq [string]$o.coveringFenceEpoch -and [string]$m.colorReadbackSerial -ceq [string]$o.readbackSerial) 'Event mask is not covered by the same explicit color command/fence'
		WT-Fail ([string]$m.temporalRecordingId -ceq [string]$Frame.proof.temporalRecordingId -and [ulong]$m.temporalRecordingId -gt 0 -and [uint64]$m.temporalPreviousFrameId -eq [uint64]$Frame.proof.temporalPreviousFrameId) 'Actual temporal recording/predecessor differs'
		$kinds=switch($EventKind){'Wake'{@('Wake')};'Splash'{@('SplashEntry','SplashExit','SplashUnclassified')};'Pour'{@('Pour','PourSplash')};default{@()}}
		WT-Need ($m.eventKind -cin $kinds -and $m.eventKey -is [Collections.IDictionary] -and $m.eventKey.Count -gt 0) 'Qualified native event kind/key unavailable'
		# Native source impacts retain both Stream and Splash class bits.
		# Match that exact ABI; accepting either bit alone loses provenance.
		$class=switch($m.eventKind){'Wake'{1024};'Pour'{4096};'PourSplash'{6144};default{2048}}
		WT-Fail ($m.sourceId -ceq $Frame.sourceId) 'Event mask belongs to another source'
		WT-Fail ($m.classBits -eq $class -and $m.normalized -is [bool] -and $m.normalized -and $m.currentLaneMask -eq 15 -and $m.priorLaneMask -eq 240 -and $m.samples -in @(1,4) -and $m.samples -eq $a.samples) 'Mask class/normalization/physical sample ABI differs'
		WT-Fail ($m.format -ceq 'R32_UINT_LE' -and $m.width -gt 0 -and $m.height -gt 0 -and ($m.internalExtent -join ',') -ceq (@($a.internalWidth,$a.internalHeight) -join ',') -and ($m.outputExtent -join ',') -ceq (@($o.width,$o.height) -join ',') -and ($m.internalExtent -join ',') -ceq (@($m.width,$m.height) -join ',')) 'Actual mask/output extents differ'
		WT-Need ([BitConverter]::IsLittleEndian -and $m.currentJitterUV.Count -eq 2 -and $m.previousJitterUV.Count -eq 2) 'Exact native mask byte order/jitter missing'
		foreach($v in @($m.currentJitterUV)+@($m.previousJitterUV)){WT-Fail ($v -isnot [bool] -and $v -isnot [string] -and [double]::IsFinite([double]$v)) 'Invalid native jitter'}
		$files=Import-Module (Resolve-Path $ProbeFilesModule).Path -PassThru;$artifact=WT-Artifact $Frame.root $m.path $files
		$count=[long]$m.width*$m.height
		WT-Fail ($count -le 4194304 -and $artifact -and [long]$artifact.bytes -eq $count*4 -and [long]$m.bytes -eq $count*4 -and $artifact.sha256 -ceq $m.sha256) 'Mask bytes/hash/count differs or exceeds 16MiB'
		$bytes=[IO.File]::ReadAllBytes((Join-Path $Frame.root $m.path));$words=[uint32[]]::new($count);[Buffer]::BlockCopy($bytes,0,$words,0,$bytes.Length)
		$all=(1 -shl [int]$m.samples)-1;$minX=[int]$m.width;$minY=[int]$m.height;$maxX=-1;$maxY=-1;$nativeCurrent=0;$nativePrior=0;$nativeVacated=0
		for($i=0;$i -lt $count;$i++){
			[uint64]$value=$words[$i];if($value -eq 0){continue}
			$cur=$value -band 15;$old=($value -shr 4) -band 15
			WT-Fail (($value -band 0x07c0e000) -eq 0 -and ($value -band 0x08000000) -eq 0 -and (($cur -bor $old) -band (15 -bxor $all)) -eq 0 -and ($value -band 0x1f00) -eq $class -and ($cur -bor $old) -ne 0) 'Invalid/foreign event mask bits'
			$vac=($old -band ($all -bxor $cur)) -ne 0;$new=($cur -band ($all -bxor $old)) -ne 0
			$mixed=$m.samples -eq 4 -and (($cur -ne 0 -and $cur -ne $all) -or ($old -ne 0 -and $old -ne $all) -or $cur -ne $old)
			[uint64]$flags=0x80000000L;if($new){$flags=$flags -bor 0x10000000};if($mixed){$flags=$flags -bor 0x20000000};if($vac){$flags=$flags -bor 0x40000000}
			WT-Fail (($value -band 0xf8000000L) -eq $flags) 'Normalized event mask flags differ from actual lanes'
			if($cur){$nativeCurrent++};if($old){$nativePrior++};if($vac){$nativeVacated++}
			$x=$i%$m.width;$y=[int][math]::Floor($i/$m.width);$minX=[math]::Min($minX,$x);$maxX=[math]::Max($maxX,$x);$minY=[math]::Min($minY,$y);$maxY=[math]::Max($maxY,$y)
		}
		WT-Fail ($nativeCurrent -eq $m.currentPixels -and $nativePrior -eq $m.priorPixels -and $nativeVacated -eq $m.vacatedPixels) 'Native mask summary counts disagree with actual bytes'
		$current=[Collections.Generic.HashSet[int]]::new();$prior=[Collections.Generic.HashSet[int]]::new();$vacated=[Collections.Generic.HashSet[int]]::new()
		if($maxX -ge 0){
			$ow=[int]$o.width;$oh=[int]$o.height;$iw=[int]$m.width;$ih=[int]$m.height;$jx=[double]$m.currentJitterUV[0];$jy=[double]$m.currentJitterUV[1]
			$x0=[math]::Max(0,[int][math]::Floor((($minX-1.5)/$iw-$jx)*$ow-.5));$x1=[math]::Min($ow-1,[int][math]::Ceiling((($maxX+1.5)/$iw-$jx)*$ow-.5))
			$y0=[math]::Max(0,[int][math]::Floor((($minY-1.5)/$ih-$jy)*$oh-.5));$y1=[math]::Min($oh-1,[int][math]::Ceiling((($maxY+1.5)/$ih-$jy)*$oh-.5))
			for($y=$y0;$y -le $y1;$y++){for($x=$x0;$x -le $x1;$x++){
				$gx=[math]::Clamp(($x+.5)/$ow+$jx,0.0,1.0)*$iw-.5;$gy=[math]::Clamp(($y+.5)/$oh+$jy,0.0,1.0)*$ih-.5
				$bx=[int][math]::Floor($gx);$by=[int][math]::Floor($gy);$fx=$gx-$bx;$fy=$gy-$by;$cur=0;$old=0
				for($dy=0;$dy -lt 2;$dy++){for($dx=0;$dx -lt 2;$dx++){
					$weight=$(if($dx){$fx}else{1-$fx})*$(if($dy){$fy}else{1-$fy});if($weight -le 0){continue}
					$ix=[math]::Clamp($bx+$dx,0,$iw-1);$iy=[math]::Clamp($by+$dy,0,$ih-1);$v=$words[$iy*$iw+$ix];$cur=$cur -bor ($v -band 15);$old=$old -bor (($v -shr 4) -band 15)
				}}
				$index=$y*$ow+$x;if($cur){$null=$current.Add($index)};if($old){$null=$prior.Add($index)};if(!$cur -and $old){$null=$vacated.Add($index)}
			}}
		}
		$r.grade='ObservedNativeEventRegion';$r.eventKey=$m.eventKey;$r.eventKind=$m.eventKind;$r.current=@($current|Sort-Object);$r.prior=@($prior|Sort-Object);$r.vacated=@($vacated|Sort-Object);$r.artifact=$artifact;$r.receipt=$m
	}catch{if($_.Exception.Message.StartsWith('Failed|')){$r.grade='Failed'};$r.missing+=,$_.Exception.Message}
	return $r
}
function WT-Luminance($frame,[int[]]$indices,$files){
	$artifact=WT-Artifact $frame.root $frame.color.path $files
	WT-Fail ($artifact -and $artifact.sha256 -ceq $frame.artifact.sha256 -and [long]$artifact.bytes -eq [long]$frame.color.width*$frame.color.height*4) 'Previously qualified color bytes changed'
	$bytes=[IO.File]::ReadAllBytes((Join-Path $frame.root $frame.color.path));$luma=[double[]]::new($indices.Count)
	for($i=0;$i -lt $indices.Count;$i++){
		$rgb=[double[]]::new(3);for($c=0;$c -lt 3;$c++){$v=$bytes[$indices[$i]*4+$c]/255.0;if($frame.color.encoding -eq 2){$v=if($v -le .04045){$v/12.92}else{[math]::Pow(($v+.055)/1.055,2.4)}};$rgb[$c]=$v}
		$luma[$i]=.2126*$rgb[0]+.7152*$rgb[1]+.0722*$rgb[2]
	};return ,$luma
}
function Get-WaterTemporalEventElision {
	# Explicit completed, exhaustive native enumeration can prove no selected
	# capsule draw. It is not a zero-filled mask or an inference from no log row.
	[CmdletBinding()]param([Parameter(Mandatory)]$Frame,[Parameter(Mandatory)]$Receipt,
		[Parameter(Mandatory)]$EventKey,[ValidateSet('Wake','Splash','Pour')][string]$EventKind='Wake')
	$r=@{grade='Unverified';eventKey=$EventKey;current=@();prior=@();vacated=@();receipt=$Receipt;missing=@()}
	try {
		$m=$Receipt;$o=$Frame.color;$a=$Frame.admission
		WT-Need ($m.kind -ceq 'water-event-coverage-frame-completed' -and $m.schemaVersion -eq 1 -and $m.completeNativeEnumeration -is [bool] -and $m.completeNativeEnumeration -and $m.enumerationDomain -ceq 'NativeCapsuleEffectPlan') 'Exhaustive native capsule-plan enumeration unavailable'
		WT-Fail ((WT-Equal $m $o @('frame','renderer','backend','publicationIndex','settingsRevision','presentationTarget','frameSlot','coveringFenceEpoch')) -and [string]$m.colorReadbackSerial -ceq [string]$o.readbackSerial) 'Native elision/color command/fence differs'
		WT-Fail ((WT-Equal $m $a @('view','sourceTarget','waterRevision','waterEpoch','waterTick')) -and [string]$m.temporalRecordingId -ceq [string]$Frame.proof.temporalRecordingId -and [ulong]$m.temporalRecordingId -gt 0 -and [uint64]$m.temporalPreviousFrameId -eq [uint64]$Frame.proof.temporalPreviousFrameId) 'Native elision/history/Water owner differs'
		WT-Fail ([string]$m.sceneGeneration -ceq [string]$Frame.completion.sceneGeneration -and $m.samples -eq $a.samples -and ($m.internalExtent -join ',') -ceq (@($a.internalWidth,$a.internalHeight) -join ',') -and ($m.outputExtent -join ',') -ceq (@($o.width,$o.height) -join ',')) 'Native elision scene/raster shape differs'
		WT-Need ($m.currentJitterUV.Count -eq 2) 'Native elision current-camera jitter proof missing'
		foreach($v in @($m.currentJitterUV)){WT-Fail ($v -isnot [bool] -and $v -isnot [string] -and [double]::IsFinite([double]$v)) 'Invalid native elision jitter'}
		$domain=if($EventKind -ceq 'Pour'){'Stream'}else{'Contact'}
		WT-Need ($domain -cin $m.eventDomains -and $m.availableEvents -eq $m.capturedEvents -and !$m.truncated -and $m.eventKeys.Count -eq $m.availableEvents) 'Native enumeration is truncated/incomplete for this event domain'
		$key=WT-Json $EventKey;foreach($actual in $m.eventKeys){WT-Need ((WT-Json $actual) -cne $key) 'Selected event is present and needs its real per-event mask'}
		$r.grade='ObservedNativeEventElision';$r.proofScope='CompletedNativePlanNoSelectedDraw';$r.eventKind=$EventKind
	}catch{if($_.Exception.Message.StartsWith('Failed|')){$r.grade='Failed'};$r.missing+=,$_.Exception.Message}
	return $r
}
function Measure-WaterTemporalRecovery {
	# Caller supplies three actual predecessor-linked candidates and their exact
	# per-frame same-event current-only and independently settled references.
	# Moving-camera anchor transport is deliberately not guessed from screen IDs.
	[CmdletBinding()]param([Parameter(Mandatory)][object[]]$CandidateFrames,
		[Parameter(Mandatory)][object[]]$CurrentOnlyFrames,[Parameter(Mandatory)][object[]]$SettledFrames,
		[Parameter(Mandatory)][string]$ProbeFilesModule)
	$r=@{grade='Unverified';pixelCriterionSatisfied=$false;recoveredAtAcceptedView=$null;nativeOwnerGrade='Unverified';cameraRoute='Unverified';frames=@();missing=@()}
	try {
		WT-Need ($CandidateFrames.Count -eq 3 -and $CurrentOnlyFrames.Count -eq 3 -and $SettledFrames.Count -eq 3) 'Three real candidate/reference/settled frames required'
		$files=Import-Module (Resolve-Path $ProbeFilesModule).Path -PassThru
		$anchor=$CandidateFrames[0];WT-Need ($anchor.region.grade -ceq 'ObservedNativeEventRegion' -and $anchor.region.vacated.Count -gt 0) 'No actual selected-event revealed region'
		$mask=[int[]]$anchor.region.vacated;$event=WT-Json $anchor.region.eventKey
		$cameraFields=@('cameraLocal','referenceCell','referenceOffsetMetres','viewMatrixColumnMajor','projectionMatrixColumnMajor')
		$anchorCamera=WT-Hash @($cameraFields|ForEach-Object {$anchor.proof[$_]});$lateLuminances=@();$lateFrames=[Collections.Generic.HashSet[string]]::new();$usesLate=$false
		for($i=0;$i -lt 3;$i++){
			$c=$CandidateFrames[$i];$ref=$CurrentOnlyFrames[$i];$settled=$SettledFrames[$i]
			foreach($f in @($c,$ref,$settled)){
				WT-Need ($f.grade -ceq 'ObservedNativeEventFrameSubset') 'Native color/event owner is not qualified'
				if($f -ne $ref){WT-Need ($f.region.grade -cin @('ObservedNativeEventRegion','ObservedNativeEventElision')) 'Native candidate/settled event-region owner is not qualified';WT-Fail ((WT-Json $f.region.eventKey) -ceq $event) 'Reference changed selected actual event key'}
				if($f -eq $settled -and $f.cameraPhaseKey -cne $c.cameraPhaseKey){
					# A quiet reference is a later state of the same authored scene,
					# not a replay of transient ripple tessellation or Water time.
					WT-Need ($f.Contains('authoredInputKey') -and $f.authoredInputKey -and $f.authoredInputKey -ceq $c.authoredInputKey -and $f.settledVisualKey -ceq $c.settledVisualKey) 'Late reference authored/camera/mode/jitter identity unavailable or different'
					WT-Need ((WT-Equal $f.scope $c.scope @('project','play','renderer','backend','scene','cameraId','viewLifetime','referenceViewId','settingsRevision','waterEpoch')) -and [uint64]$f.scope.waterTick -gt [uint64]$c.scope.waterTick) 'Late reference is not later in the same unchanged physical view'
					WT-Need ($f.region.grade -ceq 'ObservedNativeEventElision' -and $f.admission.Contains('waterContacts') -and !$f.admission.waterContacts -and $f.admission.waterCurrentOnly -is [bool] -and !$f.admission.waterCurrentOnly) 'Late native contact/event absence unavailable'
					WT-Need ($lateFrames.Add([string]$f.color.frame)) 'Repeated late image cannot prove return to rest';$usesLate=$true
				}else{WT-Fail ($f.cameraPhaseKey -ceq $c.cameraPhaseKey) 'Reference camera/settings/Water phase differs'}
				if($f.Contains('region')){WT-Fail (($f.region.receipt.currentJitterUV -join ',') -ceq ($c.region.receipt.currentJitterUV -join ',')) 'Reference actual raster jitter differs'}
			}
			if(!$ref.Contains('region')){WT-Fail ($c.Contains('eventSetPairKey') -and $ref.pairKey -ceq $c.eventSetPairKey) 'Current-only color does not match complete actual current event set';WT-Need ($ref.proof.Contains('temporalJitterPhase') -and $c.proof.Contains('temporalJitterPhase') -and $ref.proof.temporalJitterPhase -eq $c.proof.temporalJitterPhase) 'Exact current-only raster jitter phase missing'}
			WT-Fail ($ref.role -ceq 'CurrentOnly' -and $ref.admission.waterCurrentOnly -and $ref.admission.waterHistoryFallbackReason -ceq 'CurrentOnlyReference' -and $settled.role -ceq 'Settled') 'Actual independent reference roles differ'
			WT-Need ((WT-Hash @($cameraFields|ForEach-Object {$c.proof[$_]})) -ceq $anchorCamera) 'Moving camera needs a native carried/reprojected anchor region; stale screen indices are forbidden'
			if($i){
				WT-Fail ([string]$c.proof.temporalPreviousFrameId -ceq [string]$CandidateFrames[$i-1].color.frame -and (WT-Equal $c.scope $CandidateFrames[$i-1].scope @('project','play','renderer','backend','cameraId','viewLifetime','referenceViewId','settingsRevision'))) 'Captures are not consecutive accepted views of one exact lifetime'
			}
			$current=[Collections.Generic.HashSet[int]]::new([int[]]$c.region.current)
			$settledCurrent=[Collections.Generic.HashSet[int]]::new([int[]]$settled.region.current);$settledPrior=[Collections.Generic.HashSet[int]]::new([int[]]$settled.region.prior)
			foreach($index in $mask){WT-Need (!$current.Contains($index) -and !$settledCurrent.Contains($index) -and !$settledPrior.Contains($index)) 'Anchor region is not actually revealed/independently settled'}
			$cv=WT-Luminance $c $mask $files;$rv=WT-Luminance $ref $mask $files;$sv=WT-Luminance $settled $mask $files;$lateLuminances+=,$sv;$max=0.0;$refMax=0.0
			for($j=0;$j -lt $mask.Count;$j++){WT-Need ($sv[$j] -gt 0) 'Actual settled luminance is not strictly positive';$max=[math]::Max($max,[math]::Abs($cv[$j]-$sv[$j])/$sv[$j]);$refMax=[math]::Max($refMax,[math]::Abs($rv[$j]-$sv[$j])/$sv[$j])}
			WT-Need ($refMax -le .1) 'Current-only image does not match the independently settled revealed reference'
			$r.frames+=,@{acceptedViewOffset=$i+1;frame=$c.color.frame;predecessor=$c.proof.temporalPreviousFrameId;maximumPixelRelativeError=$max;currentOnlySettledMaximumRelativeError=$refMax;pixelCount=$mask.Count;criterionSatisfied=($max -le .1)}
			if($max -le .1 -and $null -eq $r.recoveredAtAcceptedView){$r.recoveredAtAcceptedView=$i+1}
		}
		if($usesLate){
			$variation=0.0;for($j=0;$j -lt $mask.Count;$j++){for($k=1;$k -lt 3;$k++){$variation=[Math]::Max($variation,[Math]::Abs($lateLuminances[$k][$j]-$lateLuminances[0][$j]))}}
			$r.settledVisualComparability=@{sameAuthoredCameraSettings=$true;sameMode=$true;distinctLateFrames=@($lateFrames);nativeSelectedEventElided=$true;maximumDecodedLuminanceVariation=$variation;restCriterion='ExactDecodedLuminanceAtTestedROIThroughThreeActualLateImages';grade=if($variation -eq 0){'ObservedLocalReturnToRest'}else{'Unverified'}}
			WT-Need ($variation -eq 0) 'Late ROI has not independently returned to exact decoded rest; measured variation retained'
		}
		$r.nativeOwnerGrade='ObservedPerEventColorFenceAndMask';$r.cameraRoute='Fixed';$r.pixelCriterionSatisfied=$null -ne $r.recoveredAtAcceptedView
		$r.grade=if($r.pixelCriterionSatisfied){'ObservedEventRecovery'}else{'Failed'}
		$r.missing+='Scope is the supplied actual event/reference cohort; other transient kinds, moving-camera carried regions and independent authored-control qualification are not inferred'
	}catch{if($_.Exception.Message.StartsWith('Failed|')){$r.grade='Failed'};$r.missing+=,$_.Exception.Message}
	return $r
}
function Add-WaterTemporalEventRegions {
	[CmdletBinding()]param([Parameter(Mandatory)]$Lane,[Parameter(Mandatory)][string]$ProbeFilesModule)
	$Lane.eventFrames=@();$Lane.maskDiagnostics=@();$Lane.normalHistoryArtifacts=@()
	foreach($frame in $Lane.frames){foreach($receipt in $frame.normalCoverage){
		$record=Get-WaterNormalHistoryArtifact $frame $receipt $ProbeFilesModule
		$Lane.normalHistoryArtifacts+=,$record;if($record.grade -ceq 'Failed'){$Lane.grade='Failed'}
	}}
	foreach($frame in $Lane.frames){foreach($receipt in $frame.coverage){
		if(!$receipt.Contains('sourceId') -or $receipt.sourceId -cne $Lane.sourceId){continue}
		$region=Get-WaterTemporalEventRegion $frame $receipt $Lane.eventKind $ProbeFilesModule
		if($region.grade -ceq 'ObservedNativeEventRegion'){
			$eventFrame=@{};foreach($key in $frame.Keys){$eventFrame[$key]=$frame[$key]}
			$eventFrame.region=$region;$eventFrame.eventSetPairKey=$frame.pairKey;$eventFrame.eventKeyHash=WT-Hash $region.eventKey
			# Keep the complete submitted event-set key as well as the selected
			# mask key; extra overlapping effects must not disappear from pairing.
			$eventFrame.pairKey=WT-Hash @($frame.pairKey,$region.eventKey)
			$Lane.eventFrames+=,$eventFrame
		}else{if($region.grade -ceq 'Failed'){$Lane.grade='Failed'};$Lane.maskDiagnostics+=,@{frame=$frame.color.frame;grade=$region.grade;missing=$region.missing}}
	}}
	return $Lane
}
function Get-WaterNormalHistoryArtifact {
	# Combined Water coverage has no unique crest association. Preserve its real
	# native owner and bytes for phase/closed-ROI analysis, without event relabels.
	[CmdletBinding()]param([Parameter(Mandatory)]$Frame,[Parameter(Mandatory)]$Receipt,
		[Parameter(Mandatory)][string]$ProbeFilesModule)
	$r=@{grade='Unverified';crestIsolation='Unverified';eventScoped=$false;missing=@()}
	try {
		$m=$Receipt;$a=$Frame.admission;$o=$Frame.color
		WT-Need ($m.kind -ceq 'water-normal-history-coverage-completed' -and $m.coverageDomain -ceq 'NativeCombinedWaterHistoryPlan' -and $m.surfaceIncluded -is [bool] -and $m.surfaceIncluded -and $m.eventScoped -is [bool] -and !$m.eventScoped) 'Actual combined normal-history receipt unavailable'
		WT-Fail ((WT-Equal $m $o @('frame','renderer','backend','publicationIndex','settingsRevision','presentationTarget','frameSlot','coveringFenceEpoch')) -and [string]$m.colorReadbackSerial -ceq [string]$o.readbackSerial -and [ulong]$m.coveringFenceEpoch -gt 0) 'Combined mask/color command/fence differs'
		WT-Fail ((WT-Equal $m $a @('view','sourceTarget','waterRevision','waterEpoch','waterTick')) -and [string]$m.temporalRecordingId -ceq [string]$Frame.proof.temporalRecordingId -and [ulong]$m.temporalRecordingId -gt 0) 'Combined mask native history/Water owner differs'
		WT-Fail ($m.format -ceq 'R32_UINT_LE' -and $m.normalized -is [bool] -and $m.normalized -and $m.samples -in @(1,4) -and $m.samples -eq $a.samples -and ($m.internalExtent -join ',') -ceq (@($m.width,$m.height) -join ',') -and ($m.internalExtent -join ',') -ceq (@($a.internalWidth,$a.internalHeight) -join ',') -and ($m.outputExtent -join ',') -ceq (@($o.width,$o.height) -join ',')) 'Combined mask format/raster differs'
		$files=Import-Module (Resolve-Path $ProbeFilesModule).Path -PassThru;$artifact=WT-Artifact $Frame.root $m.path $files
		WT-Fail ($artifact -and [long]$artifact.bytes -eq [long]$m.width*$m.height*4 -and [long]$m.bytes -eq [long]$artifact.bytes -and $artifact.sha256 -ceq $m.sha256) 'Combined mask bytes/hash differ'
		$r.grade='ObservedNormalHistoryArtifactSubset';$r.artifact=$artifact;$r.receipt=$m
		$r.missing+='A conserved phase/probe projection alone does not isolate a crest. Both source geometry owners, declared ROI and exclusion of every other crest/body/effect/boundary are still required; moving-anchor transport is not assumed'
	}catch{if($_.Exception.Message.StartsWith('Failed|')){$r.grade='Failed'};$r.missing+=,$_.Exception.Message}
	return $r
}
function Get-WaterTemporalRecoverySequences {
	[CmdletBinding()]param([Parameter(Mandatory)]$Candidate,[Parameter(Mandatory)]$CurrentOnly,$Settled,
		[Parameter(Mandatory)][string]$ProbeFilesModule)
	$r=@{grade='Unverified';nativeEventRegions=$Candidate.eventFrames.Count;anchors=0;measuredPasses=0;sequences=@();missing=@()}
	if(!$Settled -or !$Settled.Contains('eventFrames')){$r.missing+='Independent settled event-region lane unavailable';return $r}
	# Retired keys can have no per-event raster at all. Only the producer's
	# completed exhaustive enumeration may prove their native draw elision.
	$known=@{};foreach($frame in $Candidate.eventFrames){$known[$frame.eventKeyHash]=$frame.region.eventKey}
	foreach($lane in @($Candidate,$Settled)){
		$present=@{};foreach($frame in $lane.eventFrames){$present[([string]$frame.color.frame+'|'+$frame.eventKeyHash)]=$true}
		foreach($base in $lane.frames){foreach($hash in $known.Keys){
			if($present.ContainsKey([string]$base.color.frame+'|'+$hash)){continue}
			foreach($enumeration in $base.enumeration){
				if($lane.eventKind -ceq 'Crest'){continue}
				$region=Get-WaterTemporalEventElision $base $enumeration $known[$hash] $lane.eventKind
				if($region.grade -cne 'ObservedNativeEventElision'){continue}
				$frame=@{};foreach($key in $base.Keys){$frame[$key]=$base[$key]}
				$frame.region=$region;$frame.eventKeyHash=$hash;$frame.eventSetPairKey=$base.pairKey;$frame.pairKey=WT-Hash @($base.pairKey,$region.eventKey)
				$lane.eventFrames+=,$frame;$present[([string]$base.color.frame+'|'+$hash)]=$true;break
			}
		}}
	}
	foreach($anchor in $Candidate.eventFrames){
		if(!$anchor.region.vacated.Count){continue};$r.anchors++
		try {
			$c=@($anchor)
			for($i=1;$i -lt 3;$i++){
				$next=@($Candidate.eventFrames|Where-Object {$_.eventKeyHash -ceq $anchor.eventKeyHash -and [string]$_.proof.temporalPreviousFrameId -ceq [string]$c[$i-1].color.frame})
				WT-Need ($next.Count -eq 1) 'Missing/ambiguous next captured accepted view of the same selected event';$c+=,$next[0]
			}
			$references=@();$quiet=@()
			foreach($frame in $c){
				$ref=@($CurrentOnly.frames|Where-Object pairKey -CEQ $frame.eventSetPairKey)
				WT-Need ($ref.Count -eq 1) 'No unique exact same-event/configuration/phase/jitter current-only frame';$references+=,$ref[0]
				$settledMatch=@($Settled.eventFrames|Where-Object {$_.eventKeyHash -ceq $frame.eventKeyHash -and ($_.cameraPhaseKey -ceq $frame.cameraPhaseKey -or ($_.Contains('settledVisualKey') -and $frame.Contains('settledVisualKey') -and $_.settledVisualKey -ceq $frame.settledVisualKey -and [uint64]$_.scope.waterTick -gt [uint64]$frame.scope.waterTick))} |Sort-Object {[uint64]$_.color.frame})
				$already=@($quiet|ForEach-Object {[string]$_.color.frame});$settledMatch=@($settledMatch|Where-Object {[string]$_.color.frame -cnotin $already})
				WT-Need ($settledMatch.Count -gt 0) 'No independent settled frame with exact selected event/camera/settings/jitter; later Water time is allowed only with native rest proof';$quiet+=,$settledMatch[0]
			}
			$score=Measure-WaterTemporalRecovery $c $references $quiet $ProbeFilesModule
			$r.sequences+=,@{eventKey=$anchor.region.eventKey;anchorFrame=$anchor.color.frame;score=$score}
			if($score.pixelCriterionSatisfied){$r.measuredPasses++};if($score.grade -ceq 'Failed'){$r.grade='Failed'}
		}catch{$r.sequences+=,@{eventKey=$anchor.region.eventKey;anchorFrame=$anchor.color.frame;score=@{grade='Unverified';reason=$_.Exception.Message}}}
	}
	$r.missing+='Overall scenario qualification still requires both fixed/moving routes and all requested transient/control cases; no absent scenario is inferred'
	return $r
}
Export-ModuleMember -Function Get-WaterTemporalLane,Compare-WaterTemporalLanes,Get-WaterTemporalEventRegion,Get-WaterTemporalEventElision,Measure-WaterTemporalRecovery,Add-WaterTemporalEventRegions,Get-WaterTemporalRecoverySequences,Get-WaterNormalHistoryArtifact
