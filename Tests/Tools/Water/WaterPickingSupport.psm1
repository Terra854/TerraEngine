# CPU targeting and envelope assertions only; importing this module cannot launch.
Set-StrictMode -Version Latest
function Get-WaterPickCases($Marks) {
	$ids=@('wet-1','wet-3','foreground-3','bare-hole-1','bare-hole-3')
	$result=@();foreach($id in $ids){$mark=@($Marks|Where-Object id -CEQ $id);if($mark.Count -ne 1){throw "Missing unique original mark $id"}
		$result+=@{id=$id;scene=$mark[0].scene;worldPoint=$mark[0].positionMetres;expectedId=$mark[0].expectedId;expectedKind=$(if($id.StartsWith('wet-')){'Water'}else{'Mesh'});holeEntry=$(if($mark[0].ContainsKey('holeEntryMetres')){$mark[0].holeEntryMetres}else{$null})}
	};return ,$result
}
function Assert-WaterPickEnvelope($Pick,$Case) {
	if(!$Pick.ContainsKey('surfaceKind')){throw 'Typed Water serialization unavailable: surfaceKind missing'}
	if($Pick.surfaceKind -cne $Case.expectedKind -or $Pick.objectId -cne $Case.expectedId){throw "Wrong native winner for $($Case.id): $($Pick.surfaceKind) $($Pick.objectId)"}
	if([uint64]$Pick.frameId -eq 0){throw 'Missing real native pick frame'}
	$zero='0'*32
	if($Case.expectedKind -ceq 'Water'){
		foreach($field in @('waterIdentity','waterComponentGeneration','waterEpoch')){if(!$Pick.ContainsKey($field)){throw "Typed Water serialization unavailable: $field missing"}}
		if($Pick.meshId -cne $zero -or $Pick.materialId -cne $zero -or $Pick.waterIdentity.objectId -cne $Case.expectedId){throw 'Water owner must use its typed identity and empty mesh/material namespaces'}
		foreach($name in @('sceneGeneration','objectGeneration','authoredRevision')){if(!$Pick.waterIdentity.ContainsKey($name) -or [uint64]$Pick.waterIdentity[$name] -eq 0){throw "Missing positive Water $name"}}
		if([uint64]$Pick.waterComponentGeneration -eq 0 -or [uint64]$Pick.waterEpoch -eq 0){throw 'Water attachment/epoch proof missing'}
		foreach($name in @('packetId','clusterId','meshletId','selectedLod','debugIdentity')){if([uint32]$Pick[$name] -ne 0){throw 'Water pick incorrectly carries virtual geometry diagnostics'}}
	}else{if($Pick.meshId -ceq $zero){throw 'A foreground/floor Mesh must retain its genuine mesh UUID'}}
	return $true
}
function Find-WaterPickPoseJoin($Trace,$Pick,[string]$PoseSequence,[int]$Width,[int]$Height) {
	foreach($event in $Trace.events){foreach($sample in $event.samples){
		if(!$sample.sampledByAcceptedUiSubmit -or !$sample.content){continue};$c=$sample.content
		if([string]$c.frameId -cne [string]$Pick.frameId -or [string]$c.poseSequence -cne $PoseSequence -or [int]$c.aaMode -ne 4){continue}
		if($c.internalWidth -ne $Width -or $c.internalHeight -ne $Height -or $c.outputWidth -ne $Width -or $c.outputHeight -ne $Height){continue}
		return @{scope='ExactPickFrameScenePoseAndAA';content=$c;eventSequence=$event.eventSequence;uiSubmissionSerial=$event.submissionSerial;descriptorSessionIdentity=$sample.descriptorSessionIdentity;resourceGeneration=$sample.resourceGeneration}
	}};return $null
}
function Get-WaterPickTraceCoverage($Trace,$Pick,[string]$PoseSequence,[int]$Width,[int]$Height) {
	# Summarize actual accepted UI samples only. A newer UI frame cannot certify
	# an earlier native pick; it only explains why a fresh request may be needed.
	$frames=@();$matchingFrame=@()
	foreach($event in $Trace.events){foreach($sample in $event.samples){
		if(!$sample.sampledByAcceptedUiSubmit -or !$sample.content){continue};$c=$sample.content
		if([string]$c.frameId -ceq [string]$Pick.frameId){$matchingFrame+=,$c}
		if([string]$c.poseSequence -ceq $PoseSequence -and [int]$c.aaMode -eq 4 -and
			$c.internalWidth -eq $Width -and $c.internalHeight -eq $Height -and $c.outputWidth -eq $Width -and $c.outputHeight -eq $Height){$frames+=,[uint64]$c.frameId}
	}}
	return @{pickFrame=[string]$Pick.frameId;expectedPose=$PoseSequence;expectedExtent=@($Width,$Height);
		traceSession=$Trace.traceSession;oldestSequence=$Trace.oldestSequence;latestSequence=$Trace.latestSequence;droppedCount=$Trace.droppedCount;
		matchingFrameContents=$matchingFrame;qualifiedSampleCount=$frames.Count;
		latestQualifiedFrame=$(if($frames.Count){[string](($frames|Measure-Object -Maximum).Maximum)}else{'0'})}
}

function Measure-WaterMsaaResolve($Pixel,[int]$ColorFormat,[int]$DepthFormat) {
	# Observe only the compiled color/depth witness. An old identity-only row
	# or an unsupported format cannot supply a resolve comparison.
	if (($Pixel.witnessHeader -join ',') -cne (@($Pixel.pixel[0],$Pixel.pixel[1],4,0x57415334) -join ',') -or
		$Pixel.physicalColor.Count -ne 4 -or $Pixel.physicalDepth.Count -ne 4 -or $Pixel.resolvedColor.Count -ne 4 -or
		$ColorFormat -notin 97,109 -or $DepthFormat -notin 124,126) {
		throw 'Missing native four-sample HDR/depth witness or exact format.'
	}
	# R16G16B16A16_SFLOAT has 10 mantissa bits and a 2^-24 minimum step.
	# R32G32B32A32_SFLOAT has 23 mantissa bits and a 2^-149 minimum step.
	$precision,$minimumExponent = if ($ColorFormat -eq 97) { 10,-24 } else { 23,-149 }
	$expected = @(0.0,0.0,0.0,0.0)
	$absoluteError = @()
	$colorContrast = $false
	for ($channel=0; $channel -lt 4; ++$channel) {
		foreach ($sample in $Pixel.physicalColor) {
			if ($sample.Count -ne 4 -or $null -eq $sample[$channel] -or ![double]::IsFinite([double]$sample[$channel])) {
				throw 'Invalid physical HDR sample.'
			}
			$expected[$channel] += [double]$sample[$channel] / 4.0
			$colorContrast = $colorContrast -or $sample[$channel] -ne $Pixel.physicalColor[0][$channel]
		}
		$actual = $Pixel.resolvedColor[$channel]
		if ($null -eq $actual -or ![double]::IsFinite([double]$actual)) { throw 'Invalid resolved HDR value.' }
		$magnitude = [Math]::Abs($expected[$channel])
		$exponent = if ($magnitude -gt 0.0) { [Math]::Floor([Math]::Log2($magnitude)) - $precision } else { $minimumExponent }
		$tolerance = [Math]::Pow(2, [Math]::Max($minimumExponent,$exponent))
		$errorInChannel = [Math]::Abs([double]$actual - $expected[$channel])
		if ($errorInChannel -gt $tolerance) { throw "Native HDR resolve is outside one format ULP of the four-sample mean at channel $channel." }
		$absoluteError += $errorInChannel
	}
	foreach ($depth in @($Pixel.physicalDepth) + @($Pixel.resolvedDepth)) {
		if ($null -eq $depth -or ![double]::IsFinite([double]$depth) -or $depth -lt 0.0 -or $depth -gt 1.0) {
			throw 'Invalid physical/resolved depth value.'
		}
	}
	if ($Pixel.resolvedDepth -ne $Pixel.physicalDepth[0]) { throw 'Native depth resolve differs from physical sample zero.' }
	return @{expectedColor=$expected;absoluteColorError=$absoluteError;colorHasContrast=$colorContrast;
		depthHasContrast=(@($Pixel.physicalDepth | Where-Object { $_ -ne $Pixel.physicalDepth[0] }).Count -gt 0)}
}
Export-ModuleMember -Function Get-WaterPickCases,Assert-WaterPickEnvelope,Find-WaterPickPoseJoin,Get-WaterPickTraceCoverage,Measure-WaterMsaaResolve
