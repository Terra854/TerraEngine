#requires -Version 7.4
# Validation-only matrix protocol. This module never equates a managed receipt,
# command recording, rate tile or dedicated camera texture with a rendered pass.
# Native producer file: matrix-native-<caseId>.json, schemaVersion1,
# fixtureId game-view-graphics-native-v1; exact runNonce/bootId/caseId/hostType/requestId
# and hostManifestSha256 (the immutable lane host-manifest.json).
# Required groups (unknown fields must stay null/absent):
# owner{frameId,settingsRevision,canonicalGameRevision,canonicalGameFrameId,publicationIndex,renderer,backend,cameraId,
#       viewLifetime,outputKind,outputId,physicalPassGeneration,
#       rasterTargetGeneration,processingTargetGeneration,displayTargetGeneration}
# configuration{aaMode,upscalingMode,vrsEnabled,internalExtent,outputExtent,sharpness}
# capability{known,supported,reason,recordPath,recordSha256}
# execution{meshTaskDrawCount,indexedDrawCount,coverageSamples,temporalResolveCount,
#           spatialFilterMode,spatialFilterCount,previousFrameId,historyOwner,
#           colorResolveMode,depthResolveMode,identityResolveMode,motionDepthSample,
#           observedEligibleFragments,observedCoarseFragments,observedSensitiveFragments,observedSensitiveCoarseFragments,
#           rateEvidencePath,rateEvidenceSha256}
# submission{accepted,completed,serial,completionSerial,commandSerial}
# display{sampledGeneration,contentSerial,submitSerial,completionSerial} (editor only)
# captures[{stage,path,sha256,frameId,settingsRevision,targetGeneration,
#           processingTargetGeneration,extent,sourceEncoding,deliveredEncoding,
#           backendReadback,deterministicFallback,completed}]
# validation{requested,enabled,errorCount}; quality{reportPath,reportSha256}
# content{graphicsProfileId,graphicsProfileSha256,poseFileSha256,archiveControlsSha256,
#         actualOwnerProofPath,actualOwnerProofSha256}; producer must validate real
# frozen camera/object/deformation owners before publishing this profile.
# Quality is an independently scored artifact, never a Boolean from native code.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Get-GameViewGraphicsMatrixCases {
	$labels = @('off','fxaa','smaa','cmaa2','msaa4','taa')
	foreach ($hostType in @('EditorGameView','ExportedRuntime')) {
		foreach ($up in 0..1) { foreach ($aa in 0..5) { foreach ($vrs in @($false,$true)) {
			$prefix = if ($up   -eq   0) {'native'} else {'temporal'}
			$rate = if ($vrs) {'on'} else {'off'}
			@{caseId="$prefix-$($labels[$aa])-rate-$rate";hostType=$hostType
				requested=@{aaMode=$aa;upscalingMode=$up;vrsEnabled=$vrs;internalScale=$(if($up){0.5}else{1.0});sharpness=0.0}
				internalExtent=$(if($up){@(320,180)}else{@(640,360)});outputExtent=@(640,360);sampleCount=$(if($aa  -eq  4){4}else{1})
				expectedOutcome='Unresolved';capabilityRecord=$null
				requiredSequences=@('continuous','cut','cut-fresh','resize','resize-fresh','odd-resize','odd-resize-fresh','disocclusion','invalid-motion','eligible-coarse','hud')}
		} } }
	}
}
function Matrix-Require([bool]$Condition,[string]$Message) { if(!$Condition){throw $Message} }
function Matrix-WriteJson([string]$Path,$Value) {
	$text=ConvertTo-Json -InputObject $Value -Depth 80
	[IO.File]::WriteAllText($Path+'.pending',$text,[Text.UTF8Encoding]::new($false))
	[IO.File]::Move($Path+'.pending',$Path,$true)
}
function Matrix-Read([string]$Path) {
	$stream=[IO.File]::Open($Path,[IO.FileMode]::Open,[IO.FileAccess]::Read,([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
	$reader=[IO.StreamReader]::new($stream)
	try{return $reader.ReadToEnd()|ConvertFrom-Json -AsHashtable}finally{$reader.Dispose()}
}
function Matrix-Below([string]$Path,[string]$Root) {
	$path=[IO.Path]::GetFullPath($Path);$root=[IO.Path]::GetFullPath($Root).TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar
	return $path.StartsWith($root,[StringComparison]::OrdinalIgnoreCase)
}
function Matrix-Artifact([string]$Root,$Path,$Hash) {
	if($null  -eq  $Path   -or   $null  -eq  $Hash){return $false}
	$file=[IO.Path]::GetFullPath((Join-Path $Root ([string]$Path)))
	return (Matrix-Below $file $Root)   -and   (Test-Path -LiteralPath $file -PathType Leaf)   -and
		((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash  -ieq  [string]$Hash)
}
function Test-GameViewGraphicsMatrixNative {
	param([hashtable]$Case,[hashtable]$Observation,[AllowNull()][hashtable]$Native,[string]$Root)
	$result=@{caseId=$Case.caseId;hostType=$Case.hostType;status='Unverified';nativeExecutionVerified=$false;reason='Exact native evidence is missing.';missing=@()}
	if($null  -eq  $Native){return $result}
	try {
		foreach($key in @('runNonce','bootId','caseId','hostType','requestId','hostManifestSha256')) {
			Matrix-Require ($Native.ContainsKey($key)   -and   [string]$Native[$key]   -ceq   [string]$Observation[$key]) "Native $key belongs to another observation."
		}
		Matrix-Require ($Native.schemaVersion  -eq  1   -and   $Native.fixtureId  -ceq  'game-view-graphics-native-v1') 'Native matrix schema differs.'
		Matrix-Require ($Observation.receipt.requestId  -ceq  $Observation.requestId) 'Terminal managed receipt differs.'
		$receipt=$Observation.receipt
		if($Native.ContainsKey('validation') -and $null -ne $Native.validation -and $Native.validation.ContainsKey('errorCount') -and [int]$Native.validation.errorCount -gt 0){throw 'Vulkan validation reported errors for this exact attempt.'}
		if($receipt.state  -cin  @('RestartRequired','ScheduledRestart','Cancelled')) {throw 'A matrix live request restarted or silently cancelled.'}
		if($receipt.state   -cnotin   @('Applied','Rejected')) {$result.reason='Terminal native receipt is not available.';return $result}
		foreach($pair in @(@('owner',@('frameId','settingsRevision','canonicalGameRevision','canonicalGameFrameId','publicationIndex','renderer','backend','cameraId','viewLifetime','outputKind','outputId','physicalPassGeneration','rasterTargetGeneration','displayTargetGeneration')),
			@('configuration',@('aaMode','upscalingMode','vrsEnabled','internalExtent','outputExtent','sharpness')),
			@('capability',@('known','supported','reason','recordPath','recordSha256')),
			@('execution',@('meshTaskDrawCount','indexedDrawCount','coverageSamples','temporalResolveCount','spatialFilterMode','spatialFilterCount')),
			@('submission',@('accepted','completed','serial','completionSerial','commandSerial')),
			@('validation',@('requested','enabled','errorCount')))) {
			foreach($name in $pair[1]) {if(!$Native.ContainsKey($pair[0])  -or  $null  -eq  $Native[$pair[0]]  -or  !$Native[$pair[0]].ContainsKey($name)   -or   $null  -eq  $Native[$pair[0]][$name]){$result.missing+="$($pair[0]).$name"}}
		}
		if($result.missing.Count){$result.reason='Native execution observations are incomplete.';return $result}
		$o=$Native.owner;$c=$Native.configuration;$e=$Native.execution;$s=$Native.submission
		# The plain native path has a real presentation/raster owner but no
		# separate processing target. Require its generation only when used.
		$requiresProcessing=$c.aaMode -ne 0 -or $c.upscalingMode -ne 0 -or $c.vrsEnabled
		$processingGeneration=if($o.ContainsKey('processingTargetGeneration')){$o.processingTargetGeneration}else{$null}
		if($requiresProcessing -and !$processingGeneration){$result.missing+='owner.processingTargetGeneration'}
		foreach($field in @('frameId','renderer','backend','viewLifetime','rasterTargetGeneration','displayTargetGeneration')) {
			if([string]$o[$field] -notmatch '^[1-9][0-9]*$'){$result.missing+="owner.$field (positive actual lifetime required)"}
		}
		if($result.missing.Count){$result.reason='Native target lifetime observations are unavailable.';return $result}

		Matrix-Require ([uint64]$o.frameId -ge [uint64]$o.canonicalGameFrameId -and [uint64]$o.canonicalGameFrameId -ge [uint64]$Observation.effective.frameId -and [string]$o.canonicalGameRevision -ceq [string]$Observation.effective.revision -and
			  [string]$o.renderer  -ceq  [string]$Observation.effective.renderer   -and   [string]$o.backend  -ceq  [string]$Observation.effective.backend) 'Native owner differs from managed effective publication.'
		Matrix-Require ($s.accepted   -and   $s.completed   -and   [uint64]$s.serial  -gt  0   -and   [uint64]$s.completionSerial  -ge  [uint64]$s.serial   -and   [uint64]$s.commandSerial  -gt  0) 'Native submission has no completed actual queue owner.'
		Matrix-Require ($Native.validation.requested   -and   $Native.validation.enabled   -and   [int]$Native.validation.errorCount  -eq  0) 'Vulkan validation was absent or reported errors.'
		Matrix-Require ([uint64]$e.meshTaskDrawCount  -gt  0   -and   [uint64]$e.indexedDrawCount  -eq  0) 'Matrix geometry did not execute the actual mesh-only route.'
		$expectedKind=if($Case.hostType  -ceq  'EditorGameView'){0}else{2}
		Matrix-Require ($o.outputKind  -eq  $expectedKind) 'Captured output is a dedicated or incorrect host target.'
		# Output enum values are additionally validated by the native producer;
		# named host correlation must not be replaced by a dedicated target.
		if(!$Native.ContainsKey('normalOutput')   -or   !$Native.normalOutput){$result.missing+='normalOutput';return $result}
		if(!(Matrix-Artifact $Root $Native.capability.recordPath $Native.capability.recordSha256)   -or   !$Native.capability.known){$result.reason='Qualified capability record is missing.';return $result}
		if($receipt.state  -ceq  'Rejected') {
			Matrix-Require ($receipt.reason  -ceq  'Unsupported'   -and   !$Native.capability.supported) 'A supported row was rejected or a rejection has no capability reason.'
			Matrix-Require ([string]$Observation.effective.revision  -ceq  [string]$Observation.before.revision) 'Rejected live tuple changed the active revision.'
			foreach($field in @('aaMode','upscalingMode','vrsEnabled','sharpness')) {
				if(!$Observation.before.ContainsKey($field) -or $null -eq $Observation.before[$field]){$result.missing+="before.$field"}
				else{Matrix-Require ($c[$field] -eq $Observation.before[$field]) "Rejected live request changed active $field."}
			}
			if($result.missing.Count){$result.reason='Prior accepted tuple is not fully observed.';return $result}
			Matrix-Require (($c.internalExtent -join ',') -ceq ($Observation.before.internalExtent -join ',') -and ($c.outputExtent -join ',') -ceq ($Observation.before.outputExtent -join ',')) 'Rejected live request changed physical extents.'

		} else {
			Matrix-Require ([uint64]$receipt.appliedFrameId -gt 0 -and [uint64]$receipt.effectiveRevision -gt 0 -and [string]$receipt.effectiveRevision -ceq [string]$o.canonicalGameRevision -and [uint64]$o.frameId -ge [uint64]$receipt.appliedFrameId) 'Applied native frame is not joined to its terminal request receipt.'
			foreach($name in @('aaMode','upscalingMode','vrsEnabled','sharpness')) {Matrix-Require ($c[$name]  -eq  $Case.requested[$name]) "Actual $name differs from the requested tuple."}
			Matrix-Require (($c.internalExtent -join ',')  -ceq  ($Case.internalExtent -join ',')   -and   ($c.outputExtent -join ',')  -ceq  ($Case.outputExtent -join ',')   -and   $e.coverageSamples  -eq  $Case.sampleCount) 'Actual raster/output extents or coverage differ.'
			$temporal=$Case.requested.upscalingMode  -eq  1   -or   $Case.requested.aaMode  -eq  5
			Matrix-Require ($e.temporalResolveCount  -eq  $(if($temporal){1}else{0})) 'Actual temporal resolve count differs; combined TAA must share one history.'
			$spatial=$Case.requested.aaMode-in@(1,2,3)
			Matrix-Require ($e.spatialFilterMode  -eq  $(if($spatial){$Case.requested.aaMode}else{0})   -and   $e.spatialFilterCount  -eq  $(if($spatial){1}else{0})) 'Actual selected spatial filter was not observed.'
			if($Case.sampleCount  -eq  4) {
				foreach($field in @('colorResolveMode','depthResolveMode','identityResolveMode')) {if(!$e.ContainsKey($field)  -or  $null  -eq  $e[$field]){$result.missing+="execution.$field"}}
				if($temporal -and (!$e.ContainsKey('motionDepthSample') -or $null -eq $e.motionDepthSample)){$result.missing+='execution.motionDepthSample'}
				if($temporal -and $e.ContainsKey('motionDepthSample') -and $null -ne $e.motionDepthSample){Matrix-Require ($e.motionDepthSample  -eq  0) 'Multisample motion is not associated with the resolved depth sample.'}
			}
			if($Case.requested.vrsEnabled) {
				$eligibleMissing=@()
				foreach($field in @('observedEligibleFragments','observedCoarseFragments','rateEvidencePath','rateEvidenceSha256')){if(!$e.ContainsKey($field) -or $null -eq $e[$field]){$eligibleMissing+="execution.$field"}}
				$result.missing+=$eligibleMissing
				if(!$eligibleMissing.Count) {
					Matrix-Require ([uint64]$e.observedEligibleFragments -gt 0 -and [uint64]$e.observedCoarseFragments -gt 0) 'Completed eligible witness contains no positive eligible coarse fragments.'
					$rateValid=Matrix-Artifact $Root $e.rateEvidencePath $e.rateEvidenceSha256
					$result.eligibleWitness=@{observedEligibleFragments=$e.observedEligibleFragments;observedCoarseFragments=$e.observedCoarseFragments;artifactVerified=$rateValid;scope='eligible-only'}
					if(!$rateValid){$result.missing+='GPU rate evidence artifact'}
				}
				# Eligible evidence is useful independently, but cannot replace the
				# mandatory completed fine-rate sensitive/HUD witness or quality gates.
				$sensitiveMissing=@()
				foreach($field in @('observedSensitiveFragments','observedSensitiveCoarseFragments')){if(!$e.ContainsKey($field) -or $null -eq $e[$field]){$sensitiveMissing+="execution.$field"}}
				$result.missing+=$sensitiveMissing
				if(!$sensitiveMissing.Count){Matrix-Require ([uint64]$e.observedSensitiveFragments -gt 0 -and [uint64]$e.observedSensitiveCoarseFragments -eq 0) 'Sensitive fragments lack actual positive fine-rate proof.'}
			}
		}
		if($Case.hostType  -ceq  'EditorGameView') {
			foreach($field in @('sampledGeneration','contentSerial','submitSerial','completionSerial')){if(!$Native.ContainsKey('display')  -or  $null  -eq  $Native.display  -or  !$Native.display.ContainsKey($field)  -or  $null  -eq  $Native.display[$field]){$result.missing+="display.$field"}}
			if(!$result.missing.Count){Matrix-Require ([uint64]$Native.display.sampledGeneration  -eq  [uint64]$o.displayTargetGeneration   -and   [uint64]$Native.display.contentSerial  -gt  0   -and   [uint64]$Native.display.submitSerial  -gt  0   -and   [uint64]$Native.display.completionSerial  -ge  [uint64]$Native.display.submitSerial) 'Game View was not sampled by a completed editor submission.'}
		}
		if(!$Native.ContainsKey('captures')){$result.missing+='captures'}else{
			$processed=@($Native.captures|Where-Object stage -CEQ 'processed')
			if(!$processed.Count){$processed=@($Native.captures|Where-Object stage -CEQ 'composited')}
			if(!$processed.Count){$processed=@($Native.captures|Where-Object stage -CEQ 'legacy')}
			if($processed.Count  -ne  1){$result.missing+='one exact normal-output output-stage capture'}else{
				$cap=$processed[0]
				$captureMissing=@()
				foreach($field in @('backendReadback','deterministicFallback','completed','frameId','settingsRevision','targetGeneration','extent','sourceEncoding','deliveredEncoding','path','sha256')) {
					if(!$cap.ContainsKey($field)  -or  $null  -eq  $cap[$field]){$captureMissing+="captures.$field"}
				}
				$result.missing+=$captureMissing
				if($captureMissing.Count){$result.reason='Output-stage capture receipt is incomplete.';return $result}
				Matrix-Require ($cap.backendReadback   -and   !$cap.deterministicFallback   -and   $cap.completed   -and   [string]$cap.frameId  -ceq  [string]$o.frameId   -and   [string]$cap.settingsRevision  -ceq  [string]$o.settingsRevision   -and   ($cap.extent -join ',')  -ceq  ($c.outputExtent -join ',')) 'Output-stage capture has stale or independent ownership.'
				$captureProcessing=if($cap.ContainsKey('processingTargetGeneration')){$cap.processingTargetGeneration}else{$null}
				Matrix-Require ([string]$captureProcessing -ceq [string]$processingGeneration -and [uint64]$cap.targetGeneration -gt 0) 'Capture processing/physical target generation differs.'
				if(!(Matrix-Artifact $Root $cap.path $cap.sha256)){$result.missing+='processed native image artifact'}
			}
		}
		# Check genuine execution witnesses even when independent frozen sequence
		# evidence is missing. Both groups are still mandatory for acceptance.
		$result.nativeExecutionVerified=$result.missing.Count -eq 0
		if(!$Native.ContainsKey('content') -or $null -eq $Native.content) {$result.missing+='actual camera/object/deformation proof'}
		else {
			Matrix-Require ($Native.content.graphicsProfileId -ceq 'game-view-mesh-controls-v1' -and $Native.content.graphicsProfileSha256 -ceq '1abdc2f497c0473fc69ce1b5beccd499c161b1d5a1907f5a15d99e0642fc5c4b' -and
				$Native.content.poseFileSha256 -ceq '2ab4d4557f4f9a38069d21dfc314388248c153580bbd7d5662e32190caf60787' -and $Native.content.archiveControlsSha256 -ceq 'accb2c06ee36ef9be41698252b2d3e744a89b7dd6828d38cd303be68ab055936') 'Native frozen graphics profile differs.'
			if(!(Matrix-Artifact $Root $Native.content.actualOwnerProofPath $Native.content.actualOwnerProofSha256)){$result.missing+='actual camera/object/deformation proof'}
		}
		if($result.missing.Count){$result.reason='Native frame requires additional correlated observations.';return $result}
		if($receipt.state  -ceq  'Rejected'){$result.status='Unsupported';$result.reason=[string]$Native.capability.reason;return $result}
		if($Case.expectedOutcome  -cne  'Supported'){$result.reason='Manifest did not predeclare this exact capability as supported.';return $result}
		if(!$Native.ContainsKey('quality')  -or  $null  -eq  $Native.quality  -or  !(Matrix-Artifact $Root $Native.quality.reportPath $Native.quality.reportSha256)){$result.reason='Independent sequence, paired-edge, reset and disocclusion scoring is missing.';return $result}
		$quality=Matrix-Read (Join-Path $Root $Native.quality.reportPath)
		Matrix-Require ($quality.fixtureId -ceq 'game-view-graphics-matrix-v1' -and $quality.runNonce -ceq $Observation.runNonce -and $quality.caseId -ceq $Case.caseId -and $quality.hostType -ceq $Case.hostType -and $quality.hostManifestSha256 -ceq $Observation.hostManifestSha256) 'Independent quality report identity differs.'
		if($quality.status -ceq 'Unverified'){$result.reason='Independent image collection/scoring is incomplete.';return $result}
		Matrix-Require ($quality.status -ceq 'Passed' -and $quality.scorerVersion -ceq 'game-view-graphics-quality-v1' -and $quality.sourceImageSha256 -ceq $cap.sha256) 'Independent quality report failed or uses different source pixels.'
		foreach($sequence in $Case.requiredSequences){
			$scored=@($quality.sequences|Where-Object { $_.name  -ceq  $sequence  -and  $_.status  -ceq  'Passed' });Matrix-Require ($scored.Count  -eq  1) "Missing independently scored $sequence sequence."
			Matrix-Require ((Matrix-Artifact $Root $scored[0].candidatePath $scored[0].candidateSha256)  -and  (Matrix-Artifact $Root $scored[0].referencePath $scored[0].referenceSha256)) "Missing actual $sequence image artifacts."
			if($sequence  -in  @('cut','resize','odd-resize')){Matrix-Require ([double]::IsFinite([double]$scored[0].maximumLinearLuminanceDelta)  -and  [double]$scored[0].maximumLinearLuminanceDelta -ge 0 -and [double]$scored[0].maximumLinearLuminanceDelta -le  (1.0/255.0)) 'Reset comparison exceeds the frozen luminance error bound.'}
		}
		if($Case.requested.aaMode  -in  @(1,2,3)){Matrix-Require ([uint64]$quality.spatialChangedCodeCount  -gt  0) 'Spatial filtering changed no eligible quantized edge pixel.'}
		$result.status='Passed';$result.reason='Exact native normal-output execution and independent image evidence joined.'
	}catch{$result.status='Failed';$result.reason=$_.Exception.Message}
	return $result
}

function Matrix-Start([string]$Executable,[string[]]$Arguments,[string]$Root,[hashtable]$Environment) {
	$start=[Diagnostics.ProcessStartInfo]::new($Executable);$start.UseShellExecute=$false;$start.CreateNoWindow=$true
	$start.WindowStyle=[Diagnostics.ProcessWindowStyle]::Hidden;$start.WorkingDirectory=Split-Path $Executable
	$start.RedirectStandardOutput=$true;$start.RedirectStandardError=$true
	foreach($a in $Arguments){$start.ArgumentList.Add($a)};foreach($key in $Environment.Keys){$start.Environment[$key]=[string]$Environment[$key]}
	$p=[Diagnostics.Process]::Start($start)
	# Scope live diagnostics to this owned process while its stream copy runs.
	$out=[IO.File]::Open((Join-Path $Root 'stdout.log'),[IO.FileMode]::Create,[IO.FileAccess]::Write,[IO.FileShare]::Read)
	$err=[IO.File]::Open((Join-Path $Root 'stderr.log'),[IO.FileMode]::Create,[IO.FileAccess]::Write,[IO.FileShare]::Read)
	return @{process=$p;out=$out;err=$err;outTask=$p.StandardOutput.BaseStream.CopyToAsync($out);errTask=$p.StandardError.BaseStream.CopyToAsync($err)}
}
function Matrix-Stop($Owner) {
	$forced=$false
	try {if(!$Owner.process.HasExited){$null=$Owner.process.CloseMainWindow();if(!$Owner.process.WaitForExit(10000)){$forced=$true;$Owner.process.Kill($true);$Owner.process.WaitForExit()}}
		$null=$Owner.outTask.GetAwaiter().GetResult();$null=$Owner.errTask.GetAwaiter().GetResult()
		return @{forcedTermination=$forced;exitCode=$Owner.process.ExitCode}
	}finally{$Owner.out.Dispose();$Owner.err.Dispose();$Owner.process.Dispose()}
}
function Matrix-Tool([int]$Port,[string]$Name,[hashtable]$Arguments=@{},[int]$Timeout=10) {
	$body=@{jsonrpc='2.0';id=[guid]::NewGuid().ToString('N');method='tools/call';params=@{name=$Name;arguments=$Arguments}}|ConvertTo-Json -Depth 50 -Compress
	$r=Invoke-RestMethod -Uri "http://127.0.0.1:$Port/mcp" -Method Post -ContentType 'application/json' -Body $body -TimeoutSec $Timeout
	Matrix-Require ($null  -eq  $r.PSObject.Properties['error']) 'Owned matrix editor returned a JSON-RPC error.'
	$text=@($r.result.content|Where-Object type   -CEQ   'text');Matrix-Require ($text.Count  -eq  1) 'Native tool envelope is ambiguous.'
	$reply=$text[0].text|ConvertFrom-Json -AsHashtable;Matrix-Require $reply.ok "Native tool failed: $Name"
	return $reply.data
}
function Matrix-InitialCamera($Camera) {
	# The ordinary camera object owns the frozen origin. The Testing renderer
	# selects its shared orthographic projection for this exact protocol.
	$Camera.name='MatrixCamera';$Camera.uuid='73000000000000000000000000000001'
	$Camera.components.Transform.WorldPose.position.offsetMetres=@(0,0,0)
	$Camera.components.Transform.ParentRelativePose.translationMetres=@(0,0,0)
	return $Camera
}
function Matrix-SceneObjects($Objects) {
	# The real importer saves prefab meshes as descendants of an animator root.
	foreach($object in $Objects){
		$object
		if($object.ContainsKey('children')){Matrix-SceneObjects $object.children}
	}
}
function Matrix-ExportedLauncher([string]$Evidence,[string]$Package) {
	# The CLI derives the executable name from the project directory. Resolve
	# the official export result and require both files in this exact package.
	$result=Matrix-Read (Join-Path $Evidence 'export-result.json')
	$archive=[IO.Path]::GetFullPath($result.package.archivePath)
	Matrix-Require ($result.success -and [IO.Path]::GetDirectoryName($archive) -ieq $Package -and (Test-Path -LiteralPath $archive -PathType Leaf)) 'Real export did not publish an archive in its owned package.'
	$executable=[IO.Path]::ChangeExtension($archive,'.exe')
	Matrix-Require (Test-Path -LiteralPath $executable -PathType Leaf) 'Normal export launcher is absent.'
	return $executable
}
function Matrix-PrepareProject([string]$Install,[string]$Root,[string]$Source,[string]$Scene,[string]$Nonce) {
	# Copy explicitly supplied disposable authored/cooked inputs; never reimport
	# another run's captures or edit its source. The materializer can supply this
	# same prerequisite without turning an empty control scene into geometry proof.
	$project=Join-Path $Root 'Project';$null=[IO.Directory]::CreateDirectory($project)
	foreach($name in @('Assets','ProjectSettings','BuildProfiles','Build')) {if(Test-Path -LiteralPath (Join-Path $Source $name)){Copy-Item -LiteralPath (Join-Path $Source $name) -Destination (Join-Path $project $name) -Recurse}}
	$scenePath=Join-Path $project $Scene;Matrix-Require (Matrix-Below $scenePath $project) 'Matrix scene escapes the owned project.'
	$document=Matrix-Read $scenePath
	$sceneObjects=@(Matrix-SceneObjects $document.objects)
	foreach($name in @('slanted-panel','thin-rigid-foreground','deforming-ribbon','frozen-background')) {Matrix-Require (@($sceneObjects|Where-Object name   -CEQ   $name).Count  -eq  1) "Frozen scene omitted $name."}
	$template=Join-Path $Install 'Tests/Tools/Correctness/Fixtures/ManagedExportProject'
	$canonical=Matrix-Read (Join-Path $template 'Assets/Scenes/Startup.tescene')
	$controller=$canonical.objects[1];$controller.name='TemporalAAFixture';$controller.uuid='73000000000000000000000000000003'
	$bindings=@($controller.components.Script.BindingsJson|ConvertFrom-Json -AsHashtable);Matrix-Require ($bindings.Count  -eq  1) 'Canonical script binding is ambiguous.'
	$bindings[0].className='TemporalAAFixture';$bindings[0].bindingId='74000000000000000000000000000001';$controller.components.Script.BindingsJson=ConvertTo-Json -InputObject $bindings -Depth 40 -Compress
	$document.objects=@($document.objects|Where-Object name   -CNE   'TemporalAAFixture')+@($controller)
	if(@($sceneObjects|Where-Object {$_.components.ContainsKey('CameraComponent')}).Count  -eq  0){$document.objects+=@(Matrix-InitialCamera $canonical.objects[0])}
	Matrix-WriteJson $scenePath $document
	# Preserve the fixed-detail geometry of the frozen graphics profile in
	# the disposable editor as well as the separately configured package.
	$renderPath=Join-Path $project 'ProjectSettings/RenderSettings.json';$render=Matrix-Read $renderPath
	if(!$render.settings.ContainsKey('virtualGeometry')){$render.settings.virtualGeometry=@{}}
	$render.settings.virtualGeometry.lodErrorScale=64.0;$render.settings.virtualGeometry.maxLodDrop=0
	Matrix-WriteJson $renderPath $render
	$scriptRoot=Join-Path $project 'Assets/Scripts';$refs=Join-Path $project 'Build/Assembly-CSharp/References';$null=[IO.Directory]::CreateDirectory($scriptRoot);$null=[IO.Directory]::CreateDirectory($refs)
	Copy-Item -LiteralPath (Join-Path $Install 'Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj') -Destination $project
	Copy-Item -LiteralPath (Join-Path $Install 'Tests/Fixtures/PostProcessing/Scripts/TemporalAAFixture.cs') -Destination $scriptRoot
	Copy-Item -LiteralPath (Join-Path $Install 'Editor/Managed/TerraEngine.CSharp.dll') -Destination $refs
	Copy-Item -LiteralPath (Join-Path $Install 'Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll') -Destination $refs
	Matrix-WriteJson (Join-Path $project 'game.json') @{name='GameViewGraphicsMatrix';gameId=$Nonce;version='1.0.0';startupScene=$Scene.Replace('Assets/','')}
	$profile=Join-Path $project 'BuildProfiles/matrix.json';$null=[IO.Directory]::CreateDirectory((Split-Path $profile))
	# The explicit export profile owns the startup scene and validation switch.
	# Package this test's scene and request validation only for this disposable run.
	$matrixProfile=Matrix-Read (Join-Path $template 'BuildProfiles/correctness.json')
	$matrixProfile.startupScene=$Scene.Replace('Assets/','')
	$matrixProfile.enableVulkanValidationLayers=$true
	if(!$matrixProfile.ContainsKey('virtualGeometry')){$matrixProfile.virtualGeometry=@{}}
	$matrixProfile.virtualGeometry.lodErrorScale=64.0;$matrixProfile.virtualGeometry.maxLodDrop=0
	Matrix-WriteJson $profile $matrixProfile
	return @{project=$project;profile=$profile;scene=$scenePath;sceneSha256=(Get-FileHash $scenePath -Algorithm SHA256).Hash.ToLowerInvariant()}
}
# Prepublish the complete static witness scope before managed matrix-start.
# This is only an eligible-fragment diagnostic, never frozen animation/quality proof.
function Matrix-PublishRateScopes([string]$Lane,$Cases,[string]$ScenePath,[string]$FixturePath,[string]$Nonce,[string]$BootId,[string]$HostHash) {
	Import-Module (Join-Path $PSScriptRoot 'GameViewRateMask.psm1') -Force -Scope Local
	$objects=@(Matrix-SceneObjects (Matrix-Read $ScenePath).objects)
	$names=@('slanted-panel','thin-rigid-foreground','deforming-ribbon','frozen-background');$ids=@();$byName=[ordered]@{}
	foreach($name in $names) {
		$found=@($objects|Where-Object name -CEQ $name)
		Matrix-Require ($found.Count -eq 1 -and [string]$found[0].uuid -match '^[0-9a-fA-F]{32}$') "Rate scope needs one exact authored mesh UUID: $name"
		$id=([string]$found[0].uuid).ToLowerInvariant();$ids+=$id;$byName[$name]=$id
	}
	Matrix-Require (@($ids|Select-Object -Unique).Count -eq 4) 'Rate scope mesh UUIDs are duplicated.'
	$projection=@((2.0/640),0,0,0,0,(-2.0/360),0,0,0,0,(1.0/(0.1-16)),0,0,0,(0.1/(0.1-16)),1)|ForEach-Object{[double][float]$_}
	$cache=@{}
	foreach($case in $Cases|Where-Object {$_.requested.vrsEnabled}) {
		$key=$case.internalExtent -join 'x'
		if(!$cache.ContainsKey($key)) {
			$cache[$key]=Get-GameViewRateMask -FixturePath $FixturePath -Phase 0 -RasterWidth $case.internalExtent[0] -RasterHeight $case.internalExtent[1] -OutputWidth 640 -OutputHeight 360 -ProjectionMatrixFloat32 $projection -CameraPositionTicks 0,0,0 -SweptForeground
		}
		$mask=$cache[$key];$recipePath=Join-Path $Lane ("matrix-rate-recipe-"+$case.caseId+'.json')
		Matrix-WriteJson $recipePath @{schemaVersion=1;fixtureId='game-view-static-rate-recipe-v1';inputSha256=$mask.inputSha256;inputs=$mask.input;sceneSha256=(Get-FileHash $ScenePath -Algorithm SHA256).Hash.ToLowerInvariant();sceneMeshObjects=$byName;fixedTimeRecipe=$true;fixedCameraPhase=0;simulationTimeVerified=$false;animationCoverage='all-frozen-nearer-polygon-swept-bounds';frozenAnimatedSequenceProven=$false;nativeProjectionVerified=$false;sensitiveOrHudProof=$false}
		[IO.File]::WriteAllBytes((Join-Path $Lane ("matrix-rate-mask-"+$case.caseId+'.bin')),$mask.packedLittleEndian)
		$scope=@{schemaVersion=1;fixtureId='game-view-rate-mask-v1';runNonce=$Nonce;bootId=$BootId;caseId=$case.caseId;hostManifestSha256=$HostHash;
			rasterExtent=$case.internalExtent;outputExtent=$case.outputExtent;objectId=$ids[0];sceneMeshObjectIds=$ids;sceneMeshObjects=$byName;
			maskWords=$mask.words;maskSha256=$mask.maskSha256;projectionFloat32=$mask.expectedProjectionMatrixFloat32;cameraPositionTicks=$mask.expectedCameraPositionTicks;
			recipePath=[IO.Path]::GetFileName($recipePath);recipeSha256=(Get-FileHash $recipePath -Algorithm SHA256).Hash.ToLowerInvariant();eligiblePixelCount=$mask.eligiblePixelCount}
		$path=Join-Path $Lane ("matrix-rate-scope-"+$case.caseId+'.json');Matrix-WriteJson $path $scope
		Matrix-Require ((Get-Item $path).Length -lt 1MB) 'Native rate scope exceeds bounded JSON intake.'
	}
}
function Invoke-GameViewGraphicsMatrix {
	param([string]$InstallRoot,[string]$OutputDirectory,[int]$McpPort=43207,[int]$TimeoutSeconds=900,[string]$MatrixProjectRoot='',
		[string]$MatrixScene='Assets/Scenes/MovingEdges.tescene',[switch]$SensitiveRateWitness)
	$install=[IO.Path]::GetFullPath($InstallRoot);$root=[IO.Path]::GetFullPath($OutputDirectory)
	Matrix-Require (!$SensitiveRateWitness -or !$MatrixProjectRoot) 'Sensitive-rate qualification requires a freshly materialized disposable project.'
	Matrix-Require (!(Test-Path -LiteralPath $root)) 'Matrix output must be a fresh directory.'
	Matrix-Require (!(Matrix-Below $root $install)  -and  !(Matrix-Below $install $root)  -and  $root -ine $install) 'Matrix output and installation must be disjoint.'
	$null=[IO.Directory]::CreateDirectory($root);$nonce=[guid]::NewGuid().ToString('N')
	$cases=@(Get-GameViewGraphicsMatrixCases)
	$manifest=@{schemaVersion=1;fixtureId='game-view-graphics-matrix-v1';runNonce=$nonce;hostManifests=@{}
		poseFileSha256='2ab4d4557f4f9a38069d21dfc314388248c153580bbd7d5662e32190caf60787'
		archiveControlsSha256='accb2c06ee36ef9be41698252b2d3e744a89b7dd6828d38cd303be68ab055936'
		graphicsProfileId='game-view-mesh-controls-v1';graphicsProfileSha256='1abdc2f497c0473fc69ce1b5beccd499c161b1d5a1907f5a15d99e0642fc5c4b'
		installIdentities=@{};cases=$cases}
	# This separate qualification recipe never changes the default temporal/quality fixture.
	$manifest.sensitiveRateWitnessFixture=[bool]$SensitiveRateWitness
	$evidence=@{schemaVersion=1;fixtureId=$manifest.fixtureId;runNonce=$nonce;status='Unverified';attempts=@();lanes=@();missing=@()}
	$manifestPath=Join-Path $root 'manifest.json';$evidencePath=Join-Path $root 'evidence.json'
	try {
		foreach($relative in @('Editor/TerraEngine-Editor.exe','Editor/TerraEngine-Export.exe','Editor/TerraEngine.dll','Editor/Managed/TerraEngine.CSharp.dll','Tests/Fixtures/PostProcessing/Scripts/TemporalAAFixture.cs')) {
			$file=Join-Path $install $relative;Matrix-Require (Test-Path $file -PathType Leaf) "Missing installed matrix prerequisite: $relative"
			$manifest.installIdentities[$relative]=(Get-FileHash $file -Algorithm SHA256).Hash.ToLowerInvariant()
		}
		$shaderRoot=Join-Path $install 'Editor/Shaders'
		Matrix-Require (Test-Path $shaderRoot -PathType Container) 'Installed shader tree is missing.'
		$shaderFiles=@(Get-ChildItem -LiteralPath $shaderRoot -Recurse -File | Where-Object { $_.Extension -in @('.spv','.tspf') })
		Matrix-Require ($shaderFiles.Count -gt 0) 'Installed shader tree has no executable shader artifacts.'
		foreach($shader in $shaderFiles){$relative=[IO.Path]::GetRelativePath($install,$shader.FullName).Replace('\','/');$manifest.installIdentities[$relative]=(Get-FileHash $shader.FullName -Algorithm SHA256).Hash.ToLowerInvariant()}
		$fixture=Join-Path $install 'Tests/Fixtures/PostProcessing/MovingEdgesPoses.json';Matrix-Require ((Get-FileHash $fixture -Algorithm SHA256).Hash -ieq $manifest.poseFileSha256) 'Frozen matrix poses changed.'
		Matrix-WriteJson $manifestPath $manifest
		if(!$MatrixProjectRoot) { $MatrixProjectRoot=Matrix-NewOriginalProject $install $root $McpPort $nonce -SensitiveRateWitness:$SensitiveRateWitness }
		$input=Matrix-PrepareProject $install $root ([IO.Path]::GetFullPath($MatrixProjectRoot)) $MatrixScene $nonce
		$evidence.authored=@{sceneSha256=$input.sceneSha256;sourceProject=[IO.Path]::GetFullPath($MatrixProjectRoot)}
		$exportRoot=Join-Path $root 'export';$null=[IO.Directory]::CreateDirectory($exportRoot);$package=Join-Path $root 'Package'
		$export=Matrix-Start (Join-Path $install 'Editor/TerraEngine-Export.exe') @('--project',$input.project,'--profile',$input.profile,'--output',$package,'--evidence',$exportRoot,'--run-id',$nonce) $exportRoot @{}
		try{Matrix-Require ($export.process.WaitForExit(900000)) 'Matrix export deadline expired.';Matrix-Require ($export.process.ExitCode  -eq  0) 'Real installed matrix export failed.'}finally{$evidence.exportLifecycle=Matrix-Stop $export}
		$launcher=Matrix-ExportedLauncher $exportRoot $package
		$manifest.exportIdentities=@{launcher=(Get-FileHash $launcher -Algorithm SHA256).Hash.ToLowerInvariant();archive=(Get-FileHash ([IO.Path]::ChangeExtension($launcher,'.tepak')) -Algorithm SHA256).Hash.ToLowerInvariant()}
		foreach($hostType in @('EditorGameView','ExportedRuntime')) {
			$lane=Join-Path $root $hostType;$null=[IO.Directory]::CreateDirectory($lane)
			$environment=@{TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_ROOT=$lane;TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_RUN_NONCE=$nonce
				TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_HOST_TYPE=$hostType;TERRAENGINE_GRAPHICS_FIXTURE_DATA_ROOT=(Join-Path $lane 'SaveData');TERRAENGINE_SUPPRESS_PROJECT_RECENTS='1'}
			$exe=$launcher;$arguments=@('--observe-postprocess-temporal',$lane)
			if($hostType  -ceq  'EditorGameView') {
				Matrix-Require (@(Get-NetTCPConnection -LocalPort $McpPort -State Listen -ErrorAction SilentlyContinue).Count  -eq  0) 'Matrix editor port is already owned.'
				$prefs=Join-Path $lane 'preferences.json';Matrix-WriteJson $prefs @{recentProjects=@();autoBuildScripts=$true;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$McpPort;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true}
				$environment.TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs;$exe=Join-Path $install 'Editor/TerraEngine-Editor.exe';$arguments=@('--project',$input.project)
			}
			$owner=Matrix-Start $exe $arguments $lane $environment;$record=@{hostType=$hostType;pid=$owner.process.Id;status='Unverified'}
			try {
				$clock=[Diagnostics.Stopwatch]::StartNew()
				if($hostType  -ceq  'EditorGameView') {
					$ready=$false
					while($clock.Elapsed.TotalSeconds  -lt  $TimeoutSeconds) {
						try{$listeners=@(Get-NetTCPConnection -LocalPort $McpPort -State Listen -ErrorAction SilentlyContinue);Matrix-Require ($listeners.Count  -eq  1   -and   $listeners[0].OwningProcess  -eq  $owner.process.Id) 'Matrix listener belongs to another process.'
							$state=Matrix-Tool $McpPort 'project.state';if($state.hasProject  -and  [IO.Path]::GetFullPath($state.projectRoot) -ieq $input.project  -and  !$state.assetImportsActive){$ready=$true;break}}catch{}
						Matrix-Require (!$owner.process.HasExited) 'Matrix editor exited before readiness.';Start-Sleep -Milliseconds 200
					}
					Matrix-Require $ready 'Owned matrix editor was not ready.';$null=Matrix-Tool $McpPort 'play.enter' @{expectedState='stopped'}
				}
				$observationPath=Join-Path $lane 'matrix-observation.json';$started=$false;$last=$null;$hostHash='';$baselineSeen=$null
				while($clock.Elapsed.TotalSeconds  -lt  $TimeoutSeconds) {
					if(Test-Path $observationPath){
						try{$last=Matrix-Read $observationPath}catch{Start-Sleep -Milliseconds 100;continue}
						Matrix-Require ($last.schemaVersion  -eq  1  -and  $last.fixtureId  -ceq  $manifest.fixtureId  -and  $last.runNonce  -ceq  $nonce  -and  $last.hostType  -ceq  $hostType) 'Managed matrix observation identity differs.'
						Matrix-Require ($last.status  -cne  'Failed') "Managed matrix failed: $($last.failure)"
						if(!$started  -and  $last.phase  -ceq  'Baseline') {
							# A native capability file is optional for collection, mandatory
							# for predeclaring Supported. Unknown rows remain unresolved.
							$capPath=Join-Path $lane 'matrix-capabilities.json'
							if($null -eq $baselineSeen){$baselineSeen=$clock.Elapsed.TotalSeconds}
							if(!(Test-Path $capPath) -and $clock.Elapsed.TotalSeconds-$baselineSeen -lt 5){Start-Sleep -Milliseconds 100;continue}
							if(Test-Path $capPath){$caps=Matrix-Read $capPath;Matrix-Require ($caps.runNonce  -ceq  $nonce  -and  $caps.bootId  -ceq  $last.bootId) 'Capability record belongs to another boot.'
								foreach($case in $cases|Where-Object hostType   -CEQ   $hostType){$match=@($caps.cases|Where-Object caseId   -CEQ   $case.caseId);if($match.Count  -eq  1  -and  $match[0].known){$case.expectedOutcome=if($match[0].supported){'Supported'}else{'CapabilityLimited'};$case.capabilityRecord="$hostType/matrix-capabilities.json"}}}
							$hostManifest=@{schemaVersion=1;fixtureId=$manifest.fixtureId;runNonce=$nonce;hostType=$hostType;bootId=$last.bootId
								poseFileSha256=$manifest.poseFileSha256;archiveControlsSha256=$manifest.archiveControlsSha256;graphicsProfileId=$manifest.graphicsProfileId;graphicsProfileSha256=$manifest.graphicsProfileSha256
								sensitiveRateWitnessFixture=[bool]$SensitiveRateWitness;installIdentities=$manifest.installIdentities;cases=@($cases|Where-Object hostType  -CEQ  $hostType)}
							$hostManifestPath=Join-Path $lane 'host-manifest.json';Matrix-WriteJson $hostManifestPath $hostManifest
							$hostHash=(Get-FileHash $hostManifestPath -Algorithm SHA256).Hash.ToLowerInvariant();$manifest.hostManifests[$hostType]=@{path="$hostType/host-manifest.json";sha256=$hostHash}
							Matrix-WriteJson $manifestPath $manifest
							Matrix-PublishRateScopes $lane @($cases|Where-Object hostType -CEQ $hostType) $input.scene $fixture $nonce $last.bootId $hostHash
							Matrix-WriteJson (Join-Path $lane 'matrix-start.json') @{runNonce=$nonce;bootId=$last.bootId;manifestSha256=$hostHash};$started=$true
						}
						if($last.status  -ceq  'Collected'){break}
					}
					if($owner.process.HasExited){break};Start-Sleep -Milliseconds 100
				}
				foreach($case in $cases|Where-Object hostType   -CEQ   $hostType){
					# Keep a single checkpoint in an array so Count is the number of
					# checkpoints, even when the checkpoint is itself a hashtable.
					$attempt=@(if($last){$last.attempts|Where-Object caseId -CEQ $case.caseId})
					if($attempt.Count  -ne  1){$evidence.attempts+=@{caseId=$case.caseId;hostType=$hostType;status='Unverified';reason='Managed/native matrix checkpoint was not completed.'};continue}
					$observation=@{runNonce=$nonce;bootId=$last.bootId;caseId=$case.caseId;hostType=$hostType;hostManifestSha256=$hostHash;requestId=$attempt[0].requestId;receipt=$attempt[0].receipt;effective=$attempt[0].effective;before=$attempt[0].before}
					$nativePath=Join-Path $lane $attempt[0].nativeEvidenceFile;$native=if(Test-Path $nativePath){Matrix-Read $nativePath}else{$null}
					$qualityReference=$null
					$scorer=Join-Path $install 'Tests/Tools/PostProcessing/TestPostProcessImageQuality.ps1'
					if($native -and (Test-Path $scorer) -and (Get-Command $scorer).Parameters.ContainsKey('GameViewGraphicsMatrixManifest')) {
						$qualityPath=Join-Path $lane ("matrix-quality-report-"+$case.caseId+'.json');$scoreLogs=Join-Path $lane ('score-'+$case.caseId);$null=[IO.Directory]::CreateDirectory($scoreLogs)
						$score=Matrix-Start (Get-Command pwsh).Source @('-NoProfile','-File',$scorer,'-GameViewGraphicsMatrixManifest',$manifestPath,'-CaseId',$case.caseId,'-HostType',$hostType,'-Output',$qualityPath) $scoreLogs @{}
						try{Matrix-Require ($score.process.WaitForExit(180000)) 'Independent matrix scorer deadline expired.'}finally{$scoreLifecycle=Matrix-Stop $score}
						if(Test-Path $qualityPath){$qualityReference=@{reportPath=[IO.Path]::GetRelativePath($lane,$qualityPath);reportSha256=(Get-FileHash $qualityPath -Algorithm SHA256).Hash.ToLowerInvariant();process=$scoreLifecycle};$native.quality=$qualityReference}
					}
					$row=Test-GameViewGraphicsMatrixNative $case $observation $native $lane;$row.qualityEvidence=$qualityReference;$row.attemptId=[guid]::NewGuid().ToString('N');$row.managed=$observation;$row.nativeEvidenceFile=if($native){"$hostType/$($attempt[0].nativeEvidenceFile)"}else{$null};$evidence.attempts+=$row
				}
				$record.status=if($last  -and  $last.status  -ceq  'Collected'){'Collected'}else{'Unverified'}
			}finally{
				$record.lifecycle=Matrix-Stop $owner
				if($record.lifecycle.forcedTermination -or $record.lifecycle.exitCode -ne 0){$record.status='Failed';$record.failure='Owned matrix host did not terminate normally.'}
				if(Select-String -LiteralPath (Join-Path $lane 'stdout.log'),(Join-Path $lane 'stderr.log') -Pattern 'Validation Error|VUID-' -Quiet){$record.status='Failed';$record.failure='Vulkan validation error observed in owned host logs.'}
				$evidence.lanes+=$record
			}
		}
		Matrix-Require ($evidence.attempts.Count  -eq  48) 'Matrix must retain all48 host/case attempts.'
		$evidence.status=if(@($evidence.attempts|Where-Object status   -CEQ   'Failed').Count){'Failed'}elseif(@($evidence.attempts|Where-Object status   -CEQ   'Unverified').Count){'Unverified'}else{'Passed'}
		if(@($evidence.lanes|Where-Object status -CEQ 'Failed').Count){$evidence.status='Failed'}
		foreach($hostType in @('EditorGameView','ExportedRuntime')) {
			foreach($required in @('temporal-off-rate-on','temporal-msaa4-rate-off','temporal-msaa4-rate-on')) {
				if(@($evidence.attempts|Where-Object { $_.hostType -ceq $hostType -and $_.caseId -ceq $required -and $_.status -ceq 'Passed' }).Count -ne 1) {
					$evidence.missing+="$hostType/$required requires a positive native/image run on a qualifying adapter."
					if($evidence.status -ceq 'Passed'){$evidence.status='Unverified'}
				}
			}
		}

		return @{status=$evidence.status;evidence=$evidencePath}
	}catch{$evidence.status='Failed';$evidence.failure=$_.Exception.ToString();throw}
	finally{
		# A failed launch/import still records every requested attempt as missing,
		# while the top-level failure remains distinct from native Unsupported.
		foreach($case in $cases){if(@($evidence.attempts|Where-Object { $_.caseId  -ceq  $case.caseId  -and  $_.hostType  -ceq  $case.hostType }).Count  -eq  0){$evidence.attempts+=@{caseId=$case.caseId;hostType=$case.hostType;status='Unverified';reason='Collection did not produce the requested host/case evidence.'}}}
		Matrix-WriteJson $manifestPath $manifest;$evidence.manifestSha256=(Get-FileHash $manifestPath -Algorithm SHA256).Hash.ToLowerInvariant();Matrix-WriteJson $evidencePath $evidence}
}
Export-ModuleMember -Function Get-GameViewGraphicsMatrixCases,Test-GameViewGraphicsMatrixNative,Invoke-GameViewGraphicsMatrix

function Matrix-NewGltf([string]$FrozenPath,[string]$Destination,[switch]$SensitiveRateWitness) {
	# Authored glTF/binary inputs only. Actual import/cook and deformation proof
	# remain native operations. Nothing here generates pixels or GPU evidence.
	$fixture=Matrix-Read $FrozenPath
	Matrix-Require ((Get-FileHash $FrozenPath -Algorithm SHA256).Hash  -ieq  '2ab4d4557f4f9a38069d21dfc314388248c153580bbd7d5662e32190caf60787') 'Frozen materializer input differs.'
	$blob=[IO.MemoryStream]::new();$writer=[IO.BinaryWriter]::new($blob)
	$views=[Collections.Generic.List[object]]::new();$accessors=[Collections.Generic.List[object]]::new()
	$materials=[Collections.Generic.List[object]]::new();$meshes=[Collections.Generic.List[object]]::new();$nodes=[Collections.Generic.List[object]]::new()
	function Add-Accessor($Values,[int]$Components,[string]$Type,[string]$Format,[int]$ComponentType,[bool]$Bounds=$false) {
		while($blob.Position%4){$writer.Write([byte]0)};$offset=$blob.Position
		foreach($value in $Values){foreach($number in $value){if($Format  -ceq  'H'){$writer.Write([uint16]$number)}else{$writer.Write([single]$number)}}}
		$view=$views.Count;$views.Add(@{buffer=0;byteOffset=$offset;byteLength=$blob.Position-$offset})
		$accessor=@{bufferView=$view;componentType=$ComponentType;count=@($Values).Count;type=$Type}
		if($Bounds){$lo=@();$hi=@();for($axis=0;$axis  -lt  $Components;++$axis){$column=@($Values|ForEach-Object {$_[$axis]});$lo+=($column|Measure-Object -Minimum).Minimum;$hi+=($column|Measure-Object -Maximum).Maximum};$accessor.min=$lo;$accessor.max=$hi}
		$index=$accessors.Count;$accessors.Add($accessor);return $index
	}
	function World-Vertex($Vertex,[int]$Depth) {return ,@([single]($Vertex[0]/4096.0-320),[single](180-$Vertex[1]/4096.0),[single](-1-$Depth))}
	$first=$fixture.poses[0].pose;$geometry=@($first.geometry)
	$geometry+=@{id='frozen-background';depth=7;radiance=@(.04,.04,.04);world=@(@(-1024,-1024,-8),@(1024,-1024,-8),@(1024,1024,-8),@(-1024,1024,-8))}
	$ribbon=$null
	foreach($g in $geometry){
		$positions=if($g.ContainsKey('world')){$g.world}else{@($g.verticesTicks|ForEach-Object {World-Vertex $_ $g.depth})}
		$attrs=@{POSITION=(Add-Accessor $positions 3 'VEC3' 'f' 5126 $true)
			NORMAL=(Add-Accessor @(@(0,0,1),@(0,0,1),@(0,0,1),@(0,0,1)) 3 'VEC3' 'f' 5126)
			TEXCOORD_0=(Add-Accessor @(@(0,0),@(0,1),@(1,1),@(1,0)) 2 'VEC2' 'f' 5126)}
		if($g.id  -ceq  'deforming-ribbon'){
			$ribbon=$positions
			$attrs.JOINTS_0=Add-Accessor @(@(0,0,0,0),@(0,0,0,0),@(1,0,0,0),@(1,0,0,0)) 4 'VEC4' 'H' 5123
			$attrs.WEIGHTS_0=Add-Accessor @(@(1,0,0,0),@(1,0,0,0),@(1,0,0,0),@(1,0,0,0)) 4 'VEC4' 'f' 5126
		}
		$indices=Add-Accessor @(@(0),@(1),@(2),@(0),@(2),@(3)) 1 'SCALAR' 'H' 5123
		$material=@{name=$g.id+'-emissive';doubleSided=$true;pbrMetallicRoughness=@{baseColorFactor=@(0,0,0,1);metallicFactor=0;roughnessFactor=1};emissiveFactor=$g.radiance}
		# Static rate qualification only: genuine MASK with constant alpha one,
		# no alpha texture and unchanged radiance/geometry. Default replay stays opaque.
		if($SensitiveRateWitness -and $g.id -ceq 'frozen-background'){$material.alphaMode='MASK';$material.alphaCutoff=.5}
		$materials.Add($material)
		$meshes.Add(@{name=$g.id;primitives=@(@{attributes=$attrs;indices=$indices;material=$materials.Count-1;mode=4})});$nodes.Add(@{name=$g.id;mesh=$meshes.Count-1})
	}
	$root=@();$tip=@();for($axis=0;$axis  -lt  3;++$axis){$root+=[single](($ribbon[0][$axis]+$ribbon[1][$axis])*.5);$tip+=[single](($ribbon[2][$axis]+$ribbon[3][$axis])*.5)}
	$tipLocal=@();for($axis=0;$axis  -lt  3;++$axis){$tipLocal+=[single]($tip[$axis]-$root[$axis])}
	$nodes.Add(@{name='RibbonRoot';translation=$root;children=@(5)});$nodes.Add(@{name='RibbonTip';translation=$tipLocal});$nodes[2].skin=0
	$matrices=@(@(1,0,0,0,0,1,0,0,0,0,1,0,-$root[0],-$root[1],-$root[2],1),@(1,0,0,0,0,1,0,0,0,0,1,0,-$tip[0],-$tip[1],-$tip[2],1))
	$inverse=Add-Accessor $matrices 16 'MAT4' 'f' 5126
	$times=[Collections.Generic.List[object]]::new();$translations=[Collections.Generic.List[object]]::new()
	foreach($record in $fixture.poses){
		$times.Add(@([single]($record.phase/60.0)));$current=@($record.pose.geometry|Where-Object id  -CEQ  'deforming-ribbon')[0]
		$currentPositions=@($current.verticesTicks|ForEach-Object {World-Vertex $_ 1});$local=@()
		for($axis=0;$axis  -lt  3;++$axis){
			$delta=[single]($currentPositions[2][$axis]-$ribbon[2][$axis]);$local+=[single]($tipLocal[$axis]+$delta)
			Matrix-Require ([Math]::Abs(([single]($ribbon[3][$axis]+$delta))-$currentPositions[3][$axis])  -le  .00001) 'Frozen ribbon cannot be represented by its real two-joint translation.'
			Matrix-Require ($currentPositions[0][$axis]  -eq  $ribbon[0][$axis]  -and  $currentPositions[1][$axis]  -eq  $ribbon[1][$axis]) 'Frozen root vertices changed.'
		};$translations.Add($local)
	}
	$input=Add-Accessor $times.ToArray() 1 'SCALAR' 'f' 5126 $true;$output=Add-Accessor $translations.ToArray() 3 'VEC3' 'f' 5126
	$writer.Flush();$binary=$blob.ToArray();$writer.Dispose();$blob.Dispose()
	$gltf=@{asset=@{version='2.0';generator='TerraEngine game-view matrix original fixture v1'};scene=0
		buffers=@(@{byteLength=$binary.Length;uri=('data:application/octet-stream;base64,'+[Convert]::ToBase64String($binary))})
		bufferViews=$views.ToArray();accessors=$accessors.ToArray();materials=$materials.ToArray();meshes=$meshes.ToArray();nodes=$nodes.ToArray()
		skins=@(@{name='TwoJointRibbon';joints=@(4,5);skeleton=4;inverseBindMatrices=$inverse})
		animations=@(@{name='FrozenRibbonContinuous';samplers=@(@{input=$input;output=$output;interpolation='LINEAR'});channels=@(@{sampler=0;target=@{node=5;path='translation'}})})
		scenes=@(@{name='MovingEdgesContinuous';nodes=@(0,1,2,3,4)})}
	Matrix-WriteJson $Destination $gltf
	return @{path=$Destination;sha256=(Get-FileHash $Destination -Algorithm SHA256).Hash.ToLowerInvariant();joints=2;meshes=4;animationKeys=$times.Count;gpuExecuted=$false;sensitiveRateWitnessFixture=[bool]$SensitiveRateWitness}
}

function Matrix-NewOriginalProject([string]$Install,[string]$Root,[int]$Port,[string]$Nonce,[switch]$SensitiveRateWitness) {
	# Normal installed import and prefab publication own the asset identities.
	# This prerequisite launches only an owned disposable editor when the runner
	# is explicitly invoked; module import/materialization alone never launches it.
	$work=Join-Path $Root 'original-input';$project=Join-Path $work 'Project';$template=Join-Path $Install 'Tests/Tools/Correctness/Fixtures/ManagedExportProject'
	foreach($dir in @('Assets/Models','Assets/Scenes','ProjectSettings')){$null=[IO.Directory]::CreateDirectory((Join-Path $project $dir))}
	$canonical=Matrix-Read (Join-Path $template 'Assets/Scenes/Startup.tescene');$canonical.name='Moving Edges Matrix';$canonical.objects=@(Matrix-InitialCamera $canonical.objects[0])
	Matrix-WriteJson (Join-Path $project 'Assets/Scenes/MovingEdges.tescene') $canonical
	Matrix-WriteJson (Join-Path $project 'game.json') @{name='MatrixInputs';gameId=$Nonce;version='1.0.0';startupScene='Scenes/MovingEdges.tescene'}
	Copy-Item -LiteralPath (Join-Path $template 'ProjectSettings/ProjectSettings.terra') -Destination (Join-Path $project 'ProjectSettings')
	Copy-Item -LiteralPath (Join-Path $template 'ProjectSettings/RenderSettings.json') -Destination (Join-Path $project 'ProjectSettings')
	$renderPath=Join-Path $project 'ProjectSettings/RenderSettings.json';$render=Matrix-Read $renderPath
	$render.settings.enableIBL=0;$render.settings.indirectStrength=0.0;$render.settings.variableRateShading=$false
	$render.validationEnabled=$true;Matrix-WriteJson $renderPath $render

	$gltf=Join-Path $project 'Assets/Models/MovingEdgesContinuous.gltf'
	$input=Matrix-NewGltf (Join-Path $Install 'Tests/Fixtures/PostProcessing/MovingEdgesPoses.json') $gltf -SensitiveRateWitness:$SensitiveRateWitness
	$prefs=Join-Path $work 'preferences.json';Matrix-WriteJson $prefs @{recentProjects=@();autoBuildScripts=$false;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true}
	Matrix-Require (@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue).Count  -eq  0) 'Materializer port already has an owner.'
	$owner=Matrix-Start (Join-Path $Install 'Editor/TerraEngine-Editor.exe') @('--project',$project) $work @{TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs;TERRAENGINE_SUPPRESS_PROJECT_RECENTS='1'}
	$proof=@{status='Pending';authored=$input;project=$project}
	try{
		$clock=[Diagnostics.Stopwatch]::StartNew();$ready=$false
		while($clock.Elapsed.TotalSeconds  -lt  120){
			try{$listener=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)
				if($listener.Count  -eq  1  -and  $listener[0].OwningProcess  -eq  $owner.process.Id){$state=Matrix-Tool $Port 'project.state';if($state.hasProject  -and  [IO.Path]::GetFullPath($state.projectRoot)  -ieq  $project  -and  !$state.assetImportsActive){$ready=$true;break}}}catch{}
			Matrix-Require (!$owner.process.HasExited) 'Materializer editor exited before readiness.';Start-Sleep -Milliseconds 200
		};Matrix-Require $ready 'Materializer editor never became ready.'
		$null=Matrix-Tool $Port 'asset.import' @{path='Models/MovingEdgesContinuous.gltf';force=$true} 180;$clock.Restart();$receipt=$null
		while($clock.Elapsed.TotalSeconds  -lt  180){if(Test-Path ($gltf+'.import.json')){try{$receipt=Matrix-Read ($gltf+'.import.json')}catch{};if($receipt  -and  $receipt.status  -ceq  'Succeeded'){break}};Start-Sleep -Milliseconds 150}
		Matrix-Require ($receipt  -and  $receipt.status  -ceq  'Succeeded'  -and  @($receipt.generatedPrefabs).Count  -eq  1  -and  @($receipt.generatedMeshes).Count  -eq  4) 'Actual imported frozen assets are incomplete.'
		$instance=Matrix-Tool $Port 'prefab.instantiate_many' @{prefab=$receipt.generatedPrefabs[0].guid;count=1;columns=1;spacing=1;origin=@(0,0,0);namePrefix='MovingEdges'}
		Matrix-Require ($instance.instanceCount  -eq  1  -and  $instance.rootCount  -eq  1) 'Actual frozen prefab instance is incomplete.'
		$null=Matrix-Tool $Port 'scene.save';$proof.import=$receipt;$proof.instantiation=$instance;$proof.status='Imported'
	}finally{$proof.lifecycle=Matrix-Stop $owner;Matrix-WriteJson (Join-Path $work 'materialization.json') $proof}
	Matrix-Require (!$proof.lifecycle.forcedTermination  -and  $proof.lifecycle.exitCode  -eq  0) 'Materializer editor did not exit cleanly.'
	return $project
}
