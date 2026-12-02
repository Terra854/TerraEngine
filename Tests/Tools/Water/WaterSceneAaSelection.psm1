#requires -Version 7.4
# Ordinary Scene qualification/joins plus an explicit bounded native-log reader.
# Import performs no file access and launches nothing.
Set-StrictMode -Version Latest
function WSA-Need($Value,[string]$Reason){if(!$Value){throw $Reason}}
function Test-WaterSceneAaIdentity($Actual,$Expected){
	foreach($key in $Expected.Keys){if(!$Actual.Contains($key)-or [string]$Actual[$key] -cne [string]$Expected[$key]){return $false}};return $true
}
function New-WaterSceneAaNativeCache([string]$Path,[long]$StartOffset,[int]$MaximumFrames=4096){
	WSA-Need ($StartOffset -ge 0 -and $MaximumFrames -ge 8 -and $MaximumFrames -le 16384) 'Invalid native trace cache bounds'
	$file=Get-Item -LiteralPath $Path;WSA-Need ($file.Length -ge $StartOffset -and !($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) 'Native trace source differs'
	return @{path=$file.FullName;creationUtc=$file.CreationTimeUtc;offset=$StartOffset;startOffset=$StartOffset;tail=[byte[]]@();frames=@{};
		order=[Collections.Generic.Queue[string]]::new();maximumFrames=$MaximumFrames;evicted=0L;parsedRows=0L;readBytes=0L;
		pinnedFrame='';pinnedRows=[Collections.Generic.List[object]]::new();diskLookups=0L}
}
function Read-WaterSceneAaNativeFrame($Cache,[string]$Frame){
	# Read each appended byte once. A partial UTF8/log line stays private until
	# its real newline arrives; no nearby frame can replace this requested frame.
	$file=Get-Item -LiteralPath $Cache.path
	WSA-Need ($file.CreationTimeUtc -eq $Cache.creationUtc -and !($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) 'Native trace was replaced'
	WSA-Need ($Frame -cmatch '^[1-9][0-9]*$') 'Expected an exact positive native frame'
	$newFrame=$Cache.pinnedFrame -cne $Frame
	if($newFrame){
		$Cache.pinnedFrame=$Frame;$Cache.pinnedRows.Clear()
		if($Cache.frames.ContainsKey($Frame)){foreach($row in $Cache.frames[$Frame]){$Cache.pinnedRows.Add($row)}}
	}
	$stream=[IO.File]::Open($Cache.path,'Open','Read',([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
	try{
		WSA-Need ($stream.Length -ge $Cache.offset) 'Native trace was truncated';$null=$stream.Seek($Cache.offset,[IO.SeekOrigin]::Begin)
		$buffer=[byte[]]::new(1048576);$readThisCall=0
		while($readThisCall -lt 16777216 -and ($count=$stream.Read($buffer,0,$buffer.Length)) -gt 0){
			$bytes=[byte[]]::new($Cache.tail.Length+$count);[Array]::Copy($Cache.tail,0,$bytes,0,$Cache.tail.Length);[Array]::Copy($buffer,0,$bytes,$Cache.tail.Length,$count)
			$last=-1;for($i=$bytes.Length-1;$i -ge 0;--$i){if($bytes[$i] -eq 10){$last=$i;break}}
			if($last -ge 0){$text=[Text.UTF8Encoding]::new($false,$true).GetString($bytes,0,$last+1)
				foreach($line in $text.Split("`n")){
					if(!$line.StartsWith('WATER_NATIVE {',[StringComparison]::Ordinal) -or $line -notmatch '"kind"\s*:\s*"(view-admitted|water-completed|scene-ui-presentation)"'){continue}
					try{$row=ConvertFrom-Json $line.Substring(13).TrimEnd("`r") -AsHashtable -Depth 100}catch{throw 'Malformed complete native selection/fence row'}
					WSA-Need ($row.Contains('frame') -and [uint64]$row.frame -gt 0) 'Native selection/fence row lacks exact frame'
					$key=[string]$row.frame
					if($key -ceq $Frame){$Cache.pinnedRows.Add($row)}
					if(!$Cache.frames.ContainsKey($key)){$Cache.frames[$key]=[Collections.Generic.List[object]]::new();$Cache.order.Enqueue($key)}
					$Cache.frames[$key].Add($row);$Cache.parsedRows++
					while($Cache.order.Count -gt $Cache.maximumFrames){$Cache.frames.Remove($Cache.order.Dequeue());$Cache.evicted++}
				}
			}
			$Cache.tail=[byte[]]::new($bytes.Length-$last-1);[Array]::Copy($bytes,$last+1,$Cache.tail,0,$Cache.tail.Length)
			WSA-Need ($Cache.tail.Length -le 4194304) 'Native partial line exceeds bounded trace storage'
			$Cache.offset=$stream.Position;$Cache.readBytes+=$count;$readThisCall+=$count
		}
	}finally{$stream.Dispose()}
	if($newFrame -and $Cache.evicted -and ($Cache.pinnedRows.Count -lt 2 -or !@($Cache.pinnedRows|Where-Object kind -CEQ 'scene-ui-presentation').Count)){
		# A fast editor can evict the RPC frame before the first file poll. Recover
		# all exact rows from the same append-only trace; never choose a neighbor.
		WSA-Need ($Cache.offset-$Cache.startOffset -le 512MB) 'Exact native fallback exceeds the bounded trace window'
		++$Cache.diskLookups
		$stream=[IO.File]::Open($Cache.path,'Open','Read',([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
		try{
			$null=$stream.Seek($Cache.startOffset,[IO.SeekOrigin]::Begin)
			$pattern=[regex]::new('"frame"\s*:\s*"?'+$Frame+'(?="?\s*[,}])',[Text.RegularExpressions.RegexOptions]::CultureInvariant)
			$recovered=[Collections.Generic.List[object]]::new()
			$limit=$Cache.offset-$Cache.tail.Length;$tail=[byte[]]@();$buffer=[byte[]]::new(1048576)
			while($stream.Position -lt $limit){
				$count=$stream.Read($buffer,0,[Math]::Min($buffer.Length,$limit-$stream.Position));WSA-Need ($count -gt 0) 'Exact native fallback ended early'
				$bytes=[byte[]]::new($tail.Length+$count);[Array]::Copy($tail,0,$bytes,0,$tail.Length);[Array]::Copy($buffer,0,$bytes,$tail.Length,$count)
				$last=[Array]::LastIndexOf($bytes,[byte]10)
				if($last -ge 0){
					$text=[Text.UTF8Encoding]::new($false,$true).GetString($bytes,0,$last+1)
					foreach($line in $text.Split("`n")){
						if(!$line.StartsWith('WATER_NATIVE {',[StringComparison]::Ordinal) -or !$pattern.IsMatch($line) -or
							$line -notmatch '"kind"\s*:\s*"(view-admitted|water-completed|scene-ui-presentation)"'){continue}
						$row=ConvertFrom-Json $line.Substring(13) -AsHashtable -Depth 100
						if([string]$row.frame -ceq $Frame){$recovered.Add($row)}
					}
				}
				$tail=[byte[]]::new($bytes.Length-$last-1);[Array]::Copy($bytes,$last+1,$tail,0,$tail.Length)
			}
			if($recovered.Count -ge $Cache.pinnedRows.Count){$Cache.pinnedRows=$recovered}
		}finally{$stream.Dispose()}
	}
	return ,@($Cache.pinnedRows.ToArray())
}
function Get-WaterSceneAaNativeCacheFacts($Cache){
	return @{startOffset=[string]$Cache.startOffset;readOffset=[string]$Cache.offset;readBytes=[string]$Cache.readBytes;
		retainedFrames=$Cache.frames.Count;evictedFrames=[string]$Cache.evicted;parsedRows=[string]$Cache.parsedRows;partialLineBytes=$Cache.tail.Length;
		exactDiskLookups=[string]$Cache.diskLookups}
}
function Merge-WaterSceneAaArchivedTrace($LiveTrace,$Native,[string]$Frame){
	# Only the exact original settled event and trace session are admissible.
	# Later live events retain the independent native UI completion watermark.
	$events=[Collections.Generic.List[object]]::new()
	foreach($row in $Native){
		if($row.kind -ceq 'scene-ui-presentation' -and [string]$row.frame -ceq $Frame -and
			[string]$row.traceSession -ceq [string]$LiveTrace.traceSession){$events.Add($row.event)}
	}
	foreach($event in $LiveTrace.events){$events.Add($event)}
	return @{traceSession=$LiveTrace.traceSession;events=@($events.ToArray());archiveEvents=$events.Count-$LiveTrace.events.Count;liveTrace=$LiveTrace}
}
function Get-WaterSceneAaSweepOutcome($Marks,[string[]]$ExpectedIds){
	# Every original point counts, including a wrong winner or missing join.
	$missing=@($ExpectedIds|Where-Object {$id=$_;@($Marks|Where-Object id -CEQ $id).Count -ne 1})
	$failed=@($Marks|Where-Object status -CNE 'ObservedExpectedNativePixelWinner')
	$complete=$Marks.Count -eq $ExpectedIds.Count -and !$missing.Count -and !$failed.Count
	return @{complete=$complete;expectedCount=$ExpectedIds.Count;observedCount=$Marks.Count;failedCount=$failed.Count;missingOrDuplicateIds=$missing}
}
function Get-WaterSceneAaModes($State,$Definition){
	WSA-Need ($Definition.fixtureId -ceq 'water-graphics-scene-aa-v1' -and $Definition.schemaVersion -eq 1) 'Wrong pinned Scene AA definition'
	WSA-Need ($State.spatialModeMask -is [int] -or $State.spatialModeMask -is [long] -or $State.spatialModeMask -is [uint]) 'Missing exact advertised Scene mask'
	$mask=[uint32]$State.spatialModeMask;WSA-Need ($mask -gt 0 -and ($mask -band 0xffffffc0) -eq 0) 'Empty/unknown advertised Scene AA mode; do not silently omit it'
	WSA-Need ($State.affectedScope -ceq 'EditorSceneView' -and [uint64]$State.view.lifetimeGeneration -gt 0 -and $State.view.outputKind -eq 1 -and $State.view.viewType -eq 1) 'No exact Scene owner'
	$modes=@($Definition.candidateModes|Where-Object {($mask -band (1 -shl [int]$_.aaMode)) -ne 0})
	WSA-Need ($modes.Count -gt 0 -and @($modes.aaMode|Sort-Object -Unique).Count -eq $modes.Count) 'Advertised modes do not map uniquely to declared cases'
	return ,$modes
}
function Test-WaterSceneAaApplied($State,$Receipt,[uint32]$Mode,$Frozen){
	if(! (Test-WaterSceneAaIdentity $State.lifecycle $Frozen.lifecycle) -or !(Test-WaterSceneAaIdentity $State.view $Frozen.view)){throw 'Scene lifecycle/view changed; create a fresh run'}
	if([int]$Receipt.reason -ne 0){throw ('TERMINAL: AA request rejected: '+$Receipt.detail)}
	$values=@($State.effective.values|Where-Object id -eq 64)
	# Local owner revision and merged effective revision are distinct namespaces.
	return [uint64]$Receipt.appliedFrameId -gt 0 -and [string]$State.revision -ceq [string]$Receipt.effectiveRevision -and $values.Count -eq 1 -and [uint32]$values[0].value -eq $Mode
}
function Get-WaterSceneAaCompletedUiReceipt($Trace,[string]$Pose,$Graphics,$Mode,[int]$Width,[int]$Height,[uint64]$AfterSubmission=0){
	# Readiness is a real newer completed UI use, never a guessed render frame.
	# It authorizes only another attempt; the numeric winner still needs its own
	# exact same-frame UI/native/Water completion join after the request.
	$found=$null;$completion=@{}
	# Index completion once so readiness stays linear in the bounded trace size.
	foreach($event in $Trace.events){if($event.lifecycle){$key=[string]$event.lifecycle.rendererSessionGeneration+'|'+[string]$event.lifecycle.backendResourceGeneration;if(!$completion.ContainsKey($key)){$completion[$key]=0UL};$completion[$key]=[Math]::Max($completion[$key],[uint64]$event.completedUiSubmissionSerial)}}
	foreach($event in $Trace.events){
		if(!$event.drawDataInspected -or $event.sampleOverflow -ne 0 -or !$event.wsiEnqueued -or [uint64]$event.submissionSerial -le $AfterSubmission){continue}
		foreach($sample in $event.samples){
			if(!$sample.sampledByAcceptedUiSubmit -or !$sample.content){continue};$c=$sample.content
			if([string]$c.poseSequence -cne $Pose -or $c.aaMode -ne $Mode.aaMode -or $c.imageStage -cne 'composited' -or
				[string]$c.sceneAaRevision -cne [string]$Graphics.revision -or [string]$c.settingsRevision -cne [string]$Graphics.effective.revision){continue}
			if(!(Test-WaterSceneAaIdentity $c @{rendererSessionGeneration=$Graphics.lifecycle.rendererSessionGeneration;backendResourceGeneration=$Graphics.lifecycle.backendResourceGeneration;projectGeneration=$Graphics.lifecycle.projectGeneration;viewLifetimeGeneration=$Graphics.view.lifetimeGeneration;viewType=1;outputKind=1;outputId=$Graphics.view.outputId})){continue}
			if($c.internalWidth -ne $Width -or $c.internalHeight -ne $Height -or $c.outputWidth -ne $Width -or $c.outputHeight -ne $Height){continue}
			$key=[string]$c.rendererSessionGeneration+'|'+[string]$c.backendResourceGeneration
			$completed=$(if($completion.ContainsKey($key)){$completion[$key]}else{0UL})
			if($completed -lt [uint64]$event.submissionSerial){continue}
			if(!$found -or [uint64]$event.submissionSerial -gt [uint64]$found.submissionSerial){$found=@{frameId=$c.frameId;submissionSerial=$event.submissionSerial;completedUiSerial=[string]$completed;traceSession=$Trace.traceSession;content=$c}}
		}
	}
	return $found
}
function Find-WaterSceneAaPickJoin($Trace,$Native,$Pick,[string]$Pose,$Graphics,$Mode,[int]$Width,[int]$Height){
	$found=@()
	foreach($event in $Trace.events){
		if(!$event.drawDataInspected -or [int]$event.sampleOverflow -ne 0){continue}
		foreach($sample in $event.samples){
			if(!$sample.sampledByAcceptedUiSubmit -or !$sample.content){continue};$c=$sample.content
			if([string]$c.frameId -cne [string]$Pick.frameId -or [string]$c.poseSequence -cne $Pose -or [uint32]$c.aaMode -ne [uint32]$Mode.aaMode -or $c.imageStage -cne 'composited'){continue}
			if([string]$c.sceneAaRevision -cne [string]$Graphics.revision -or [string]$c.settingsRevision -cne [string]$Graphics.effective.revision){continue}
			if(!(Test-WaterSceneAaIdentity $c @{rendererSessionGeneration=$Graphics.lifecycle.rendererSessionGeneration;backendResourceGeneration=$Graphics.lifecycle.backendResourceGeneration;projectGeneration=$Graphics.lifecycle.projectGeneration;viewLifetimeGeneration=$Graphics.view.lifetimeGeneration;viewType=1;outputKind=1;outputId=$Graphics.view.outputId})){continue}
			if($c.internalWidth -ne $Width -or $c.internalHeight -ne $Height -or $c.outputWidth -ne $Width -or $c.outputHeight -ne $Height){continue}
			$complete=0UL;foreach($later in $Trace.events){if($later.lifecycle -and [string]$later.lifecycle.rendererSessionGeneration -ceq [string]$c.rendererSessionGeneration -and [string]$later.lifecycle.backendResourceGeneration -ceq [string]$c.backendResourceGeneration){$complete=[Math]::Max($complete,[uint64]$later.completedUiSubmissionSerial)}}
			if(!$event.submissionSerial -or $complete -lt [uint64]$event.submissionSerial){continue}
			$views=@($Native|Where-Object {$_.kind -ceq 'view-admitted' -and $_.outputKind -eq 1 -and [string]$_.frame -ceq [string]$c.frameId -and [string]$_.renderer -ceq [string]$c.rendererSessionGeneration -and [string]$_.backend -ceq [string]$c.backendResourceGeneration -and [string]$_.sourceTarget -ceq [string]$c.targetGeneration -and [string]$_.view -ceq [string]$c.outputId -and [string]$_.settingsRevision -ceq [string]$c.settingsRevision -and $_.aaMode -eq $Mode.aaMode -and $_.samples -eq $Mode.sampleCount -and $_.internalWidth -eq $Width -and $_.internalHeight -eq $Height})
			if($views.Count -ne 1){continue};$v=$views[0]
			if(!$v.waterDemand -or !$v.waterRecorded -or $v.waterTriangles -le 0 -or [string]$v.waterTarget -cne [string]$c.postProcessTargetGeneration -or $v.upscalingMode -ne 0 -or $v.opaqueRateAttachment -or $v.temporalResolveCount -ne $(if($Mode.aaMode -eq 5){1}else{0})){continue}
			$fences=@($Native|Where-Object {$f=$_;if($f.kind -cne 'water-completed'){return $false};foreach($k in @('frame','renderer','backend','view','sourceTarget','waterTarget','waterRevision','waterEpoch','waterTick')){if([string]$f[$k] -cne [string]$v[$k]){return $false}};return $f.samples -eq $Mode.sampleCount -and [uint64]$f.useEpoch -gt 0 -and [uint64]$f.observedEpoch -ge [uint64]$f.useEpoch})
			if($fences.Count -ne 1){continue}
			if($Pick.surfaceKind -ceq 'Water' -and ([string]$Pick.waterEpoch -cne [string]$fences[0].waterEpoch -or [string]$Pick.waterIdentity.sceneGeneration -cne [string]$fences[0].sceneGeneration)){continue}
			$found+=,@{content=$c;admission=$v;waterCompletion=$fences[0];uiSubmissionSerial=$event.submissionSerial;completedUiSerial=[string]$complete;descriptorSession=$sample.descriptorSessionIdentity;descriptorGeneration=$sample.resourceGeneration}
		}
	}
	# Repeated UI sampling of the same exact content is legal; conflicting native
	# owner tuples are not. Do not choose a nearby frame when this frame is absent.
	if(!$found.Count){return $null};$keys=@($found|ForEach-Object {($_.content|ConvertTo-Json -Depth 30 -Compress)}|Sort-Object -Unique);if($keys.Count -ne 1){return $null};return $found[-1]
}
Export-ModuleMember -Function Get-WaterSceneAaModes,Test-WaterSceneAaApplied,Find-WaterSceneAaPickJoin,New-WaterSceneAaNativeCache,Read-WaterSceneAaNativeFrame,Get-WaterSceneAaNativeCacheFacts,Get-WaterSceneAaSweepOutcome,Merge-WaterSceneAaArchivedTrace,Get-WaterSceneAaCompletedUiReceipt
